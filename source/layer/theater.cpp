// TotK VR: theater mode. See theater.h for the frame path.
#define VK_USE_PLATFORM_WIN32_KHR
#include "theater.h"

#include <windows.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <wrl/client.h>

#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D12
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <algorithm>
#include <functional>
#include <array>
#include <atomic>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <unordered_map>
#include <vector>

#include "controls.h"
#include "weapon_motion.h"
#include "guest_memory.h"
#include "split.h"
#include "ui_alpha_cs.h" // g_ui_alpha_cs: compiled from layer/ui_alpha.hlsl at build time
#include <cstdint>
#include "desktop_vs.h" // g_desktop_vs / g_desktop_fs: SPIR-V of layer/desktop.vert / .frag (glslang at build time)
#include "desktop_fs.h"
#include "log.h"
#include "mailbox.h"
#include "mailbox_layout.h"

using Microsoft::WRL::ComPtr;

namespace totkvr {

namespace {

thread_local bool t_xr_thread = false;

constexpr std::string_view kTag = "VR";
// Virtual screen texture. The game image is scaled to fit and letterboxed. Split (3D/UI) frames are
// copied at the game's own size and passed with that rect, so this is the largest game image the
// headset path takes: 3840x2160 = docked 1080p at Lichii 2x (1.5x = 2880x1620).
constexpr uint32_t kScreenW = 3840;
constexpr uint32_t kScreenH = 2160;
// Screen placement in LOCAL space (origin = head position when the session started).
constexpr float kScreenDistance = 2.0f; // meters in front
constexpr float kScreenWidth = 2.4f;    // meters; height follows 16:9
constexpr uint32_t kSlots = 3;          // shared textures: latest, being read, being written
constexpr uint32_t kUiDescPerSlot = 3;  // UI compute table: SRV ui_texture, UAV ui_out_, UAV HUD counter

#define TOTKVR_VK_FUNCS(X)                                                                         \
    X(vkCreateCommandPool) X(vkDestroyCommandPool) X(vkAllocateCommandBuffers)                     \
    X(vkBeginCommandBuffer) X(vkEndCommandBuffer) X(vkCmdPipelineBarrier) X(vkCmdBlitImage)        \
    X(vkCmdClearColorImage) X(vkQueueSubmit) X(vkCreateSemaphore) X(vkDestroySemaphore)            \
    X(vkCreateFence) X(vkDestroyFence) X(vkWaitForFences) X(vkResetFences) X(vkCreateImage)        \
    X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory)          \
    X(vkBindImageMemory) X(vkGetMemoryWin32HandlePropertiesKHR)                                    \
    X(vkImportSemaphoreWin32HandleKHR) X(vkDeviceWaitIdle) X(vkCmdCopyImage)                        \
    X(vkCreateBuffer) X(vkDestroyBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory)    \
    X(vkMapMemory) X(vkCmdCopyImageToBuffer) X(vkGetFenceStatus)                                   \
    X(vkCreateImageView) X(vkDestroyImageView) X(vkCreateRenderPass) X(vkDestroyRenderPass)         \
    X(vkCreateFramebuffer) X(vkDestroyFramebuffer) X(vkCreateShaderModule) X(vkDestroyShaderModule) \
    X(vkCreatePipelineLayout) X(vkDestroyPipelineLayout) X(vkCreateGraphicsPipelines)               \
    X(vkDestroyPipeline) X(vkCreateDescriptorSetLayout) X(vkDestroyDescriptorSetLayout)             \
    X(vkCreateDescriptorPool) X(vkDestroyDescriptorPool) X(vkAllocateDescriptorSets)                \
    X(vkUpdateDescriptorSets) X(vkCreateSampler) X(vkDestroySampler) X(vkCmdBeginRenderPass)        \
    X(vkCmdEndRenderPass) X(vkCmdBindPipeline) X(vkCmdBindDescriptorSets) X(vkCmdPushConstants)     \
    X(vkCmdSetViewport) X(vkCmdSetScissor) X(vkCmdDraw)

struct VkFns {
#define X(name) PFN_##name name = nullptr;
    TOTKVR_VK_FUNCS(X)
#undef X
    bool Load(VkDevice device, PFN_vkGetDeviceProcAddr gdpa) {
        bool ok = true;
#define X(name)                                                                \
    name = reinterpret_cast<PFN_##name>(gdpa(device, #name));                  \
    if (!name) {                                                               \
        log::Error(kTag, "Missing Vulkan function {}", #name);                 \
        ok = false;                                                            \
    }
        TOTKVR_VK_FUNCS(X)
#undef X
        return ok;
    }
};

std::string Hr(HRESULT hr) {
    return std::format("HRESULT {:#010x}", static_cast<uint32_t>(hr));
}

bool XrOk(XrResult r, std::string_view what) {
    if (XR_SUCCEEDED(r)) {
        return true;
    }
    log::Error(kTag, "{} failed: XrResult {}", what, static_cast<int>(r));
    return false;
}

struct Slot {
    ComPtr<ID3D12Resource> texture;
    HANDLE handle = nullptr;
    VkImage image = VK_NULL_HANDLE;
    VkDeviceMemory memory = VK_NULL_HANDLE;
    uint64_t read_value = 0; // read fence value that marks the last XR read of this slot as done
    // UI layer texture (3D/UI split): TotK's UI drawn on black, same size and format.
    ComPtr<ID3D12Resource> ui_texture;
    HANDLE ui_handle = nullptr;
    VkImage ui_image = VK_NULL_HANDLE;
    VkDeviceMemory ui_memory = VK_NULL_HANDLE;
    // Right-eye 3D texture (stereo: the module draws each frame once per eye; texture = left eye).
    ComPtr<ID3D12Resource> texture_r;
    HANDLE handle_r = nullptr;
    VkImage image_r = VK_NULL_HANDLE;
    VkDeviceMemory memory_r = VK_NULL_HANDLE;
    // Frame info (written under slot_mutex_ when the slot is published)
    uint32_t pose_seq = 0;   // head pose the game camera used for this frame (0 = none)
    XrRect2Di rect{};        // game image inside the shared texture (letterbox)
    bool split = false;      // texture = 3D only, ui_texture = UI on black
    bool stereo = false;     // split frame with both eyes: texture = left, texture_r = right
};

// --- small quaternion helpers for the floating UI panel (BetterVR Layer2D) ---
XrQuaternionf QuatSlerp(XrQuaternionf a, XrQuaternionf b, float t) {
    float d = a.x * b.x + a.y * b.y + a.z * b.z + a.w * b.w;
    if (d < 0.0f) {
        b = {-b.x, -b.y, -b.z, -b.w};
        d = -d;
    }
    float wa = 1.0f - t, wb = t;
    if (d < 0.9995f) {
        const float th = std::acos(d), s = std::sin(th);
        wa = std::sin((1.0f - t) * th) / s;
        wb = std::sin(t * th) / s;
    }
    XrQuaternionf r{wa * a.x + wb * b.x, wa * a.y + wb * b.y, wa * a.z + wb * b.z, wa * a.w + wb * b.w};
    const float n = std::sqrt(r.x * r.x + r.y * r.y + r.z * r.z + r.w * r.w);
    return {r.x / n, r.y / n, r.z / n, r.w / n};
}

XrVector3f QuatRotate(XrQuaternionf q, XrVector3f v) {
    // v' = v + 2w(q x v) + 2 q x (q x v)
    const XrVector3f u{q.x, q.y, q.z};
    const XrVector3f c1{u.y * v.z - u.z * v.y, u.z * v.x - u.x * v.z, u.x * v.y - u.y * v.x};
    const XrVector3f c2{u.y * c1.z - u.z * c1.y, u.z * c1.x - u.x * c1.z, u.x * c1.y - u.y * c1.x};
    return {v.x + 2 * (q.w * c1.x + c2.x), v.y + 2 * (q.w * c1.y + c2.y), v.z + 2 * (q.w * c1.z + c2.z)};
}

// BetterVR settings (mod_settings.h defaults): hudDistance 1.85 m, hudSize 0.85, 16:9, follow gaze
// with slerp 0.05 per frame. Distance set to 1.3 m at the user's request (2026-11-13: the default was
// hard to read at TotK's 720p); BetterVR's own range is 0.5-2.5 m. A settings menu comes later.
constexpr float kHudDistance = 1.3f;
constexpr float kHudSize = 0.85f;
constexpr float kHudFollow = 0.05f;
// First person (BetterVR default camera mode). Eye height above the camera's look-at point is a
// first guess, to be tuned in the headset.
constexpr bool kFirstPerson = true;
// Eye relative to Link's position (the Player actor's +0x2b4, his feet): MacNativeGames' zeldaVR
// (MIT) uses 1.70 m up and 0.15 m forward along the view so his own head is behind the near plane.
// The patch computes E = P - back * forward, so back is -0.15.
constexpr float kFpLookAtAhead = -0.15f;
constexpr bool kHandLead = true; // ask controller poses ahead by the game's picture age (see RenderFrame)
constexpr float kFpEyeHeight = 1.72f; // 1.70 put the posed feet 1.5 cm under the game stance (measured 2026-11-18)
constexpr float kLinkEyeHeight = 1.65f; // BetterVR openxr.cpp kLinkEyeHeight (Link's eye level, used when seated / no floor)
constexpr bool kTurnOwned = true;  // first-person turn owned by the module (YAW_OWN in module/main.c): off, see CAMERA_YAW_2026-11-18.md

// Head pose sent to the game, kept so the frame rendered from it can be shown at the same pose.
struct PoseRecord {
    uint32_t seq = 0;
    XrPosef pose{};
    float fovy = 0.0f; // fovy the game was given (radians)
    float ipd = 0.0f;  // eye separation the module drew with (metres; eye n at -/+ ipd/2 along head x)
    XrTime time = 0;   // display time the pose was predicted for
    // BetterVR game-side stereo (module/stereo_port.inc): pose = the middle pose the game drew from; each eye's
    // pose and render FOV, as the module gave each eye's camera block.
    bool port = false;
    XrPosef eye_pose[2]{};
    XrFovf eye_fov[2]{};
    XrFovf eye_fov_raw[2]{}; // the headset's own FOV (BetterVR presents this and crops the widened render to it)
};
constexpr size_t kPoseRing = 128;

XrQuaternionf QuatMul(XrQuaternionf a, XrQuaternionf b) {
    return {a.w * b.x + a.x * b.w + a.y * b.z - a.z * b.y, a.w * b.y - a.x * b.z + a.y * b.w + a.z * b.x,
            a.w * b.z + a.x * b.y - a.y * b.x + a.z * b.w, a.w * b.w - a.x * b.x - a.y * b.y - a.z * b.z};
}
XrQuaternionf QuatConj(XrQuaternionf q) {
    return {-q.x, -q.y, -q.z, q.w};
}
// Inverse of a pose as a 3x4 row-major matrix: [R^T | -R^T t].
void InversePose3x4(const XrPosef& p, float out[3][4]) {
    const float x = p.orientation.x, y = p.orientation.y, z = p.orientation.z, w = p.orientation.w;
    const float r[3][3] = {
        {1 - 2 * (y * y + z * z), 2 * (x * y - z * w), 2 * (x * z + y * w)},
        {2 * (x * y + z * w), 1 - 2 * (x * x + z * z), 2 * (y * z - x * w)},
        {2 * (x * z - y * w), 2 * (y * z + x * w), 1 - 2 * (x * x + y * y)},
    };
    const float t[3] = {p.position.x, p.position.y, p.position.z};
    for (int i = 0; i < 3; ++i) {
        float dot = 0.0f;
        for (int k = 0; k < 3; ++k) {
            out[i][k] = r[k][i]; // transpose
            dot += r[k][i] * t[k];
        }
        out[i][3] = -dot;
    }
}

struct PerImage {
    VkCommandBuffer cmd = VK_NULL_HANDLE;
    VkFence fence = VK_NULL_HANDLE;
    VkSemaphore done = VK_NULL_HANDLE; // our copy finished -> real present may proceed
    bool used = false;
};

struct SwapchainState {
    VkFormat format = VK_FORMAT_UNDEFINED;
    VkColorSpaceKHR color_space = VK_COLOR_SPACE_SRGB_NONLINEAR_KHR;
    VkExtent2D extent{};
    bool transfer_src = false;
    std::vector<VkImage> images;
    std::vector<PerImage> per_image;
    // Desktop pass (world under the HUD in the window): a view + framebuffer per window image, and one copy of
    // the window image (the HUD on black) to sample while drawing into the window image itself.
    std::vector<VkImageView> desk_views;
    std::vector<VkFramebuffer> desk_fbs;
    VkImage desk_hud = VK_NULL_HANDLE;
    VkDeviceMemory desk_hud_memory = VK_NULL_HANDLE;
    VkImageView desk_hud_view = VK_NULL_HANDLE;
    bool desk_failed = false;
};

class TheaterImpl final : public Theater {
public:
    explicit TheaterImpl(const TheaterDeviceInfo& info) : info_(info) {}

    bool Init() {
        if (!fns_.Load(info_.device, info_.gdpa)) {
            return false;
        }
        split_ = std::make_unique<SceneSplit>(info_.device, info_.gdpa, info_.memory_props);
        if (!split_->Load()) {
            log::Warn(kTag, "3D/UI split unavailable (missing Vulkan functions); UI stays in the 3D view");
            split_.reset();
        }
        mailbox_ = GuestMailbox::Create();
        thread_ = std::thread([this] { XrThreadMain(); });
        return true;
    }

    ~TheaterImpl() override {
        stop_ = true;
        if (thread_.joinable()) {
            thread_.join();
        }
        mailbox_.reset(); // clears the mailbox so the game's input is untouched afterwards
        DestroyVulkanSide();
        split_.reset(); // after the device is idle (DestroyVulkanSide waits)
        DestroySharedD3D12();
    }

    // ------------------------------------------------------------------------------------------
    // Vulkan side (Lichii's render thread, inside Lichii's queue submit lock)
    // ------------------------------------------------------------------------------------------

    SceneSplit* Split() override {
        return split_.get();
    }

    void OnQueue(VkQueue queue, uint32_t family) override {
        std::scoped_lock lock{vk_mutex_};
        queue_family_[queue] = family;
    }

    void OnSwapchainCreated(VkSwapchainKHR sc, const VkSwapchainCreateInfoKHR& ci) override {
        std::scoped_lock lock{vk_mutex_};
        SwapchainState& s = swapchains_[sc];
        s.format = ci.imageFormat;
        s.color_space = ci.imageColorSpace;
        s.extent = ci.imageExtent;
        s.transfer_src = (ci.imageUsage & VK_IMAGE_USAGE_TRANSFER_SRC_BIT) != 0;
        if (ci.imageColorSpace != VK_COLOR_SPACE_SRGB_NONLINEAR_KHR) {
            log::Warn(kTag, "Lichii is presenting HDR. The headset screen expects SDR; turn HDR off in "
                            "Lichii if colors look wrong.");
        }
    }

    void OnSwapchainImages(VkSwapchainKHR sc, uint32_t count, const VkImage* images) override {
        std::scoped_lock lock{vk_mutex_};
        auto it = swapchains_.find(sc);
        if (it == swapchains_.end()) {
            return;
        }
        RetirePerImage(it->second);
        it->second.images.assign(images, images + count);
        it->second.per_image.assign(count, PerImage{});
    }

    void OnSwapchainDestroyed(VkSwapchainKHR sc) override {
        std::scoped_lock lock{vk_mutex_};
        auto it = swapchains_.find(sc);
        if (it == swapchains_.end()) {
            return;
        }
        RetirePerImage(it->second);
        swapchains_.erase(it);
    }

    VkResult Present(VkQueue queue, const VkPresentInfoKHR* info,
                     PFN_vkQueuePresentKHR next) override {
        game_frames_.fetch_add(1, std::memory_order_relaxed); // one present per game frame
        std::unique_lock lock{vk_mutex_};
        if (info->swapchainCount != 1 || !EnsureImported()) {
            return next(queue, info);
        }
        // 3D/UI split bookkeeping. A present without a submitted marker while head tracking wants
        // the split is a repeat or an unmarked frame: its image is the UI on black (repeat) or has
        // the UI baked in. Keep showing the last split frame instead (up to kMaxHeld presents).
        SplitFrame sf{};
        const bool have_split = split_ && split_->TakeFrame(sf);
        const bool wanted = split_wanted_.load(std::memory_order_relaxed);
        // Also holds the few unmarked frames right after head tracking turns on (leaving a menu),
        // keeping the previous screen until the first marker. If markers never come (kMaxHeld
        // presents), frames are shown as they are until the next split frame.
        if (!have_split && wanted) {
            if (!hold_gave_up_ && held_run_ < kMaxHeld) {
                ++held_run_;
                return next(queue, info);
            }
            hold_gave_up_ = true;
            if (!held_gave_up_logged_) {
                held_gave_up_logged_ = true;
                log::Warn(kTag, "Split: no marker for {} presents while head tracking; showing frames as they are",
                          kMaxHeld);
            }
        }
        auto sc_it = swapchains_.find(info->pSwapchains[0]);
        if (sc_it == swapchains_.end() || !sc_it->second.transfer_src) {
            return next(queue, info);
        }
        SwapchainState& sc = sc_it->second;
        const uint32_t index = info->pImageIndices[0];
        if (index >= sc.images.size()) {
            return next(queue, info);
        }
        const auto fam = queue_family_.find(queue);
        if (fam == queue_family_.end() || !EnsurePool(fam->second)) {
            return next(queue, info);
        }
        const int slot = PickWriteSlot();
        if (slot < 0) {
            return next(queue, info); // XR side still holds every slot; skip this frame
        }
        PerImage& p = sc.per_image[index];
        if (!EnsurePerImage(p)) {
            return next(queue, info);
        }
        if (p.used) {
            fns_.vkWaitForFences(info_.device, 1, &p.fence, VK_TRUE, UINT64_MAX);
        }
        fns_.vkResetFences(info_.device, 1, &p.fence);

        // 3D/UI split frame (marker seen this frame): 3D and UI go to the slot's two textures.
        // Otherwise the presented frame goes to the screen texture.
        // A submitted marker means the game image now holds only the UI, so the split path is the
        // only correct one for this frame, whatever head tracking wants right now.
        const bool use_split = have_split && sf.count && slots_[slot].ui_image &&
                               split_->SceneImage(sf.eye_image[0]) && sf.extent.width <= kScreenW &&
                               sf.extent.height <= kScreenH;
        const bool use_stereo = use_split && sf.count >= 2 && slots_[slot].image_r &&
                                split_->SceneImage(sf.eye_image[1]);
        const XrRect2Di rect = use_split ? RecordSplitCopy(p.cmd, sf, slots_[slot], sc.images[index], sc.extent,
                                                           use_stereo, sc, index)
                                         : RecordCopy(p.cmd, sc.images[index], sc.extent, slots_[slot].image);
        // Which head pose the game camera used for the frame being presented. The status block
        // holds the newest one applied; Lichii's GPU work can trail the CPU by a frame or two.
        uint32_t pose_seq = 0;
        if (const std::shared_ptr<GuestMemory> mem = mailbox_->Memory()) {
            pose_seq = mem->Read<uint32_t>(mem->MainBase() + kStatusMainOffset + 4).value_or(0);
        }
        // The frame's own pose: the module sends the pose its camera used with the frame's markers (split.h
        // SplitFrame::pose_code = (sequence & 0x7fff) + 1). The status value above is the newest pose applied, which
        // belongs to a later frame than the picture being presented.
        if (use_split && sf.pose_code && pose_seq) {
            const uint32_t low = (sf.pose_code - 1) & 0x7FFFu;
            const uint32_t behind = (pose_seq - low) & 0x7FFFu;
            if (behind < 64 && pose_seq > behind) {
                pose_seq -= behind;
            }
        }

        std::vector<VkPipelineStageFlags> wait_stages(info->waitSemaphoreCount,
                                                      VK_PIPELINE_STAGE_TRANSFER_BIT);
        const uint64_t write_value = ++write_value_;
        const VkSemaphore signal[2] = {vk_write_fence_, p.done};
        const uint64_t signal_values[2] = {write_value, 0};
        VkTimelineSemaphoreSubmitInfo timeline{VK_STRUCTURE_TYPE_TIMELINE_SEMAPHORE_SUBMIT_INFO};
        timeline.signalSemaphoreValueCount = 2;
        timeline.pSignalSemaphoreValues = signal_values;
        VkSubmitInfo submit{VK_STRUCTURE_TYPE_SUBMIT_INFO};
        submit.pNext = &timeline;
        submit.waitSemaphoreCount = info->waitSemaphoreCount;
        submit.pWaitSemaphores = info->pWaitSemaphores;
        submit.pWaitDstStageMask = wait_stages.data();
        submit.commandBufferCount = 1;
        submit.pCommandBuffers = &p.cmd;
        submit.signalSemaphoreCount = 2;
        submit.pSignalSemaphores = signal;
        const VkResult r = fns_.vkQueueSubmit(queue, 1, &submit, p.fence);
        if (r != VK_SUCCESS) {
            --write_value_;
            if (!submit_error_logged_) {
                log::Error(kTag, "Frame copy submit failed ({}); passing frames through", static_cast<int>(r));
                submit_error_logged_ = true;
            }
            return next(queue, info);
        }
        p.used = true;
        {
            std::scoped_lock slot_lock{slot_mutex_};
            latest_ = slot;
            latest_write_value_ = write_value;
            slots_[slot].pose_seq = pose_seq;
            slots_[slot].rect = rect;
            slots_[slot].split = use_split;
            slots_[slot].stereo = use_stereo;
            last_published_split_ = use_split;
            held_run_ = 0;
            if (use_split) {
                hold_gave_up_ = false; // markers are back: hold unmarked frames again
                held_gave_up_logged_ = false;
            }
            if (!wanted) {
                hold_gave_up_ = false; // head tracking off: the next switch-on starts fresh
            }
        }

        VkPresentInfoKHR present = *info;
        present.waitSemaphoreCount = 1;
        present.pWaitSemaphores = &p.done;
        lock.unlock();
        return next(queue, &present);
    }

private:
    int PickWriteSlot() {
        std::scoped_lock lock{slot_mutex_};
        const uint64_t done = read_fence_->GetCompletedValue();
        for (int s = 0; s < static_cast<int>(kSlots); ++s) {
            if (s != latest_ && s != reading_ && done >= slots_[s].read_value) {
                return s;
            }
        }
        return -1;
    }

    // Split frame: UI-on-black capture, then 3D and UI sRGB images into the slot's textures
    // (raw copies; both formats are 32-bit and the bytes are already sRGB-encoded).
    // The UI comes from the presented image (the finished frame: UI on black, as the desktop shows),
    // not from the marker image: at lower dynamic resolution (e.g. camera pointed down, 1024x576)
    // TotK draws the UI straight into its output image, leaving the marker image empty.
    // Stereo: the frame's first marker (eye 0) -> slot.image, the second (eye 1) -> slot.image_r. One
    // marker only: it -> slot.image (mono).
    XrRect2Di RecordSplitCopy(VkCommandBuffer cmd, const SplitFrame& f, const Slot& slot, VkImage present,
                              VkExtent2D present_extent, bool stereo, SwapchainState& sc, uint32_t index) {
        // Desktop pass resources (made before recording starts: making them may wait for the device)
        const bool desktop = DesktopPrepare(sc, f);
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        fns_.vkBeginCommandBuffer(cmd, &begin);
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier pre[4]{};
        for (int i = 0; i < 4; ++i) {
            pre[i] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            pre[i].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            pre[i].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            pre[i].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            pre[i].srcQueueFamilyIndex = pre[i].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            pre[i].image = i == 0 ? slot.image : i == 1 ? slot.ui_image : slot.image_r;
            pre[i].subresourceRange = range;
        }
        pre[2].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        pre[2].oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        pre[2].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        pre[2].image = present;
        const uint32_t barrier_count = stereo ? 4 : 3;
        fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0,
                                  nullptr, 0, nullptr, barrier_count, pre);
        VkImageCopy region{};
        region.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        region.dstSubresource = region.srcSubresource;
        region.extent = {f.extent.width, f.extent.height, 1};
        fns_.vkCmdCopyImage(cmd, split_->SceneImage(f.eye_image[0]), VK_IMAGE_LAYOUT_GENERAL, slot.image,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        if (stereo) {
            fns_.vkCmdCopyImage(cmd, split_->SceneImage(f.eye_image[1]), VK_IMAGE_LAYOUT_GENERAL, slot.image_r,
                                VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
        }
        VkImageBlit blit{};
        blit.srcSubresource = region.srcSubresource;
        blit.srcOffsets[1] = {static_cast<int32_t>(present_extent.width),
                              static_cast<int32_t>(present_extent.height), 1};
        blit.dstSubresource = region.srcSubresource;
        blit.dstOffsets[1] = {static_cast<int32_t>(f.extent.width), static_cast<int32_t>(f.extent.height), 1};
        fns_.vkCmdBlitImage(cmd, present, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, slot.ui_image,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
        if (desktop) {
            DesktopCopyHud(cmd, sc, present);
        }
        VkImageMemoryBarrier post[4] = {pre[0], pre[1], pre[2], pre[3]};
        for (int i : {0, 1, 3}) {
            post[i].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            post[i].dstAccessMask = 0;
            post[i].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            post[i].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        }
        post[2].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        post[2].dstAccessMask = 0;
        post[2].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        post[2].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0,
                                  nullptr, 0, nullptr, barrier_count, post);
        if (desktop) {
            DesktopDraw(cmd, sc, index, present, f);
        }
        fns_.vkEndCommandBuffer(cmd);
        return XrRect2Di{{0, 0}, {static_cast<int32_t>(f.extent.width), static_cast<int32_t>(f.extent.height)}};
    }

    // ------------------------------------------------------------------------------------------
    // Desktop pass: the window shows the game as it is (world + HUD), as BetterVR's desktop pass makes it
    // (cemu/capture.cpp OnHud: after the HUD capture, vulkan_imgui.cpp Render draws the captured 3D image as the
    // background and the HUD over it, DrawAndCopyToImage puts that into the image Cemu shows). Here the window
    // image holds TotK's UI on black (the 3D/UI split cleared the world out of it for the headset's UI panel):
    // it is copied aside, then the left eye's world with that UI over it is drawn back into the window image.
    // Any failure leaves the window as before (HUD only) with one warning.
    // ------------------------------------------------------------------------------------------

    void DesktopWarn(const char* what) {
        if (!desk_warned_) {
            desk_warned_ = true;
            log::Warn(kTag, "Desktop view: {} failed; the window shows the HUD only", what);
        }
    }

    void DestroyDesktopPipeline() {
        const VkDevice d = info_.device;
        if (desk_pipe_) fns_.vkDestroyPipeline(d, desk_pipe_, nullptr);
        if (desk_pl_) fns_.vkDestroyPipelineLayout(d, desk_pl_, nullptr);
        if (desk_dpool_) fns_.vkDestroyDescriptorPool(d, desk_dpool_, nullptr); // frees the sets
        if (desk_dsl_) fns_.vkDestroyDescriptorSetLayout(d, desk_dsl_, nullptr);
        if (desk_rp_) fns_.vkDestroyRenderPass(d, desk_rp_, nullptr);
        if (desk_sampler_) fns_.vkDestroySampler(d, desk_sampler_, nullptr);
        desk_pipe_ = VK_NULL_HANDLE;
        desk_pl_ = VK_NULL_HANDLE;
        desk_dpool_ = VK_NULL_HANDLE;
        desk_dsl_ = VK_NULL_HANDLE;
        desk_rp_ = VK_NULL_HANDLE;
        desk_sampler_ = VK_NULL_HANDLE;
        for (int n = 0; n < SceneSplit::kSceneSlots; ++n) {
            desk_sets_[n] = VK_NULL_HANDLE;
            desk_set_world_[n] = VK_NULL_HANDLE;
            desk_set_hud_[n] = VK_NULL_HANDLE;
        }
    }

    bool EnsureDesktopPipeline(VkFormat format) {
        if (desk_pipe_failed_) {
            return false;
        }
        if (desk_pipe_ && desk_format_ == format) {
            return true;
        }
        if (desk_pipe_) { // another window format: nothing of the old pipeline may still be in use
            fns_.vkDeviceWaitIdle(info_.device);
            DestroyDesktopPipeline();
        }
        const VkDevice d = info_.device;
        auto fail = [&](const char* what) {
            DestroyDesktopPipeline();
            desk_pipe_failed_ = true;
            DesktopWarn(what);
            return false;
        };
        VkSamplerCreateInfo si{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
        si.magFilter = VK_FILTER_LINEAR;
        si.minFilter = VK_FILTER_LINEAR;
        si.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
        si.addressModeU = si.addressModeV = si.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
        si.maxLod = 0.0f;
        if (fns_.vkCreateSampler(d, &si, nullptr, &desk_sampler_) != VK_SUCCESS) {
            desk_sampler_ = VK_NULL_HANDLE;
            return fail("sampler");
        }
        const VkSampler immutable[2] = {desk_sampler_, desk_sampler_};
        VkDescriptorSetLayoutBinding b[2]{};
        for (uint32_t i = 0; i < 2; ++i) {
            b[i].binding = i; // 0 world, 1 HUD
            b[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
            b[i].descriptorCount = 1;
            b[i].stageFlags = VK_SHADER_STAGE_FRAGMENT_BIT;
            b[i].pImmutableSamplers = &immutable[i];
        }
        VkDescriptorSetLayoutCreateInfo dl{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_LAYOUT_CREATE_INFO};
        dl.bindingCount = 2;
        dl.pBindings = b;
        if (fns_.vkCreateDescriptorSetLayout(d, &dl, nullptr, &desk_dsl_) != VK_SUCCESS) {
            desk_dsl_ = VK_NULL_HANDLE;
            return fail("descriptor layout");
        }
        VkPushConstantRange push{VK_SHADER_STAGE_FRAGMENT_BIT, 0, 4 * sizeof(float)};
        VkPipelineLayoutCreateInfo pli{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
        pli.setLayoutCount = 1;
        pli.pSetLayouts = &desk_dsl_;
        pli.pushConstantRangeCount = 1;
        pli.pPushConstantRanges = &push;
        if (fns_.vkCreatePipelineLayout(d, &pli, nullptr, &desk_pl_) != VK_SUCCESS) {
            desk_pl_ = VK_NULL_HANDLE;
            return fail("pipeline layout");
        }
        // The window image is overwritten entirely and handed back ready to present.
        VkAttachmentDescription att{};
        att.format = format;
        att.samples = VK_SAMPLE_COUNT_1_BIT;
        att.loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
        att.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
        att.stencilStoreOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
        att.initialLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        att.finalLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        VkAttachmentReference ref{0, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL};
        VkSubpassDescription sub{};
        sub.pipelineBindPoint = VK_PIPELINE_BIND_POINT_GRAPHICS;
        sub.colorAttachmentCount = 1;
        sub.pColorAttachments = &ref;
        VkSubpassDependency dep{};
        dep.srcSubpass = VK_SUBPASS_EXTERNAL;
        dep.dstSubpass = 0;
        dep.srcStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstStageMask = VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT;
        dep.dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        VkRenderPassCreateInfo rpi{VK_STRUCTURE_TYPE_RENDER_PASS_CREATE_INFO};
        rpi.attachmentCount = 1;
        rpi.pAttachments = &att;
        rpi.subpassCount = 1;
        rpi.pSubpasses = &sub;
        rpi.dependencyCount = 1;
        rpi.pDependencies = &dep;
        if (fns_.vkCreateRenderPass(d, &rpi, nullptr, &desk_rp_) != VK_SUCCESS) {
            desk_rp_ = VK_NULL_HANDLE;
            return fail("render pass");
        }
        VkShaderModule vs = VK_NULL_HANDLE, fs = VK_NULL_HANDLE;
        VkShaderModuleCreateInfo smi{VK_STRUCTURE_TYPE_SHADER_MODULE_CREATE_INFO};
        smi.codeSize = sizeof(g_desktop_vs);
        smi.pCode = g_desktop_vs;
        const bool vs_ok = fns_.vkCreateShaderModule(d, &smi, nullptr, &vs) == VK_SUCCESS;
        smi.codeSize = sizeof(g_desktop_fs);
        smi.pCode = g_desktop_fs;
        const bool fs_ok = fns_.vkCreateShaderModule(d, &smi, nullptr, &fs) == VK_SUCCESS;
        VkResult pr = VK_ERROR_INITIALIZATION_FAILED;
        if (vs_ok && fs_ok) {
            VkPipelineShaderStageCreateInfo st[2]{};
            st[0] = {VK_STRUCTURE_TYPE_PIPELINE_SHADER_STAGE_CREATE_INFO};
            st[0].stage = VK_SHADER_STAGE_VERTEX_BIT;
            st[0].module = vs;
            st[0].pName = "main";
            st[1] = st[0];
            st[1].stage = VK_SHADER_STAGE_FRAGMENT_BIT;
            st[1].module = fs;
            VkPipelineVertexInputStateCreateInfo vin{VK_STRUCTURE_TYPE_PIPELINE_VERTEX_INPUT_STATE_CREATE_INFO};
            VkPipelineInputAssemblyStateCreateInfo ia{VK_STRUCTURE_TYPE_PIPELINE_INPUT_ASSEMBLY_STATE_CREATE_INFO};
            ia.topology = VK_PRIMITIVE_TOPOLOGY_TRIANGLE_LIST;
            VkPipelineViewportStateCreateInfo vp{VK_STRUCTURE_TYPE_PIPELINE_VIEWPORT_STATE_CREATE_INFO};
            vp.viewportCount = 1;
            vp.scissorCount = 1;
            VkPipelineRasterizationStateCreateInfo rs{VK_STRUCTURE_TYPE_PIPELINE_RASTERIZATION_STATE_CREATE_INFO};
            rs.polygonMode = VK_POLYGON_MODE_FILL;
            rs.cullMode = VK_CULL_MODE_NONE;
            rs.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
            rs.lineWidth = 1.0f;
            VkPipelineMultisampleStateCreateInfo ms{VK_STRUCTURE_TYPE_PIPELINE_MULTISAMPLE_STATE_CREATE_INFO};
            ms.rasterizationSamples = VK_SAMPLE_COUNT_1_BIT;
            VkPipelineColorBlendAttachmentState cba{};
            cba.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                                 VK_COLOR_COMPONENT_A_BIT;
            VkPipelineColorBlendStateCreateInfo cb{VK_STRUCTURE_TYPE_PIPELINE_COLOR_BLEND_STATE_CREATE_INFO};
            cb.attachmentCount = 1;
            cb.pAttachments = &cba;
            const VkDynamicState dyn_states[2] = {VK_DYNAMIC_STATE_VIEWPORT, VK_DYNAMIC_STATE_SCISSOR};
            VkPipelineDynamicStateCreateInfo dyn{VK_STRUCTURE_TYPE_PIPELINE_DYNAMIC_STATE_CREATE_INFO};
            dyn.dynamicStateCount = 2;
            dyn.pDynamicStates = dyn_states;
            VkGraphicsPipelineCreateInfo gp{VK_STRUCTURE_TYPE_GRAPHICS_PIPELINE_CREATE_INFO};
            gp.stageCount = 2;
            gp.pStages = st;
            gp.pVertexInputState = &vin;
            gp.pInputAssemblyState = &ia;
            gp.pViewportState = &vp;
            gp.pRasterizationState = &rs;
            gp.pMultisampleState = &ms;
            gp.pColorBlendState = &cb;
            gp.pDynamicState = &dyn;
            gp.layout = desk_pl_;
            gp.renderPass = desk_rp_;
            gp.subpass = 0;
            pr = fns_.vkCreateGraphicsPipelines(d, VK_NULL_HANDLE, 1, &gp, nullptr, &desk_pipe_);
        }
        if (vs) fns_.vkDestroyShaderModule(d, vs, nullptr);
        if (fs) fns_.vkDestroyShaderModule(d, fs, nullptr);
        if (pr != VK_SUCCESS) {
            desk_pipe_ = VK_NULL_HANDLE;
            return fail("pipeline");
        }
        constexpr uint32_t kSets = SceneSplit::kSceneSlots;
        VkDescriptorPoolSize ps{VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 2 * kSets};
        VkDescriptorPoolCreateInfo dpi{VK_STRUCTURE_TYPE_DESCRIPTOR_POOL_CREATE_INFO};
        dpi.maxSets = kSets;
        dpi.poolSizeCount = 1;
        dpi.pPoolSizes = &ps;
        if (fns_.vkCreateDescriptorPool(d, &dpi, nullptr, &desk_dpool_) != VK_SUCCESS) {
            desk_dpool_ = VK_NULL_HANDLE;
            return fail("descriptor pool");
        }
        VkDescriptorSetLayout layouts[kSets];
        for (uint32_t n = 0; n < kSets; ++n) {
            layouts[n] = desk_dsl_;
        }
        VkDescriptorSetAllocateInfo dai{VK_STRUCTURE_TYPE_DESCRIPTOR_SET_ALLOCATE_INFO};
        dai.descriptorPool = desk_dpool_;
        dai.descriptorSetCount = kSets;
        dai.pSetLayouts = layouts;
        if (fns_.vkAllocateDescriptorSets(d, &dai, desk_sets_) != VK_SUCCESS) {
            return fail("descriptor sets");
        }
        desk_format_ = format;
        return true;
    }

    void DestroyDesktopSwapchain(SwapchainState& s) {
        const VkDevice d = info_.device;
        for (VkFramebuffer fb : s.desk_fbs) {
            if (fb) fns_.vkDestroyFramebuffer(d, fb, nullptr);
        }
        for (VkImageView v : s.desk_views) {
            if (v) fns_.vkDestroyImageView(d, v, nullptr);
        }
        if (s.desk_hud_view) fns_.vkDestroyImageView(d, s.desk_hud_view, nullptr);
        if (s.desk_hud) fns_.vkDestroyImage(d, s.desk_hud, nullptr);
        if (s.desk_hud_memory) fns_.vkFreeMemory(d, s.desk_hud_memory, nullptr);
        s.desk_fbs.clear();
        s.desk_views.clear();
        s.desk_hud_view = VK_NULL_HANDLE;
        s.desk_hud = VK_NULL_HANDLE;
        s.desk_hud_memory = VK_NULL_HANDLE;
    }

    bool EnsureDesktopSwapchain(SwapchainState& s) {
        if (s.desk_failed) {
            return false;
        }
        if (s.desk_hud_view && s.desk_fbs.size() == s.images.size()) {
            return true;
        }
        DestroyDesktopSwapchain(s);
        const VkDevice d = info_.device;
        auto fail = [&](const char* what) {
            DestroyDesktopSwapchain(s);
            s.desk_failed = true;
            DesktopWarn(what);
            return false;
        };
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        for (VkImage img : s.images) {
            VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
            vi.image = img;
            vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
            vi.format = s.format;
            vi.subresourceRange = range;
            VkImageView v = VK_NULL_HANDLE;
            if (fns_.vkCreateImageView(d, &vi, nullptr, &v) != VK_SUCCESS) {
                return fail("window image view");
            }
            s.desk_views.push_back(v);
            VkFramebufferCreateInfo fi{VK_STRUCTURE_TYPE_FRAMEBUFFER_CREATE_INFO};
            fi.renderPass = desk_rp_;
            fi.attachmentCount = 1;
            fi.pAttachments = &v;
            fi.width = s.extent.width;
            fi.height = s.extent.height;
            fi.layers = 1;
            VkFramebuffer fb = VK_NULL_HANDLE;
            if (fns_.vkCreateFramebuffer(d, &fi, nullptr, &fb) != VK_SUCCESS) {
                return fail("framebuffer");
            }
            s.desk_fbs.push_back(fb);
        }
        VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
        ci.imageType = VK_IMAGE_TYPE_2D;
        ci.format = s.format;
        ci.extent = {s.extent.width, s.extent.height, 1};
        ci.mipLevels = 1;
        ci.arrayLayers = 1;
        ci.samples = VK_SAMPLE_COUNT_1_BIT;
        ci.tiling = VK_IMAGE_TILING_OPTIMAL;
        ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
        ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        if (fns_.vkCreateImage(d, &ci, nullptr, &s.desk_hud) != VK_SUCCESS) {
            s.desk_hud = VK_NULL_HANDLE;
            return fail("HUD copy image");
        }
        VkMemoryRequirements req{};
        fns_.vkGetImageMemoryRequirements(d, s.desk_hud, &req);
        uint32_t type = UINT32_MAX;
        for (uint32_t i = 0; i < info_.memory_props.memoryTypeCount; ++i) {
            if ((req.memoryTypeBits & (1u << i)) &&
                (info_.memory_props.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                type = i;
                break;
            }
        }
        VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
        ai.allocationSize = req.size;
        ai.memoryTypeIndex = type;
        if (type == UINT32_MAX || fns_.vkAllocateMemory(d, &ai, nullptr, &s.desk_hud_memory) != VK_SUCCESS) {
            s.desk_hud_memory = VK_NULL_HANDLE;
            return fail("HUD copy memory");
        }
        if (fns_.vkBindImageMemory(d, s.desk_hud, s.desk_hud_memory, 0) != VK_SUCCESS) {
            return fail("HUD copy memory bind");
        }
        VkImageViewCreateInfo hv{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
        hv.image = s.desk_hud;
        hv.viewType = VK_IMAGE_VIEW_TYPE_2D;
        hv.format = s.format;
        hv.subresourceRange = range;
        if (fns_.vkCreateImageView(d, &hv, nullptr, &s.desk_hud_view) != VK_SUCCESS) {
            s.desk_hud_view = VK_NULL_HANDLE;
            return fail("HUD copy view");
        }
        return true;
    }

    // Everything the desktop pass needs for this frame, made or brought up to date before recording.
    bool DesktopPrepare(SwapchainState& s, const SplitFrame& f) {
        if (!f.extent.width || !f.extent.height || !s.extent.width || !s.extent.height ||
            s.format == VK_FORMAT_UNDEFINED || !EnsureDesktopPipeline(s.format) || !EnsureDesktopSwapchain(s)) {
            return false;
        }
        const int n = f.eye_image[0] % SceneSplit::kSceneSlots;
        const VkImageView world = split_->SceneView(n);
        if (!world) {
            return false;
        }
        const uint32_t gen = split_->SceneGeneration();
        if (gen != desk_scene_gen_) { // scene images were made again: every set is written afresh
            desk_scene_gen_ = gen;
            for (int k = 0; k < SceneSplit::kSceneSlots; ++k) {
                desk_set_hud_[k] = VK_NULL_HANDLE;
            }
        }
        if (desk_set_world_[n] != world || desk_set_hud_[n] != s.desk_hud_view) {
            if (desk_set_world_[n]) {
                fns_.vkDeviceWaitIdle(info_.device); // the set may be in use by an earlier frame (rare: new images)
            }
            VkDescriptorImageInfo img[2]{};
            img[0].imageView = world;
            img[0].imageLayout = VK_IMAGE_LAYOUT_GENERAL; // the split keeps its images in GENERAL
            img[1].imageView = s.desk_hud_view;
            img[1].imageLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
            VkWriteDescriptorSet w[2]{};
            for (uint32_t i = 0; i < 2; ++i) {
                w[i] = {VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET};
                w[i].dstSet = desk_sets_[n];
                w[i].dstBinding = i;
                w[i].descriptorCount = 1;
                w[i].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
                w[i].pImageInfo = &img[i];
            }
            fns_.vkUpdateDescriptorSets(info_.device, 2, w, 0, nullptr);
            desk_set_world_[n] = world;
            desk_set_hud_[n] = s.desk_hud_view;
        }
        return true;
    }

    // Window image in TRANSFER_SRC (after the UI panel blit): copy it (TotK's UI on black) aside.
    void DesktopCopyHud(VkCommandBuffer cmd, const SwapchainState& s, VkImage present) {
        VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        b.srcAccessMask = 0; // the previous frame's shader read: an execution dependency is enough
        b.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b.oldLayout = VK_IMAGE_LAYOUT_UNDEFINED;
        b.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        b.image = s.desk_hud;
        b.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1, &b);
        VkImageCopy c{};
        c.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        c.dstSubresource = c.srcSubresource;
        c.extent = {s.extent.width, s.extent.height, 1};
        fns_.vkCmdCopyImage(cmd, present, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, s.desk_hud,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &c);
    }

    // Window image in PRESENT_SRC (after the split copy's last barrier): draw world + UI into it; the render pass
    // hands it back in PRESENT_SRC.
    void DesktopDraw(VkCommandBuffer cmd, const SwapchainState& s, uint32_t index, VkImage present,
                     const SplitFrame& f) {
        const int n = f.eye_image[0] % SceneSplit::kSceneSlots;
        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier b[3]{};
        for (VkImageMemoryBarrier& x : b) {
            x = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            x.srcQueueFamilyIndex = x.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            x.subresourceRange = range;
        }
        b[0].srcAccessMask = 0; // read by the UI panel blit and the HUD copy (transfer stage)
        b[0].dstAccessMask = VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT;
        b[0].oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        b[0].newLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
        b[0].image = present;
        b[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        b[1].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        b[1].newLayout = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
        b[1].image = s.desk_hud;
        b[2].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT; // the marker capture's blit into the scene image
        b[2].dstAccessMask = VK_ACCESS_SHADER_READ_BIT;
        b[2].oldLayout = VK_IMAGE_LAYOUT_GENERAL;
        b[2].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        b[2].image = split_->SceneImage(n);
        fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT | VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT, 0,
                                  0, nullptr, 0, nullptr, 3, b);
        VkRenderPassBeginInfo rb{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
        rb.renderPass = desk_rp_;
        rb.framebuffer = s.desk_fbs[index];
        rb.renderArea = {{0, 0}, s.extent};
        fns_.vkCmdBeginRenderPass(cmd, &rb, VK_SUBPASS_CONTENTS_INLINE);
        fns_.vkCmdBindPipeline(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, desk_pipe_);
        const VkViewport viewport{0.0f, 0.0f, static_cast<float>(s.extent.width), static_cast<float>(s.extent.height),
                                  0.0f, 1.0f};
        const VkRect2D scissor{{0, 0}, s.extent};
        fns_.vkCmdSetViewport(cmd, 0, 1, &viewport);
        fns_.vkCmdSetScissor(cmd, 0, 1, &scissor);
        fns_.vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, desk_pl_, 0, 1, &desk_sets_[n], 0, nullptr);
        // The game picture fitted into the window keeping its shape, centred (as Lichii places it)
        const float sx = static_cast<float>(s.extent.width) / static_cast<float>(f.extent.width);
        const float sy = static_cast<float>(s.extent.height) / static_cast<float>(f.extent.height);
        const float sc = sx < sy ? sx : sy;
        const float w = f.extent.width * sc / s.extent.width, h = f.extent.height * sc / s.extent.height;
        const float rect[4] = {(1.0f - w) * 0.5f, (1.0f - h) * 0.5f, w, h};
        fns_.vkCmdPushConstants(cmd, desk_pl_, VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(rect), rect);
        fns_.vkCmdDraw(cmd, 3, 1, 0, 0);
        fns_.vkCmdEndRenderPass(cmd);
    }

    XrRect2Di RecordCopy(VkCommandBuffer cmd, VkImage src, VkExtent2D src_extent, VkImage dst) {
        VkCommandBufferBeginInfo begin{VK_STRUCTURE_TYPE_COMMAND_BUFFER_BEGIN_INFO};
        begin.flags = VK_COMMAND_BUFFER_USAGE_ONE_TIME_SUBMIT_BIT;
        fns_.vkBeginCommandBuffer(cmd, &begin);

        const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
        VkImageMemoryBarrier to_copy[2]{};
        to_copy[0] = {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
        to_copy[0].srcAccessMask = 0;
        to_copy[0].dstAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        to_copy[0].oldLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        to_copy[0].newLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        to_copy[0].srcQueueFamilyIndex = to_copy[0].dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
        to_copy[0].image = src;
        to_copy[0].subresourceRange = range;
        to_copy[1] = to_copy[0];
        to_copy[1].dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        to_copy[1].oldLayout = VK_IMAGE_LAYOUT_UNDEFINED; // previous contents not needed
        to_copy[1].newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        to_copy[1].image = dst;
        fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  0, 0, nullptr, 0, nullptr, 2, to_copy);

        // Letterbox: fit the game image into the 16:9 screen texture.
        const float sx = static_cast<float>(kScreenW) / src_extent.width;
        const float sy = static_cast<float>(kScreenH) / src_extent.height;
        const float s = sx < sy ? sx : sy;
        // With the emulator's vertical factor (EDEN_TOTKVR_EYE_YMUL, eye-shaped 3D targets) the game image is still a
        // 16:9 picture, only with more rows: it fills the screen instead of being fitted by its pixel shape.
        static const bool tall_image = [] {
            const char* const value = std::getenv("EDEN_TOTKVR_EYE_YMUL");
            return value != nullptr && std::atoi(value) > 1;
        }();
        const int32_t w = tall_image ? static_cast<int32_t>(kScreenW) : static_cast<int32_t>(src_extent.width * s);
        const int32_t h = tall_image ? static_cast<int32_t>(kScreenH) : static_cast<int32_t>(src_extent.height * s);
        const int32_t x = (static_cast<int32_t>(kScreenW) - w) / 2;
        const int32_t y = (static_cast<int32_t>(kScreenH) - h) / 2;
        if (w != static_cast<int32_t>(kScreenW) || h != static_cast<int32_t>(kScreenH)) {
            const VkClearColorValue black{};
            fns_.vkCmdClearColorImage(cmd, dst, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &black, 1, &range);
            VkImageMemoryBarrier after_clear{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
            after_clear.srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            after_clear.dstAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
            after_clear.oldLayout = after_clear.newLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
            after_clear.srcQueueFamilyIndex = after_clear.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
            after_clear.image = dst;
            after_clear.subresourceRange = range;
            fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                      VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 1,
                                      &after_clear);
        }

        VkImageBlit blit{};
        blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
        blit.srcOffsets[1] = {static_cast<int32_t>(src_extent.width),
                              static_cast<int32_t>(src_extent.height), 1};
        blit.dstSubresource = blit.srcSubresource;
        blit.dstOffsets[0] = {x, y, 0};
        blit.dstOffsets[1] = {x + w, y + h, 1};
        fns_.vkCmdBlitImage(cmd, src, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, dst,
                            VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);

        VkImageMemoryBarrier back[2] = {to_copy[0], to_copy[1]};
        back[0].srcAccessMask = VK_ACCESS_TRANSFER_READ_BIT;
        back[0].dstAccessMask = 0;
        back[0].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL;
        back[0].newLayout = VK_IMAGE_LAYOUT_PRESENT_SRC_KHR;
        back[1].srcAccessMask = VK_ACCESS_TRANSFER_WRITE_BIT;
        back[1].dstAccessMask = 0;
        back[1].oldLayout = VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL;
        back[1].newLayout = VK_IMAGE_LAYOUT_GENERAL;
        fns_.vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                                  VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, 0, 0, nullptr, 0, nullptr, 2,
                                  back);
        fns_.vkEndCommandBuffer(cmd);
        return XrRect2Di{{x, y}, {w, h}};
    }

    bool EnsurePool(uint32_t family) {
        if (pool_ != VK_NULL_HANDLE) {
            return pool_family_ == family;
        }
        VkCommandPoolCreateInfo ci{VK_STRUCTURE_TYPE_COMMAND_POOL_CREATE_INFO};
        ci.flags = VK_COMMAND_POOL_CREATE_RESET_COMMAND_BUFFER_BIT;
        ci.queueFamilyIndex = family;
        if (fns_.vkCreateCommandPool(info_.device, &ci, nullptr, &pool_) != VK_SUCCESS) {
            pool_ = VK_NULL_HANDLE;
            return false;
        }
        pool_family_ = family;
        return true;
    }

    bool EnsurePerImage(PerImage& p) {
        if (p.cmd != VK_NULL_HANDLE) {
            return true;
        }
        VkCommandBufferAllocateInfo ai{VK_STRUCTURE_TYPE_COMMAND_BUFFER_ALLOCATE_INFO};
        ai.commandPool = pool_;
        ai.level = VK_COMMAND_BUFFER_LEVEL_PRIMARY;
        ai.commandBufferCount = 1;
        if (fns_.vkAllocateCommandBuffers(info_.device, &ai, &p.cmd) != VK_SUCCESS) {
            p.cmd = VK_NULL_HANDLE;
            return false;
        }
        // Command buffers created below the loader need the loader's dispatch pointer.
        info_.set_loader_data(info_.device, p.cmd);
        VkFenceCreateInfo fi{VK_STRUCTURE_TYPE_FENCE_CREATE_INFO};
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        fns_.vkCreateFence(info_.device, &fi, nullptr, &p.fence);
        fns_.vkCreateSemaphore(info_.device, &si, nullptr, &p.done);
        return p.fence != VK_NULL_HANDLE && p.done != VK_NULL_HANDLE;
    }

    // Swapchain gone or recreated: wait our copies, keep semaphores until the device is destroyed
    // (a pending present may still wait on them).
    void RetirePerImage(SwapchainState& s) {
        for (PerImage& p : s.per_image) {
            if (p.used) {
                fns_.vkWaitForFences(info_.device, 1, &p.fence, VK_TRUE, UINT64_MAX);
            }
            if (p.fence) {
                retired_fences_.push_back(p.fence);
            }
            if (p.done) {
                retired_semaphores_.push_back(p.done);
            }
            // Command buffers return to the pool when it is destroyed.
        }
        s.per_image.clear();
        // Our command buffers were the only users of the desktop pass objects (waited for above).
        DestroyDesktopSwapchain(s);
        s.desk_failed = false;
        for (int k = 0; k < SceneSplit::kSceneSlots; ++k) {
            desk_set_hud_[k] = VK_NULL_HANDLE; // the HUD copy's view is gone: sets are written afresh
        }
    }

    // Imports the D3D12 shared textures and write fence once the XR thread has created them.
    bool EnsureImported() {
        if (imported_) {
            return true;
        }
        if (import_failed_ || !shared_ready_.load()) {
            return false;
        }
        auto import_one = [&](HANDLE handle, VkImage& image, VkDeviceMemory& memory) -> bool {
            Slot s{};
            s.handle = handle;
            if (!ImportTexture(s)) {
                return false;
            }
            image = s.image;
            memory = s.memory;
            return true;
        };
        for (Slot& s : slots_) {
            if (!import_one(s.handle, s.image, s.memory)) {
                return false;
            }
            if (s.ui_handle && !import_one(s.ui_handle, s.ui_image, s.ui_memory)) {
                return false;
            }
            if (s.handle_r && !import_one(s.handle_r, s.image_r, s.memory_r)) {
                return false;
            }
        }
        return ImportFence();
    }

    // Imports one shared D3D12 texture (s.handle) as a Vulkan image (s.image, s.memory).
    bool ImportTexture(Slot& s) {
        {
            VkExternalMemoryImageCreateInfo ext{VK_STRUCTURE_TYPE_EXTERNAL_MEMORY_IMAGE_CREATE_INFO};
            ext.handleTypes = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
            VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
            ci.pNext = &ext;
            ci.imageType = VK_IMAGE_TYPE_2D;
            ci.format = shared_vk_format_;
            ci.extent = {kScreenW, kScreenH, 1};
            ci.mipLevels = 1;
            ci.arrayLayers = 1;
            ci.samples = VK_SAMPLE_COUNT_1_BIT;
            ci.tiling = VK_IMAGE_TILING_OPTIMAL;
            ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT;
            ci.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
            ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
            if (fns_.vkCreateImage(info_.device, &ci, nullptr, &s.image) != VK_SUCCESS) {
                return ImportFailed("vkCreateImage (shared)");
            }
            VkMemoryWin32HandlePropertiesKHR hp{VK_STRUCTURE_TYPE_MEMORY_WIN32_HANDLE_PROPERTIES_KHR};
            if (fns_.vkGetMemoryWin32HandlePropertiesKHR(
                    info_.device, VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT, s.handle, &hp) !=
                VK_SUCCESS) {
                return ImportFailed("vkGetMemoryWin32HandlePropertiesKHR");
            }
            VkMemoryRequirements req{};
            fns_.vkGetImageMemoryRequirements(info_.device, s.image, &req);
            uint32_t type = UINT32_MAX;
            const uint32_t bits = req.memoryTypeBits & hp.memoryTypeBits;
            for (uint32_t i = 0; i < info_.memory_props.memoryTypeCount; ++i) {
                if ((bits & (1u << i)) && (info_.memory_props.memoryTypes[i].propertyFlags &
                                           VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
                    type = i;
                    break;
                }
            }
            if (type == UINT32_MAX) {
                return ImportFailed("no compatible memory type");
            }
            VkMemoryDedicatedAllocateInfo dedicated{VK_STRUCTURE_TYPE_MEMORY_DEDICATED_ALLOCATE_INFO};
            dedicated.image = s.image;
            VkImportMemoryWin32HandleInfoKHR import{VK_STRUCTURE_TYPE_IMPORT_MEMORY_WIN32_HANDLE_INFO_KHR};
            import.pNext = &dedicated;
            import.handleType = VK_EXTERNAL_MEMORY_HANDLE_TYPE_D3D12_RESOURCE_BIT;
            import.handle = s.handle;
            VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
            ai.pNext = &import;
            ai.allocationSize = req.size;
            ai.memoryTypeIndex = type;
            if (fns_.vkAllocateMemory(info_.device, &ai, nullptr, &s.memory) != VK_SUCCESS) {
                return ImportFailed("vkAllocateMemory (import)");
            }
            if (fns_.vkBindImageMemory(info_.device, s.image, s.memory, 0) != VK_SUCCESS) {
                return ImportFailed("vkBindImageMemory");
            }
        }
        return true;
    }

    bool ImportFence() {
        VkSemaphoreTypeCreateInfo type{VK_STRUCTURE_TYPE_SEMAPHORE_TYPE_CREATE_INFO};
        type.semaphoreType = VK_SEMAPHORE_TYPE_TIMELINE;
        VkSemaphoreCreateInfo si{VK_STRUCTURE_TYPE_SEMAPHORE_CREATE_INFO};
        si.pNext = &type;
        if (fns_.vkCreateSemaphore(info_.device, &si, nullptr, &vk_write_fence_) != VK_SUCCESS) {
            return ImportFailed("vkCreateSemaphore (timeline)");
        }
        VkImportSemaphoreWin32HandleInfoKHR isi{VK_STRUCTURE_TYPE_IMPORT_SEMAPHORE_WIN32_HANDLE_INFO_KHR};
        isi.semaphore = vk_write_fence_;
        isi.handleType = VK_EXTERNAL_SEMAPHORE_HANDLE_TYPE_D3D12_FENCE_BIT;
        isi.handle = write_fence_handle_;
        if (fns_.vkImportSemaphoreWin32HandleKHR(info_.device, &isi) != VK_SUCCESS) {
            return ImportFailed("vkImportSemaphoreWin32HandleKHR");
        }
        imported_ = true;
        return true;
    }

    bool ImportFailed(std::string_view what) {
        log::Error(kTag, "{} failed; theater mode disabled for this session", what);
        import_failed_ = true;
        return false;
    }

    void DestroyVulkanSide() {
        if (fns_.vkDeviceWaitIdle) {
            fns_.vkDeviceWaitIdle(info_.device);
        }
        for (auto& [sc, s] : swapchains_) {
            RetirePerImage(s);
        }
        DestroyDesktopPipeline();
        for (VkFence f : retired_fences_) {
            fns_.vkDestroyFence(info_.device, f, nullptr);
        }
        for (VkSemaphore s : retired_semaphores_) {
            fns_.vkDestroySemaphore(info_.device, s, nullptr);
        }
        if (pool_) {
            fns_.vkDestroyCommandPool(info_.device, pool_, nullptr);
        }
        for (Slot& s : slots_) {
            for (VkImage img : {s.image, s.ui_image, s.image_r}) {
                if (img) {
                    fns_.vkDestroyImage(info_.device, img, nullptr);
                }
            }
            for (VkDeviceMemory mem : {s.memory, s.ui_memory, s.memory_r}) {
                if (mem) {
                    fns_.vkFreeMemory(info_.device, mem, nullptr);
                }
            }
        }
        if (vk_write_fence_) {
            fns_.vkDestroySemaphore(info_.device, vk_write_fence_, nullptr);
        }
    }

    // ------------------------------------------------------------------------------------------
    // XR thread (OpenXR + D3D12)
    // ------------------------------------------------------------------------------------------

    void XrThreadMain() {
        t_xr_thread = true;
        bool waiting_logged = false;
        while (!stop_) {
            if (!instance_ && !CreateInstance()) {
                Sleep(2000);
                continue;
            }
            if (system_ == XR_NULL_SYSTEM_ID) {
                XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
                sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
                const XrResult r = xrGetSystem(instance_, &sgi, &system_);
                if (XR_FAILED(r)) {
                    system_ = XR_NULL_SYSTEM_ID;
                    if (!waiting_logged) {
                        waiting_logged = true;
                    }
                    Sleep(2000);
                    continue;
                }
                XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
                xrGetSystemProperties(instance_, system_, &sp);
            }
            if (!d3d_device_ && !CreateD3D12()) {
                break; // wrong GPU or D3D12 failure: logged, theater stays off
            }
            if (!session_ && !CreateSession()) {
                Sleep(2000);
                continue;
            }
            PollEvents();
            if (!session_running_) {
                mailbox_->Write(MailboxInput{}); // no headset input: hook adds nothing
                Sleep(50);
                continue;
            }
            RenderFrame();
        }
        mailbox_->Write(MailboxInput{});
        DestroyXr();
    }

    bool CreateInstance() {
        const char* exts[] = {XR_KHR_D3D12_ENABLE_EXTENSION_NAME};
        XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
        std::snprintf(ci.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "TotK VR");
        std::snprintf(ci.applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "Lichii");
        ci.enabledExtensionCount = 1;
        ci.enabledExtensionNames = exts;
        // Virtual Desktop accepts 1.1 (xrprobe, 2026-11-13); fall back to 1.0 for other runtimes.
        ci.applicationInfo.apiVersion = XR_API_VERSION_1_1;
        XrResult r = xrCreateInstance(&ci, &instance_);
        if (r == XR_ERROR_API_VERSION_UNSUPPORTED) {
            ci.applicationInfo.apiVersion = XR_API_VERSION_1_0;
            r = xrCreateInstance(&ci, &instance_);
        }
        if (XR_FAILED(r)) {
            instance_ = XR_NULL_HANDLE;
            if (!instance_error_logged_) {
                log::Error(kTag, "xrCreateInstance failed ({}). Is Virtual Desktop's OpenXR runtime active?",
                           static_cast<int>(r));
                instance_error_logged_ = true;
            }
            return false;
        }
        XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
        xrGetInstanceProperties(instance_, &ip);
        controls_.Create(instance_); // failure is logged; the screen still works without controllers
        return true;
    }

    bool CreateD3D12() {
        PFN_xrGetD3D12GraphicsRequirementsKHR get_req = nullptr;
        xrGetInstanceProcAddr(instance_, "xrGetD3D12GraphicsRequirementsKHR",
                              reinterpret_cast<PFN_xrVoidFunction*>(&get_req));
        XrGraphicsRequirementsD3D12KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
        if (!get_req || !XrOk(get_req(instance_, system_, &req), "xrGetD3D12GraphicsRequirementsKHR")) {
            return false;
        }
        if (info_.luid_valid && std::memcmp(&req.adapterLuid, info_.luid, sizeof(LUID)) != 0) {
            log::Error(kTag, "The headset runtime uses a different GPU than Lichii. Select the GPU "
                             "the headset is connected to in Lichii's graphics settings.");
            return false;
        }
        ComPtr<IDXGIFactory4> factory;
        HRESULT hr = CreateDXGIFactory1(IID_PPV_ARGS(&factory));
        ComPtr<IDXGIAdapter1> adapter;
        if (SUCCEEDED(hr)) {
            hr = factory->EnumAdapterByLuid(req.adapterLuid, IID_PPV_ARGS(&adapter));
        }
        if (SUCCEEDED(hr)) {
            hr = D3D12CreateDevice(adapter.Get(), req.minFeatureLevel, IID_PPV_ARGS(&d3d_device_));
        }
        if (FAILED(hr)) {
            log::Error(kTag, "D3D12 device creation failed: {}", Hr(hr));
            d3d_device_.Reset();
            return false;
        }
        D3D12_COMMAND_QUEUE_DESC qd{};
        qd.Type = D3D12_COMMAND_LIST_TYPE_DIRECT;
        hr = d3d_device_->CreateCommandQueue(&qd, IID_PPV_ARGS(&d3d_queue_));
        if (SUCCEEDED(hr)) {
            hr = d3d_device_->CreateFence(0, D3D12_FENCE_FLAG_SHARED, IID_PPV_ARGS(&write_fence_));
        }
        if (SUCCEEDED(hr)) {
            hr = d3d_device_->CreateSharedHandle(write_fence_.Get(), nullptr, GENERIC_ALL, nullptr,
                                                 &write_fence_handle_);
        }
        if (SUCCEEDED(hr)) {
            hr = d3d_device_->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&read_fence_));
        }
        if (FAILED(hr)) {
            log::Error(kTag, "D3D12 queue/fence creation failed: {}", Hr(hr));
            return false;
        }
        read_event_ = CreateEventW(nullptr, FALSE, FALSE, nullptr);
        DXGI_ADAPTER_DESC1 desc{};
        adapter->GetDesc1(&desc);
        return true;
    }

    bool CreateSession() {
        XrGraphicsBindingD3D12KHR binding{XR_TYPE_GRAPHICS_BINDING_D3D12_KHR};
        binding.device = d3d_device_.Get();
        binding.queue = d3d_queue_.Get();
        XrSessionCreateInfo ci{XR_TYPE_SESSION_CREATE_INFO};
        ci.next = &binding;
        ci.systemId = system_;
        if (!XrOk(xrCreateSession(instance_, &ci, &session_), "xrCreateSession")) {
            session_ = XR_NULL_HANDLE;
            return false;
        }
        XrReferenceSpaceCreateInfo sci{XR_TYPE_REFERENCE_SPACE_CREATE_INFO};
        sci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_LOCAL;
        sci.poseInReferenceSpace.orientation.w = 1.0f;
        if (!XrOk(xrCreateReferenceSpace(session_, &sci, &space_), "xrCreateReferenceSpace")) {
            DestroySession();
            return false;
        }
        sci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_VIEW; // the head, for head tracking
        if (!XrOk(xrCreateReferenceSpace(session_, &sci, &view_space_), "xrCreateReferenceSpace (VIEW)")) {
            DestroySession();
            return false;
        }
        // BetterVR locates the head against the STAGE space (floor origin): the eye height in the game is the
        // player's real eye height above the floor (rendering/openxr.cpp ReplaceStageSpace, m_stageSpace).
        sci.referenceSpaceType = XR_REFERENCE_SPACE_TYPE_STAGE;
        if (XR_FAILED(xrCreateReferenceSpace(session_, &sci, &stage_space_))) {
            stage_space_ = XR_NULL_HANDLE;
            log::Warn(kTag, "No STAGE reference space: eye height falls back to {} m above the start pose", kLinkEyeHeight);
        }
        if (!CreateSwapchain()) {
            DestroySession();
            return false;
        }
        controls_.Attach(session_);
        return true;
    }

    bool CreateSwapchain() {
        uint32_t n = 0;
        xrEnumerateSwapchainFormats(session_, 0, &n, nullptr);
        std::vector<int64_t> formats(n);
        xrEnumerateSwapchainFormats(session_, n, &n, formats.data());
        // The game image is sRGB-encoded 8-bit. Copy its bytes into an _SRGB swapchain so the
        // compositor decodes it correctly. The shared texture uses the matching UNORM format.
        struct Choice {
            DXGI_FORMAT xr;
            DXGI_FORMAT shared;
            VkFormat vk;
        };
        const Choice prefs[] = {
            {DXGI_FORMAT_R8G8B8A8_UNORM_SRGB, DXGI_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM},
            {DXGI_FORMAT_B8G8R8A8_UNORM_SRGB, DXGI_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM},
            {DXGI_FORMAT_R8G8B8A8_UNORM, DXGI_FORMAT_R8G8B8A8_UNORM, VK_FORMAT_R8G8B8A8_UNORM},
            {DXGI_FORMAT_B8G8R8A8_UNORM, DXGI_FORMAT_B8G8R8A8_UNORM, VK_FORMAT_B8G8R8A8_UNORM},
        };
        const Choice* chosen = nullptr;
        for (const Choice& c : prefs) {
            for (int64_t f : formats) {
                if (f == c.xr) {
                    chosen = &c;
                    break;
                }
            }
            if (chosen) {
                break;
            }
        }
        if (!chosen) {
            log::Error(kTag, "No usable 8-bit swapchain format offered by the runtime");
            return false;
        }
        if (shared_ready_ && chosen->shared != shared_dxgi_format_) {
            log::Error(kTag, "Runtime swapchain format changed between sessions; restart Lichii");
            return false;
        }

        XrSwapchainCreateInfo ci{XR_TYPE_SWAPCHAIN_CREATE_INFO};
        ci.usageFlags = XR_SWAPCHAIN_USAGE_TRANSFER_DST_BIT | XR_SWAPCHAIN_USAGE_COLOR_ATTACHMENT_BIT;
        ci.format = chosen->xr;
        ci.sampleCount = 1;
        ci.width = kScreenW;
        ci.height = kScreenH;
        ci.faceCount = 1;
        ci.arraySize = 1;
        ci.mipCount = 1;
        if (!XrOk(xrCreateSwapchain(session_, &ci, &swapchain_), "xrCreateSwapchain")) {
            swapchain_ = XR_NULL_HANDLE;
            return false;
        }
        xrEnumerateSwapchainImages(swapchain_, 0, &n, nullptr);
        std::vector<XrSwapchainImageD3D12KHR> imgs(n, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
        xrEnumerateSwapchainImages(swapchain_, n, &n,
                                   reinterpret_cast<XrSwapchainImageBaseHeader*>(imgs.data()));
        xr_images_.clear();
        allocators_.clear();
        allocator_values_.assign(n, 0);
        if (!ui_swapchain_) { // UI panel swapchain (3D/UI split), same size and format
            if (XR_SUCCEEDED(xrCreateSwapchain(session_, &ci, &ui_swapchain_))) {
                uint32_t un = 0;
                xrEnumerateSwapchainImages(ui_swapchain_, 0, &un, nullptr);
                std::vector<XrSwapchainImageD3D12KHR> uimgs(un, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
                xrEnumerateSwapchainImages(ui_swapchain_, un, &un,
                                           reinterpret_cast<XrSwapchainImageBaseHeader*>(uimgs.data()));
                ui_images_.clear();
                for (const auto& u : uimgs) {
                    ui_images_.push_back(u.texture);
                }
            } else {
                ui_swapchain_ = XR_NULL_HANDLE;
                log::Warn(kTag, "UI panel swapchain creation failed; the UI stays in the 3D view");
            }
        }
        if (!swapchain_r_) { // right-eye 3D swapchain (stereo), same size and format
            if (XR_SUCCEEDED(xrCreateSwapchain(session_, &ci, &swapchain_r_))) {
                uint32_t rn = 0;
                xrEnumerateSwapchainImages(swapchain_r_, 0, &rn, nullptr);
                std::vector<XrSwapchainImageD3D12KHR> rimgs(rn, {XR_TYPE_SWAPCHAIN_IMAGE_D3D12_KHR});
                xrEnumerateSwapchainImages(swapchain_r_, rn, &rn,
                                           reinterpret_cast<XrSwapchainImageBaseHeader*>(rimgs.data()));
                xr_images_r_.clear();
                for (const auto& r : rimgs) {
                    xr_images_r_.push_back(r.texture);
                }
            } else {
                swapchain_r_ = XR_NULL_HANDLE;
                log::Warn(kTag, "Right-eye swapchain creation failed; the 3D view stays mono");
            }
        }
        for (const auto& img : imgs) {
            xr_images_.push_back(img.texture);
            ComPtr<ID3D12CommandAllocator> alloc;
            if (FAILED(d3d_device_->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                           IID_PPV_ARGS(&alloc)))) {
                return false;
            }
            allocators_.push_back(alloc);
        }
        if (!cmd_list_) {
            if (FAILED(d3d_device_->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT,
                                                      allocators_[0].Get(), nullptr,
                                                      IID_PPV_ARGS(&cmd_list_)))) {
                return false;
            }
            cmd_list_->Close(); // created open
        } else if (cmd_list_open_) {
            cmd_list_->Close();
        }
        cmd_list_open_ = false;
        return shared_ready_ || CreateSharedTextures(*chosen);
    }

    template <class Choice>
    bool CreateSharedTextures(const Choice& c) {
        D3D12_HEAP_PROPERTIES heap{};
        heap.Type = D3D12_HEAP_TYPE_DEFAULT;
        D3D12_RESOURCE_DESC desc{};
        desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
        desc.Width = kScreenW;
        desc.Height = kScreenH;
        desc.DepthOrArraySize = 1;
        desc.MipLevels = 1;
        desc.Format = c.shared;
        desc.SampleDesc.Count = 1;
        desc.Layout = D3D12_TEXTURE_LAYOUT_UNKNOWN;
        desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
        for (Slot& s : slots_) {
            for (int which = 0; which < 3; ++which) { // screen/left 3D, UI, right-eye 3D
                ComPtr<ID3D12Resource>& tex = which == 0 ? s.texture : which == 1 ? s.ui_texture : s.texture_r;
                HANDLE& handle = which == 0 ? s.handle : which == 1 ? s.ui_handle : s.handle_r;
                HRESULT hr = d3d_device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_SHARED, &desc,
                                                                  D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                                  IID_PPV_ARGS(&tex));
                if (SUCCEEDED(hr)) {
                    hr = d3d_device_->CreateSharedHandle(tex.Get(), nullptr, GENERIC_ALL, nullptr, &handle);
                }
                if (FAILED(hr)) {
                    log::Error(kTag, "Shared texture creation failed: {}", Hr(hr));
                    return false;
                }
            }
        }
        if (!CreateUiPipeline(c.shared)) {
            log::Warn(kTag, "UI panel pipeline unavailable; the UI stays in the 3D view");
        }
        shared_dxgi_format_ = c.shared;
        shared_vk_format_ = c.vk;
        shared_ready_ = true; // the Vulkan side imports on its next present
        return true;
    }

    void PollEvents() {
        XrEventDataBuffer ev{XR_TYPE_EVENT_DATA_BUFFER};
        while (xrPollEvent(instance_, &ev) == XR_SUCCESS) {
            if (ev.type == XR_TYPE_EVENT_DATA_SESSION_STATE_CHANGED) {
                const auto& sc = reinterpret_cast<const XrEventDataSessionStateChanged&>(ev);
                focused_ = sc.state == XR_SESSION_STATE_FOCUSED; // input only while focused
                switch (sc.state) {
                case XR_SESSION_STATE_READY: {
                    XrSessionBeginInfo bi{XR_TYPE_SESSION_BEGIN_INFO};
                    bi.primaryViewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
                    session_running_ = XrOk(xrBeginSession(session_, &bi), "xrBeginSession");
                    break;
                }
                case XR_SESSION_STATE_STOPPING:
                    xrEndSession(session_);
                    session_running_ = false;
                    break;
                case XR_SESSION_STATE_EXITING:
                case XR_SESSION_STATE_LOSS_PENDING:
                    session_running_ = false;
                    DestroySession(); // recreated by the main loop when the headset is back
                    system_ = XR_NULL_SYSTEM_ID;
                    return;
                default:
                    break;
                }
            } else if (ev.type == XR_TYPE_EVENT_DATA_INSTANCE_LOSS_PENDING) {
                log::Warn(kTag, "OpenXR instance lost; reconnecting");
                session_running_ = false;
                DestroySession();
                xrDestroyInstance(instance_);
                instance_ = XR_NULL_HANDLE;
                controls_.Reset();
                system_ = XR_NULL_SYSTEM_ID;
                return;
            }
            ev = {XR_TYPE_EVENT_DATA_BUFFER};
        }
    }

    void RenderFrame() {
        XrFrameState fs{XR_TYPE_FRAME_STATE};
        if (!XrOk(xrWaitFrame(session_, nullptr, &fs), "xrWaitFrame")) {
            Sleep(10);
            return;
        }
        // Controller input, once per headset frame (BetterVR samples it in the game's VPADRead).
        const uint64_t game_frame = game_frames_.load(std::memory_order_relaxed);
        const bool in_game = UpdateInGame(game_frame);
        controls_.SetHeld(held_[0].load(), held_[1].load());
        MailboxInput input = controls_.Update(session_, focused_, game_frame, in_game && !ScreenMenu());
        ApplyTurning(input);
        // Head tracking + 3D/UI split whenever TotK is detected and the headset has focus, menus
        // included (BetterVR: menus are 2D-layer UI on the panel; the 3D behind them is the last
        // frame, frozen and world-locked because the game camera stops). Controls still switch
        // sets by in_game. The theater screen is only used before TotK is detected.
        UpdateHead(fs.predictedDisplayTime, game_known_ && focused_ && world_view_);
        mailbox_->Write(input);
        if (!XrOk(xrBeginFrame(session_, nullptr), "xrBeginFrame")) {
            return;
        }
        XrCompositionLayerQuad quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        XrCompositionLayerProjection proj{XR_TYPE_COMPOSITION_LAYER_PROJECTION};
        XrCompositionLayerProjectionView proj_views[2]{{XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW},
                                                       {XR_TYPE_COMPOSITION_LAYER_PROJECTION_VIEW}};
        XrCompositionLayerQuad ui_quad{XR_TYPE_COMPOSITION_LAYER_QUAD};
        const XrCompositionLayerBaseHeader* layers[2] = {};
        uint32_t layer_count = 0;

        int slot = -1;
        uint64_t write_value = 0;
        uint32_t slot_pose_seq = 0;
        XrRect2Di slot_rect{};
        bool slot_split = false;
        bool slot_stereo = false;
        if (fs.shouldRender) {
            std::scoped_lock lock{slot_mutex_};
            if (latest_ >= 0) {
                slot = latest_;
                write_value = latest_write_value_;
                reading_ = slot;
                slots_[slot].read_value = read_counter_ + 1;
                slot_pose_seq = slots_[slot].pose_seq;
                slot_rect = slots_[slot].rect;
                slot_split = slots_[slot].split;
                slot_stereo = slots_[slot].stereo;
            }
        }
        UpdateUiPanelPose();
        // A frame the game rendered from a head pose is shown world-locked at that pose; the
        // compositor reprojects it to the current head pose. Anything else uses the theater screen.
        const PoseRecord* rec = nullptr;
        if (head_active_ && slot_pose_seq) {
            const PoseRecord& r = pose_ring_[slot_pose_seq % kPoseRing];
            if (r.seq == slot_pose_seq && r.fovy > 0.0f && slot_rect.extent.height > 0) {
                rec = &r;
                // Age of the game's picture when it is first shown: display time now minus the display time its
                // pose was predicted for. The hands are drawn by the game, so they are this late; they are
                // asked from the runtime this far ahead instead (kHandLead).
                if (slot_pose_seq != age_seq_ && r.time) {
                    age_seq_ = slot_pose_seq;
                    const double ms = static_cast<double>(fs.predictedDisplayTime - r.time) / 1e6;
                    if (ms > 0.0 && ms < 500.0) {
                        age_ms_ = age_ms_ > 0.0 ? age_ms_ * 0.95 + ms * 0.05 : ms;
                        age_min_ = std::min(age_min_, ms); age_max_ = std::max(age_max_, ms); ++age_n_;
                        if (age_n_ >= 300) {
                            age_n_ = 0; age_min_ = 1e9; age_max_ = 0.0;
                        }
                    }
                }
            }
        }
        const bool with_ui = slot_split && rec && ui_ready_ && ui_swapchain_;
        // Panel view also covers world frames the game rendered before it applied a head pose (the
        // first ~3.5 s after a loading screen): showing them on the tiny theater screen lingered.
        const bool menu_mode = (!world_view_ || !rec) && game_known_ && focused_ && ui_ready_ && ui_swapchain_;
        // Stereo: both eyes were drawn by the game (at -/+ ipd/2 along the head's x) and there is a
        // right-eye swapchain. Otherwise mono: both eyes see one image from the head center.
        const bool stereo = slot_stereo && rec && rec->ipd > 0.0f && swapchain_r_ && !xr_images_r_.empty();
        if (slot >= 0 && rec && world_view_ && CopyToSwapchain(slot, write_value, with_ui, slot_rect, true, stereo)) {
            frozen_rec_ = *rec; // CopyToSwapchain also copied this 3D frame into frozen_
            frozen_rec_.ipd = 0.0f; // the frozen copy is the left eye only: show it from the head center
            frozen_rect_ = slot_rect;
            frozen_valid_ = frozen_ != nullptr;
            const float aspect = static_cast<float>(slot_rect.extent.width) / slot_rect.extent.height;
            const float half_v = rec->fovy * 0.5f;
            const float half_h = std::atan(std::tan(half_v) * aspect);
            render_aspect_.store(aspect, std::memory_order_relaxed);
            for (int eye = 0; eye < 2; ++eye) {
                XrCompositionLayerProjectionView& v = proj_views[eye];
                v.pose = rec->pose;
                if (rec->port) {
                    // BetterVR: each eye's picture was drawn with that eye's pose and render FOV; without the
                    // right picture both eyes see the left one.
                    const int src = stereo ? eye : 0;
                    v.pose = rec->eye_pose[src];
                    // BetterVR GetPresentationUvTransform (render_utils.h CalculateSubFovUvTransform): the eye is shown
                    // with the headset's own FOV and the widened render is cut down to it (here by the image rectangle).
                    v.fov = rec->eye_fov_raw[src];
                    v.subImage.swapchain = stereo && eye == 1 ? swapchain_r_ : swapchain_;
                    v.subImage.imageRect = PresentationRect(slot_rect, rec->eye_fov[src], rec->eye_fov_raw[src]);
                    v.subImage.imageArrayIndex = 0;
                    continue;
                }
                if (stereo) {
                    const XrVector3f off = QuatRotate(rec->pose.orientation, {(eye ? 0.5f : -0.5f) * rec->ipd, 0, 0});
                    v.pose.position = {v.pose.position.x + off.x, v.pose.position.y + off.y,
                                       v.pose.position.z + off.z};
                }
                v.fov = {-half_h, half_h, half_v, -half_v};
                v.subImage.swapchain = stereo && eye == 1 ? swapchain_r_ : swapchain_;
                v.subImage.imageRect = slot_rect;
                v.subImage.imageArrayIndex = 0;
            }
            proj.space = space_;
            proj.viewCount = 2;
            proj.views = proj_views;
            layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&proj);
            layer_count = 1;
            if (with_ui) {
                // BetterVR Layer2D: a 16:9 quad, hudSize tall, hudDistance ahead, following the
                // gaze, blended by the texture's alpha (premultiplied: UI drawn on black).
                ui_quad.layerFlags = XR_COMPOSITION_LAYER_BLEND_TEXTURE_SOURCE_ALPHA_BIT;
                ui_quad.space = space_;
                ui_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
                ui_quad.subImage.swapchain = ui_swapchain_;
                ui_quad.subImage.imageRect = slot_rect;
                ui_quad.pose = ui_pose_;
                ui_quad.size = {kHudSize * 16.0f / 9.0f, kHudSize};
                layers[1] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&ui_quad);
                layer_count = 2;
            }
        } else if (slot >= 0 && menu_mode && CopyMenu(slot, write_value)) {
            // Menus/loading/save select (BetterVR: 2D layer only): the last world frame frozen and
            // world-locked behind, the whole menu frame on the panel, its direction locked.
            if (frozen_valid_) {
                const float aspect = static_cast<float>(frozen_rect_.extent.width) / frozen_rect_.extent.height;
                const float half_v = frozen_rec_.fovy * 0.5f;
                const float half_h = std::atan(std::tan(half_v) * aspect);
                for (auto& v : proj_views) {
                    v.pose = frozen_rec_.pose;
                    v.fov = {-half_h, half_h, half_v, -half_v};
                    v.subImage.swapchain = swapchain_;
                    v.subImage.imageRect = frozen_rect_;
                    v.subImage.imageArrayIndex = 0;
                }
                proj.space = space_;
                proj.viewCount = 2;
                proj.views = proj_views;
                layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&proj);
            }
            ui_quad.space = space_;
            ui_quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            ui_quad.subImage.swapchain = ui_swapchain_;
            ui_quad.subImage.imageRect = slot_rect;
            ui_quad.pose = ui_pose_;
            ui_quad.size = {kHudSize * 16.0f / 9.0f, kHudSize};
            layers[layer_count++] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&ui_quad);
        } else if (slot >= 0 && CopyToSwapchain(slot, write_value, false, slot_rect, false, false)) {
            quad.space = space_;
            quad.eyeVisibility = XR_EYE_VISIBILITY_BOTH;
            quad.subImage.swapchain = swapchain_;
            quad.subImage.imageRect = {{0, 0}, {static_cast<int32_t>(kScreenW), static_cast<int32_t>(kScreenH)}};
            quad.pose.orientation.w = 1.0f;
            quad.pose.position = {0.0f, 0.0f, -kScreenDistance};
            quad.size = {kScreenWidth, kScreenWidth * kScreenH / kScreenW};
            layers[0] = reinterpret_cast<const XrCompositionLayerBaseHeader*>(&quad);
            layer_count = 1;
        }
        XrFrameEndInfo ei{XR_TYPE_FRAME_END_INFO};
        ei.displayTime = fs.predictedDisplayTime;
        ei.environmentBlendMode = XR_ENVIRONMENT_BLEND_MODE_OPAQUE;
        ei.layerCount = layer_count;
        ei.layers = layers;
        XrOk(xrEndFrame(session_, &ei), "xrEndFrame");
    }

    // Head pose for the game camera (BetterVR third person: view' = inverse(head) * game view).
    // Uses the LOCAL space (origin = where the head was when the session started / was recentered).
    void UpdateHead(XrTime time, bool want) {
        MailboxHead head{};
        XrSpaceLocation loc{XR_TYPE_SPACE_LOCATION};
        const bool located = want && view_space_ &&
                             XR_SUCCEEDED(xrLocateSpace(view_space_, space_, time, &loc)) &&
                             (loc.locationFlags & XR_SPACE_LOCATION_ORIENTATION_VALID_BIT) &&
                             (loc.locationFlags & XR_SPACE_LOCATION_POSITION_VALID_BIT);
        if (located && headset_fovy_ <= 0.0f) {
            // Headset vertical FOV (symmetric) from the per-eye FOVs.
            XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
            vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            vli.displayTime = time;
            vli.space = space_;
            XrViewState vs{XR_TYPE_VIEW_STATE};
            XrView views[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            uint32_t n = 0;
            if (XR_SUCCEEDED(xrLocateViews(session_, &vli, &vs, 2, &n, views)) && n == 2) {
                float half = 0.0f;
                for (const XrView& v : views) {
                    half = std::max({half, v.fov.angleUp, -v.fov.angleDown});
                }
                headset_fovy_ = 2.0f * half;
                // Eye separation for the per-eye game cameras (stereo).
                const XrVector3f a = views[0].pose.position, b = views[1].pose.position;
                const float dx = b.x - a.x, dy = b.y - a.y, dz = b.z - a.z;
                ipd_ = std::sqrt(dx * dx + dy * dy + dz * dz);
                if (ipd_ < 0.04f || ipd_ > 0.09f) {
                    log::Warn(kTag, "Headset IPD {:.1f} mm looks wrong; using 63 mm", ipd_ * 1000.0f);
                    ipd_ = 0.063f;
                }
            }
        }
        XrPosef eye_rel[2]{}; // each eye relative to the middle pose
        bool eyes_ok = false;
        if (located) {
            // BetterVR (renderer.h MiddlePoseOf): the game camera is the middle pose between the eyes = the mean of
            // their positions and the half-way slerp of their orientations; each eye is that pose times its offset.
            XrViewLocateInfo vli{XR_TYPE_VIEW_LOCATE_INFO};
            vli.viewConfigurationType = XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO;
            vli.displayTime = time;
            vli.space = space_;
            XrViewState vs{XR_TYPE_VIEW_STATE};
            XrView eyes[2]{{XR_TYPE_VIEW}, {XR_TYPE_VIEW}};
            uint32_t n = 0;
            if (XR_SUCCEEDED(xrLocateViews(session_, &vli, &vs, 2, &n, eyes)) && n == 2 &&
                (vs.viewStateFlags & XR_VIEW_STATE_ORIENTATION_VALID_BIT) &&
                (vs.viewStateFlags & XR_VIEW_STATE_POSITION_VALID_BIT)) {
                XrPosef middle{};
                middle.position = {(eyes[0].pose.position.x + eyes[1].pose.position.x) * 0.5f,
                                   (eyes[0].pose.position.y + eyes[1].pose.position.y) * 0.5f,
                                   (eyes[0].pose.position.z + eyes[1].pose.position.z) * 0.5f};
                middle.orientation = QuatSlerp(eyes[0].pose.orientation, eyes[1].pose.orientation, 0.5f);
                const XrQuaternionf inv = QuatConj(middle.orientation);
                for (int e = 0; e < 2; ++e) {
                    eye_rel[e].position = QuatRotate(inv, {eyes[e].pose.position.x - middle.position.x,
                                                           eyes[e].pose.position.y - middle.position.y,
                                                           eyes[e].pose.position.z - middle.position.z});
                    eye_rel[e].orientation = QuatMul(inv, eyes[e].pose.orientation);
                    port_raw_fov_[e] = eyes[e].fov;
                }
                loc.pose = middle;
                eyes_ok = true;
            }
        }
        if (located) {
            head_pose_ = loc.pose; // for the UI panel
            have_head_pose_ = true;
        }
        if (located && headset_fovy_ > 0.0f) {
            head.active = true;
            head.ui_split = split_ != nullptr; // ask the game for the 3D/UI marker
            head.fov_override = headset_fovy_;
            // BetterVR's default camera mode is first person, at Link's actual position (the Player
            // actor found in the resident actor list, see FindPlayerPos). Third person until found.
            head.fp_pos = kFirstPerson ? player_pos_va_ : 0;
            // BetterVR camera.cpp: eye = Link's position (feet) + base yaw * headset pose; the headset's own
            // height above the floor is the eye height, no fixed height and no forward push.
            XrPosef game_pose = loc.pose;
            // Height: Link's own head height above his feet plus the headset's movement since the start pose,
            // as in the head-hidden build the user confirmed (2026-11-18). The floor-based height (STAGE space)
            // put the camera near the ground on the user's headset.
            game_pose.position.y = loc.pose.position.y + kFpEyeHeight + StanceOffset(); // crouch / riding: BetterVR offsets
            { // climbing: keep the eye 0.35 m off the wall (BetterVR camera.cpp ResolveClimbWallCameraOffset)
                const XrVector3f wall = ClimbWallOffset(game_pose.position, 0.0f);
                game_pose.position.x += wall.x;
                game_pose.position.y += wall.y;
                game_pose.position.z += wall.z;
            }
            head.fp_back = 0.0f;
            head.fp_height = 0.0f;
            { // hands: LOCAL space like the head, with the head's floor-height shift
                XrPosef hp[2]{};
                bool hv[2] = {false, false};
                XrVector3f hvel[2]{};
                bool hvel_ok[2] = {false, false};
                XrVector3f hang[2]{};
                bool hang_ok[2] = {false, false};
                const XrTime hand_time = time + static_cast<XrTime>(HandLeadMs() * 1e6);
                controls_.LocateHands(session_, space_, hand_time, hp, hv, hvel, hvel_ok, hang, hang_ok);
                { // real swing hits (BetterVR hook_EnableWeaponAttackSensor): the right hand while it holds a melee weapon
                    uint32_t sw = 0;
                    if ((held_[1].load() & 0xFF) == 1 && hv[1] && hvel_ok[1] && hang_ok[1]) {
                        swing_.Update({hp[1].position.x, hp[1].position.y, hp[1].position.z},
                                      {hp[1].orientation.x, hp[1].orientation.y, hp[1].orientation.z, hp[1].orientation.w},
                                      {hvel[1].x, hvel[1].y, hvel[1].z}, {hang[1].x, hang[1].y, hang[1].z}, true,
                                      {loc.pose.position.x, loc.pose.position.y, loc.pose.position.z}, hand_time);
                        if (swing_.IsAttacking()) {
                            sw = 1u | static_cast<uint32_t>(std::clamp(swing_.GetSwingPower(), 0.0f, 1.0f) * 255.0f) << 8;
                        }
                    } else if ((held_[1].load() & 0xFF) != 1) {
                        swing_.Reset();
                    }
                    swing_state_ = sw;
                }
                controls_.SetTracking(loc.pose, hp, hv, hvel, hvel_ok); // body-slot gestures (controls.cpp)
                const float lift = game_pose.position.y - loc.pose.position.y;
                // the climbing-wall push moves the anchor like BetterVR's (camera and hands together)
                const float shift_x = game_pose.position.x - loc.pose.position.x, shift_z = game_pose.position.z - loc.pose.position.z;
                std::lock_guard<std::mutex> lock(hands_mutex_);
                for (int i = 0; i < 2; ++i) {
                    hands_valid_[i] = hv[i] ? 1u : 0u;
                    if (!hv[i]) continue;
                    hands_[i][0] = hp[i].position.x + shift_x;
                    hands_[i][1] = hp[i].position.y + lift;
                    hands_[i][2] = hp[i].position.z + shift_z;
                    hands_[i][3] = hp[i].orientation.x;
                    hands_[i][4] = hp[i].orientation.y;
                    hands_[i][5] = hp[i].orientation.z;
                    hands_[i][6] = hp[i].orientation.w;
                }
            }
            InversePose3x4(head.fp_pos ? game_pose : loc.pose, head.inv); // third person keeps the start-relative pose
            head.pose_seq = ++pose_seq_ ? pose_seq_ : ++pose_seq_; // never 0
            PoseRecord& r = pose_ring_[head.pose_seq % kPoseRing];
            r.seq = head.pose_seq;
            r.pose = loc.pose;
            r.fovy = headset_fovy_;
            r.ipd = StereoIpd();
            r.time = time;
            r.port = eyes_ok && PortUpdate(eye_rel);
            if (r.port) {
                std::lock_guard<std::mutex> lock(port_mutex_);
                for (int e = 0; e < 2; ++e) {
                    // eye pose = middle * offset (the pose the module's per-eye camera block was made for)
                    const XrVector3f o = QuatRotate(loc.pose.orientation, eye_rel[e].position);
                    r.eye_pose[e].position = {loc.pose.position.x + o.x, loc.pose.position.y + o.y,
                                              loc.pose.position.z + o.z};
                    r.eye_pose[e].orientation = QuatMul(loc.pose.orientation, eye_rel[e].orientation);
                    r.eye_fov[e] = port_render_fov_[e];
                    r.eye_fov_raw[e] = port_raw_fov_[e];
                }
            }
        }
        split_wanted_.store(head.ui_split, std::memory_order_relaxed);
        if (head.active != head_active_) {
            head_active_ = head.active;
        }
        mailbox_->WriteHead(head);
        // The hands go to the module with the head pose, every headset frame. (Until 2026-11-19 they were only
        // written by WriteModuleControl, which runs with the 100 ms sample: Link's hands moved 10 times a second.)
        if (module_ctl_va_) {
            if (const std::shared_ptr<GuestMemory> mem = mailbox_->Memory()) {
                WriteHands(*mem);
            }
        }
    }

    void WriteHands(const GuestMemory& mem) {
        ModuleControl ctl{};
        {
            std::lock_guard<std::mutex> lock(hands_mutex_);
            std::memcpy(ctl.hand, hands_, sizeof(ctl.hand));
            ctl.hand_valid[0] = hands_valid_[0];
            ctl.hand_valid[1] = hands_valid_[1];
        }
        ctl.hand_seq = ++hand_write_seq_;
        mem.Write(module_ctl_va_ + offsetof(ModuleControl, hand), ctl.hand, offsetof(ModuleControl, pad_144) - offsetof(ModuleControl, hand));
        { // weapon swing (weapon_motion.h)
            uint32_t sw[3] = {0, swing_state_.load(), ctl.hand_seq};
            mem.Write(module_ctl_va_ + offsetof(ModuleControl, swing), sw, sizeof(sw));
        }
        { // view yaw - game camera yaw from the module (every headset frame)
            struct { float err; uint32_t seq; } y{};
            if (mem.Read(module_ctl_va_ + offsetof(ModuleControl, yaw_err), &y, sizeof(y))) {
                if (y.seq != yaw_err_seq_seen_) { yaw_err_seq_seen_ = y.seq; yaw_err_same_ = 0; }
                else if (yaw_err_same_ < 1000) ++yaw_err_same_;
                yaw_err_fresh_ = yaw_err_same_ < 20;
                yaw_err_ = y.err;
            }
        }
    }

    // BetterVR IsInGame(): the game camera updated within the last 4 game frames. The exefs patch
    // counts camera updates in the status block (main+0x3adefd0). Without guest memory access
    // (TotK not found yet) everything counts as in game, which is how the first build behaved.
    // Is Link in the world? Title and loading screens keep the camera running but have no player.
    // The mailbox thread searches memory for the Player actor (totk-mod-menu's method, see
    // kPlayerNameStrings); here the cached result is re-validated every 250 ms, and a new search is
    // requested (at most every 2 s) when it's gone.
    bool PlayerPresent(const GuestMemory& mem) {
        const auto now = std::chrono::steady_clock::now();
        if (now - player_check_time_ < std::chrono::milliseconds(250)) {
            return player_present_;
        }
        player_check_time_ = now;
        const uint64_t actor = mailbox_->PlayerActor();
        const bool found = actor && IsPlayerActor(mem, actor);
        // Search again while there's no Link: after 2 s, then doubling up to 30 s (title screen,
        // long loads). Losing Link (a load) starts again at 2 s.
        if (found) {
            player_scan_interval_ = std::chrono::seconds(2);
        } else if (now - player_scan_time_ >= player_scan_interval_) {
            player_scan_time_ = now;
            mailbox_->RequestPlayerScan();
            player_scan_interval_ = std::min<std::chrono::seconds>(player_scan_interval_ * 2, std::chrono::seconds(30));
        }
        player_present_ = found;
        return found;
    }

    bool UpdateInGame(uint64_t game_frame) {
        const std::shared_ptr<GuestMemory> mem = mailbox_->Memory();
        const auto count = mem ? mem->Read<uint32_t>(mem->MainBase() + kStatusMainOffset) : std::nullopt;
        game_known_ = count.has_value();
        if (!count) {
            return true; // TotK not found yet: gameplay controls as in the first build; no head tracking
        }
        if (*count != cam_count_) {
            cam_count_ = *count;
            cam_change_frame_ = game_frame;
        }
        // BetterVR IsInGame(): camera updated within the last 4 frames (screen checks: see notes).
        // No Link requirement: BetterVR has none, and cutscenes without Link must stay in VR.
        const bool in_game = game_frame - cam_change_frame_ <= 4;
        // Diagnostic (2026-11-13): which layers TotK drew since the last check (status.layer_mask,
        // bit = layer draw order: Main_3D_0 1, UI 2D 5, UI_2D_Overlay 7, Tool 2D 0x14, ...). Logged on
        // change with the camera rule's verdict, to find a layer that means menu/loading/save screen.
        // Sampled every 100 ms so each sample covers ~3 game frames (no flapping). World view =
        // the 3D world layer (order 0) drawn and the menu layer (order 6) not drawn; otherwise
        // menus, loading, save select: panel only (BetterVR shows those as 2D-layer UI).
        if (std::chrono::steady_clock::now() - layer_mask_time_ >= std::chrono::milliseconds(100)) {
            layer_mask_time_ = std::chrono::steady_clock::now();
            const uint64_t va = mem->MainBase() + kStatusMainOffset + offsetof(GameStatus, layer_mask);
            const uint32_t mask = mem->Read<uint32_t>(va).value_or(0);
            if (mask) {
                const uint32_t zero = 0;
                mem->Write(va, &zero, sizeof(zero));
                bool world = (mask & 0x1) && !(mask & 0x40);
                // A sample without the world layer and without the menu layer is not evidence of a menu: after a
                // hitch of 100 ms or more (shader compile, autosave) the sample holds only the tail of one frame
                // (measured 2026-11-19: mask 0x2 for one sample, the head-tracked view dropped to the theater
                // screen for 220 ms and first person restarted with a new base yaw). The world view is left at
                // once when the menu layer is drawn, otherwise only after three such samples in a row.
                if (!world && !(mask & 0x40) && world_view_) {
                    if (++worldless_samples_ < 3) {
                        world = true;
                    }
                } else {
                    worldless_samples_ = 0;
                }
                if (world != world_view_) {
                    world_view_ = world;
                }
            }
            SampleCameraTarget(mem);
        }
        if (in_game != in_game_) {
            in_game_ = in_game;
        }
        const auto now = std::chrono::steady_clock::now();
        return in_game;
    }

    // Shop / talk screens: BetterVR uses its menu controls while BotW's MessageDialog or ShopBG_00 screen is up
    // (game_state.cpp IsShowingMenu), not only while the game camera stands still: TotK keeps its camera running in a talk
    // and in a shop, so B stayed jump there. The module publishes TotK's MessageDialogScreen (dbg[44] / dbg[45]; its byte
    // +0x16e is nonzero while a talk box is up) and the UIShopMenuScreens that exist (dbg[46]); module/main.c totkvr_scr_*.
    // Crouch / riding (BetterVR camera.cpp ResolvePlayerHeightAdjustment / UpdateCrouchOffset): riding lowers the first-person
    // eye 0.85 m (in place of everything else; BetterVR 0.65 m), crouching 0.34 m (TotK, below; BetterVR 0.8 m), blended over 150 ms. Head, hands and Link's posed body all
    // hang from this height. The module publishes the game's crouch / riding flags in dbg[47] (riding) and dbg[48] (crouching)
    // (module/main.c PlayerStance).
    float StanceOffset() {
        const std::shared_ptr<GuestMemory> mem = mailbox_->Memory();
        uint32_t w[2]{};
        if (!mem || !module_ctl_va_ || !mem->Read(module_ctl_va_ + offsetof(ModuleControl, dbg) + 47 * 4, w, sizeof(w))) {
            return 0.0f;
        }
        const bool riding = w[0] != 0, crouching = w[1] != 0;
        const auto now = std::chrono::steady_clock::now();
        if (crouching != stance_crouching_) {
            stance_crouching_ = crouching;
            stance_change_ = now;
        }
        if (riding != stance_riding_) {
            stance_riding_ = riding;
        }
        // Crouch drop for TotK (BetterVR's BotW value is 0.8 m): the game's own skeleton, measured in the rig 2026-11-26 (eyes / hips above
        // Link's feet): standing 1.577 / 0.978 m, crouched 0.875 / 0.440 m. The posed body hangs from the eye by the standing
        // eye-to-hip distance, about 0.74 m below our 1.72 m eye (kFpEyeHeight puts the posed feet on the ground), so the posed
        // hips meet the game's crouched 0.44 m at 1.72 - 0.74 - 0.44 = 0.54 m. With 0.8 m they were a quarter metre underground.
        // 2026-11-26: 0.54 m, then 0.44 m still left his feet in the ground in the headset (user); 10 cm higher each time.
        // Riding: BetterVR 0.65 m left the view too high on the horse in the headset (user, 2026-11-26): 10 cm lower, then 10 cm more.
        constexpr float kCrouch = 0.34f, kRiding = 0.85f, kBlendSeconds = 0.15f;
        const float t = std::clamp(std::chrono::duration<float>(now - stance_change_).count() / kBlendSeconds, 0.0f, 1.0f);
        const float crouch = crouching ? kCrouch * t : kCrouch * (1.0f - t);
        return riding ? -kRiding : -crouch;
    }

    // Climbing wall (BetterVR camera.cpp ResolveClimbWallCameraOffset / UpdateClimbWallCameraOffset): while Link climbs,
    // the eye (Link's position + base yaw * head pose, as BetterVR's headPos) is kept 0.35 m off the wall he hangs on,
    // pushed straight out along the wall normal, the push smoothed with a 60 ms half-life, once a frame for both eyes.
    // BetterVR's guards: the wall reading only while climbing, the contact point within 3 m, Link on the wall's free side,
    // a normal that is set. The module publishes the state (dbg[37]), the wall normal / contact point (dbg[38..43]) and
    // the yaw the view is built with (dbg[49]: the base yaw, or the game camera yaw while the base yaw is not applied; valid
    // while dbg[50] != 0) (module/main.c PlayerStance). Returns the push in the head pose's frame.
    // Eye in the world (gen_patch.py first-person view + main.c YawOwnView, base yaw b): E = P - back * (sin b, 0, cos b)
    // + h.x * (-cos b, 0, sin b) + h.y * (0, 1, 0) + h.z * (-sin b, 0, -cos b), h = the head pose's position.
    XrVector3f ClimbWallOffset(const XrVector3f& h, float back) {
        constexpr float kClearance = 0.35f, kMaxContact = 3.0f, kHalfLife = 0.06f;
        const auto now = std::chrono::steady_clock::now();
        const float dt = climb_time_ == std::chrono::steady_clock::time_point{} ? 0.0f : std::chrono::duration<float>(now - climb_time_).count();
        climb_time_ = now;
        float target[3] = {0.0f, 0.0f, 0.0f};
        float sb = 0.0f, cb = 1.0f;
        bool yaw_ok = false;
        const std::shared_ptr<GuestMemory> mem = mailbox_->Memory();
        uint32_t w[14]{}; // dbg[37..50]
        if (mem && module_ctl_va_ && player_pos_va_ && mem->Read(module_ctl_va_ + offsetof(ModuleControl, dbg) + 37 * 4, w, sizeof(w))) {
            const auto f = [](uint32_t u) { float v; std::memcpy(&v, &u, 4); return v; };
            yaw_ok = w[13] != 0;
            const float b = f(w[12]) * 0.017453293f;
            sb = std::sin(b);
            cb = std::cos(b);
            float n[3] = {f(w[1]), f(w[2]), f(w[3])};
            const float c[3] = {f(w[4]), f(w[5]), f(w[6])};
            float P[3]{};
            const float n2 = n[0] * n[0] + n[1] * n[1] + n[2] * n[2];
            if (w[0] != 0 && yaw_ok && std::isfinite(n2) && n2 >= 0.5f && std::isfinite(c[0] + c[1] + c[2]) &&
                mem->Read(player_pos_va_, P, sizeof(P)) && std::isfinite(P[0] + P[1] + P[2])) {
                const float inv = 1.0f / std::sqrt(n2);
                for (float& v : n) v *= inv;
                const float dx = P[0] - c[0], dy = P[1] - c[1], dz = P[2] - c[2];
                if (dx * dx + dy * dy + dz * dz <= kMaxContact * kMaxContact && dx * n[0] + dy * n[1] + dz * n[2] > 0.0f) {
                    const float e[3] = {P[0] - back * sb - h.x * cb - h.z * sb, P[1] + h.y, P[2] - back * cb + h.x * sb - h.z * cb};
                    const float clearance = (e[0] - c[0]) * n[0] + (e[1] - c[1]) * n[1] + (e[2] - c[2]) * n[2];
                    if (std::isfinite(clearance) && clearance < kClearance) {
                        for (int i = 0; i < 3; i++) target[i] = n[i] * (kClearance - clearance);
                    }
                }
            }
        }
        const float blend = (dt <= 0.0f || dt > 0.5f) ? 1.0f : 1.0f - std::exp2(-dt / kHalfLife);
        for (int i = 0; i < 3; i++) climb_off_[i] += (target[i] - climb_off_[i]) * blend;
        const float len = std::sqrt(climb_off_[0] * climb_off_[0] + climb_off_[1] * climb_off_[1] + climb_off_[2] * climb_off_[2]);
        const bool pushing = len > 0.005f;
        if (!yaw_ok || !pushing) return {0.0f, 0.0f, 0.0f};
        // world push -> the head pose's frame (inverse of the mapping above)
        return {-cb * climb_off_[0] + sb * climb_off_[2], climb_off_[1], -sb * climb_off_[0] - cb * climb_off_[2]};
    }

    bool ScreenMenu() {
        const std::shared_ptr<GuestMemory> mem = mailbox_->Memory();
        if (!mem || !module_ctl_va_) {
            return false;
        }
        uint32_t w[3]{};
        if (!mem->Read(module_ctl_va_ + offsetof(ModuleControl, dbg) + 44 * 4, w, sizeof(w))) {
            return false;
        }
        bool dialog = false;
        if (const uint64_t screen = (uint64_t{w[1]} << 32) | w[0]; screen != 0 &&
            mem->Read<uint64_t>(screen).value_or(0) == mem->MainBase() + 0x372bbe8ull) { // its vtable: still that screen
            dialog = mem->Read<uint8_t>(screen + 0x16e).value_or(0) != 0;
        }
        const bool shop = w[2] != 0;
        return dialog || shop;
    }

    // Menu mode: frozen_ (last world 3D) -> 3D swapchain, the slot's whole frame -> UI swapchain.
    // BetterVR CalculateSubFovUvTransform(render FOV, raw FOV) applied to the eye's image rectangle.
    static XrRect2Di PresentationRect(const XrRect2Di& rect, const XrFovf& render, const XrFovf& raw) {
        const float sl = std::tan(render.angleLeft), sr = std::tan(render.angleRight);
        const float st = std::tan(render.angleUp), sb = std::tan(render.angleDown);
        const float dl = std::tan(raw.angleLeft), dr = std::tan(raw.angleRight);
        const float dt = std::tan(raw.angleUp), db = std::tan(raw.angleDown);
        const float sw = sr - sl, sh = sb - st, dw = dr - dl, dh = db - dt;
        if (!std::isfinite(sw) || !std::isfinite(sh) || sw == 0.0f || sh == 0.0f || !std::isfinite(dw) ||
            !std::isfinite(dh)) {
            return rect;
        }
        const float w = static_cast<float>(rect.extent.width), h = static_cast<float>(rect.extent.height);
        XrRect2Di out;
        out.offset.x = rect.offset.x + static_cast<int32_t>(std::lround((dl - sl) / sw * w));
        out.offset.y = rect.offset.y + static_cast<int32_t>(std::lround((dt - st) / sh * h));
        out.extent.width = static_cast<int32_t>(std::lround(dw / sw * w));
        out.extent.height = static_cast<int32_t>(std::lround(dh / sh * h));
        if (out.extent.width <= 0 || out.extent.height <= 0 || out.offset.x < rect.offset.x || out.offset.y < rect.offset.y ||
            out.offset.x + out.extent.width > rect.offset.x + rect.extent.width ||
            out.offset.y + out.extent.height > rect.offset.y + rect.extent.height) {
            return rect;
        }
        return out;
    }

    bool CopyMenu(int slot, uint64_t write_value) {
        uint32_t index = 0, ui_index = 0;
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        if (!XrOk(xrAcquireSwapchainImage(swapchain_, &ai, &index), "xrAcquireSwapchainImage") ||
            !XrOk(xrWaitSwapchainImage(swapchain_, &wi), "xrWaitSwapchainImage")) {
            return false;
        }
        if (!XrOk(xrAcquireSwapchainImage(ui_swapchain_, &ai, &ui_index), "xrAcquireSwapchainImage (UI)") ||
            !XrOk(xrWaitSwapchainImage(ui_swapchain_, &wi), "xrWaitSwapchainImage (UI)")) {
            XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
            xrReleaseSwapchainImage(swapchain_, &ri);
            return false;
        }
        if (read_fence_->GetCompletedValue() < allocator_values_[index]) {
            read_fence_->SetEventOnCompletion(allocator_values_[index], read_event_);
            WaitForSingleObject(read_event_, INFINITE);
        }
        ID3D12CommandAllocator* alloc = allocators_[index].Get();
        alloc->Reset();
        cmd_list_->Reset(alloc, nullptr);
        cmd_list_open_ = true;
        auto copy = [&](ID3D12Resource* dst, ID3D12Resource* src) {
            D3D12_RESOURCE_BARRIER b{};
            b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
            b.Transition.pResource = dst;
            b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
            b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            cmd_list_->ResourceBarrier(1, &b);
            cmd_list_->CopyResource(dst, src);
            std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
            cmd_list_->ResourceBarrier(1, &b);
        };
        if (frozen_valid_) {
            copy(xr_images_[index], frozen_.Get());
        }
        copy(ui_images_[ui_index], slots_[slot].texture.Get());
        cmd_list_->Close();
        cmd_list_open_ = false;
        d3d_queue_->Wait(write_fence_.Get(), write_value);
        ID3D12CommandList* lists[] = {cmd_list_.Get()};
        d3d_queue_->ExecuteCommandLists(1, lists);
        const uint64_t done = ++read_counter_;
        d3d_queue_->Signal(read_fence_.Get(), done);
        allocator_values_[index] = done;
        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        XrOk(xrReleaseSwapchainImage(ui_swapchain_, &ri), "xrReleaseSwapchainImage (UI)");
        return XrOk(xrReleaseSwapchainImage(swapchain_, &ri), "xrReleaseSwapchainImage");
    }

    // stereo: also the slot's right-eye texture -> the right-eye swapchain (the caller checked it exists).
    bool CopyToSwapchain(int slot, uint64_t write_value, bool with_ui, XrRect2Di rect, bool freeze, bool stereo) {
        uint32_t index = 0;
        XrSwapchainImageAcquireInfo ai{XR_TYPE_SWAPCHAIN_IMAGE_ACQUIRE_INFO};
        if (!XrOk(xrAcquireSwapchainImage(swapchain_, &ai, &index), "xrAcquireSwapchainImage")) {
            return false;
        }
        XrSwapchainImageWaitInfo wi{XR_TYPE_SWAPCHAIN_IMAGE_WAIT_INFO};
        wi.timeout = XR_INFINITE_DURATION;
        if (!XrOk(xrWaitSwapchainImage(swapchain_, &wi), "xrWaitSwapchainImage")) {
            return false;
        }
        // Right eye. If it can't be acquired, release what was taken and fail this copy (view 1 would
        // otherwise point at an image that wasn't written).
        uint32_t r_index = 0;
        if (stereo) {
            if (!XrOk(xrAcquireSwapchainImage(swapchain_r_, &ai, &r_index), "xrAcquireSwapchainImage (right)")) {
                XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(swapchain_, &ri);
                return false;
            }
            if (!XrOk(xrWaitSwapchainImage(swapchain_r_, &wi), "xrWaitSwapchainImage (right)")) {
                XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
                xrReleaseSwapchainImage(swapchain_r_, &ri);
                xrReleaseSwapchainImage(swapchain_, &ri);
                return false;
            }
        }
        uint32_t ui_index = 0;
        if (with_ui) {
            if (!XrOk(xrAcquireSwapchainImage(ui_swapchain_, &ai, &ui_index), "xrAcquireSwapchainImage (UI)") ||
                !XrOk(xrWaitSwapchainImage(ui_swapchain_, &wi), "xrWaitSwapchainImage (UI)")) {
                with_ui = false; // show the 3D view anyway
            }
        }
        // The allocator for this image must be idle before reuse.
        if (read_fence_->GetCompletedValue() < allocator_values_[index]) {
            read_fence_->SetEventOnCompletion(allocator_values_[index], read_event_);
            WaitForSingleObject(read_event_, INFINITE);
        }
        ID3D12CommandAllocator* alloc = allocators_[index].Get();
        alloc->Reset();
        cmd_list_->Reset(alloc, nullptr);
        cmd_list_open_ = true;

        ID3D12Resource* dst = xr_images_[index];
        D3D12_RESOURCE_BARRIER b{};
        b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b.Transition.pResource = dst;
        b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET; // XR_KHR_D3D12_enable
        b.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd_list_->ResourceBarrier(1, &b);
        cmd_list_->CopyResource(dst, slots_[slot].texture.Get());
        std::swap(b.Transition.StateBefore, b.Transition.StateAfter);
        cmd_list_->ResourceBarrier(1, &b);
        if (stereo) {
            D3D12_RESOURCE_BARRIER rb = b;
            rb.Transition.pResource = xr_images_r_[r_index];
            rb.Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
            rb.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            cmd_list_->ResourceBarrier(1, &rb);
            cmd_list_->CopyResource(xr_images_r_[r_index], slots_[slot].texture_r.Get());
            std::swap(rb.Transition.StateBefore, rb.Transition.StateAfter);
            cmd_list_->ResourceBarrier(1, &rb);
        }
        if (freeze && frozen_) {
            cmd_list_->CopyResource(frozen_.Get(), slots_[slot].texture.Get()); // for menus
        }
        if (with_ui) {
            RecordUiPanel(slot, ui_images_[ui_index], rect, index);
        }
        cmd_list_->Close();
        cmd_list_open_ = false;

        d3d_queue_->Wait(write_fence_.Get(), write_value); // Lichii's copy into this slot is done
        ID3D12CommandList* lists[] = {cmd_list_.Get()};
        d3d_queue_->ExecuteCommandLists(1, lists);
        const uint64_t done = ++read_counter_;
        d3d_queue_->Signal(read_fence_.Get(), done);
        allocator_values_[index] = done;

        XrSwapchainImageReleaseInfo ri{XR_TYPE_SWAPCHAIN_IMAGE_RELEASE_INFO};
        if (with_ui) {
            XrOk(xrReleaseSwapchainImage(ui_swapchain_, &ri), "xrReleaseSwapchainImage (UI)");
        }
        if (stereo) {
            XrOk(xrReleaseSwapchainImage(swapchain_r_, &ri), "xrReleaseSwapchainImage (right)");
        }
        return XrOk(xrReleaseSwapchainImage(swapchain_, &ri), "xrReleaseSwapchainImage");
    }

    // UI panel: alpha from brightness (compute, ui_alpha.hlsl) into ui_out_, then into the UI
    // swapchain image. The UI was drawn on black, so its colours are already premultiplied.
    void RecordUiPanel(int slot, ID3D12Resource* dst, XrRect2Di rect, uint32_t index) {
        const bool count = hud_counter_ && hud_zero_ && hud_readback_ && index < kDiagSlots;
        D3D12_RESOURCE_BARRIER cb{};
        cb.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        cb.Transition.pResource = hud_counter_.Get();
        cb.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        if (count) { // zero the coverage counter
            cb.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            cb.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
            cmd_list_->ResourceBarrier(1, &cb);
            cmd_list_->CopyBufferRegion(hud_counter_.Get(), 0, hud_zero_.Get(), 0, 4);
            std::swap(cb.Transition.StateBefore, cb.Transition.StateAfter);
            cmd_list_->ResourceBarrier(1, &cb);
        }
        ID3D12DescriptorHeap* heaps[] = {ui_heap_.Get()};
        cmd_list_->SetDescriptorHeaps(1, heaps);
        cmd_list_->SetComputeRootSignature(ui_rs_.Get());
        cmd_list_->SetPipelineState(ui_pso_.Get());
        D3D12_GPU_DESCRIPTOR_HANDLE table = ui_heap_->GetGPUDescriptorHandleForHeapStart();
        table.ptr += static_cast<UINT64>(slot) * kUiDescPerSlot * ui_desc_size_;
        cmd_list_->SetComputeRootDescriptorTable(0, table);
        cmd_list_->Dispatch((rect.extent.width + 7) / 8, (rect.extent.height + 7) / 8, 1);
        if (count) { // counter -> readback[index], read when this image index is reused
            cb.Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
            cb.Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
            cmd_list_->ResourceBarrier(1, &cb);
            cmd_list_->CopyBufferRegion(hud_readback_.Get(), index * 4ull, hud_counter_.Get(), 0, 4);
            std::swap(cb.Transition.StateBefore, cb.Transition.StateAfter);
            cmd_list_->ResourceBarrier(1, &cb);
        }
        D3D12_RESOURCE_BARRIER b[2]{};
        b[0].Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
        b[0].Transition.pResource = ui_out_.Get();
        b[0].Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
        b[0].Transition.StateBefore = D3D12_RESOURCE_STATE_UNORDERED_ACCESS;
        b[0].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_SOURCE;
        b[1] = b[0];
        b[1].Transition.pResource = dst;
        b[1].Transition.StateBefore = D3D12_RESOURCE_STATE_RENDER_TARGET;
        b[1].Transition.StateAfter = D3D12_RESOURCE_STATE_COPY_DEST;
        cmd_list_->ResourceBarrier(2, b);
        cmd_list_->CopyResource(dst, ui_out_.Get());
        for (auto& x : b) {
            std::swap(x.Transition.StateBefore, x.Transition.StateAfter);
        }
        cmd_list_->ResourceBarrier(2, b);
    }

    bool CreateUiPipeline(DXGI_FORMAT format) {
        const D3D12_SHADER_BYTECODE cs{g_ui_alpha_cs, sizeof(g_ui_alpha_cs)};
        HRESULT hr = d3d_device_->CreateRootSignature(0, cs.pShaderBytecode, cs.BytecodeLength, IID_PPV_ARGS(&ui_rs_));
        if (SUCCEEDED(hr)) {
            D3D12_COMPUTE_PIPELINE_STATE_DESC pd{};
            pd.pRootSignature = ui_rs_.Get();
            pd.CS = cs;
            hr = d3d_device_->CreateComputePipelineState(&pd, IID_PPV_ARGS(&ui_pso_));
        }
        if (SUCCEEDED(hr)) {
            D3D12_HEAP_PROPERTIES heap{};
            heap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC desc{};
            desc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            desc.Width = kScreenW;
            desc.Height = kScreenH;
            desc.DepthOrArraySize = 1;
            desc.MipLevels = 1;
            desc.Format = format;
            desc.SampleDesc.Count = 1;
            desc.Flags = D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS;
            hr = d3d_device_->CreateCommittedResource(&heap, D3D12_HEAP_FLAG_NONE, &desc,
                                                      D3D12_RESOURCE_STATE_UNORDERED_ACCESS, nullptr,
                                                      IID_PPV_ARGS(&ui_out_));
        }
        if (SUCCEEDED(hr)) {
            D3D12_DESCRIPTOR_HEAP_DESC hd{};
            hd.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
            hd.NumDescriptors = kSlots * kUiDescPerSlot;
            hd.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
            hr = d3d_device_->CreateDescriptorHeap(&hd, IID_PPV_ARGS(&ui_heap_));
        }
        if (FAILED(hr)) {
            log::Error(kTag, "UI panel pipeline creation failed: {}", Hr(hr));
            return false;
        }
        {   // frozen last world frame for menus (simultaneous access: no state tracking needed)
            D3D12_HEAP_PROPERTIES fheap{};
            fheap.Type = D3D12_HEAP_TYPE_DEFAULT;
            D3D12_RESOURCE_DESC fdesc{};
            fdesc.Dimension = D3D12_RESOURCE_DIMENSION_TEXTURE2D;
            fdesc.Width = kScreenW;
            fdesc.Height = kScreenH;
            fdesc.DepthOrArraySize = 1;
            fdesc.MipLevels = 1;
            fdesc.Format = format;
            fdesc.SampleDesc.Count = 1;
            fdesc.Flags = D3D12_RESOURCE_FLAG_ALLOW_SIMULTANEOUS_ACCESS;
            if (FAILED(d3d_device_->CreateCommittedResource(&fheap, D3D12_HEAP_FLAG_NONE, &fdesc,
                                                            D3D12_RESOURCE_STATE_COMMON, nullptr,
                                                            IID_PPV_ARGS(&frozen_)))) {
                frozen_.Reset();
            }
        }
        CreateHudCoverageBuffers();
        ui_desc_size_ = d3d_device_->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
        D3D12_CPU_DESCRIPTOR_HANDLE h = ui_heap_->GetCPUDescriptorHandleForHeapStart();
        for (Slot& s : slots_) {
            D3D12_SHADER_RESOURCE_VIEW_DESC srv{};
            srv.Format = format;
            srv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
            srv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
            srv.Texture2D.MipLevels = 1;
            d3d_device_->CreateShaderResourceView(s.ui_texture.Get(), &srv, h);
            h.ptr += ui_desc_size_;
            D3D12_UNORDERED_ACCESS_VIEW_DESC uav{};
            uav.Format = format;
            uav.ViewDimension = D3D12_UAV_DIMENSION_TEXTURE2D;
            d3d_device_->CreateUnorderedAccessView(ui_out_.Get(), nullptr, &uav, h);
            h.ptr += ui_desc_size_;
            D3D12_UNORDERED_ACCESS_VIEW_DESC cuav{};
            cuav.Format = DXGI_FORMAT_R32_TYPELESS;
            cuav.ViewDimension = D3D12_UAV_DIMENSION_BUFFER;
            cuav.Buffer.NumElements = 1;
            cuav.Buffer.Flags = D3D12_BUFFER_UAV_FLAG_RAW;
            // A null resource still makes a valid (empty) descriptor if the counter is missing.
            d3d_device_->CreateUnorderedAccessView(hud_counter_.Get(), nullptr, &cuav, h);
            h.ptr += ui_desc_size_;
        }
        ui_ready_ = true;
        return true;
    }

    // Link's position, BetterVR-style (walk the actor list, pick the actor by name). TotK 1.4.3 chain
    // from MacNativeGames games/totk/runtime/world_survey.c player_actor() (MIT): module =
    // [main+0x3add238], scene = [module+0x1e8], [scene+0x50] count 14..256, components =
    // [scene+0x58], resident = [components+13*8], [resident+0x20] count 1..64, links =
    // [resident+0x28] (stride 0x70), actor = [[link+8]+0x40], name = [actor+0x218] == "Player\0",
    // position actor+0x2b4 (valid_xyz). Returns the guest address of the position, or 0; *step says
    // where the walk stopped (for the log).
    static uint64_t FindPlayerPos(const GuestMemory& mem, const char** step) {
        auto ptr = [&](uint64_t va) { return mem.Read<uint64_t>(va).value_or(0); };
        const uint64_t module = ptr(mem.MainBase() + 0x3ADD238);
        const uint64_t scene = module ? ptr(module + 0x1E8) : 0;
        if (!scene) {
            *step = "no scene";
            return 0;
        }
        const uint32_t ncomp = mem.Read<uint32_t>(scene + 0x50).value_or(0);
        const uint64_t components = ptr(scene + 0x58);
        if (ncomp < 14 || ncomp > 256 || !components) {
            *step = "scene has no component list yet";
            return 0;
        }
        const uint64_t resident = ptr(components + 13 * 8);
        const uint32_t n = resident ? mem.Read<uint32_t>(resident + 0x20).value_or(0) : 0;
        const uint64_t links = resident ? ptr(resident + 0x28) : 0;
        if (n < 1 || n > 64 || !links) {
            *step = "no resident actor list";
            return 0;
        }
        for (uint32_t i = 0; i < n; ++i) {
            const uint64_t data = ptr(links + i * 0x70ull + 8);
            const uint64_t actor = data ? ptr(data + 0x40) : 0;
            const uint64_t name = actor ? ptr(actor + kActorNamePtr) : 0;
            char text[7]{};
            if (!name || !mem.Read(name, text, sizeof(text)) || std::memcmp(text, "Player", 7) != 0) {
                continue;
            }
            float p[3]{};
            if (mem.Read(actor + kActorPosition, p, sizeof(p)) && std::isfinite(p[0]) && std::isfinite(p[1]) &&
                std::isfinite(p[2]) && std::fabs(p[0]) <= 5500 && p[1] >= -1500 && p[1] <= 3500 &&
                std::fabs(p[2]) <= 5000) {
                *step = "found";
                return actor + kActorPosition;
            }
        }
        *step = "no actor named Player in the resident list";
        return 0;
    }

    struct YawCand { uint64_t va; uint8_t form; };
    static bool YawFormMatch(float v, float yaw, int form) {
        const bool deg = form & 1;
        const float sign = (form & 2) ? -1.0f : 1.0f;
        const float k = static_cast<float>(form >> 2) * 1.5707964f;
        float want = sign * yaw + k;
        float have = deg ? v * 0.017453292f : v;
        float d = std::fmod(have - want, 6.2831855f);
        if (d > 3.1415927f) d -= 6.2831855f;
        if (d < -3.1415927f) d += 6.2831855f;
        return std::fabs(d) < 0.004f;
    }
    static std::string Tag4(const GuestMemory& mem, uint64_t va) {
        char c[5]{};
        if (!va || (va >> 32) == 0 || (va >> 32) > 0xff || !mem.Read(va, c, 4)) return "";
        for (int i = 0; i < 4; ++i) if (c[i] < 0x20 || c[i] > 0x7e) return "";
        return c;
    }

    void UpdatePlayerPos(const GuestMemory& mem) {
        const auto now = std::chrono::steady_clock::now();
        if (player_pos_va_ && now - player_lookup_time_ < std::chrono::seconds(1)) {
            return; // re-checked once a second (the actor changes when an area loads)
        }
        player_lookup_time_ = now;
        const char* step = "";
        const uint64_t va = FindPlayerPos(mem, &step);
        player_pos_va_ = va;
        player_lookup_step_ = step;
    }

    // Eye separation the game cameras use: the headset's, while head tracking in the world (the module
    // moves eye n's view -/+ ipd/2 along view-space x). 0 = both eyes at the head center.
    float StereoIpd() const {
        // Not tied to world_view_: that is detected about 3 game frames after a menu closes, and with
        // the separation at 0 until then both eyes drew the same picture for those frames (measured
        // 2026-11-18). While a menu is up the world layers do not draw, so the value is not used.
        if (!game_known_) {
            return 0.0f;
        }
        return ipd_;
    }

    void WriteModuleControl(const GuestMemory& mem) {
        if (!module_ctl_va_) {
            if (module_ctl_searched_) {
                return;
            }
            module_ctl_searched_ = true;
            // The module's writable data starts on the page after its code and read-only data; with
            // more code it moves up a page, so the next pages are searched too.
            std::vector<uint8_t> buf(0x1000);
            bool readable = false;
            for (uint64_t extra = 0; extra < 0x40000 && !module_ctl_va_; extra += 0x1000) { // the module has grown past 0x6000
                const uint64_t page = mem.MainBase() + kModuleMainOffset + kModuleRwOffset + extra;
                if (!mem.Read(page, buf.data(), buf.size())) {
                    continue;
                }
                readable = true;
                for (size_t off = 0; off + sizeof(ModuleControl) <= buf.size(); off += 8) {
                    if (std::memcmp(buf.data() + off, kModuleCtlMagic, sizeof(kModuleCtlMagic)) == 0) {
                        module_ctl_va_ = page + off;
                        break;
                    }
                }
            }
            if (!readable) {
                log::Warn(kTag, "Module control block: module RW page not readable");
                return;
            }
            if (!module_ctl_va_) {
                log::Warn(kTag, "Module control block not found (old subsdk9?)");
                return;
            }
        }
        ModuleControl ctl{};
        std::memcpy(ctl.magic, kModuleCtlMagic, sizeof(ctl.magic));
        ctl.main_cam = main_cam_;
        const float ipd = StereoIpd();
        // eye_shift[i] moves world view i (module ViewEye: view 0 = Main_3D_0, view 1 = Main_3D_1). The
        // split labels each captured image by the view that drew it (tagged markers), so view 0 is the
        // left eye's image and view 1 the right's, whatever order the game draws the two layers in.
        ctl.eye_shift[0] = -0.5f * ipd; // view 0 = left eye: camera moves left
        ctl.eye_shift[1] = 0.5f * ipd;  // view 1 = right eye: camera moves right
        ctl.seq = ++module_ctl_seq_;
        // Everything after the magic (it stays); one page, so one write.
        mem.Write(module_ctl_va_ + offsetof(ModuleControl, main_cam), &ctl.main_cam,
                  offsetof(ModuleControl, pool_kib) - offsetof(ModuleControl, main_cam));
        { // the module counts the camera calls that owned the yaw in dbg[53]: only then is the stick withheld
            const uint32_t n = mem.Read<uint32_t>(module_ctl_va_ + offsetof(ModuleControl, dbg) + 53 * 4).value_or(0);
            const auto now_own = std::chrono::steady_clock::now();
            if (n != yaw_own_count_) { yaw_own_count_ = n; yaw_own_seen_ = now_own; }
            yaw_owned_.store(n != 0 && now_own - yaw_own_seen_ < std::chrono::milliseconds(300));
        }
        { // BetterVR game-side stereo data (module/stereo_port.inc) and the module's counters
            ModuleControl pc{};
            {
                std::lock_guard<std::mutex> lock(port_mutex_);
                pc.port_on = port_ready_ ? 1u : 0u;
                std::memcpy(pc.eye_rel_inv, port_ctl_.eye_rel_inv, sizeof(pc.eye_rel_inv));
                std::memcpy(pc.eye_proj, port_ctl_.eye_proj, sizeof(pc.eye_proj));
                std::memcpy(pc.eye_fovy, port_ctl_.eye_fovy, sizeof(pc.eye_fovy));
                std::memcpy(pc.eye_aspect, port_ctl_.eye_aspect, sizeof(pc.eye_aspect));
                std::memcpy(pc.comb, port_ctl_.comb, sizeof(pc.comb));
            }
            pc.port_seq = module_ctl_seq_;
            mem.Write(module_ctl_va_ + offsetof(ModuleControl, port_on), &pc.port_on,
                      offsetof(ModuleControl, port_stat) - offsetof(ModuleControl, port_on));
            { // HUD panel for the module's marker placement (BetterVR hook_PlaceScreenMarker)
                std::lock_guard<std::mutex> lock(port_mutex_);
                pc.hud_valid = hud_valid_ ? 1u : 0u;
                std::memcpy(pc.hud_pos, hud_pos_, sizeof(pc.hud_pos));
                std::memcpy(pc.hud_axis, hud_axis_, sizeof(pc.hud_axis));
            }
            pc.hud_size[0] = kHudSize * 16.0f / 9.0f; // the quad's size (BetterVR Layer2D: width * hudSize, hudSize)
            pc.hud_size[1] = kHudSize;
            pc.hud_seq = module_ctl_seq_;
            pc.mono_view = game_known_ && !world_view_ ? 1u : 0u; // menus (BetterVR mono during menus and pictures)
            mem.Write(module_ctl_va_ + offsetof(ModuleControl, hud_valid), &pc.hud_valid,
                      sizeof(ModuleControl) - offsetof(ModuleControl, hud_valid));
        }
        ctl.turn_rate = turn_rate_.load();
        ctl.turn_seq = module_ctl_seq_;
        mem.Write(module_ctl_va_ + offsetof(ModuleControl, turn_rate), &ctl.turn_rate, 8);
        { // the game's own attack request, as the module saw it (held.inc)
            uint32_t gr[14]{};
            if (mem.Read(module_ctl_va_ + offsetof(ModuleControl, game_req), gr, sizeof(gr)) && gr[13] != game_req_seq_seen_) {
                game_req_seq_seen_ = gr[13];
            }
        }
        { // what Link holds (module held.inc)
            uint32_t held[3]{};
            if (mem.Read(module_ctl_va_ + offsetof(ModuleControl, held), held, sizeof(held)) && (held[0] != held_[0] || held[1] != held_[1])) {
                held_[0] = held[0];
                held_[1] = held[1];
            }
        }
        { // controller grip poses for the body/arm pose (module body.inc), in the head pose's frame
            // (written every headset frame by WriteHands)
        }
    }

    void SampleCameraTarget(const std::shared_ptr<GuestMemory>& mem) {
        UpdatePlayerPos(*mem);
        const auto cam = mem->Read<uint64_t>(mem->MainBase() + kStatusMainOffset + offsetof(GameStatus, cam_obj));
        if (cam && *cam) {
            ++cam_counts_[*cam];
        }
        const auto now = std::chrono::steady_clock::now();
        if (now - cam_count_time_ >= std::chrono::seconds(1)) {
            cam_count_time_ = now;
            uint32_t best = 0;
            for (const auto& [obj, n] : cam_counts_) {
                if (n > best) {
                    best = n;
                    main_cam_ = obj;
                }
            }
            cam_counts_.clear();
        }
        WriteModuleControl(*mem);
    }

    std::map<uint64_t, uint32_t> cam_counts_;
    uint64_t main_cam_ = 0;
    uint64_t module_ctl_va_ = 0;
    bool stance_crouching_ = false, stance_riding_ = false; // StanceOffset
    float climb_off_[3] = {0.0f, 0.0f, 0.0f};             // ClimbWallOffset: smoothed push, world space
    std::chrono::steady_clock::time_point climb_time_{};
    std::chrono::steady_clock::time_point stance_change_{};
    bool module_ctl_searched_ = false;
    uint32_t module_ctl_seq_ = 0;
    int worldless_samples_ = 0;              // consecutive layer samples with neither world nor menu layer
    uint32_t hand_write_seq_ = 0;            // hand poses written to the module (every headset frame)
    WeaponMotionAnalyser swing_;             // right hand (weapon_motion.h)
    std::atomic<uint32_t> swing_state_{0};   // bit 0 attack under way, bits 8-15 power
    std::atomic<float> yaw_err_{0.0f};        // module: view yaw - game camera yaw
    std::atomic<bool> yaw_err_fresh_{false};
    uint32_t yaw_err_seq_seen_ = 0, yaw_err_same_ = 0;
    uint32_t game_req_seq_seen_ = 0;
    uint64_t player_pos_va_ = 0;  // guest address of Link's position (Player actor +0x2b4), 0 = not found
    std::chrono::steady_clock::time_point player_lookup_time_{};
    const char* player_lookup_step_ = "";
    std::chrono::steady_clock::time_point cam_count_time_{};

    // ---- HUD pixel counter the UI panel shader writes (the shader binds it) ----
    void CreateHudCoverageBuffers() {
        auto buffer = [&](D3D12_HEAP_TYPE type, D3D12_RESOURCE_FLAGS flags, D3D12_RESOURCE_STATES state,
                          ComPtr<ID3D12Resource>& out) {
            D3D12_HEAP_PROPERTIES hp{};
            hp.Type = type;
            D3D12_RESOURCE_DESC d{};
            d.Dimension = D3D12_RESOURCE_DIMENSION_BUFFER;
            d.Width = 256;
            d.Height = 1;
            d.DepthOrArraySize = 1;
            d.MipLevels = 1;
            d.SampleDesc.Count = 1;
            d.Layout = D3D12_TEXTURE_LAYOUT_ROW_MAJOR;
            d.Flags = flags;
            if (FAILED(d3d_device_->CreateCommittedResource(&hp, D3D12_HEAP_FLAG_NONE, &d, state, nullptr,
                                                            IID_PPV_ARGS(&out)))) {
                out.Reset();
            }
        };
        buffer(D3D12_HEAP_TYPE_DEFAULT, D3D12_RESOURCE_FLAG_ALLOW_UNORDERED_ACCESS,
               D3D12_RESOURCE_STATE_UNORDERED_ACCESS, hud_counter_);
        buffer(D3D12_HEAP_TYPE_UPLOAD, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_GENERIC_READ, hud_zero_);
        buffer(D3D12_HEAP_TYPE_READBACK, D3D12_RESOURCE_FLAG_NONE, D3D12_RESOURCE_STATE_COPY_DEST, hud_readback_);
        void* p = nullptr;
        if (hud_zero_ && SUCCEEDED(hud_zero_->Map(0, nullptr, &p))) {
            std::memset(p, 0, 256);
            hud_zero_->Unmap(0, nullptr);
        } else {
            hud_zero_.Reset();
        }
        if (hud_readback_ && SUCCEEDED(hud_readback_->Map(0, nullptr, &p))) {
            hud_rb_ptr_ = static_cast<const uint32_t*>(p); // stays mapped (allowed for readback heaps)
        }
        if (!hud_counter_ || !hud_zero_ || !hud_rb_ptr_) {
            log::Warn(kTag, "HUD pixel counter buffers unavailable");
        }
    }

    // Head pitch in degrees (+ up, - down), from the latest head pose.
    // The panel follows the gaze (BetterVR uiFollowsGaze default): its orientation slerps toward
    // the head's by kHudFollow per headset frame; it sits kHudDistance ahead along that direction.
    void UpdateUiPanelPose() {
        if (!have_head_pose_) {
            return;
        }
        // BetterVR locks the panel's gaze direction while the pause menu is open.
        panel_locked_ = !world_view_ && game_known_;
        if (panel_locked_ && ui_pose_valid_) {
            return;
        }
        if (!ui_pose_valid_) {
            ui_orient_ = head_pose_.orientation;
            ui_pose_valid_ = true;
        } else {
            ui_orient_ = QuatSlerp(ui_orient_, head_pose_.orientation, kHudFollow);
        }
        const XrVector3f fwd = QuatRotate(ui_orient_, {0.0f, 0.0f, -kHudDistance});
        ui_pose_.orientation = ui_orient_;
        ui_pose_.position = {head_pose_.position.x + fwd.x, head_pose_.position.y + fwd.y,
                             head_pose_.position.z + fwd.z};
        // BetterVR hook_PlaceScreenMarker (GetHudQuad + HeadPose): the panel relative to the head = the middle pose
        // the game draws from, so the module can work in the game camera's view space.
        const XrQuaternionf inv = QuatConj(head_pose_.orientation);
        const XrQuaternionf rel = QuatMul(inv, ui_orient_);
        const XrVector3f c = QuatRotate(inv, fwd);
        const XrVector3f ax[3] = {QuatRotate(rel, {1.0f, 0.0f, 0.0f}), QuatRotate(rel, {0.0f, 1.0f, 0.0f}),
                                  QuatRotate(rel, {0.0f, 0.0f, 1.0f})};
        std::lock_guard<std::mutex> lock(port_mutex_);
        hud_valid_ = world_view_ && !panel_locked_;
        hud_pos_[0] = c.x;
        hud_pos_[1] = c.y;
        hud_pos_[2] = c.z;
        for (int i = 0; i < 3; ++i) {
            hud_axis_[i][0] = ax[i].x;
            hud_axis_[i][1] = ax[i].y;
            hud_axis_[i][2] = ax[i].z;
        }
    }
    bool hud_valid_ = false; // UpdateUiPanelPose -> module (port_mutex_)
    float hud_pos_[3] = {};
    float hud_axis_[3][3] = {};

    void WaitD3D12Idle() {
        if (d3d_queue_ && read_fence_) {
            const uint64_t v = ++read_counter_;
            d3d_queue_->Signal(read_fence_.Get(), v);
            if (read_fence_->GetCompletedValue() < v) {
                read_fence_->SetEventOnCompletion(v, read_event_);
                WaitForSingleObject(read_event_, 5000);
            }
        }
    }

    void DestroySession() {
        WaitD3D12Idle();
        if (swapchain_) {
            xrDestroySwapchain(swapchain_);
            swapchain_ = XR_NULL_HANDLE;
        }
        xr_images_.clear();
        if (ui_swapchain_) {
            xrDestroySwapchain(ui_swapchain_);
            ui_swapchain_ = XR_NULL_HANDLE;
        }
        ui_images_.clear();
        if (swapchain_r_) {
            xrDestroySwapchain(swapchain_r_);
            swapchain_r_ = XR_NULL_HANDLE;
        }
        xr_images_r_.clear();
        if (view_space_) {
            xrDestroySpace(view_space_);
            if (stage_space_) { xrDestroySpace(stage_space_); stage_space_ = XR_NULL_HANDLE; }
            view_space_ = XR_NULL_HANDLE;
        }
        if (space_) {
            xrDestroySpace(space_);
            space_ = XR_NULL_HANDLE;
        }
        if (session_) {
            xrDestroySession(session_);
            session_ = XR_NULL_HANDLE;
        }
        session_running_ = false;
        focused_ = false;
    }

    void DestroyXr() {
        DestroySession();
        if (instance_) {
            xrDestroyInstance(instance_);
            instance_ = XR_NULL_HANDLE;
        }
        controls_.Reset();
    }

    void DestroySharedD3D12() {
        WaitD3D12Idle();
        for (Slot& s : slots_) {
            if (s.handle) {
                CloseHandle(s.handle);
            }
            if (s.ui_handle) {
                CloseHandle(s.ui_handle);
            }
            if (s.handle_r) {
                CloseHandle(s.handle_r);
            }
            s.texture.Reset();
            s.ui_texture.Reset();
            s.texture_r.Reset();
        }
        ui_out_.Reset();
        frozen_.Reset();
        if (hud_readback_ && hud_rb_ptr_) {
            hud_readback_->Unmap(0, nullptr);
        }
        hud_rb_ptr_ = nullptr;
        hud_counter_.Reset();
        hud_zero_.Reset();
        hud_readback_.Reset();
        ui_heap_.Reset();
        ui_pso_.Reset();
        ui_rs_.Reset();
        if (write_fence_handle_) {
            CloseHandle(write_fence_handle_);
        }
        if (read_event_) {
            CloseHandle(read_event_);
        }
    }

    TheaterDeviceInfo info_;
    VkFns fns_;
    std::thread thread_;
    std::atomic<bool> stop_{false};

    // Vulkan side
    std::mutex vk_mutex_;
    std::unordered_map<VkQueue, uint32_t> queue_family_;
    std::unordered_map<VkSwapchainKHR, SwapchainState> swapchains_;
    std::vector<VkFence> retired_fences_;
    std::vector<VkSemaphore> retired_semaphores_;
    VkCommandPool pool_ = VK_NULL_HANDLE;
    // Desktop pass (see DesktopPrepare): one pipeline for the window's format, one descriptor set per scene slot
    // (world view + HUD copy view), and the views each set was last written with.
    VkFormat desk_format_ = VK_FORMAT_UNDEFINED;
    VkSampler desk_sampler_ = VK_NULL_HANDLE;
    VkDescriptorSetLayout desk_dsl_ = VK_NULL_HANDLE;
    VkPipelineLayout desk_pl_ = VK_NULL_HANDLE;
    VkRenderPass desk_rp_ = VK_NULL_HANDLE;
    VkPipeline desk_pipe_ = VK_NULL_HANDLE;
    VkDescriptorPool desk_dpool_ = VK_NULL_HANDLE;
    VkDescriptorSet desk_sets_[SceneSplit::kSceneSlots]{};
    VkImageView desk_set_world_[SceneSplit::kSceneSlots]{};
    VkImageView desk_set_hud_[SceneSplit::kSceneSlots]{};
    uint32_t desk_scene_gen_ = 0;
    bool desk_pipe_failed_ = false;
    bool desk_warned_ = false;
    uint32_t pool_family_ = 0;
    VkSemaphore vk_write_fence_ = VK_NULL_HANDLE; // imported D3D12 write fence (timeline)
    uint64_t write_value_ = 0;
    bool imported_ = false;
    bool import_failed_ = false;
    bool submit_error_logged_ = false;
    // Split bookkeeping (vk_mutex_)
    static constexpr int kMaxHeld = 30;
    bool last_published_split_ = false;
    int held_run_ = 0;
    bool held_gave_up_logged_ = false;
    bool hold_gave_up_ = false;

    // Shared between the two sides
    std::array<Slot, kSlots> slots_{};
    std::atomic<bool> shared_ready_{false};
    DXGI_FORMAT shared_dxgi_format_ = DXGI_FORMAT_UNKNOWN;
    VkFormat shared_vk_format_ = VK_FORMAT_UNDEFINED;
    ComPtr<ID3D12Fence> write_fence_; // Vulkan signals after each copy
    HANDLE write_fence_handle_ = nullptr;
    ComPtr<ID3D12Fence> read_fence_; // D3D12 signals after each read; checked on the CPU
    std::mutex slot_mutex_;
    int latest_ = -1;
    uint64_t latest_write_value_ = 0;
    int reading_ = -1;
    uint64_t read_counter_ = 0;

    // XR side
    XrInstance instance_ = XR_NULL_HANDLE;
    XrSystemId system_ = XR_NULL_SYSTEM_ID;
    XrSession session_ = XR_NULL_HANDLE;
    XrSpace space_ = XR_NULL_HANDLE;
    XrSwapchain swapchain_ = XR_NULL_HANDLE;
    bool session_running_ = false;
    bool focused_ = false;
    bool instance_error_logged_ = false;
    std::atomic<float> turn_rate_{0.0f};     // first-person turn for the module, degrees per second (+ = right)
    std::atomic<uint32_t> held_[2] = {};      // module: equip type | weapon type << 8 | occupied << 16 per hand
    std::mutex hands_mutex_;
    // BetterVR game-side stereo (PortUpdate)
    std::mutex port_mutex_;
    bool port_ready_ = false;
    ModuleControl port_ctl_{};
    XrFovf port_raw_fov_[2]{};
    XrFovf port_render_fov_[2]{};
    std::atomic<float> render_aspect_{0.0f}; // the game image's width / height, from the frames shown
    float headset_aspect_ = 0.0f;            // recommended eye image width / height

    // Per-eye render FOVs (BetterVR GetRenderFov: widened to the render image's aspect when it is more than 5 %
    // wider than the headset's, capture.cpp), their union for the game's projection (stereo_view.cpp
    // TryGetCombinedFOV + CalculateFOVAndOffset), and each eye's view relative to the middle pose. False until the
    // game image's aspect is known.
    bool PortUpdate(const XrPosef eye_rel[2]) {
        const float render_aspect = render_aspect_.load(std::memory_order_relaxed);
        if (headset_aspect_ <= 0.0f && instance_ && system_) {
            uint32_t n = 0;
            XrViewConfigurationView cv[2]{{XR_TYPE_VIEW_CONFIGURATION_VIEW}, {XR_TYPE_VIEW_CONFIGURATION_VIEW}};
            if (XR_SUCCEEDED(xrEnumerateViewConfigurationViews(instance_, system_, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                                                2, &n, cv)) && n >= 1 && cv[0].recommendedImageRectHeight > 0) {
                headset_aspect_ = static_cast<float>(cv[0].recommendedImageRectWidth) / cv[0].recommendedImageRectHeight;
            }
        }
        if (render_aspect <= 0.0f || headset_aspect_ <= 0.0f) {
            return false;
        }
        // 2026-11-22: the game renders the eyes' own FOV (BetterVR's normal mode), not the FOV widened to the game
        // image's 16:9 shape (BetterVR's widened render is its Recording Mode; its normal mode has the 3D targets sized
        // to the eye). Widened, the game drew +-64.3 degrees and each eye was shown an 892x1080 cut of a 1920x1080
        // image (headset eye image 2112x2304): over half the rendered pixels and the draws outside the eyes' FOV were
        // for nothing. Now the whole image is the eye's FOV; its pixels are not square (the eye's 0.917 shape in a 16:9
        // image) until the emulator sizes the 3D targets per axis.
        ModuleControl c{};
        XrFovf fov[2];
        for (int e = 0; e < 2; ++e) {
            fov[e] = port_raw_fov_[e];
            // Horizontally symmetric render FOV (the wider side mirrored; the headset gets the eye's own FOV and
            // PresentationRect cuts the image to it, as for the widened render). TotK's shadow-side pass (vs 0115c7db /
            // fs fc5e20d5, 400x224 at pass 63 of the frame dump) mishandles a projection with a negative horizontal
            // offset: measured 2026-11-21 at separation 0, block face 90 (left FOV), 60 (right FOV), 88 / 88 (either
            // made symmetric). The game's own projection is horizontally symmetric, so its shaders assume that.
            {
                const float half = (std::max)(std::abs(fov[e].angleLeft), std::abs(fov[e].angleRight));
                fov[e].angleLeft = -half;
                fov[e].angleRight = half;
            }
            // Vertically symmetric too (the wider of up / down mirrored), for the same reason: TotK's projection has no
            // vertical offset either, and its shaders that rebuild a position from the depth assume none. The glyph decal
            // (pipeline 6f8d224028c29e83, fragment shader: view position = (w68 * (1 - 2u), w69 * (2v - 1)) * -z from
            // its slot 4 block, no centre term) put every rebuilt point 0.0406 * distance off along the view's up with
            // the eyes' +48 / -50 degrees (24.75 m at the glyph 610 m away, 2026-11-25). That error turns with the head
            // while the decal's box stays put: the glyph and the clouds slid over the mountain when the head turned.
            // PresentationRect cuts the image back to the eye's own FOV.
            {
                const float half = (std::max)(std::abs(fov[e].angleUp), std::abs(fov[e].angleDown));
                fov[e].angleUp = half;
                fov[e].angleDown = -half;
            }
            const float l = std::tan(fov[e].angleLeft), r = std::tan(fov[e].angleRight);
            const float u = std::tan(fov[e].angleUp), d = std::tan(fov[e].angleDown);
            if (!(r - l > 0.0f) || !(u - d > 0.0f)) {
                return false;
            }
            // BetterVR CalculateProjectionMatrix rows 0 and 1 (near cancels)
            c.eye_proj[e][0] = 2.0f / (r - l);
            c.eye_proj[e][1] = (r + l) / (r - l);
            c.eye_proj[e][2] = 2.0f / (u - d);
            c.eye_proj[e][3] = (u + d) / (u - d);
            c.eye_fovy[e] = 2.0f * std::atan((u - d) * 0.5f); // CalculateFOVAndOffset
            c.eye_aspect[e] = (r - l) / (u - d);
            float inv[3][4];
            InversePose3x4(eye_rel[e], inv);
            std::memcpy(c.eye_rel_inv[e], inv, sizeof(inv));
        }
        const float l = std::tan((std::min)(fov[0].angleLeft, fov[1].angleLeft));
        const float r = std::tan((std::max)(fov[0].angleRight, fov[1].angleRight));
        const float u = std::tan((std::max)(fov[0].angleUp, fov[1].angleUp));
        const float d = std::tan((std::min)(fov[0].angleDown, fov[1].angleDown));
        const float w = r - l, h = u - d;
        const float fovy = 2.0f * std::atan(h * 0.5f);
        c.comb[0] = fovy;
        c.comb[1] = std::sin(fovy * 0.5f);
        c.comb[2] = std::cos(fovy * 0.5f);
        c.comb[3] = std::tan(fovy * 0.5f);
        c.comb[4] = w / h;
        c.comb[5] = (l + r) / (2.0f * w);
        c.comb[6] = (u + d) / (2.0f * h);
        std::lock_guard<std::mutex> lock(port_mutex_);
        port_ctl_ = c;
        port_render_fov_[0] = fov[0];
        port_render_fov_[1] = fov[1];
        port_ready_ = true;
        return true;
    }
    float hands_[2][7] = {};                 // controller grip poses for the module (head pose frame)
    uint32_t hands_valid_[2] = {};
    std::atomic<bool> yaw_owned_{false};      // the module is applying the base yaw (its dbg[53] is counting)
    uint32_t yaw_own_count_ = 0;
    std::chrono::steady_clock::time_point yaw_own_seen_{};
    void ApplyTurning(MailboxInput& input) {
        const auto now = std::chrono::steady_clock::now();
        // First-person turning (BetterVR UpdateFirstPersonTurning, smooth turn 120 deg/s): in first-person
        // gameplay the right stick's X is withheld from the game and turns the view through the module.
        {
            float rate = 0.0f;
            if (kTurnOwned && yaw_owned_.load() && kFirstPerson && world_view_ && in_game_ && player_pos_va_ &&
                !controls_.QuickMenuHeld()) { // a held quick menu takes the right stick
                const float x = static_cast<float>(input.stick_r[0]) / 32767.0f;
                if (std::fabs(x) > 0.15f) rate = x * 120.0f;
                input.stick_r[0] = 0;
                // The game's own camera is steered to the view's yaw with the game's right stick (module yaw_err =
                // view - game camera; a right turn lowers the yaw, stick right is +): what the game aims by its
                // camera (Ultrahand) follows the view.
                const float err = yaw_err_.load();
                // Measured 2026-11-20 01:40 with a gentle correction (full stick at 45 deg): the game camera fell 38 deg
                // behind a 120 deg/s turn. So: the user's own turn is passed to the game's stick at once (feed-forward),
                // and the error correction reaches full stick at 12 deg.
                if (yaw_err_fresh_.load()) {
                    float stick = std::fabs(x) > 0.15f ? (x > 0.0f ? 1.0f : -1.0f) : 0.0f;
                    if (std::fabs(err) > 1.5f) {
                        const float mag = 0.3f + 0.7f * std::min(1.0f, std::fabs(err) / 12.0f);
                        stick += (err < 0.0f ? 1.0f : -1.0f) * mag;
                    }
                    stick = std::clamp(stick, -1.0f, 1.0f);
                    if (stick != 0.0f) {
                        input.stick_r[0] = static_cast<int32_t>(stick * 32767.0f);
                        input.active = true;
                    }
                }
            }
            turn_rate_.store(rate);
        }
    }
    XrControls controls_;
    std::unique_ptr<GuestMailbox> mailbox_;
    std::atomic<uint64_t> game_frames_{0};
    bool world_view_ = true;      // from the layer set (see UpdateInGame)
    // Menu mode: the last world 3D frame, frozen, with its pose; the panel locks its direction.
    ComPtr<ID3D12Resource> frozen_;
    bool frozen_valid_ = false;
    PoseRecord frozen_rec_{};
    XrRect2Di frozen_rect_{};
    bool panel_locked_ = false;
    std::chrono::steady_clock::time_point layer_mask_time_{};
    XrSpace view_space_ = XR_NULL_HANDLE;
    // Hands are predicted this far past the head's display time: the measured age of the game's picture.
    double HandLeadMs() const { return kHandLead ? std::clamp(age_ms_.load(), 0.0, 120.0) : 0.0; }
    std::atomic<double> age_ms_{0.0};
    double age_min_ = 1e9, age_max_ = 0.0;
    int age_n_ = 0;
    uint32_t age_seq_ = 0;
    XrSpace stage_space_ = XR_NULL_HANDLE; // floor-origin space, for the eye height only
    // 3D/UI split
    std::unique_ptr<SceneSplit> split_;
    std::atomic<bool> split_wanted_{false};
    XrSwapchain ui_swapchain_ = XR_NULL_HANDLE;
    std::vector<ID3D12Resource*> ui_images_;
    XrSwapchain swapchain_r_ = XR_NULL_HANDLE; // right-eye 3D (stereo); swapchain_ is the left eye
    std::vector<ID3D12Resource*> xr_images_r_;
    float ipd_ = 0.0f; // headset eye separation (metres), from the OpenXR views
    ComPtr<ID3D12Resource> ui_out_;
    ComPtr<ID3D12DescriptorHeap> ui_heap_;
    ComPtr<ID3D12PipelineState> ui_pso_;
    ComPtr<ID3D12RootSignature> ui_rs_;
    UINT ui_desc_size_ = 0;
    bool ui_ready_ = false;
    static constexpr uint32_t kDiagSlots = 64;     // swapchain image indices tracked
    ComPtr<ID3D12Resource> hud_counter_, hud_zero_, hud_readback_;
    const uint32_t* hud_rb_ptr_ = nullptr;
    XrPosef head_pose_{};
    bool have_head_pose_ = false;
    XrQuaternionf ui_orient_{0, 0, 0, 1};
    XrPosef ui_pose_{{0, 0, 0, 1}, {0, 0, -kHudDistance}};
    bool ui_pose_valid_ = false;
    float headset_fovy_ = 0.0f;
    bool head_active_ = false;
    uint32_t pose_seq_ = 0;
    std::array<PoseRecord, kPoseRing> pose_ring_{};
    std::chrono::steady_clock::time_point player_check_time_{};
    bool player_present_ = false;
    std::chrono::steady_clock::time_point player_scan_time_{};
    std::chrono::seconds player_scan_interval_{2};
    const char* screen_diag_label_ = nullptr;
    std::chrono::steady_clock::time_point screen_diag_at_{};
    bool screen_diag_state_ = true;
    bool screen_diag_boot_done_ = false;
    bool game_known_ = false; // the status block is readable (TotK with the patch is running)
    uint32_t cam_count_ = 0;
    uint64_t cam_change_frame_ = 0;
    bool in_game_ = true;
    uint32_t stereo_timeouts_ = 0;
    ComPtr<ID3D12Device> d3d_device_;
    ComPtr<ID3D12CommandQueue> d3d_queue_;
    ComPtr<ID3D12GraphicsCommandList> cmd_list_;
    bool cmd_list_open_ = false;
    std::vector<ID3D12Resource*> xr_images_;
    std::vector<ComPtr<ID3D12CommandAllocator>> allocators_;
    std::vector<uint64_t> allocator_values_;
    HANDLE read_event_ = nullptr;
};

} // namespace

bool IsXrThread() {
    return t_xr_thread;
}

std::unique_ptr<Theater> Theater::Create(const TheaterDeviceInfo& info) {
    auto t = std::make_unique<TheaterImpl>(info);
    if (!t->Init()) {
        return nullptr;
    }
    return t;
}

} // namespace totkvr
