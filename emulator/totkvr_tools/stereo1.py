# Stage 1 of emulator-side stereo in the Lichii copy: scope from the markers, replay list in the scheduler,
# sibling images and right framebuffers in the texture cache. The right pass draws with the LEFT eye's data
# (descriptor swaps come in stage 2). Off unless EDEN_TOTKVR_STEREO=1.
import io
BS = chr(92)

def load(p):
    s = io.open(p, encoding="utf-8", newline="").read()
    return s, ("\r\n" if "\r\n" in s else "\n")

def save(p, s):
    io.open(p, "w", encoding="utf-8", newline="").write(s)

def put(s, nl, anchor, text, after=True, count=1):
    a = anchor.replace("\n", nl)
    assert s.count(a) == count, (anchor[:70], s.count(a))
    t = text.replace("\n", nl)
    return s.replace(a, a + t if after else t + a)

# ---------------- vk_scheduler.h ----------------
p = "src/video_core/renderer_vulkan/vk_scheduler.h"
s, nl = load(p)
s = put(s, nl, "#pragma once\n", "\n#include <functional>\n#include <type_traits>\n#include <vector>\n#include \"video_core/renderer_vulkan/totkvr_stereo.h\"\n")
s = put(s, nl, """    void Record(T&& c, std::source_location location = std::source_location::current()) {
""", """        if (totkvr_capture) [[unlikely]] {
            // TotK VR stereo: the left pass's commands are kept for the right pass (EndRenderPass).
            if constexpr (std::is_copy_constructible_v<std::decay_t<T>>) {
                totkvr_list.emplace_back(c);
            }
        }
""")
s = put(s, nl, """    /// Whether anything was recorded since the last Flush or Finish, or waits to be: batched
""", """    /// TotK VR stereo: a draw's vertex and index buffer binds, which are recorded before its render
    /// pass begins. In the left eye's part they are kept and open the next pass's replay list.
    template <typename T>
        requires std::is_invocable_v<T, vk::CommandBuffer>
    void RecordDrawState(T&& c, std::source_location location = std::source_location::current()) {
        if (TotkvrStereo::enabled && TotkvrStereo::segment == 1 && !totkvr_capture) [[unlikely]] {
            if constexpr (std::is_copy_constructible_v<std::decay_t<T>>) {
                totkvr_prelude.emplace_back(c);
            }
        }
        Record(std::forward<T>(c), location);
    }
    /// TotK VR stereo: a draw's preparation begins (what was kept for an earlier draw is dropped).
    void TotkvrDrawBegin() {
        if (!totkvr_capture) {
            totkvr_prelude.clear();
        }
    }
    /// TotK VR stereo: the pass being recorded has a draw (a pass without one is not replayed).
    void TotkvrNoteDraw() {
        if (totkvr_capture) {
            totkvr_has_draw = true;
            ++totkvr_draws;
        }
    }
    /// TotK VR stereo: gives the right eye's framebuffer for a left one (and records what its images
    /// need first), or nullptr.
    void TotkvrSetRightProvider(std::function<const Framebuffer*(const Framebuffer*)> provider) {
        totkvr_right_provider = std::move(provider);
    }
    [[nodiscard]] bool TotkvrCapturing() const noexcept {
        return totkvr_capture;
    }

""", after=False)
s = put(s, nl, """    void WorkerThread(std::stop_token stop_token);
""", """
    // TotK VR stereo (totkvr_stereo.h)
    void TotkvrRecordReplay();
    std::function<const Framebuffer*(const Framebuffer*)> totkvr_right_provider;
    std::vector<std::function<void(vk::CommandBuffer)>> totkvr_list;
    std::vector<std::function<void(vk::CommandBuffer)>> totkvr_prelude;
    bool totkvr_capture = false;
    bool totkvr_has_draw = false;
    bool totkvr_in_provider = false;
    u32 totkvr_draws = 0;
    VkRenderPass totkvr_renderpass{};
    VkFramebuffer totkvr_framebuffer{};
    VkExtent2D totkvr_area{};
    std::array<VkClearValue, 9> totkvr_clear_values{};
    u32 totkvr_clear_count = 0;
    u32 totkvr_num_images = 0;
    std::array<VkImage, 9> totkvr_images{};
    std::array<VkImageSubresourceRange, 9> totkvr_ranges{};
""")
save(p, s)

# ---------------- vk_scheduler.cpp ----------------
p = "src/video_core/renderer_vulkan/vk_scheduler.cpp"
s, nl = load(p)
s = put(s, nl, """    if (VideoCommon::Nx2Profile::Enabled()) {
        g_profile_renderpasses.fetch_add(1, std::memory_order_relaxed);
    }
    const VkFramebuffer framebuffer_handle = framebuffer->Handle();
""", """    // TotK VR stereo: in the left eye's part the pass gets a right-eye twin. Its framebuffer is asked for
    // here, before the pass begins: what its images need first (seed copies) is recorded now.
    const Framebuffer* totkvr_right = nullptr;
    if (TotkvrStereo::enabled && TotkvrStereo::segment == 1 && totkvr_right_provider &&
        !totkvr_in_provider) [[unlikely]] {
        totkvr_in_provider = true;
        totkvr_right = totkvr_right_provider(framebuffer);
        totkvr_in_provider = false;
        if (totkvr_right == nullptr) {
            TotkvrStereo::skipped_passes.fetch_add(1, std::memory_order_relaxed);
        }
    }
""", after=False)
s = put(s, nl, """    num_renderpass_images = framebuffer->NumImages();
    renderpass_images = framebuffer->Images();
    renderpass_image_ranges = framebuffer->ImageRanges();
    framebuffer->MarkResolveShadowsUpToDate();
""", """    if (totkvr_right != nullptr) [[unlikely]] {
        // The replay starts from nothing: the pass's first draw binds its pipeline and sets every
        // dynamic state again, so the list holds all of it.
        totkvr_renderpass = renderpass;
        totkvr_framebuffer = totkvr_right->Handle();
        totkvr_area = totkvr_right->RenderArea();
        totkvr_clear_values = values;
        totkvr_clear_count = clear_value_count;
        totkvr_num_images = totkvr_right->NumImages();
        totkvr_images = totkvr_right->Images();
        totkvr_ranges = totkvr_right->ImageRanges();
        totkvr_list = std::move(totkvr_prelude);
        totkvr_prelude.clear();
        totkvr_has_draw = false;
        totkvr_draws = 0;
        InvalidateState();
        totkvr_capture = true;
    }
""")
s = put(s, nl, """        RealizeDeferredClear();
        if (!state.renderpass) {
            return;
        }
""", """        const bool totkvr_replay = totkvr_capture && totkvr_has_draw;
        totkvr_capture = false;
""")
s = put(s, nl, """        state.renderpass = VkRenderPass{};
        num_renderpass_images = 0;
""", """        if (totkvr_replay) {
            TotkvrRecordReplay();
        } else {
            totkvr_list.clear();
        }
        totkvr_has_draw = false;
""")
s = put(s, nl, """void Scheduler::AcquireNewChunk() {
""", """// TotK VR stereo: the right eye's pass. The commands kept from the left pass run again, on the right
// framebuffer, with TotkvrStereo::right_eye set for the ones that pick their data by eye.
void Scheduler::TotkvrRecordReplay() {
    TotkvrStereo::replayed_passes.fetch_add(1, std::memory_order_relaxed);
    TotkvrStereo::replayed_commands.fetch_add(static_cast<unsigned>(totkvr_list.size()),
                                              std::memory_order_relaxed);
    TotkvrStereo::replayed_draws.fetch_add(totkvr_draws, std::memory_order_relaxed);
    Record([list = std::move(totkvr_list), renderpass = totkvr_renderpass,
            framebuffer = totkvr_framebuffer, render_area = totkvr_area,
            values = totkvr_clear_values, count = totkvr_clear_count,
            num_images = totkvr_num_images, images = totkvr_images,
            ranges = totkvr_ranges](vk::CommandBuffer cmdbuf) {
        const VkRenderPassBeginInfo renderpass_bi{
            .sType = VK_STRUCTURE_TYPE_RENDER_PASS_BEGIN_INFO,
            .pNext = nullptr,
            .renderPass = renderpass,
            .framebuffer = framebuffer,
            .renderArea = {.offset = {.x = 0, .y = 0}, .extent = render_area},
            .clearValueCount = count,
            .pClearValues = count != 0 ? values.data() : nullptr,
        };
        cmdbuf.BeginRenderPass(renderpass_bi, VK_SUBPASS_CONTENTS_INLINE);
        TotkvrStereo::right_eye = true;
        for (const auto& command : list) {
            command(cmdbuf);
        }
        TotkvrStereo::right_eye = false;
        cmdbuf.EndRenderPass();
        std::array<VkImageMemoryBarrier, 9> barriers;
        for (size_t i = 0; i < num_images; ++i) {
            const bool is_color = (ranges[i].aspectMask & VK_IMAGE_ASPECT_COLOR_BIT) != 0;
            barriers[i] = VkImageMemoryBarrier{
                .sType = VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER,
                .pNext = nullptr,
                .srcAccessMask = static_cast<VkAccessFlags>(
                    is_color ? VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT
                             : VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT),
                .dstAccessMask = VK_ACCESS_SHADER_READ_BIT | VK_ACCESS_SHADER_WRITE_BIT |
                                 VK_ACCESS_COLOR_ATTACHMENT_READ_BIT |
                                 VK_ACCESS_COLOR_ATTACHMENT_WRITE_BIT |
                                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_READ_BIT |
                                 VK_ACCESS_DEPTH_STENCIL_ATTACHMENT_WRITE_BIT,
                .oldLayout = VK_IMAGE_LAYOUT_GENERAL,
                .newLayout = VK_IMAGE_LAYOUT_GENERAL,
                .srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED,
                .image = images[i],
                .subresourceRange = ranges[i],
            };
        }
        cmdbuf.PipelineBarrier(VK_PIPELINE_STAGE_EARLY_FRAGMENT_TESTS_BIT |
                                   VK_PIPELINE_STAGE_LATE_FRAGMENT_TESTS_BIT |
                                   VK_PIPELINE_STAGE_COLOR_ATTACHMENT_OUTPUT_BIT,
                               vk::PIPELINE_STAGE_GRAPHICS_COMPUTE, 0, nullptr, nullptr,
                               vk::Span(barriers.data(), num_images));
    });
    totkvr_list.clear();
    // What the replay left bound and set is the left pass's last state again, except for what the
    // right eye's descriptors replaced: the next draw sets everything anew.
    InvalidateState();
}

""", after=False)
save(p, s)

# ---------------- vk_buffer_cache.cpp: vertex / index binds are draw state ----------------
p = "src/video_core/renderer_vulkan/vk_buffer_cache.cpp"
s, nl = load(p)
n = 0
for a in ("    scheduler.Record([vk_buffer, vk_offset, vk_index_type](vk::CommandBuffer cmdbuf) {",
          "    scheduler.Record([buffer = staging.buffer, offset = staging.offset](vk::CommandBuffer cmdbuf) {",
          "        scheduler.Record([this](vk::CommandBuffer cmdbuf) {",
          "        scheduler.Record([index, buffer, offset, size, stride](vk::CommandBuffer cmdbuf) {",
          "        scheduler.Record([index, buffer, offset](vk::CommandBuffer cmdbuf) {"):
    c = s.count(a)
    assert c >= 1, a
    s = s.replace(a, a.replace("scheduler.Record(", "scheduler.RecordDrawState("))
    n += c
a = "        scheduler.Record([bindings_ = std::move(bindings), buffer_handles_ = std::move(buffer_handles), binding_count](vk::CommandBuffer"
assert s.count(a) == 2
s = s.replace(a, a.replace("scheduler.Record(", "scheduler.RecordDrawState("))
save(p, s)
print("buffer cache draw-state sites:", n + 2)

# ---------------- texture cache: siblings ----------------
p = "src/video_core/texture_cache/texture_cache_base.h"
s, nl = load(p)
s = put(s, nl, "    ::Common::unordered_map<RenderTargets, FramebufferId> framebuffers;\n", """
    // TotK VR stereo (renderer_vulkan/totkvr_stereo.h): right-eye copies of render targets.
    struct TotkvrSibling {
        std::unique_ptr<Image> image;
        u64 left_handle = 0; ///< the left image the copy was made for (ids are reused)
        bool valid = false;  ///< holds this frame's right-eye contents (or a seed of the left's)
    };
    struct TotkvrSiblingView {
        std::unique_ptr<ImageView> view;
        u64 left_handle = 0;
        Image* image = nullptr;
    };
    struct TotkvrRightFramebuffer {
        std::unique_ptr<Framebuffer> framebuffer;
        RenderTargets key;
    };
    std::unordered_map<u32, TotkvrSibling> totkvr_siblings;          ///< by ImageId
    std::unordered_map<u32, TotkvrSiblingView> totkvr_sibling_views; ///< by ImageViewId
    std::unordered_map<u64, TotkvrRightFramebuffer> totkvr_right_framebuffers; ///< by left handle
    std::vector<std::unique_ptr<Image>> totkvr_old_images; ///< replaced copies, kept (the GPU may use them)
    std::vector<std::unique_ptr<ImageView>> totkvr_old_views;
    std::vector<std::unique_ptr<Framebuffer>> totkvr_old_framebuffers;
    ImageView* TotkvrSiblingViewFor(ImageViewId id, bool seed);
""")
a = "    typename P::Framebuffer* GetFramebuffer();"
if s.count(a) != 1:
    a = "    Framebuffer* GetFramebuffer();"
assert s.count(a) == 1, "GetFramebuffer decl"
s = s.replace(a, a + nl + nl + "    /// TotK VR stereo: the right eye's framebuffer for `left` (its images are made and seeded as" + nl +
              "    /// needed), or nullptr when it cannot be made." + nl +
              "    Framebuffer* TotkvrRightFramebufferFor(const Framebuffer* left);" + nl +
              "    /// TotK VR stereo: a new frame's scene begins, no right-eye copy holds its contents yet." + nl +
              "    void TotkvrNewFrame();" + nl +
              "    /// TotK VR stereo: the right-eye copy of the image `id` views, if it holds this frame's contents." + nl +
              "    Image* TotkvrValidSibling(ImageViewId id);" + nl +
              "    Image& TotkvrImageOf(ImageViewId id) { return slot_images[slot_image_views[id].image_id]; }")
save(p, s)

p = "src/video_core/texture_cache/texture_cache.h"
s, nl = load(p)
anchor = "template <class P>" + nl + "FramebufferId TextureCache<P>::GetFramebufferId(const RenderTargets& key) {"
assert s.count(anchor) == 1
code = """// ---- TotK VR stereo: right-eye copies ("siblings") of render targets, after BetterVR's Cemu fork ----
template <class P>
void TextureCache<P>::TotkvrNewFrame() {
    for (auto& [id, sibling] : totkvr_siblings) {
        sibling.valid = false;
    }
}

template <class P>
typename P::Image* TextureCache<P>::TotkvrValidSibling(ImageViewId id) {
    if (!id) {
        return nullptr;
    }
    const ImageId image_id = slot_image_views[id].image_id;
    if (!image_id) {
        return nullptr;
    }
    const auto it = totkvr_siblings.find(image_id.index);
    if (it == totkvr_siblings.end() || !it->second.valid || !it->second.image ||
        it->second.left_handle != static_cast<u64>(reinterpret_cast<uintptr_t>(slot_images[image_id].Handle()))) {
        return nullptr;
    }
    return it->second.image.get();
}

template <class P>
typename P::ImageView* TextureCache<P>::TotkvrSiblingViewFor(ImageViewId id, bool seed) {
    ImageView& left_view = slot_image_views[id];
    const ImageId image_id = left_view.image_id;
    if (!image_id) {
        return nullptr;
    }
    Image& left_image = slot_images[image_id];
    const u64 left_image_handle = static_cast<u64>(reinterpret_cast<uintptr_t>(left_image.Handle()));
    TotkvrSibling& sibling = totkvr_siblings[image_id.index];
    if (!sibling.image || sibling.left_handle != left_image_handle) {
        if (sibling.image) {
            totkvr_old_images.push_back(std::move(sibling.image));
        }
        sibling.image = std::make_unique<Image>(runtime, left_image.info, left_image.gpu_addr,
                                                left_image.cpu_addr);
        sibling.left_handle = left_image_handle;
        sibling.valid = false;
    }
    if (seed && !sibling.valid) {
        // BetterVR "seeds" a sibling from the texture before its first partial write: here every
        // level and layer of the left image, before the left pass draws into it.
        boost::container::small_vector<ImageCopy, 16> copies;
        const auto& info = left_image.info;
        for (s32 level = 0; level < info.resources.levels; ++level) {
            copies.push_back(ImageCopy{
                .src_subresource = {.base_level = level, .base_layer = 0, .num_layers = info.resources.layers},
                .dst_subresource = {.base_level = level, .base_layer = 0, .num_layers = info.resources.layers},
                .src_offset = {},
                .dst_offset = {},
                .extent = {.width = (std::max)(info.size.width >> level, 1U),
                           .height = (std::max)(info.size.height >> level, 1U),
                           .depth = (std::max)(info.size.depth >> level, 1U)},
            });
        }
        runtime.CopyImage(*sibling.image, left_image, copies);
        sibling.valid = true;
    }
    const u64 left_view_handle = static_cast<u64>(reinterpret_cast<uintptr_t>(left_view.RenderTarget()));
    TotkvrSiblingView& view = totkvr_sibling_views[id.index];
    if (!view.view || view.left_handle != left_view_handle || view.image != sibling.image.get()) {
        const auto found = std::ranges::find(left_image.image_view_ids, id);
        if (found == left_image.image_view_ids.end()) {
            return nullptr;
        }
        const ImageViewInfo& view_info =
            left_image.image_view_infos[static_cast<size_t>(found - left_image.image_view_ids.begin())];
        if (view.view) {
            totkvr_old_views.push_back(std::move(view.view));
        }
        view.view = std::make_unique<ImageView>(runtime, view_info, image_id, *sibling.image);
        view.left_handle = left_view_handle;
        view.image = sibling.image.get();
    }
    return view.view.get();
}

template <class P>
typename P::Framebuffer* TextureCache<P>::TotkvrRightFramebufferFor(const Framebuffer* left) {
    const u64 handle = static_cast<u64>(reinterpret_cast<uintptr_t>(left->Handle()));
    auto it = totkvr_right_framebuffers.find(handle);
    const RenderTargets* key = it != totkvr_right_framebuffers.end() ? &it->second.key : nullptr;
    if (key == nullptr) {
        for (const auto& [targets, id] : framebuffers) {
            if (slot_framebuffers[id].Handle() == left->Handle()) {
                key = &targets;
                break;
            }
        }
        if (key == nullptr) {
            return nullptr;
        }
    }
    const RenderTargets targets = *key;
    std::array<ImageView*, NUM_RT> colors{};
    bool changed = it == totkvr_right_framebuffers.end();
    for (size_t index = 0; index < NUM_RT; ++index) {
        if (!targets.color_buffer_ids[index]) {
            continue;
        }
        const u32 view_index = targets.color_buffer_ids[index].index;
        const ImageView* const before =
            totkvr_sibling_views.contains(view_index) ? totkvr_sibling_views[view_index].view.get() : nullptr;
        colors[index] = TotkvrSiblingViewFor(targets.color_buffer_ids[index], true);
        if (colors[index] == nullptr) {
            return nullptr;
        }
        changed |= colors[index] != before;
    }
    ImageView* depth = nullptr;
    if (targets.depth_buffer_id) {
        const u32 view_index = targets.depth_buffer_id.index;
        const ImageView* const before =
            totkvr_sibling_views.contains(view_index) ? totkvr_sibling_views[view_index].view.get() : nullptr;
        depth = TotkvrSiblingViewFor(targets.depth_buffer_id, true);
        if (depth == nullptr) {
            return nullptr;
        }
        changed |= depth != before;
    }
    if (changed) {
        if (it != totkvr_right_framebuffers.end() && it->second.framebuffer) {
            totkvr_old_framebuffers.push_back(std::move(it->second.framebuffer));
        }
        TotkvrRightFramebuffer& right = totkvr_right_framebuffers[handle];
        right.key = targets;
        right.framebuffer = std::make_unique<Framebuffer>(
            runtime, std::span<ImageView*, NUM_RT>{colors}, depth, targets);
        return right.framebuffer.get();
    }
    return it->second.framebuffer.get();
}

""".replace("\n", nl)
s = s.replace(anchor, code + anchor)
save(p, s)

print("stage 1 text edits done (rasterizer hooks follow in stereo1b.py)")
