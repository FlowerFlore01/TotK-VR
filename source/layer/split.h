// TotK VR: 3D/UI split (BetterVR's magic-clear capture, TotK version).
//
// The subsdk9 module issues nvnCommandBufferClearColor with kMarkerColors[eye] right before TotK draws its
// "UI 2D" layer (main+0x973e8), i.e. after the 3D world is finished and tonemapped. Lichii turns it
// into vkCmdClearAttachments inside the open render pass, or a load-op clear in the next
// vkCmdBeginRenderPass. At that point we copy the 3D image (blit to sRGB), clear it to black, and
// resume, so TotK draws its UI onto black. At present the UI-on-black image is copied too.
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>

#include <array>
#include <atomic>
#include <cstdint>
#include <string>
#include <mutex>
#include <unordered_map>
#include <vector>
#include <memory>

namespace totkvr {

// Marker colours = tags (module/main.c kMarkerColors, keep in sync):
//   0: world view 0's layer starts, 1: world view 1's layer starts, 2: "UI 2D" starts.
// The capture at "view X starts" holds the view drawn before X; the one at "UI 2D" holds the last view
// drawn (BetterVR-style: each image is labelled by the view that drew it, whatever the draw order).
constexpr int kMarkerTagUi = 2;
// Own-target mode (2026-11-17): the right-eye layer (view 1) renders into its own image, so the "view 1
// starts" marker lands on that image and not on the shared one. Then nothing is captured mid-frame:
// at "UI 2D" the shared image is the left eye's picture and the right layer's image is the right eye's.
// Not marker colours: labels of those two captures (record order: right, then left, which ends the frame).
constexpr int kCaptureRight = 3;
constexpr int kCaptureLeftFinal = 4;
// End markers (2026-11-17 night): 3 = world view 0's layer finished, 4 = world view 1's layer finished.
// The marker lands on the image that layer's last step left bound = that eye's finished picture; it is
// copied right there (no blacken). With end markers the start markers (0, 1) capture nothing.
constexpr int kMarkerTagEnd0 = 3;
constexpr int kMarkerCount = 5;
constexpr int kCaptureEye0 = 5;  // record labels: an end-marker capture of eye 0 / eye 1,
constexpr int kCaptureEye1 = 6;
constexpr int kCaptureUiEnd = 7; // and the "UI 2D" capture that ends such a frame
constexpr int kRecForeign = 8;   // record label: a world marker landed off the shared image (no capture)
constexpr float kMarkerColors[kMarkerCount][4] = {
    {0.0f, 0.123456789f, 0.987654321f, 0.5f},
    {0.0f, 0.123456789f, 0.987654321f, 0.625f},
    {0.0f, 0.123456789f, 0.987654321f, 0.75f},
    {0.0f, 0.123456789f, 0.987654321f, 0.8125f},
    {0.0f, 0.123456789f, 0.987654321f, 0.875f},
};

struct SplitFrame {
    VkImage source = VK_NULL_HANDLE; // the game's 3D/UI image (holds the UI on black at present)
    VkExtent2D extent{};
    uint64_t serial = 0;
    // A finished frame (completed by its "UI 2D" marker): count = views captured (2 = stereo,
    // 1 = one view), eye_image[v] = scene slot of world view v (view 0 = left eye, 1 = right eye);
    // with count 1, eye_image[0] holds the one image.
    uint32_t count = 0;
    uint8_t eye_image[2] = {0, 0};
    uint32_t eye_mask = 0;
    // (head pose sequence & 0x7fff) + 1 the module sent with this frame's markers, 0 = none
    uint32_t pose_code = 0;
    // Recorded (one command buffer): tag, scene slot and source image of each capture, in record order.
    uint32_t rec_count = 0;
    uint8_t rec_image[4] = {0, 0, 0, 0};
    uint8_t rec_tag[4] = {0, 0, 0, 0};
};

class SceneSplit {
public:
    SceneSplit(VkDevice device, PFN_vkGetDeviceProcAddr gdpa,
               const VkPhysicalDeviceMemoryProperties& memory_props);
    ~SceneSplit();
    bool Load();

    // Object tracking (layer.cpp forwards the create/destroy calls here after the next layer ran).
    void OnImage(VkImage image, const VkImageCreateInfo& ci);
    void OnImageDestroyed(VkImage image);
    void OnView(VkImageView view, const VkImageViewCreateInfo& ci);
    void OnViewDestroyed(VkImageView view);
    void OnFramebuffer(VkFramebuffer fb, const VkFramebufferCreateInfo& ci);
    void OnFramebufferDestroyed(VkFramebuffer fb);
    // Render passes: we also create a twin whose CLEAR load ops are LOAD, to resume after a marker.
    VkResult CreateRenderPass(const VkRenderPassCreateInfo* ci, const VkAllocationCallbacks* alloc,
                              VkRenderPass* out, PFN_vkCreateRenderPass next);
    VkResult CreateRenderPass2(const VkRenderPassCreateInfo2* ci, const VkAllocationCallbacks* alloc,
                               VkRenderPass* out, PFN_vkCreateRenderPass2 next);
    void OnRenderPassDestroyed(VkRenderPass rp);

    // Commands (replace the next layer's call; they call it themselves).
    void CmdBeginRenderPass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info, VkSubpassContents contents);
    void CmdEndRenderPass(VkCommandBuffer cmd);
    void CmdClearAttachments(VkCommandBuffer cmd, uint32_t count, const VkClearAttachment* atts,
                             uint32_t rect_count, const VkClearRect* rects);

    // GPU-order pairing: a marker belongs to the command buffer it was recorded in, and becomes a
    // frame only when that command buffer is submitted. Lichii can record frame N+1 before it
    // presents frame N; queue order (submit N, present N, submit N+1) is what the GPU runs.
    void OnBeginCommandBuffer(VkCommandBuffer cmd);
    void OnSubmit(uint32_t count, const VkSubmitInfo* submits);
    void OnSubmit2(uint32_t count, const VkSubmitInfo2* submits);

    // Present side: the newest split frame submitted since the last call, if any.
    bool TakeFrame(SplitFrame& out);
    // Records: blit source (UI on black) -> UI sRGB image. Both intermediates end in GENERAL.
    void RecordUiCapture(VkCommandBuffer cmd, const SplitFrame& f);
    // Scene slot n (SplitFrame::eye_image says which slot holds which eye).
    VkImage SceneImage(int n) const { return scene_[n % kSceneSlots].image; }
    // The same image as raw 8-bit UNORM (its sRGB-encoded bytes as they are), for the desktop pass to sample.
    VkImageView SceneView(int n) const { return scene_[n % kSceneSlots].view; }
    // Counts scene images made (a new handle may have the value of a destroyed one): views cached elsewhere are
    // refreshed when it changes.
    uint32_t SceneGeneration() const { return scene_generation_.load(std::memory_order_acquire); }
    // Captured images, used in turn. A frame makes up to 3 captures (before view 0/1, view, view) and
    // Lichii submits frame N+1 before frame N's present copy runs, so 3 frames' worth are kept: a
    // frame's images are not overwritten before its present reads them (eye dumps 2026-11-15 showed
    // one eye as UI-on-black with 2 slots).
    static constexpr int kSceneSlots = 9;
    VkImage UiImage() const { return ui_.image; }

private:
    struct ImageInfo {
        VkFormat format = VK_FORMAT_UNDEFINED;
        VkExtent2D extent{};
    };
    struct PassState {
        VkRenderPass rp = VK_NULL_HANDLE;
        VkFramebuffer fb = VK_NULL_HANDLE;
        VkRect2D area{};
    };
    struct Owned {
        VkImage image = VK_NULL_HANDLE;
        VkDeviceMemory memory = VK_NULL_HANDLE;
        VkImageView view = VK_NULL_HANDLE; // R8G8B8A8_UNORM view of the sRGB image (desktop pass)
        VkExtent2D extent{};
    };
    // tag 0..4, or -1 when not a marker; *pose_code = the pose code in its red component (0 = none)
    static int MarkerEye(const VkClearColorValue& c, uint32_t* pose_code = nullptr);
    bool EnsureOwned(Owned& o, VkExtent2D extent);
    void DestroyOwned(Owned& o);
    // Color attachment `index` of a framebuffer -> image (+ info). Lock held.
    bool AttachmentImage(VkFramebuffer fb, uint32_t index, VkImage& image, ImageInfo& info);
    // Records the 3D copy + black clear. The image must be outside a render pass.
    // blacken = false: copy only (the right eye's own image). size: the scene image's size (the left
    // eye's), so both eyes' captures match; null = the source's own size.
    void Capture3D(VkCommandBuffer cmd, VkImage image, const ImageInfo& info, int tag, bool blacken = true,
                   const VkExtent2D* size = nullptr);
    // What to do with a marker on `image`: true = capture as before (Capture3D with `tag`), false = the
    // marker was handled without a capture at this point (own-target mode). Lock held.
    bool OnMarker(VkCommandBuffer cmd, VkImage image, const ImageInfo& info, int tag);
    void Submitted(VkCommandBuffer cmd); // lock held

    VkDevice device_;
    PFN_vkGetDeviceProcAddr gdpa_;
    VkPhysicalDeviceMemoryProperties memory_props_;

#define TOTKVR_SPLIT_FUNCS(X)                                                                  \
    X(vkCmdBeginRenderPass) X(vkCmdEndRenderPass) X(vkCmdClearAttachments)                     \
    X(vkCmdPipelineBarrier) X(vkCmdBlitImage) X(vkCmdClearColorImage) X(vkCreateImage)         \
    X(vkDestroyImage) X(vkGetImageMemoryRequirements) X(vkAllocateMemory) X(vkFreeMemory)      \
    X(vkBindImageMemory) X(vkDestroyRenderPass) X(vkCmdDraw) X(vkCmdDrawIndexed)                \
    X(vkCmdDrawIndirect) X(vkCmdDrawIndexedIndirect) X(vkCmdBindPipeline)                     \
    X(vkCreateBuffer) X(vkGetBufferMemoryRequirements) X(vkBindBufferMemory)                  \
    X(vkCmdCopyImageToBuffer) X(vkCmdCopyBufferToImage) X(vkCmdSetStencilReference)           \
    X(vkCmdSetStencilCompareMask) X(vkCmdSetStencilWriteMask) X(vkMapMemory) X(vkCmdCopyBuffer)      \
    X(vkCreateImageView) X(vkDestroyImageView)
#define X(name) PFN_##name name = nullptr;
    TOTKVR_SPLIT_FUNCS(X)
#undef X

    std::mutex mutex_;
    std::unordered_map<VkImage, ImageInfo> images_;
    std::unordered_map<VkImageView, VkImage> views_;
    std::unordered_map<VkFramebuffer, std::vector<VkImageView>> framebuffers_;
    std::unordered_map<VkRenderPass, VkRenderPass> load_variants_;
    std::unordered_map<VkCommandBuffer, PassState> passes_;
    std::unordered_map<VkCommandBuffer, SplitFrame> recorded_; // markers not yet submitted
    Owned scene_[kSceneSlots], ui_;
    std::atomic<uint32_t> scene_generation_{0};
    SplitFrame pending_{};
    bool has_pending_ = false;
    uint64_t serial_ = 0;
    uint32_t record_parity_ = 0;   // scene slot for the next recorded marker
    // GPU-order labelling state (Submitted): the view whose layer started last (-1 = none this frame),
    // and the views captured so far in the current frame.
    int last_start_ = -1;
    uint8_t frame_image_[2] = {0, 0};
    std::unordered_map<VkCommandBuffer, uint32_t> pose_codes_; // record: the pose code of a command buffer's marker
    uint32_t frame_pose_code_ = 0;                             // submit order: the newest one
    uint32_t frame_mask_ = 0;
    // Own-target mode, record order.
    VkImage shared_image_ = VK_NULL_HANDLE; // the image the last "UI 2D" marker landed on
    VkImage right_image_ = VK_NULL_HANDLE;  // the right layer's own image for this frame (from its marker)
    ImageInfo right_info_{};
    bool own_target_ = false;               // the last "view 1 starts" marker landed on another image
    bool logged_own_ = false, logged_shared_ = false, logged_size_ = false;
    bool logged_first_ = false;
    bool logged_reject_ = false;
    bool end_mode_ = false;                       // end markers seen: they carry the eye captures
    VkImage start_image_[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE}; // where each eye's start marker landed
    VkImage end_seen_[2] = {VK_NULL_HANDLE, VK_NULL_HANDLE};
    int end_logs_ = 0;
    int dbg_submit_logs_ = 0;
    bool frame_bad_ = false;   // submit order: a world marker of this frame was off the shared image
    uint64_t held_frames_ = 0;
    int foreign_logs_ = 0;
};

} // namespace totkvr
