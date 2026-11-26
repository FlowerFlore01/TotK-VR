// TotK VR: 3D/UI split. See split.h.
#include "split.h"

#include <algorithm>
#include <cmath>
#include <cstdio>
#include <cstring>
#include <filesystem>
#include <format>
#include <string>

#include "log.h"

namespace totkvr {

namespace {
constexpr std::string_view kTag = "Split";
constexpr VkImageSubresourceRange kColorRange{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};

bool IsDepthFormat(VkFormat f) {
    switch (f) {
    case VK_FORMAT_D16_UNORM:
    case VK_FORMAT_X8_D24_UNORM_PACK32:
    case VK_FORMAT_D32_SFLOAT:
    case VK_FORMAT_S8_UINT:
    case VK_FORMAT_D16_UNORM_S8_UINT:
    case VK_FORMAT_D24_UNORM_S8_UINT:
    case VK_FORMAT_D32_SFLOAT_S8_UINT:
        return true;
    default:
        return false;
    }
}

VkImageMemoryBarrier Barrier(VkImage image, VkImageLayout from, VkImageLayout to, VkAccessFlags src,
                             VkAccessFlags dst) {
    VkImageMemoryBarrier b{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
    b.srcAccessMask = src;
    b.dstAccessMask = dst;
    b.oldLayout = from;
    b.newLayout = to;
    b.srcQueueFamilyIndex = b.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
    b.image = image;
    b.subresourceRange = kColorRange;
    return b;
}
} // namespace

SceneSplit::SceneSplit(VkDevice device, PFN_vkGetDeviceProcAddr gdpa,
                       const VkPhysicalDeviceMemoryProperties& memory_props)
    : device_(device), gdpa_(gdpa), memory_props_(memory_props) {}

SceneSplit::~SceneSplit() {
    for (Owned& s : scene_) {
        DestroyOwned(s);
    }
    DestroyOwned(ui_);
    for (auto& [rp, variant] : load_variants_) {
        if (variant != rp && vkDestroyRenderPass) {
            vkDestroyRenderPass(device_, variant, nullptr);
        }
    }
}

bool SceneSplit::Load() {
    bool ok = true;
#define X(name)                                                                \
    name = reinterpret_cast<PFN_##name>(gdpa_(device_, #name));                \
    if (!name) {                                                               \
        log::Error(kTag, "Missing Vulkan function {}", #name);                 \
        ok = false;                                                            \
    }
    TOTKVR_SPLIT_FUNCS(X)
#undef X
    return ok;
}

int SceneSplit::MarkerEye(const VkClearColorValue& c, uint32_t* pose_code) {
    // red: 0 or the module's pose code / 65536 (module/main.c MarkerColour), at most 0.5
    const float scaled = c.float32[0] * 65536.0f;
    const float whole = std::round(scaled);
    if (!(c.float32[0] >= 0.0f && c.float32[0] <= 0.5001f) || std::fabs(scaled - whole) > 0.01f) {
        return -1;
    }
    for (int eye = 0; eye < kMarkerCount; ++eye) {
        bool match = true;
        for (int i = 1; i < 4 && match; ++i) {
            match = std::fabs(c.float32[i] - kMarkerColors[eye][i]) <= 1e-4f;
        }
        if (match) {
            if (pose_code) {
                *pose_code = static_cast<uint32_t>(whole);
            }
            return eye;
        }
    }
    return -1;
}

void SceneSplit::OnImage(VkImage image, const VkImageCreateInfo& ci) {
    if (ci.imageType != VK_IMAGE_TYPE_2D) {
        return;
    }
    std::scoped_lock lock{mutex_};
    if (IsDepthFormat(ci.format)) {
        return;
    }
    images_[image] = {ci.format, {ci.extent.width, ci.extent.height}};
}

void SceneSplit::OnImageDestroyed(VkImage image) {
    std::scoped_lock lock{mutex_};
    images_.erase(image);
}

void SceneSplit::OnView(VkImageView view, const VkImageViewCreateInfo& ci) {
    std::scoped_lock lock{mutex_};
    views_[view] = ci.image;
}

void SceneSplit::OnViewDestroyed(VkImageView view) {
    std::scoped_lock lock{mutex_};
    views_.erase(view);
}

void SceneSplit::OnFramebuffer(VkFramebuffer fb, const VkFramebufferCreateInfo& ci) {
    if (ci.flags & VK_FRAMEBUFFER_CREATE_IMAGELESS_BIT) {
        return;
    }
    std::scoped_lock lock{mutex_};
    framebuffers_[fb].assign(ci.pAttachments, ci.pAttachments + ci.attachmentCount);
}

void SceneSplit::OnFramebufferDestroyed(VkFramebuffer fb) {
    std::scoped_lock lock{mutex_};
    framebuffers_.erase(fb);
}

VkResult SceneSplit::CreateRenderPass(const VkRenderPassCreateInfo* ci, const VkAllocationCallbacks* alloc,
                                      VkRenderPass* out, PFN_vkCreateRenderPass next) {
    const VkResult r = next(device_, ci, alloc, out);
    if (r != VK_SUCCESS) {
        return r;
    }
    std::vector<VkAttachmentDescription> atts(ci->pAttachments, ci->pAttachments + ci->attachmentCount);
    bool changed = false;
    for (auto& a : atts) {
        if (a.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) { a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; changed = true; }
        if (a.stencilLoadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) { a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD; changed = true; }
    }
    VkRenderPass variant = *out;
    if (changed) {
        VkRenderPassCreateInfo c = *ci;
        c.pAttachments = atts.data();
        if (next(device_, &c, nullptr, &variant) != VK_SUCCESS) {
            variant = VK_NULL_HANDLE;
        }
    }
    std::scoped_lock lock{mutex_};
    load_variants_[*out] = variant;
    return r;
}

VkResult SceneSplit::CreateRenderPass2(const VkRenderPassCreateInfo2* ci, const VkAllocationCallbacks* alloc,
                                       VkRenderPass* out, PFN_vkCreateRenderPass2 next) {
    const VkResult r = next(device_, ci, alloc, out);
    if (r != VK_SUCCESS) {
        return r;
    }
    std::vector<VkAttachmentDescription2> atts(ci->pAttachments, ci->pAttachments + ci->attachmentCount);
    bool changed = false;
    for (auto& a : atts) {
        if (a.loadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) { a.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD; changed = true; }
        if (a.stencilLoadOp == VK_ATTACHMENT_LOAD_OP_CLEAR) { a.stencilLoadOp = VK_ATTACHMENT_LOAD_OP_LOAD; changed = true; }
    }
    VkRenderPass variant = *out;
    if (changed) {
        VkRenderPassCreateInfo2 c = *ci;
        c.pAttachments = atts.data();
        if (next(device_, &c, nullptr, &variant) != VK_SUCCESS) {
            variant = VK_NULL_HANDLE;
        }
    }
    std::scoped_lock lock{mutex_};
    load_variants_[*out] = variant;
    return r;
}

void SceneSplit::OnRenderPassDestroyed(VkRenderPass rp) {
    VkRenderPass variant = VK_NULL_HANDLE;
    {
        std::scoped_lock lock{mutex_};
        const auto it = load_variants_.find(rp);
        if (it == load_variants_.end()) {
            return;
        }
        variant = it->second;
        load_variants_.erase(it);
    }
    if (variant && variant != rp) {
        vkDestroyRenderPass(device_, variant, nullptr);
    }
}

bool SceneSplit::AttachmentImage(VkFramebuffer fb, uint32_t index, VkImage& image, ImageInfo& info) {
    const auto f = framebuffers_.find(fb);
    if (f == framebuffers_.end() || index >= f->second.size()) {
        return false;
    }
    const auto v = views_.find(f->second[index]);
    if (v == views_.end()) {
        return false;
    }
    const auto i = images_.find(v->second);
    if (i == images_.end()) {
        return false;
    }
    image = v->second;
    info = i->second;
    // Only a full-size color target qualifies (the marker must never paint anything else).
    return info.extent.width >= 640 && info.extent.height >= 360 && info.extent.width <= 4096 &&
           info.extent.height <= 4096;
}

bool SceneSplit::EnsureOwned(Owned& o, VkExtent2D extent) {
    if (o.image && o.extent.width == extent.width && o.extent.height == extent.height) {
        return true;
    }
    if (o.image) {
        log::Warn(kTag, "Game render size changed to {}x{}; recreating split images", extent.width, extent.height);
        DestroyOwned(o); // rare (resolution change); Lichii idles the device around it
    }
    VkImageCreateInfo ci{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
    ci.imageType = VK_IMAGE_TYPE_2D;
    ci.format = VK_FORMAT_R8G8B8A8_SRGB; // blit encodes linear -> sRGB, like TotK's final pass
    ci.flags = VK_IMAGE_CREATE_MUTABLE_FORMAT_BIT; // + a UNORM view of the same bytes for the desktop pass
    ci.extent = {extent.width, extent.height, 1};
    ci.mipLevels = 1;
    ci.arrayLayers = 1;
    ci.samples = VK_SAMPLE_COUNT_1_BIT;
    ci.tiling = VK_IMAGE_TILING_OPTIMAL;
    ci.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    ci.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
    if (vkCreateImage(device_, &ci, nullptr, &o.image) != VK_SUCCESS) {
        o.image = VK_NULL_HANDLE;
        return false;
    }
    VkMemoryRequirements req{};
    vkGetImageMemoryRequirements(device_, o.image, &req);
    uint32_t type = UINT32_MAX;
    for (uint32_t i = 0; i < memory_props_.memoryTypeCount; ++i) {
        if ((req.memoryTypeBits & (1u << i)) &&
            (memory_props_.memoryTypes[i].propertyFlags & VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT)) {
            type = i;
            break;
        }
    }
    VkMemoryAllocateInfo ai{VK_STRUCTURE_TYPE_MEMORY_ALLOCATE_INFO};
    ai.allocationSize = req.size;
    ai.memoryTypeIndex = type;
    if (type == UINT32_MAX || vkAllocateMemory(device_, &ai, nullptr, &o.memory) != VK_SUCCESS ||
        vkBindImageMemory(device_, o.image, o.memory, 0) != VK_SUCCESS) {
        DestroyOwned(o);
        return false;
    }
    VkImageViewCreateInfo vi{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    vi.image = o.image;
    vi.viewType = VK_IMAGE_VIEW_TYPE_2D;
    vi.format = VK_FORMAT_R8G8B8A8_UNORM;
    vi.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
    if (vkCreateImageView(device_, &vi, nullptr, &o.view) != VK_SUCCESS) {
        o.view = VK_NULL_HANDLE; // the desktop pass skips a slot without a view
    }
    scene_generation_.fetch_add(1, std::memory_order_release);
    o.extent = extent;
    return true;
}

void SceneSplit::DestroyOwned(Owned& o) {
    if (o.view && vkDestroyImageView) {
        vkDestroyImageView(device_, o.view, nullptr);
    }
    if (o.image && vkDestroyImage) {
        vkDestroyImage(device_, o.image, nullptr);
    }
    if (o.memory && vkFreeMemory) {
        vkFreeMemory(device_, o.memory, nullptr);
    }
    o = {};
}

bool SceneSplit::OnMarker(VkCommandBuffer cmd, VkImage image, const ImageInfo& info, int tag) {
    if (tag >= kMarkerTagEnd0) {
        // A world layer finished: this image holds that eye's picture. Copy it, leave it as it is.
        const int eye = tag - kMarkerTagEnd0;
        end_mode_ = true;
        if (end_seen_[eye] != image && end_logs_ < 30) {
            ++end_logs_;
        }
        end_seen_[eye] = image;
        VkExtent2D size = info.extent;
        const auto sh = images_.find(shared_image_);
        if (sh != images_.end()) {
            size = sh->second.extent;
        }
        Capture3D(cmd, image, info, eye ? kCaptureEye1 : kCaptureEye0, false, &size);
        return false;
    }
    if (end_mode_) {
        if (tag < kMarkerTagUi) {
            start_image_[tag] = image;
            return false;
        }
        shared_image_ = image;
        Capture3D(cmd, image, info, kCaptureUiEnd); // blacken for the UI; ends the frame
        return false;
    }
    if (tag < kMarkerTagUi) {
        // A world layer's start marker belongs on the shared final image. When a menu opens the layers
        // stop drawing into it for a frame and the marker lands on some other image: nothing is copied
        // or cleared there, and the frame is marked so that the last good pair stays up (Submitted).
        if (shared_image_ && image != shared_image_) {
            SplitFrame& rec = recorded_[cmd];
            if (rec.rec_count < 4) {
                rec.rec_tag[rec.rec_count] = kRecForeign;
                rec.rec_image[rec.rec_count] = 0;
                ++rec.rec_count;
            }
            if (foreign_logs_ < 10) {
                ++foreign_logs_;
            }
            return false;
        }
        return true;
    }
    shared_image_ = image; // "UI 2D": the shared final image
    return true;
}

void SceneSplit::Capture3D(VkCommandBuffer cmd, VkImage image, const ImageInfo& info, int tag, bool blacken,
                           const VkExtent2D* size) {
    // Alternate slots by record order; the eye is assigned at submit (GPU order), see Submitted.
    const uint8_t slot = static_cast<uint8_t>(record_parity_ % kSceneSlots);
    Owned& scene = scene_[slot];
    const VkExtent2D out = size ? *size : info.extent;
    if (!EnsureOwned(scene, out)) {
        return;
    }
    ++record_parity_;
    VkImageMemoryBarrier pre[2] = {
        Barrier(image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        Barrier(scene.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT),
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr, 0, nullptr, 2, pre);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {static_cast<int32_t>(info.extent.width), static_cast<int32_t>(info.extent.height), 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[1] = {static_cast<int32_t>(out.width), static_cast<int32_t>(out.height), 1};
    const bool same_size = out.width == info.extent.width && out.height == info.extent.height;
    vkCmdBlitImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, scene.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                   &blit, (same_size || info.format == VK_FORMAT_R8_UNORM) ? VK_FILTER_NEAREST : VK_FILTER_LINEAR);
    if (blacken) {
        VkImageMemoryBarrier mid = Barrier(image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                                           VK_ACCESS_TRANSFER_READ_BIT, VK_ACCESS_TRANSFER_WRITE_BIT);
        vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                             0, nullptr, 1, &mid);
        const VkClearColorValue black{};
        vkCmdClearColorImage(cmd, image, VK_IMAGE_LAYOUT_GENERAL, &black, 1, &kColorRange);
    }
    VkImageMemoryBarrier post[2] = {
        Barrier(image, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                blacken ? VK_ACCESS_TRANSFER_WRITE_BIT : VK_ACCESS_TRANSFER_READ_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_READ_BIT | VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                    VK_ACCESS_SHADER_READ_BIT),
        Barrier(scene.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT,
                         VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT | VK_PIPELINE_STAGE_FRAGMENT_SHADER_BIT |
                             VK_PIPELINE_STAGE_TRANSFER_BIT,
                         0, 0, nullptr, 0, nullptr, 2, post);
    // Becomes part of the frame when cmd is submitted (one command buffer may hold both eyes).
    SplitFrame& rec = recorded_[cmd];
    rec.source = image;
    rec.extent = out;
    rec.serial = ++serial_;
    if (rec.rec_count == 4) { // keep the newest four
        for (int i = 0; i < 3; ++i) {
            rec.rec_image[i] = rec.rec_image[i + 1];
            rec.rec_tag[i] = rec.rec_tag[i + 1];
        }
        rec.rec_count = 3;
    }
    rec.rec_image[rec.rec_count] = slot;
    rec.rec_tag[rec.rec_count] = static_cast<uint8_t>(tag);
    ++rec.rec_count;
    if (!logged_first_) {
        logged_first_ = true;
    }
}

void SceneSplit::CmdBeginRenderPass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info,
                                    VkSubpassContents contents) {
    VkRenderPassBeginInfo bi = *info;
    std::vector<VkClearValue> values;
    {
        std::scoped_lock lock{mutex_};
        for (uint32_t i = 0; i < info->clearValueCount; ++i) {
            uint32_t pose_code = 0;
            const int eye = MarkerEye(info->pClearValues[i].color, &pose_code);
            if (eye < 0) {
                continue;
            }
            if (pose_code) {
                pose_codes_[cmd] = pose_code;
            }
            VkImage image = VK_NULL_HANDLE;
            ImageInfo ii{};
            if (values.empty()) {
                values.assign(info->pClearValues, info->pClearValues + info->clearValueCount);
            }
            values[i] = VkClearValue{}; // the pass clears to black instead of the marker colour
            if (AttachmentImage(info->framebuffer, i, image, ii)) {
                if (OnMarker(cmd, image, ii, eye)) {
                    Capture3D(cmd, image, ii, eye); // outside the pass: it hasn't begun yet
                } else if (eye < kMarkerTagUi && !end_mode_) {
                    const auto lv = load_variants_.find(info->renderPass);
                    if (lv != load_variants_.end() && lv->second) {
                        bi.renderPass = lv->second; // foreign image: keep its contents
                    }
                }
            } else if (!logged_reject_) {
                logged_reject_ = true;
                log::Warn(kTag, "Marker clear on an unexpected target (load-op path); ignored");
            }
        }
        passes_[cmd] = {info->renderPass, info->framebuffer, info->renderArea};
    }
    if (!values.empty()) {
        bi.pClearValues = values.data();
    }
    vkCmdBeginRenderPass(cmd, &bi, contents);
}

void SceneSplit::CmdEndRenderPass(VkCommandBuffer cmd) {
    {
        std::scoped_lock lock{mutex_};
        passes_.erase(cmd);
    }
    vkCmdEndRenderPass(cmd);
}

void SceneSplit::CmdClearAttachments(VkCommandBuffer cmd, uint32_t count, const VkClearAttachment* atts,
                                     uint32_t rect_count, const VkClearRect* rects) {
    std::vector<VkClearAttachment> others;
    bool resumed = false;
    {
        std::scoped_lock lock{mutex_};
        for (uint32_t i = 0; i < count; ++i) {
            const VkClearAttachment& a = atts[i];
            uint32_t pose_code = 0;
            const int eye = (a.aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) ? MarkerEye(a.clearValue.color, &pose_code) : -1;
            if (eye >= 0 && pose_code) {
                pose_codes_[cmd] = pose_code;
            }
            if (eye < 0) {
                others.push_back(a);
                continue;
            }
            const auto p = passes_.find(cmd);
            VkImage image = VK_NULL_HANDLE;
            ImageInfo ii{};
            const auto lv = p != passes_.end() ? load_variants_.find(p->second.rp) : load_variants_.end();
            if (p == passes_.end() || lv == load_variants_.end() || !lv->second ||
                !AttachmentImage(p->second.fb, a.colorAttachment, image, ii)) {
                if (!logged_reject_) {
                    logged_reject_ = true;
                    log::Warn(kTag, "Marker clear on an unexpected target (in-pass path); ignored");
                }
                continue; // drop it: never paint the marker colour
            }
            // Own-target mode: the markers at the two world layers' starts need no capture and leave
            // the pass as it is (the marker clear is dropped).
            if (eye < kMarkerTagUi && !OnMarker(cmd, image, ii, eye)) {
                continue;
            }
            // Leave the pass, copy (+ blacken), resume with the LOAD twin of the same pass.
            vkCmdEndRenderPass(cmd);
            if (eye < kMarkerTagUi || OnMarker(cmd, image, ii, eye)) {
                Capture3D(cmd, image, ii, eye);
            }
            VkRenderPassBeginInfo bi{VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO};
            bi.renderPass = lv->second;
            bi.framebuffer = p->second.fb;
            bi.renderArea = p->second.area;
            vkCmdBeginRenderPass(cmd, &bi, VK_SUBPASS_CONTENTS_INLINE);
            resumed = true;
        }
    }
    (void)resumed;
    if (!others.empty()) {
        vkCmdClearAttachments(cmd, static_cast<uint32_t>(others.size()), others.data(), rect_count, rects);
    }
}

void SceneSplit::OnBeginCommandBuffer(VkCommandBuffer cmd) {
    std::scoped_lock lock{mutex_};
    recorded_.erase(cmd); // re-recorded without being submitted: its old marker never ran
    passes_.erase(cmd);
}

void SceneSplit::Submitted(VkCommandBuffer cmd) {
    if (const auto pc = pose_codes_.find(cmd); pc != pose_codes_.end()) {
        frame_pose_code_ = pc->second;
        pose_codes_.erase(pc);
    }
    const auto it = recorded_.find(cmd);
    if (it != recorded_.end()) {
        // Captures in GPU (submit) order, labelled by tag: "view X starts" holds the view that
        // started before it (the first one of a frame holds no view); "UI 2D" holds the last view
        // started and completes the frame.
        const SplitFrame& rec = it->second;
        for (uint32_t i = 0; i < rec.rec_count; ++i) {
            int tag = rec.rec_tag[i];
            const uint8_t slot = rec.rec_image[i];
            // Own-target mode: explicit eye captures. Right first; the left one ends the frame, so
            // it goes on as a "UI 2D" capture of view 0.
            if (tag == kCaptureRight) {
                frame_image_[1] = slot;
                frame_mask_ |= 2u;
                continue;
            }
            if (tag == kRecForeign) {
                frame_bad_ = true;
                continue;
            }
            if (tag == kCaptureEye0 || tag == kCaptureEye1) {
                const int e = tag == kCaptureEye1;
                frame_image_[e] = slot;
                frame_mask_ |= 1u << e;
                continue;
            }
            if (tag == kCaptureUiEnd) {
                last_start_ = frame_mask_ ? 9 : -1; // 9: eyes already labelled; -1: mono
                tag = kMarkerTagUi;
            } else if (tag == kCaptureLeftFinal) {
                last_start_ = 0;
                tag = kMarkerTagUi;
            }
            if (last_start_ >= 0 && last_start_ < 2) {
                frame_image_[last_start_] = slot;
                frame_mask_ |= 1u << last_start_;
            }
            if (tag != kMarkerTagUi) {
                last_start_ = tag;
                continue;
            }
            const bool mono = last_start_ < 0; // no world-view markers: the one view is this image
            // Hold (finish no frame, the last good pair stays up) when a world marker was off the shared
            // image, or when only one eye of a stereo frame was captured (a menu closing: the first
            // layer's marker is replaced before it runs).
            if (frame_bad_ || (!mono && frame_mask_ != 3)) {
                ++held_frames_;
                frame_bad_ = false;
                last_start_ = -1;
                frame_mask_ = 0;
                continue;
            }
            pending_.source = rec.source;
            pending_.extent = rec.extent;
            pending_.serial = rec.serial;
            pending_.eye_mask = frame_mask_;
            pending_.pose_code = frame_pose_code_;
            if (frame_mask_ == 3) {
                pending_.count = 2;
                pending_.eye_image[0] = frame_image_[0];
                pending_.eye_image[1] = frame_image_[1];
            } else {
                pending_.count = 1;
                pending_.eye_image[0] = mono ? slot : frame_image_[frame_mask_ == 2 ? 1 : 0];
            }
            has_pending_ = true;
            last_start_ = -1;
            frame_mask_ = 0;
        }
        recorded_.erase(it);
    }
}

void SceneSplit::OnSubmit(uint32_t count, const VkSubmitInfo* submits) {
    std::scoped_lock lock{mutex_};
    if (recorded_.empty()) {
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t j = 0; j < submits[i].commandBufferCount; ++j) {
            Submitted(submits[i].pCommandBuffers[j]);
        }
    }
}

void SceneSplit::OnSubmit2(uint32_t count, const VkSubmitInfo2* submits) {
    std::scoped_lock lock{mutex_};
    if (recorded_.empty()) {
        return;
    }
    for (uint32_t i = 0; i < count; ++i) {
        for (uint32_t j = 0; j < submits[i].commandBufferInfoCount; ++j) {
            Submitted(submits[i].pCommandBufferInfos[j].commandBuffer);
        }
    }
}

bool SceneSplit::TakeFrame(SplitFrame& out) {
    std::scoped_lock lock{mutex_};
    if (!has_pending_) {
        return false;
    }
    out = pending_;
    has_pending_ = false;
    pending_.count = 0;
    return true;
}

void SceneSplit::RecordUiCapture(VkCommandBuffer cmd, const SplitFrame& f) {
    if (!EnsureOwned(ui_, f.extent)) {
        return;
    }
    VkImageMemoryBarrier pre[2] = {
        Barrier(f.source, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
        Barrier(ui_.image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 0,
                VK_ACCESS_TRANSFER_WRITE_BIT),
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, VK_PIPELINE_STAGE_TRANSFER_BIT, 0, 0, nullptr,
                         0, nullptr, 2, pre);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {static_cast<int32_t>(f.extent.width), static_cast<int32_t>(f.extent.height), 1};
    blit.dstSubresource = blit.srcSubresource;
    blit.dstOffsets[1] = blit.srcOffsets[1];
    vkCmdBlitImage(cmd, f.source, VK_IMAGE_LAYOUT_GENERAL, ui_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1,
                   &blit, VK_FILTER_NEAREST);
    VkImageMemoryBarrier post[2] = {
        Barrier(f.source, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_GENERAL, VK_ACCESS_TRANSFER_READ_BIT,
                VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT | VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_TRANSFER_WRITE_BIT),
        Barrier(ui_.image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL,
                VK_ACCESS_TRANSFER_WRITE_BIT, VK_ACCESS_TRANSFER_READ_BIT),
    };
    vkCmdPipelineBarrier(cmd, VK_PIPELINE_STAGE_TRANSFER_BIT, VK_PIPELINE_STAGE_ALL_COMMANDS_BIT, 0, 0, nullptr,
                         0, nullptr, 2, post);
}

} // namespace totkvr
