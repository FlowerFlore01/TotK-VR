// TotK VR: Vulkan layer loaded into lichii.exe.
//
// Structure follows BetterVR's layer (BetterVR loads into an unmodified Cemu the same way).
// Version facts come from Lichii build 160, not BetterVR:
//   - Lichii's rendering instance requests VK_API_VERSION_1_3 (vulkan_wrapper.cpp:483).
//     This layer never changes what Lichii requests.
//   - Lichii creates instances in 3 places: the renderer, Qt device enumeration
//     (qt_common/util/vk.cpp:44) and the startup check (yuzu/startup_checks.cpp:34).
//   - Lichii's render device is the one that enables VK_KHR_swapchain. Only that device gets VR.
//   - Lichii's swapchain usage is COLOR_ATTACHMENT | TRANSFER_DST (vk_swapchain.cpp:374); we add
//     TRANSFER_SRC so the frame can be copied to the headset.
//   - Lichii does not enable VK_KHR_external_memory_win32 / external_semaphore_win32; we add them
//     for the D3D12 interop. It does enable timelineSemaphore, which the interop needs.

#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_WIN32_KHR
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <atomic>
#include <chrono>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

#include "lichii_config.h"
#include "log.h"
#include "split.h"

#include "theater.h"

namespace {

using totkvr::Theater;

constexpr std::string_view kTag = "Layer";

template <typename T>
void* Key(T handle) {
    // Dispatchable handles start with the loader's dispatch table pointer. A VkInstance shares it
    // with its VkPhysicalDevices, and a VkDevice shares it with its VkQueues.
    return *reinterpret_cast<void**>(handle);
}

struct InstanceData {
    VkInstance instance = VK_NULL_HANDLE;
    PFN_vkGetInstanceProcAddr gipa = nullptr;
    PFN_vkDestroyInstance destroy = nullptr;
    PFN_vkGetPhysicalDeviceProperties get_props = nullptr;
    PFN_vkGetPhysicalDeviceProperties2 get_props2 = nullptr;
    PFN_vkGetPhysicalDeviceMemoryProperties get_mem_props = nullptr;
    PFN_vkEnumerateDeviceExtensionProperties enum_dev_exts = nullptr;
    PFN_vkCreateWin32SurfaceKHR create_win32_surface = nullptr;
};

struct DeviceData {
    VkDevice device = VK_NULL_HANDLE;
    PFN_vkGetDeviceProcAddr gdpa = nullptr;
    PFN_vkDestroyDevice destroy = nullptr;
    PFN_vkQueuePresentKHR present = nullptr;
    PFN_vkCreateSwapchainKHR create_swapchain = nullptr;
    PFN_vkDestroySwapchainKHR destroy_swapchain = nullptr;
    PFN_vkGetSwapchainImagesKHR get_swapchain_images = nullptr;
    PFN_vkGetDeviceQueue get_queue = nullptr;
    PFN_vkGetDeviceQueue2 get_queue2 = nullptr;
    // 3D/UI split tracking (split.h); hooked only when the theater/split exists.
    PFN_vkCreateImage create_image = nullptr;
    PFN_vkDestroyImage destroy_image = nullptr;
    PFN_vkCreateImageView create_view = nullptr;
    PFN_vkDestroyImageView destroy_view = nullptr;
    PFN_vkCreateFramebuffer create_fb = nullptr;
    PFN_vkDestroyFramebuffer destroy_fb = nullptr;
    PFN_vkCreateRenderPass create_rp = nullptr;
    PFN_vkCreateRenderPass2 create_rp2 = nullptr;
    PFN_vkCreateRenderPass2 create_rp2_khr = nullptr;
    PFN_vkDestroyRenderPass destroy_rp = nullptr;
    PFN_vkQueueSubmit queue_submit = nullptr;
    PFN_vkQueueSubmit2 queue_submit2 = nullptr;
    PFN_vkQueueSubmit2 queue_submit2_khr = nullptr;
    PFN_vkBeginCommandBuffer begin_cmd = nullptr;
    totkvr::SceneSplit* split = nullptr; // owned by the theater
    std::string gpu_name;
    std::unique_ptr<Theater> theater;
};

std::mutex g_mutex;
std::unordered_map<void*, InstanceData> g_instances;
std::unordered_map<void*, DeviceData> g_devices;
std::atomic<HWND> g_last_window{nullptr};
std::once_flag g_init_once;

std::string VersionString(uint32_t v) {
    return std::format("{}.{}.{}", VK_API_VERSION_MAJOR(v), VK_API_VERSION_MINOR(v),
                       VK_API_VERSION_PATCH(v));
}

std::string WindowTitle(HWND hwnd) {
    if (!hwnd) {
        return "(no window)";
    }
    std::wstring buf(512, L'\0');
    const int n = GetWindowTextW(hwnd, buf.data(), static_cast<int>(buf.size()));
    buf.resize(n > 0 ? static_cast<size_t>(n) : 0);
    return totkvr::ToUtf8(buf);
}

void InitOnce() {
    std::call_once(g_init_once, [] {
        // The launcher sets TOTKVR_LOG. Fallback: next to this DLL.
        std::wstring path(32768, L'\0');
        DWORD n = GetEnvironmentVariableW(L"TOTKVR_LOG", path.data(), static_cast<DWORD>(path.size()));
        if (n == 0 || n >= path.size()) {
            HMODULE self = nullptr;
            GetModuleHandleExW(GET_MODULE_HANDLE_EX_FLAG_FROM_ADDRESS |
                                   GET_MODULE_HANDLE_EX_FLAG_UNCHANGED_REFCOUNT,
                               reinterpret_cast<LPCWSTR>(&InitOnce), &self);
            n = GetModuleFileNameW(self, path.data(), static_cast<DWORD>(path.size()));
            path.resize(n);
            path = (std::filesystem::path(path).parent_path() / L"TotKVR_layer_log.txt").native();
        } else {
            path.resize(n);
        }
        totkvr::log::Init(path, false, false);

        std::wstring exe(32768, L'\0');
        exe.resize(GetModuleFileNameW(nullptr, exe.data(), static_cast<DWORD>(exe.size())));
    });
}

// Reads the Add-ons tab. Returns true if "TotK VR" is checked (VR allowed).
bool AddonEnabled() {
    const auto user_dir = totkvr::LichiiUserDir(totkvr::ExeDir());
    const auto ini = totkvr::QtIni::Load(totkvr::QtConfigPath(user_dir));
    const auto st = totkvr::ReadAddonState(ini, totkvr::kTotKTitleId, totkvr::kModName);
    if (!st.config_found) {
        totkvr::log::Warn(kTag, "Could not read {}", totkvr::ToUtf8(totkvr::QtConfigPath(user_dir)));
        return false;
    }
    return !st.disabled;
}

bool HasExtension(const VkDeviceCreateInfo* ci, const char* name) {
    for (uint32_t i = 0; i < ci->enabledExtensionCount; ++i) {
        if (std::strcmp(ci->ppEnabledExtensionNames[i], name) == 0) {
            return true;
        }
    }
    return false;
}

bool TimelineSemaphoreEnabled(const VkDeviceCreateInfo* ci) {
    for (auto* s = static_cast<const VkBaseInStructure*>(ci->pNext); s; s = s->pNext) {
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_VULKAN_1_2_FEATURES &&
            reinterpret_cast<const VkPhysicalDeviceVulkan12Features*>(s)->timelineSemaphore) {
            return true;
        }
        if (s->sType == VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_TIMELINE_SEMAPHORE_FEATURES &&
            reinterpret_cast<const VkPhysicalDeviceTimelineSemaphoreFeatures*>(s)->timelineSemaphore) {
            return true;
        }
    }
    return false;
}

// ---------------------------------------------------------------------------------------------
// Instance
// ---------------------------------------------------------------------------------------------

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateInstance(const VkInstanceCreateInfo* pCreateInfo,
                                                      const VkAllocationCallbacks* pAllocator,
                                                      VkInstance* pInstance) {
    InitOnce();

    auto* chain = reinterpret_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(pCreateInfo->pNext));
    while (chain && !(chain->sType == VK_STRUCTURE_TYPE_LOADER_INSTANCE_CREATE_INFO &&
                      chain->function == VK_LAYER_LINK_INFO)) {
        chain = reinterpret_cast<VkLayerInstanceCreateInfo*>(const_cast<void*>(chain->pNext));
    }
    if (!chain) {
        totkvr::log::Error(kTag, "vkCreateInstance: loader link info missing");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const PFN_vkGetInstanceProcAddr next_gipa = chain->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    chain->u.pLayerInfo = chain->u.pLayerInfo->pNext;

    const auto next_create =
        reinterpret_cast<PFN_vkCreateInstance>(next_gipa(VK_NULL_HANDLE, "vkCreateInstance"));
    const VkResult result = next_create(pCreateInfo, pAllocator, pInstance);

    if (result != VK_SUCCESS) {
        return result;
    }

    InstanceData d;
    d.instance = *pInstance;
    d.gipa = next_gipa;
    auto load = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(next_gipa(*pInstance, name));
    };
    load(d.destroy, "vkDestroyInstance");
    load(d.get_props, "vkGetPhysicalDeviceProperties");
    load(d.get_props2, "vkGetPhysicalDeviceProperties2");
    load(d.get_mem_props, "vkGetPhysicalDeviceMemoryProperties");
    load(d.enum_dev_exts, "vkEnumerateDeviceExtensionProperties");
    load(d.create_win32_surface, "vkCreateWin32SurfaceKHR");

    std::scoped_lock lock{g_mutex};
    g_instances[Key(*pInstance)] = d;
    return result;
}

VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyInstance(VkInstance instance,
                                                   const VkAllocationCallbacks* pAllocator) {
    if (!instance) {
        return;
    }
    PFN_vkDestroyInstance destroy = nullptr;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_instances.find(Key(instance));
        if (it == g_instances.end()) {
            return;
        }
        destroy = it->second.destroy;
        g_instances.erase(it);
    }
    destroy(instance, pAllocator);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateWin32SurfaceKHR(
    VkInstance instance, const VkWin32SurfaceCreateInfoKHR* pCreateInfo,
    const VkAllocationCallbacks* pAllocator, VkSurfaceKHR* pSurface) {
    PFN_vkCreateWin32SurfaceKHR next = nullptr;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_instances.find(Key(instance));
        if (it != g_instances.end()) {
            next = it->second.create_win32_surface;
        }
    }
    if (!next) {
        return VK_ERROR_EXTENSION_NOT_PRESENT;
    }
    const VkResult result = next(instance, pCreateInfo, pAllocator, pSurface);
    if (result == VK_SUCCESS) {
        g_last_window = pCreateInfo->hwnd;
    }
    return result;
}

// ---------------------------------------------------------------------------------------------
// Device
// ---------------------------------------------------------------------------------------------

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateDevice(VkPhysicalDevice physicalDevice,
                                                    const VkDeviceCreateInfo* pCreateInfo,
                                                    const VkAllocationCallbacks* pAllocator,
                                                    VkDevice* pDevice) {
    VkLayerDeviceCreateInfo* link = nullptr;
    PFN_vkSetDeviceLoaderData set_loader_data = nullptr;
    for (auto* c = reinterpret_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(pCreateInfo->pNext));
         c; c = reinterpret_cast<VkLayerDeviceCreateInfo*>(const_cast<void*>(c->pNext))) {
        if (c->sType != VK_STRUCTURE_TYPE_LOADER_DEVICE_CREATE_INFO) {
            continue;
        }
        if (c->function == VK_LAYER_LINK_INFO && !link) {
            link = c;
        } else if (c->function == VK_LOADER_DATA_CALLBACK) {
            set_loader_data = c->u.pfnSetDeviceLoaderData;
        }
    }
    if (!link) {
        totkvr::log::Error(kTag, "vkCreateDevice: loader link info missing");
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    const PFN_vkGetInstanceProcAddr next_gipa = link->u.pLayerInfo->pfnNextGetInstanceProcAddr;
    const PFN_vkGetDeviceProcAddr next_gdpa = link->u.pLayerInfo->pfnNextGetDeviceProcAddr;
    link->u.pLayerInfo = link->u.pLayerInfo->pNext;

    InstanceData inst;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_instances.find(Key(physicalDevice));
        if (it == g_instances.end()) {
            totkvr::log::Error(kTag, "vkCreateDevice: unknown instance");
            return VK_ERROR_INITIALIZATION_FAILED;
        }
        inst = it->second;
    }

    VkPhysicalDeviceIDProperties id_props{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_ID_PROPERTIES};
    VkPhysicalDeviceProperties2 props2{VK_STRUCTURE_TYPE_PHYSICAL_DEVICE_PROPERTIES_2, &id_props};
    if (inst.get_props2) {
        inst.get_props2(physicalDevice, &props2);
    } else if (inst.get_props) {
        inst.get_props(physicalDevice, &props2.properties);
    }
    const VkPhysicalDeviceProperties& props = props2.properties;

    // Decide on VR for this device: Lichii's render device (it presents), add-on checked,
    // and the GPU supports what the D3D12 interop needs.
    const bool is_render_device = HasExtension(pCreateInfo, VK_KHR_SWAPCHAIN_EXTENSION_NAME);
    bool want_vr = is_render_device && !totkvr::IsXrThread() && set_loader_data;
    std::vector<const char*> exts(pCreateInfo->ppEnabledExtensionNames,
                                  pCreateInfo->ppEnabledExtensionNames + pCreateInfo->enabledExtensionCount);
    if (want_vr) {
        want_vr = AddonEnabled();
    }
    if (want_vr && !TimelineSemaphoreEnabled(pCreateInfo)) {
        totkvr::log::Warn(kTag, "Lichii did not enable timeline semaphores; theater mode off");
        want_vr = false;
    }
    if (want_vr) {
        uint32_t n = 0;
        inst.enum_dev_exts(physicalDevice, nullptr, &n, nullptr);
        std::vector<VkExtensionProperties> avail(n);
        inst.enum_dev_exts(physicalDevice, nullptr, &n, avail.data());
        for (const char* needed : {VK_KHR_EXTERNAL_MEMORY_WIN32_EXTENSION_NAME,
                                   VK_KHR_EXTERNAL_SEMAPHORE_WIN32_EXTENSION_NAME}) {
            bool supported = false;
            for (const auto& e : avail) {
                supported |= std::strcmp(e.extensionName, needed) == 0;
            }
            if (!supported) {
                totkvr::log::Warn(kTag, "GPU lacks {}; theater mode off", needed);
                want_vr = false;
            } else if (!HasExtension(pCreateInfo, needed)) {
                exts.push_back(needed);
            }
        }
    }
    VkDeviceCreateInfo ci = *pCreateInfo;
    if (want_vr) {
        ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
        ci.ppEnabledExtensionNames = exts.data();
    }

    const auto next_create =
        reinterpret_cast<PFN_vkCreateDevice>(next_gipa(inst.instance, "vkCreateDevice"));
    VkResult result = next_create(physicalDevice, &ci, pAllocator, pDevice);
    if (result != VK_SUCCESS && want_vr) {
        totkvr::log::Warn(kTag, "vkCreateDevice with interop extensions failed ({}); retrying as Lichii asked",
                          static_cast<int>(result));
        want_vr = false;
        result = next_create(physicalDevice, pCreateInfo, pAllocator, pDevice);
    }
    if (result != VK_SUCCESS) {
        return result;
    }

    DeviceData d;
    d.device = *pDevice;
    d.gdpa = next_gdpa;
    auto load = [&](auto& fn, const char* name) {
        fn = reinterpret_cast<std::remove_reference_t<decltype(fn)>>(next_gdpa(*pDevice, name));
    };
    load(d.destroy, "vkDestroyDevice");
    load(d.present, "vkQueuePresentKHR");
    load(d.create_swapchain, "vkCreateSwapchainKHR");
    load(d.destroy_swapchain, "vkDestroySwapchainKHR");
    load(d.get_swapchain_images, "vkGetSwapchainImagesKHR");
    load(d.get_queue, "vkGetDeviceQueue");
    load(d.get_queue2, "vkGetDeviceQueue2");
    load(d.create_image, "vkCreateImage");
    load(d.destroy_image, "vkDestroyImage");
    load(d.create_view, "vkCreateImageView");
    load(d.destroy_view, "vkDestroyImageView");
    load(d.create_fb, "vkCreateFramebuffer");
    load(d.destroy_fb, "vkDestroyFramebuffer");
    load(d.create_rp, "vkCreateRenderPass");
    load(d.create_rp2, "vkCreateRenderPass2");
    load(d.create_rp2_khr, "vkCreateRenderPass2KHR");
    load(d.destroy_rp, "vkDestroyRenderPass");
    load(d.queue_submit, "vkQueueSubmit");
    load(d.queue_submit2, "vkQueueSubmit2");
    load(d.queue_submit2_khr, "vkQueueSubmit2KHR");
    load(d.begin_cmd, "vkBeginCommandBuffer");
    d.gpu_name = props.deviceName;

    if (want_vr) {
        totkvr::TheaterDeviceInfo ti;
        ti.device = *pDevice;
        ti.gdpa = next_gdpa;
        ti.set_loader_data = set_loader_data;
        if (inst.get_mem_props) {
            inst.get_mem_props(physicalDevice, &ti.memory_props);
        }
        std::memcpy(ti.luid, id_props.deviceLUID, VK_LUID_SIZE);
        ti.luid_valid = id_props.deviceLUIDValid == VK_TRUE;
        d.theater = Theater::Create(ti);
        d.split = d.theater ? d.theater->Split() : nullptr;
    }

    std::scoped_lock lock{g_mutex};
    g_devices[Key(*pDevice)] = std::move(d);
    return result;
}

VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyDevice(VkDevice device,
                                                 const VkAllocationCallbacks* pAllocator) {
    if (!device) {
        return;
    }
    DeviceData d;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_devices.find(Key(device));
        if (it == g_devices.end()) {
            return;
        }
        d = std::move(it->second);
        g_devices.erase(it);
    }
    d.theater.reset(); // stops the XR thread and frees our objects before the device goes away
    d.destroy(device, pAllocator);
}

// Looks up a device's data under the lock and returns a pointer (map nodes are stable).
DeviceData* FindDevice(void* key) {
    std::scoped_lock lock{g_mutex};
    const auto it = g_devices.find(key);
    return it == g_devices.end() ? nullptr : &it->second;
}

VKAPI_ATTR void VKAPI_CALL Layer_vkGetDeviceQueue(VkDevice device, uint32_t family, uint32_t index,
                                                  VkQueue* pQueue) {
    DeviceData* d = FindDevice(Key(device));
    if (!d) {
        return;
    }
    d->get_queue(device, family, index, pQueue);
    if (d->theater && *pQueue) {
        d->theater->OnQueue(*pQueue, family);
    }
}

VKAPI_ATTR void VKAPI_CALL Layer_vkGetDeviceQueue2(VkDevice device, const VkDeviceQueueInfo2* pInfo,
                                                   VkQueue* pQueue) {
    DeviceData* d = FindDevice(Key(device));
    if (!d) {
        return;
    }
    d->get_queue2(device, pInfo, pQueue);
    if (d->theater && *pQueue) {
        d->theater->OnQueue(*pQueue, pInfo->queueFamilyIndex);
    }
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateSwapchainKHR(VkDevice device,
                                                          const VkSwapchainCreateInfoKHR* pCreateInfo,
                                                          const VkAllocationCallbacks* pAllocator,
                                                          VkSwapchainKHR* pSwapchain) {
    DeviceData* d = FindDevice(Key(device));
    if (!d) {
        return VK_ERROR_DEVICE_LOST;
    }
    if (!d->theater) {
        return d->create_swapchain(device, pCreateInfo, pAllocator, pSwapchain);
    }
    VkSwapchainCreateInfoKHR ci = *pCreateInfo;
    ci.imageUsage |= VK_IMAGE_USAGE_TRANSFER_SRC_BIT; // so the frame can be copied to the headset
    VkResult r = d->create_swapchain(device, &ci, pAllocator, pSwapchain);
    if (r != VK_SUCCESS) {
        totkvr::log::Warn(kTag, "Swapchain with TRANSFER_SRC failed ({}); using Lichii's settings",
                          static_cast<int>(r));
        ci = *pCreateInfo;
        r = d->create_swapchain(device, &ci, pAllocator, pSwapchain);
    }
    if (r == VK_SUCCESS) {
        d->theater->OnSwapchainCreated(*pSwapchain, ci);
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL Layer_vkDestroySwapchainKHR(VkDevice device, VkSwapchainKHR swapchain,
                                                       const VkAllocationCallbacks* pAllocator) {
    DeviceData* d = FindDevice(Key(device));
    if (!d) {
        return;
    }
    if (d->theater && swapchain) {
        d->theater->OnSwapchainDestroyed(swapchain);
    }
    d->destroy_swapchain(device, swapchain, pAllocator);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkGetSwapchainImagesKHR(VkDevice device, VkSwapchainKHR swapchain,
                                                             uint32_t* pCount, VkImage* pImages) {
    DeviceData* d = FindDevice(Key(device));
    if (!d) {
        return VK_ERROR_DEVICE_LOST;
    }
    const VkResult r = d->get_swapchain_images(device, swapchain, pCount, pImages);
    if (d->theater && pImages && r == VK_SUCCESS) {
        d->theater->OnSwapchainImages(swapchain, *pCount, pImages);
    }
    return r;
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkQueuePresentKHR(VkQueue queue,
                                                       const VkPresentInfoKHR* pPresentInfo) {
    PFN_vkQueuePresentKHR next = nullptr;
    Theater* theater = nullptr;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_devices.find(Key(queue));
        if (it == g_devices.end()) {
            return VK_ERROR_DEVICE_LOST;
        }
        DeviceData& d = it->second;
        next = d.present;
        theater = d.theater.get();
    }
    return theater ? theater->Present(queue, pPresentInfo, next) : next(queue, pPresentInfo);
}

// ---------------------------------------------------------------------------------------------
// 3D/UI split tracking (split.h). Hooked only when the split exists.
// ---------------------------------------------------------------------------------------------

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateImage(VkDevice device, const VkImageCreateInfo* ci,
                                                   const VkAllocationCallbacks* a, VkImage* out) {
    DeviceData* d = FindDevice(Key(device));
    const VkResult r = d->create_image(device, ci, a, out);
    if (r == VK_SUCCESS && d->split) {
        d->split->OnImage(*out, *ci);
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyImage(VkDevice device, VkImage image, const VkAllocationCallbacks* a) {
    DeviceData* d = FindDevice(Key(device));
    if (d->split && image) {
        d->split->OnImageDestroyed(image);
    }
    d->destroy_image(device, image, a);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateImageView(VkDevice device, const VkImageViewCreateInfo* ci,
                                                       const VkAllocationCallbacks* a, VkImageView* out) {
    DeviceData* d = FindDevice(Key(device));
    const VkResult r = d->create_view(device, ci, a, out);
    if (r == VK_SUCCESS && d->split) {
        d->split->OnView(*out, *ci);
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyImageView(VkDevice device, VkImageView view,
                                                    const VkAllocationCallbacks* a) {
    DeviceData* d = FindDevice(Key(device));
    if (d->split && view) {
        d->split->OnViewDestroyed(view);
    }
    d->destroy_view(device, view, a);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateFramebuffer(VkDevice device, const VkFramebufferCreateInfo* ci,
                                                         const VkAllocationCallbacks* a, VkFramebuffer* out) {
    DeviceData* d = FindDevice(Key(device));
    const VkResult r = d->create_fb(device, ci, a, out);
    if (r == VK_SUCCESS && d->split) {
        d->split->OnFramebuffer(*out, *ci);
    }
    return r;
}

VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyFramebuffer(VkDevice device, VkFramebuffer fb,
                                                      const VkAllocationCallbacks* a) {
    DeviceData* d = FindDevice(Key(device));
    if (d->split && fb) {
        d->split->OnFramebufferDestroyed(fb);
    }
    d->destroy_fb(device, fb, a);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateRenderPass(VkDevice device, const VkRenderPassCreateInfo* ci,
                                                        const VkAllocationCallbacks* a, VkRenderPass* out) {
    DeviceData* d = FindDevice(Key(device));
    return d->split ? d->split->CreateRenderPass(ci, a, out, d->create_rp) : d->create_rp(device, ci, a, out);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateRenderPass2(VkDevice device, const VkRenderPassCreateInfo2* ci,
                                                         const VkAllocationCallbacks* a, VkRenderPass* out) {
    DeviceData* d = FindDevice(Key(device));
    return d->split ? d->split->CreateRenderPass2(ci, a, out, d->create_rp2) : d->create_rp2(device, ci, a, out);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkCreateRenderPass2KHR(VkDevice device, const VkRenderPassCreateInfo2* ci,
                                                            const VkAllocationCallbacks* a, VkRenderPass* out) {
    DeviceData* d = FindDevice(Key(device));
    return d->split ? d->split->CreateRenderPass2(ci, a, out, d->create_rp2_khr)
                    : d->create_rp2_khr(device, ci, a, out);
}

VKAPI_ATTR void VKAPI_CALL Layer_vkDestroyRenderPass(VkDevice device, VkRenderPass rp,
                                                     const VkAllocationCallbacks* a) {
    DeviceData* d = FindDevice(Key(device));
    if (d->split && rp) {
        d->split->OnRenderPassDestroyed(rp);
    }
    d->destroy_rp(device, rp, a);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkBeginCommandBuffer(VkCommandBuffer cmd,
                                                         const VkCommandBufferBeginInfo* info) {
    DeviceData* d = FindDevice(Key(cmd));
    d->split->OnBeginCommandBuffer(cmd);
    return d->begin_cmd(cmd, info);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkQueueSubmit(VkQueue queue, uint32_t count, const VkSubmitInfo* submits,
                                                   VkFence fence) {
    DeviceData* d = FindDevice(Key(queue));
    d->split->OnSubmit(count, submits); // queue order = GPU order (pairs markers with presents)
    return d->queue_submit(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkQueueSubmit2(VkQueue queue, uint32_t count, const VkSubmitInfo2* submits,
                                                    VkFence fence) {
    DeviceData* d = FindDevice(Key(queue));
    d->split->OnSubmit2(count, submits);
    return d->queue_submit2(queue, count, submits, fence);
}

VKAPI_ATTR VkResult VKAPI_CALL Layer_vkQueueSubmit2KHR(VkQueue queue, uint32_t count,
                                                       const VkSubmitInfo2* submits, VkFence fence) {
    DeviceData* d = FindDevice(Key(queue));
    d->split->OnSubmit2(count, submits);
    return d->queue_submit2_khr(queue, count, submits, fence);
}

VKAPI_ATTR void VKAPI_CALL Layer_vkCmdBeginRenderPass(VkCommandBuffer cmd, const VkRenderPassBeginInfo* info,
                                                      VkSubpassContents contents) {
    FindDevice(Key(cmd))->split->CmdBeginRenderPass(cmd, info, contents);
}

VKAPI_ATTR void VKAPI_CALL Layer_vkCmdEndRenderPass(VkCommandBuffer cmd) {
    FindDevice(Key(cmd))->split->CmdEndRenderPass(cmd);
}

VKAPI_ATTR void VKAPI_CALL Layer_vkCmdClearAttachments(VkCommandBuffer cmd, uint32_t count,
                                                       const VkClearAttachment* atts, uint32_t rect_count,
                                                       const VkClearRect* rects) {
    FindDevice(Key(cmd))->split->CmdClearAttachments(cmd, count, atts, rect_count, rects);
}

// ---------------------------------------------------------------------------------------------
// Proc addr
// ---------------------------------------------------------------------------------------------

#define TOTKVR_HOOK(fn)                                           \
    if (std::strcmp(pName, #fn) == 0) {                           \
        return reinterpret_cast<PFN_vkVoidFunction>(&Layer_##fn); \
    }

} // namespace

extern "C" {

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Layer_vkGetDeviceProcAddr(VkDevice device, const char* pName);

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Layer_vkGetInstanceProcAddr(VkInstance instance,
                                                                     const char* pName) {
    TOTKVR_HOOK(vkGetInstanceProcAddr)
    TOTKVR_HOOK(vkCreateInstance)
    TOTKVR_HOOK(vkDestroyInstance)
    TOTKVR_HOOK(vkCreateDevice)
    TOTKVR_HOOK(vkGetDeviceProcAddr)
    TOTKVR_HOOK(vkDestroyDevice)
    TOTKVR_HOOK(vkGetDeviceQueue)
    TOTKVR_HOOK(vkGetDeviceQueue2)
    TOTKVR_HOOK(vkQueuePresentKHR)
    TOTKVR_HOOK(vkCreateSwapchainKHR)
    TOTKVR_HOOK(vkDestroySwapchainKHR)
    TOTKVR_HOOK(vkGetSwapchainImagesKHR)
    if (!instance) {
        return nullptr;
    }
    PFN_vkGetInstanceProcAddr next = nullptr;
    bool has_win32_surface = false;
    {
        std::scoped_lock lock{g_mutex};
        const auto it = g_instances.find(Key(instance));
        if (it == g_instances.end()) {
            return nullptr;
        }
        next = it->second.gipa;
        has_win32_surface = it->second.create_win32_surface != nullptr;
    }
    if (has_win32_surface && std::strcmp(pName, "vkCreateWin32SurfaceKHR") == 0) {
        return reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCreateWin32SurfaceKHR);
    }
    return next(instance, pName);
}

VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL Layer_vkGetDeviceProcAddr(VkDevice device,
                                                                   const char* pName) {
    TOTKVR_HOOK(vkGetDeviceProcAddr)
    TOTKVR_HOOK(vkDestroyDevice)
    TOTKVR_HOOK(vkGetDeviceQueue)
    DeviceData* d = FindDevice(Key(device));
    if (!d) {
        return nullptr;
    }
    // Hook these only when the next layer provides them (i.e. the extension/version is enabled).
    struct Hook {
        const char* name;
        void* next;
        PFN_vkVoidFunction ours;
    };
    const Hook hooks[] = {
        {"vkGetDeviceQueue2", reinterpret_cast<void*>(d->get_queue2),
         reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkGetDeviceQueue2)},
        {"vkQueuePresentKHR", reinterpret_cast<void*>(d->present),
         reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkQueuePresentKHR)},
        {"vkCreateSwapchainKHR", reinterpret_cast<void*>(d->create_swapchain),
         reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCreateSwapchainKHR)},
        {"vkDestroySwapchainKHR", reinterpret_cast<void*>(d->destroy_swapchain),
         reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkDestroySwapchainKHR)},
        {"vkGetSwapchainImagesKHR", reinterpret_cast<void*>(d->get_swapchain_images),
         reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkGetSwapchainImagesKHR)},
    };
    for (const Hook& h : hooks) {
        if (std::strcmp(pName, h.name) == 0) {
            return h.next ? h.ours : nullptr;
        }
    }
    if (d->split) {
        const Hook split_hooks[] = {
            {"vkCreateImage", reinterpret_cast<void*>(d->create_image),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCreateImage)},
            {"vkDestroyImage", reinterpret_cast<void*>(d->destroy_image),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkDestroyImage)},
            {"vkCreateImageView", reinterpret_cast<void*>(d->create_view),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCreateImageView)},
            {"vkDestroyImageView", reinterpret_cast<void*>(d->destroy_view),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkDestroyImageView)},
            {"vkCreateFramebuffer", reinterpret_cast<void*>(d->create_fb),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCreateFramebuffer)},
            {"vkDestroyFramebuffer", reinterpret_cast<void*>(d->destroy_fb),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkDestroyFramebuffer)},
            {"vkCreateRenderPass", reinterpret_cast<void*>(d->create_rp),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCreateRenderPass)},
            {"vkCreateRenderPass2", reinterpret_cast<void*>(d->create_rp2),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCreateRenderPass2)},
            {"vkCreateRenderPass2KHR", reinterpret_cast<void*>(d->create_rp2_khr),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCreateRenderPass2KHR)},
            {"vkDestroyRenderPass", reinterpret_cast<void*>(d->destroy_rp),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkDestroyRenderPass)},
            {"vkBeginCommandBuffer", reinterpret_cast<void*>(d->begin_cmd),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkBeginCommandBuffer)},
            {"vkQueueSubmit", reinterpret_cast<void*>(d->queue_submit),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkQueueSubmit)},
            {"vkQueueSubmit2", reinterpret_cast<void*>(d->queue_submit2),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkQueueSubmit2)},
            {"vkQueueSubmit2KHR", reinterpret_cast<void*>(d->queue_submit2_khr),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkQueueSubmit2KHR)},
            {"vkCmdBeginRenderPass", reinterpret_cast<void*>(1),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCmdBeginRenderPass)},
            {"vkCmdEndRenderPass", reinterpret_cast<void*>(1),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCmdEndRenderPass)},
            {"vkCmdClearAttachments", reinterpret_cast<void*>(1),
             reinterpret_cast<PFN_vkVoidFunction>(&Layer_vkCmdClearAttachments)},
        };
        for (const Hook& h : split_hooks) {
            if (std::strcmp(pName, h.name) == 0) {
                return h.next ? h.ours : nullptr;
            }
        }
    }
    return d->gdpa(device, pName);
}

VKAPI_ATTR VkResult VKAPI_CALL
vkNegotiateLoaderLayerInterfaceVersion(VkNegotiateLayerInterface* pVersionStruct) {
    if (!pVersionStruct || pVersionStruct->sType != LAYER_NEGOTIATE_INTERFACE_STRUCT) {
        return VK_ERROR_INITIALIZATION_FAILED;
    }
    if (pVersionStruct->loaderLayerInterfaceVersion >= 2) {
        pVersionStruct->loaderLayerInterfaceVersion = 2;
        pVersionStruct->pfnGetInstanceProcAddr = Layer_vkGetInstanceProcAddr;
        pVersionStruct->pfnGetDeviceProcAddr = Layer_vkGetDeviceProcAddr;
        pVersionStruct->pfnGetPhysicalDeviceProcAddr = nullptr;
    }
    return VK_SUCCESS;
}

} // extern "C"
