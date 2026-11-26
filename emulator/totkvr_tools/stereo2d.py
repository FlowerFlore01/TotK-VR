# Stage 2 of emulator-side stereo: the right pass draws with the right eye's camera block (the game's own view 1
# block) and samples right-eye images where they hold this frame's contents; a switch shows the result.
import io

def load(p):
    s = io.open(p, encoding="utf-8", newline="").read()
    return s, ("\r\n" if "\r\n" in s else "\n")

def save(p, s):
    io.open(p, "w", encoding="utf-8", newline="").write(s)

def put(s, nl, anchor, text, after=True, count=1):
    a = anchor.replace("\n", nl)
    assert s.count(a) == count, (anchor[:80], s.count(a))
    t = text.replace("\n", nl)
    return s.replace(a, a + t if after else t + a)

def swap(s, nl, old, new, count=1):
    a = old.replace("\n", nl)
    assert s.count(a) == count, (old[:80], s.count(a))
    return s.replace(a, new.replace("\n", nl))

# ---------------- totkvr_stereo.h ----------------
p = "src/video_core/renderer_vulkan/totkvr_stereo.h"
s, nl = load(p)
s = put(s, nl, "#include <cstdlib>\n", "#include <unordered_map>\n#include <vector>\n")
s = put(s, nl, "} // namespace TotkvrStereo\n", """/// The camera block: the uniform block the scene's draws bind most in vertex slot 4, per eye, learned
/// from the frame before while the game still draws both views (device addresses; 0 = not known).
inline unsigned long long left_cam = 0;
inline unsigned long long right_cam = 0;
inline std::unordered_map<unsigned long long, unsigned> cam_count_left;
inline std::unordered_map<unsigned long long, unsigned> cam_count_right;
inline void NoteCamera(unsigned long long device_addr) {
    if (segment == 1) {
        ++cam_count_left[device_addr];
    } else if (segment == 2) {
        ++cam_count_right[device_addr];
    }
}
/// At the start of a frame: the blocks counted in the frame before become the pair.
inline void LearnCamera() {
    const auto most = [](std::unordered_map<unsigned long long, unsigned>& counts) {
        unsigned long long best = 0;
        unsigned best_count = 0;
        for (const auto& [addr, count] : counts) {
            if (count > best_count) {
                best = addr;
                best_count = count;
            }
        }
        counts.clear();
        return best_count >= 16 ? best : 0ULL;
    };
    const unsigned long long left = most(cam_count_left);
    const unsigned long long right = most(cam_count_right);
    if (left != 0 && right != 0 && left != right) {
        left_cam = left;
        right_cam = right;
    }
}

/// What the right eye's descriptors replace in the draw being prepared (entry = index in the draw's
/// descriptor payload). Filled by the buffer cache and the image descriptor loop, used and cleared by
/// GraphicsPipeline::ConfigureDraw. Handles are stored as numbers (this header has no Vulkan types).
struct BufferPatch {
    unsigned entry;
    unsigned long long buffer;
    unsigned long long offset;
    unsigned long long size;
};
struct ImagePatch {
    unsigned entry;
    unsigned long long view;
};
inline std::vector<BufferPatch> buffer_patches;
inline std::vector<ImagePatch> image_patches;
inline std::atomic<unsigned> patched_buffers{0};
inline std::atomic<unsigned> patched_images{0};

/// EDEN_TOTKVR_STEREO_SHOW=1: at the end of the left eye's part every right-eye image is copied over
/// its left image, so what is shown (and captured) as the left eye is the emulator-made right eye.
inline const bool show = [] {
    const char* const value = std::getenv("EDEN_TOTKVR_STEREO_SHOW");
    return value != nullptr && value[0] == '1';
}();
/// EDEN_TOTKVR_STEREO_NOPATCH=1: the right pass keeps the left eye's descriptors (stage 1 behaviour).
inline const bool no_patch = std::getenv("EDEN_TOTKVR_STEREO_NOPATCH") != nullptr;

""", after=False)
save(p, s)

# ---------------- vk_update_descriptor.h ----------------
p = "src/video_core/renderer_vulkan/vk_update_descriptor.h"
s, nl = load(p)
s = put(s, nl, """    void ReplaceSampledImage(size_t entry, VkImageView image_view) {
""", """    /// TotK VR stereo: a second copy of the draw's first `count` entries, behind them, for the right
    /// eye (the caller reserved the room with Acquire).
    DescriptorUpdateEntry* TotkvrClone(size_t count) {
        DescriptorUpdateEntry* const copy = payload_cursor;
        std::memcpy(copy, upload_start, count * sizeof(DescriptorUpdateEntry));
        payload_cursor += count;
        return copy;
    }

""", after=False)
save(p, s)

# ---------------- vk_buffer_cache.h (runtime) ----------------
p = "src/video_core/renderer_vulkan/vk_buffer_cache.h"
s, nl = load(p)
s = put(s, nl, """    /// The allocation of the latest BindMappedUniformBuffer call.
""", """    /// TotK VR stereo: how many descriptor entries the draw being prepared has so far.
    [[nodiscard]] size_t TotkvrDescriptorCount() const noexcept {
        return guest_descriptor_queue.UpdateCount();
    }
    /// TotK VR stereo: stream memory for a right-eye uniform block (not added to the descriptors).
    [[nodiscard]] StagingBufferRef TotkvrStreamUniform(u32 size) {
        return staging_pool.Request(size, MemoryUsage::Upload);
    }

""", after=False)
save(p, s)

# ---------------- buffer_cache.h ----------------
p = "src/video_core/buffer_cache/buffer_cache.h"
s, nl = load(p)
if "totkvr_stereo.h" not in s:
    s = put(s, nl, "#pragma once\n", "\n#include \"video_core/renderer_vulkan/totkvr_stereo.h\"\n")
s = swap(s, nl, """        const bool needs_bind = ((dirty >> index) & 1) != 0;
        BindHostGraphicsUniformBuffer(stage, index, binding_index, needs_bind);
""", """        const bool needs_bind = ((dirty >> index) & 1) != 0;
        // TotK VR stereo: the camera block is counted per eye (to learn the pair) and, in the left
        // eye's part, gets a right-eye twin: the game's own view 1 block, streamed for the replay.
        const bool totkvr_on = TotkvrStereo::enabled && TotkvrStereo::segment != 0;
        size_t totkvr_before = 0;
        if constexpr (requires { runtime.TotkvrDescriptorCount(); }) {
            if (totkvr_on) {
                totkvr_before = runtime.TotkvrDescriptorCount();
            }
        }
        BindHostGraphicsUniformBuffer(stage, index, binding_index, needs_bind);
        if constexpr (requires { runtime.TotkvrDescriptorCount(); }) {
            if (totkvr_on) [[unlikely]] {
                const Binding& totkvr_binding = channel_state->uniform_buffers[stage][index];
                const u32 totkvr_size = (std::min)(
                    totkvr_binding.size, (*channel_state->uniform_buffer_sizes)[stage][index]);
                if (stage == 0 && index == 4) {
                    TotkvrStereo::NoteCamera(totkvr_binding.device_addr);
                }
                if (TotkvrStereo::segment == 1 && !TotkvrStereo::no_patch && TotkvrStereo::right_cam != 0 &&
                    totkvr_binding.device_addr == TotkvrStereo::left_cam && totkvr_size != 0 &&
                    runtime.TotkvrDescriptorCount() == totkvr_before + 1) {
                    const auto stream = runtime.TotkvrStreamUniform(totkvr_size);
                    device_memory.ReadBlockUnsafe(TotkvrStereo::right_cam, stream.mapped_span.data(),
                                                  totkvr_size);
                    TotkvrStereo::buffer_patches.push_back(TotkvrStereo::BufferPatch{
                        .entry = static_cast<unsigned>(totkvr_before),
                        .buffer = static_cast<unsigned long long>(
                            reinterpret_cast<uintptr_t>(stream.buffer)),
                        .offset = stream.offset,
                        .size = totkvr_size,
                    });
                }
            }
        }
""")
save(p, s)

# ---------------- texture cache ----------------
p = "src/video_core/texture_cache/texture_cache_base.h"
s, nl = load(p)
s = put(s, nl, "    Image& TotkvrImageOf(ImageViewId id) { return slot_images[slot_image_views[id].image_id]; }", """
    /// TotK VR stereo: the right-eye image view to sample in place of view `id` (as a host handle
    /// number), or 0 when its image has no right-eye copy with this frame's contents.
    template <typename TextureType>
    u64 TotkvrSiblingSampled(ImageViewId id, TextureType type);
    /// TotK VR stereo (EDEN_TOTKVR_STEREO_SHOW): every valid right-eye copy is copied over its left image.
    void TotkvrShowSiblings();""")
save(p, s)

p = "src/video_core/texture_cache/texture_cache.h"
s, nl = load(p)
anchor = "template <class P>" + nl + "typename P::ImageView* TextureCache<P>::TotkvrSiblingViewFor(ImageViewId id, bool seed) {"
assert s.count(anchor) == 1
code = """template <class P>
template <typename TextureType>
u64 TextureCache<P>::TotkvrSiblingSampled(ImageViewId id, TextureType type) {
    if constexpr (!TotkvrHasRenderTarget<ImageView>) {
        return 0;
    } else {
        if (TotkvrValidSibling(id) == nullptr) {
            return 0;
        }
        ImageView* const view = TotkvrSiblingViewFor(id, false);
        return view != nullptr ? TotkvrHandle((view->Handle(type))) : 0;
    }
}

template <class P>
void TextureCache<P>::TotkvrShowSiblings() {
    if constexpr (TotkvrHasRenderTarget<ImageView>) {
        for (auto& [index, sibling] : totkvr_siblings) {
            ImageId image_id;
            image_id.index = index;
            if (!sibling.valid || !sibling.image || !slot_images.contains(image_id)) {
                continue;
            }
            Image& left_image = slot_images[image_id];
            if (sibling.left_handle != TotkvrHandle((left_image.Handle()))) {
                continue;
            }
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
            runtime.CopyImage(left_image, *sibling.image, copies);
        }
    }
}

""".replace("\n", nl)
s = s.replace(anchor, code + anchor)
save(p, s)

# ---------------- pipeline_helper.h ----------------
p = "src/video_core/renderer_vulkan/pipeline_helper.h"
s, nl = load(p)
s = put(s, nl, """            guest_descriptor_queue.AddSampledImage(vk_image_view,
                                                   sampler.HandleFor(image_view, desc.is_depth));
""", """            if (TotkvrStereo::enabled && TotkvrStereo::segment == 1 && !TotkvrStereo::no_patch) [[unlikely]] {
                // TotK VR stereo: the right eye samples its own copy of an image drawn this frame.
                if (const u64 sibling = texture_cache.TotkvrSiblingSampled(image_view_id, desc.type);
                    sibling != 0) {
                    TotkvrStereo::image_patches.push_back(TotkvrStereo::ImagePatch{
                        .entry = static_cast<unsigned>(guest_descriptor_queue.UpdateCount() - 1),
                        .view = sibling,
                    });
                }
            }
""")
if "totkvr_stereo.h" not in s:
    s = put(s, nl, "#pragma once\n", "\n#include \"video_core/renderer_vulkan/totkvr_stereo.h\"\n")
save(p, s)

# ---------------- vk_graphics_pipeline.cpp ----------------
p = "src/video_core/renderer_vulkan/vk_graphics_pipeline.cpp"
s, nl = load(p)
s = swap(s, nl, """    uses_descriptor_buffer = !mesh_emulation && builder.CanUseDescriptorBuffer() &&
                             descriptor_buffer_ring.IsValid();
""", """    // TotK VR stereo: the right eye's descriptors are a second payload for push descriptors and
    // sets; descriptor buffers are not used while it is on.
    uses_descriptor_buffer = !mesh_emulation && !TotkvrStereo::enabled &&
                             builder.CanUseDescriptorBuffer() && descriptor_buffer_ring.IsValid();
""")
s = swap(s, nl, """        guest_descriptor_queue.Acquire(scheduler, num_descriptor_entries, uses_descriptor_buffer);
""", """        guest_descriptor_queue.Acquire(scheduler,
                                       TotkvrStereo::enabled ? num_descriptor_entries * 2
                                                             : num_descriptor_entries,
                                       uses_descriptor_buffer);
        TotkvrStereo::buffer_patches.clear();
        TotkvrStereo::image_patches.clear();
""", count=2)
s = swap(s, nl, """    bool update_descriptors = true;
    if (descriptor_set_layout && !uses_push_descriptor && !uses_descriptor_buffer) {
""", """    // TotK VR stereo: the right eye's copy of this draw's descriptors, with what it replaces.
    const void* totkvr_right_data = nullptr;
    if (TotkvrStereo::enabled && TotkvrStereo::segment == 1 && num_descriptor_entries != 0 &&
        (!TotkvrStereo::buffer_patches.empty() || !TotkvrStereo::image_patches.empty())) [[unlikely]] {
        DescriptorUpdateEntry* const right = guest_descriptor_queue.TotkvrClone(num_descriptor_entries);
        for (const auto& patch : TotkvrStereo::buffer_patches) {
            if (patch.entry < num_descriptor_entries) {
                right[patch.entry].buffer = VkDescriptorBufferInfo{
                    .buffer = reinterpret_cast<VkBuffer>(static_cast<uintptr_t>(patch.buffer)),
                    .offset = patch.offset,
                    .range = patch.size,
                };
                TotkvrStereo::patched_buffers.fetch_add(1, std::memory_order_relaxed);
            }
        }
        for (const auto& patch : TotkvrStereo::image_patches) {
            if (patch.entry < num_descriptor_entries) {
                right[patch.entry].image.imageView =
                    reinterpret_cast<VkImageView>(static_cast<uintptr_t>(patch.view));
                TotkvrStereo::patched_images.fetch_add(1, std::memory_order_relaxed);
            }
        }
        totkvr_right_data = right;
    }
    TotkvrStereo::buffer_patches.clear();
    TotkvrStereo::image_patches.clear();
    bool update_descriptors = true;
    if (descriptor_set_layout && !uses_push_descriptor && !uses_descriptor_buffer) {
""")
s = swap(s, nl, """    scheduler.Record([this, descriptor_data, bind_pipeline, update_descriptors,
                      descriptor_buffer_offset, descriptor_buffer_chunk, bind_descriptor_buffer,
                      rescaling_data = rescaling.Data(), is_rescaling, update_rescaling,
                      uses_render_area = render_area.uses_render_area,
                      render_area_data = render_area.words](vk::CommandBuffer cmdbuf) {
""", """    if (TotkvrStereo::enabled) {
        update_descriptors = true; // a replay leaves the right eye's set bound
    }
    scheduler.Record([this, left_descriptor_data = descriptor_data, totkvr_right_data, bind_pipeline,
                      update_descriptors,
                      descriptor_buffer_offset, descriptor_buffer_chunk, bind_descriptor_buffer,
                      rescaling_data = rescaling.Data(), is_rescaling, update_rescaling,
                      uses_render_area = render_area.uses_render_area,
                      render_area_data = render_area.words](vk::CommandBuffer cmdbuf) {
        const void* const descriptor_data =
            TotkvrStereo::right_eye && totkvr_right_data != nullptr ? totkvr_right_data
                                                                    : left_descriptor_data;
""")
save(p, s)

# ---------------- vk_rasterizer.cpp ----------------
p = "src/video_core/renderer_vulkan/vk_rasterizer.cpp"
s, nl = load(p)
s = swap(s, nl, """            if (totkvr_tag != 0 && before == 1) {
                scheduler.RequestOutsideRenderPassOperationContext(); // the left part's last pass ends here
            }
""", """            if (totkvr_tag != 0 && before == 1) {
                scheduler.RequestOutsideRenderPassOperationContext(); // the left part's last pass ends here
                if (TotkvrStereo::show) {
                    std::scoped_lock lock{texture_cache.mutex};
                    texture_cache.TotkvrShowSiblings();
                }
            }
            if (totkvr_tag == 0) {
                TotkvrStereo::LearnCamera();
            }
""")
s = swap(s, nl, """                         TotkvrStereo::replayed_draws.exchange(0), TotkvrStereo::skipped_passes.exchange(0));
""", """                         TotkvrStereo::replayed_draws.exchange(0), TotkvrStereo::skipped_passes.exchange(0));
                LOG_INFO(HW_GPU, "TotK VR stereo: camera block left {:#x} right {:#x}; {} right-eye blocks and {} "
                                 "right-eye images put into the replayed draws",
                         TotkvrStereo::left_cam, TotkvrStereo::right_cam,
                         TotkvrStereo::patched_buffers.exchange(0), TotkvrStereo::patched_images.exchange(0));
""")
save(p, s)
print("stage 2 edits done")
