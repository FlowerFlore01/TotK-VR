# stereo5c.py: test filter and a log for the right-eye sampled images, by the left image's width and height.
# EDEN_TOTKVR_STEREO_SKIPIMG=<w>x<h>[,<w>x<h>...]: images of these sizes keep the left image in the right pass.
# EDEN_TOTKVR_STEREO_ONLYIMG=<w>x<h>[,...]: only images of these sizes get their right-eye copy.
import io
P = 'C:/Users/Owner/Downloads/lichii-src-split/src/video_core/texture_cache/texture_cache.h'
text = io.open(P, encoding='utf-8', newline='').read()
nl = '\r\n' if '\r\n' in text else '\n'
old = ('        if (TotkvrValidSibling(id) == nullptr) {\n            return 0;\n        }\n'
       '        ImageView* const view = TotkvrSiblingViewFor(id, false);\n').replace('\n', nl)
new = ('        if (TotkvrValidSibling(id) == nullptr) {\n            return 0;\n        }\n'
       '        {\n'
       '            const ImageInfo& totkvr_info = slot_images[slot_image_views[id].image_id].info;\n'
       '            const std::string size = fmt::format("{}x{}", totkvr_info.size.width, totkvr_info.size.height);\n'
       '            static const auto list = [](const char* name) {\n'
       '                const char* const value = std::getenv(name);\n'
       '                return std::string(value != nullptr ? value : "");\n'
       '            };\n'
       '            static const std::string skip = "," + list("EDEN_TOTKVR_STEREO_SKIPIMG") + ",";\n'
       '            static const std::string only = "," + list("EDEN_TOTKVR_STEREO_ONLYIMG") + ",";\n'
       '            static std::unordered_map<std::string, u32> seen;\n'
       '            const std::string key = fmt::format("{} depth {} levels {} layers {} format {} view type {}", size,\n'
       '                                                totkvr_info.size.depth, totkvr_info.resources.levels,\n'
       '                                                totkvr_info.resources.layers,\n'
       '                                                static_cast<u32>(totkvr_info.format),\n'
       '                                                static_cast<u32>(slot_image_views[id].type));\n'
       '            if (++seen[key] == 1 && seen.size() <= 120) {\n'
       '                LOG_INFO(HW_GPU, "TotK VR stereo: right-eye copy sampled: {} gpu {:#x}", key,\n'
       '                         slot_images[slot_image_views[id].image_id].gpu_addr);\n'
       '            }\n'
       '            if (skip.size() > 2 && skip.find("," + size + ",") != std::string::npos) {\n'
       '                return 0;\n'
       '            }\n'
       '            if (only.size() > 2 && only.find("," + size + ",") == std::string::npos) {\n'
       '                return 0;\n'
       '            }\n'
       '        }\n'
       '        ImageView* const view = TotkvrSiblingViewFor(id, false);\n').replace('\n', nl)
assert text.count(old) == 1
io.open(P, 'w', encoding='utf-8', newline='').write(text.replace(old, new))
print('ok')
