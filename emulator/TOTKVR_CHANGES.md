# TotK VR changes to Lichii

This folder is Lichii by zortos293 (https://github.com/zortos293/Lichii), modified for TotK VR in November 2026.
It is licensed under the GNU General Public License v3.0, the same as the original (see `LICENSE.txt`).

Base: upstream commit `9c9a1dfa56973c26fa1159f323c05e307496e17c` (2026-11-17).

The changes make the emulator draw the right eye itself for the TotK VR mod (stereo rendering, per-eye copies of
render targets and buffers, and the switches the mod's launcher sets).

## Changed files (modified 2026-11)

- `src/common/settings.cpp`, `src/common/settings.h`
- `src/core/arm/dynarmic/arm_dynarmic_64.cpp`
- `src/shader_recompiler/ir_opt/rescaling_pass.cpp`
- `src/video_core/buffer_cache/buffer_cache.h`, `buffer_cache_base.h`
- `src/video_core/engines/engine_upload.cpp`, `maxwell_3d.cpp`, `maxwell_dma.cpp`
- `src/video_core/gpu_split.cpp`
- `src/video_core/renderer_vulkan/blit_image.cpp`, `pipeline_helper.h`, `present/layer.cpp`, `present/lsfg_mipmaps.cpp`,
  `vk_buffer_cache.cpp`, `vk_buffer_cache.h`, `vk_frame_dump.cpp`, `vk_graphics_pipeline.cpp`, `vk_pipeline_cache.cpp`,
  `vk_rasterizer.cpp`, `vk_rasterizer.h`, `vk_scheduler.cpp`, `vk_scheduler.h`, `vk_texture_cache.cpp`,
  `vk_update_descriptor.h`
- `src/video_core/texture_cache/texture_cache.h`, `texture_cache_base.h`, `util.cpp`, `util.h`

## Added files

- `src/video_core/renderer_vulkan/totkvr_stereo.h` (the stereo rendering code)
- `totkvr_build.cmd` (build script)
- `totkvr_tools/` (development scripts; includes Khronos glslang, see `totkvr_tools/glslang/LICENSE.txt`)
