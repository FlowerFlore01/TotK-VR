// TotK VR: read-only probe of the active OpenXR runtime. Prints what it supports so design
// choices (API version, graphics binding) come from the user's runtime, not from BetterVR.
#define XR_USE_PLATFORM_WIN32
#define XR_USE_GRAPHICS_API_D3D12
#define XR_USE_GRAPHICS_API_VULKAN
#include <windows.h>
#include <d3d12.h>
#include <unknwn.h>
#define VK_NO_PROTOTYPES
#include <vulkan/vulkan.h>
#include <openxr/openxr.h>
#include <openxr/openxr_platform.h>

#include <cstdio>
#include <string>
#include <vector>

static const char* R(XrResult r) {
    static char buf[64];
    std::snprintf(buf, sizeof(buf), "%d", static_cast<int>(r));
    return buf;
}

static bool TryCreate(XrVersion version, const std::vector<const char*>& exts, XrInstance& out) {
    XrInstanceCreateInfo ci{XR_TYPE_INSTANCE_CREATE_INFO};
    std::snprintf(ci.applicationInfo.applicationName, XR_MAX_APPLICATION_NAME_SIZE, "TotKVR xrprobe");
    std::snprintf(ci.applicationInfo.engineName, XR_MAX_ENGINE_NAME_SIZE, "TotKVR");
    ci.applicationInfo.apiVersion = version;
    ci.enabledExtensionCount = static_cast<uint32_t>(exts.size());
    ci.enabledExtensionNames = exts.data();
    const XrResult r = xrCreateInstance(&ci, &out);
    std::printf("xrCreateInstance(API %u.%u) -> %s\n", XR_VERSION_MAJOR(version),
                XR_VERSION_MINOR(version), R(r));
    return XR_SUCCEEDED(r);
}

int main() {
    uint32_t n = 0;
    if (XR_FAILED(xrEnumerateInstanceExtensionProperties(nullptr, 0, &n, nullptr))) {
        std::puts("No OpenXR runtime reachable.");
        return 1;
    }
    std::vector<XrExtensionProperties> props(n, {XR_TYPE_EXTENSION_PROPERTIES});
    xrEnumerateInstanceExtensionProperties(nullptr, n, &n, props.data());
    std::printf("Runtime extensions (%u):\n", n);
    bool d3d12 = false, vk1 = false, vk2 = false;
    for (const auto& p : props) {
        std::printf("  %s v%u\n", p.extensionName, p.extensionVersion);
        d3d12 |= std::string(p.extensionName) == XR_KHR_D3D12_ENABLE_EXTENSION_NAME;
        vk1 |= std::string(p.extensionName) == XR_KHR_VULKAN_ENABLE_EXTENSION_NAME;
        vk2 |= std::string(p.extensionName) == XR_KHR_VULKAN_ENABLE2_EXTENSION_NAME;
    }

    std::vector<const char*> exts;
    if (d3d12) exts.push_back(XR_KHR_D3D12_ENABLE_EXTENSION_NAME);
    if (vk1) exts.push_back(XR_KHR_VULKAN_ENABLE_EXTENSION_NAME);
    XrInstance instance = XR_NULL_HANDLE;
    if (!TryCreate(XR_API_VERSION_1_1, exts, instance) &&
        !TryCreate(XR_API_VERSION_1_0, exts, instance)) {
        return 1;
    }
    XrInstanceProperties ip{XR_TYPE_INSTANCE_PROPERTIES};
    xrGetInstanceProperties(instance, &ip);
    std::printf("Runtime: %s %u.%u.%u\n", ip.runtimeName, XR_VERSION_MAJOR(ip.runtimeVersion),
                XR_VERSION_MINOR(ip.runtimeVersion), XR_VERSION_PATCH(ip.runtimeVersion));

    XrSystemGetInfo sgi{XR_TYPE_SYSTEM_GET_INFO};
    sgi.formFactor = XR_FORM_FACTOR_HEAD_MOUNTED_DISPLAY;
    XrSystemId system = XR_NULL_SYSTEM_ID;
    XrResult r = xrGetSystem(instance, &sgi, &system);
    std::printf("xrGetSystem(HMD) -> %s\n", R(r));
    if (XR_SUCCEEDED(r)) {
        XrSystemProperties sp{XR_TYPE_SYSTEM_PROPERTIES};
        xrGetSystemProperties(instance, system, &sp);
        std::printf("System: %s, max layers %u, max swapchain %ux%u\n", sp.systemName,
                    sp.graphicsProperties.maxLayerCount, sp.graphicsProperties.maxSwapchainImageWidth,
                    sp.graphicsProperties.maxSwapchainImageHeight);
        uint32_t vc = 0;
        xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                          0, &vc, nullptr);
        std::vector<XrViewConfigurationView> views(vc, {XR_TYPE_VIEW_CONFIGURATION_VIEW});
        xrEnumerateViewConfigurationViews(instance, system, XR_VIEW_CONFIGURATION_TYPE_PRIMARY_STEREO,
                                          vc, &vc, views.data());
        for (uint32_t i = 0; i < vc; ++i) {
            std::printf("View %u: recommended %ux%u\n", i, views[i].recommendedImageRectWidth,
                        views[i].recommendedImageRectHeight);
        }
        if (d3d12) {
            PFN_xrGetD3D12GraphicsRequirementsKHR fn = nullptr;
            xrGetInstanceProcAddr(instance, "xrGetD3D12GraphicsRequirementsKHR",
                                  reinterpret_cast<PFN_xrVoidFunction*>(&fn));
            XrGraphicsRequirementsD3D12KHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_D3D12_KHR};
            r = fn ? fn(instance, system, &req) : XR_ERROR_FUNCTION_UNSUPPORTED;
            std::printf("D3D12 requirements -> %s: adapter LUID %08lx:%08lx, min feature level %#x\n",
                        R(r), req.adapterLuid.HighPart, req.adapterLuid.LowPart, req.minFeatureLevel);
        }
        if (vk1) {
            PFN_xrGetVulkanGraphicsRequirementsKHR fn = nullptr;
            PFN_xrGetVulkanInstanceExtensionsKHR ie = nullptr;
            PFN_xrGetVulkanDeviceExtensionsKHR de = nullptr;
            xrGetInstanceProcAddr(instance, "xrGetVulkanGraphicsRequirementsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&fn));
            xrGetInstanceProcAddr(instance, "xrGetVulkanInstanceExtensionsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&ie));
            xrGetInstanceProcAddr(instance, "xrGetVulkanDeviceExtensionsKHR", reinterpret_cast<PFN_xrVoidFunction*>(&de));
            XrGraphicsRequirementsVulkanKHR req{XR_TYPE_GRAPHICS_REQUIREMENTS_VULKAN_KHR};
            r = fn ? fn(instance, system, &req) : XR_ERROR_FUNCTION_UNSUPPORTED;
            std::printf("Vulkan requirements -> %s: API %u.%u to %u.%u\n", R(r),
                        XR_VERSION_MAJOR(req.minApiVersionSupported), XR_VERSION_MINOR(req.minApiVersionSupported),
                        XR_VERSION_MAJOR(req.maxApiVersionSupported), XR_VERSION_MINOR(req.maxApiVersionSupported));
            for (auto [name, f] : {std::pair{"instance", ie}, std::pair{"device", de}}) {
                uint32_t len = 0;
                if (f && XR_SUCCEEDED(f(instance, system, 0, &len, nullptr))) {
                    std::string s(len, '\0');
                    f(instance, system, len, &len, s.data());
                    std::printf("Vulkan %s extensions required: %s\n", name, s.c_str());
                }
            }
        }
    }
    xrDestroyInstance(instance);
    return 0;
}
