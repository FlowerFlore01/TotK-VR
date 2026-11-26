// TotK VR: theater mode (milestone 2). Lichii's presented frame on a virtual screen in the headset.
//
// Frame path (BetterVR-style D3D12 interop, chosen 2026-11-13):
//   Lichii vkQueuePresentKHR (inside Lichii's submit lock)
//     -> our blit of the swapchain image into a shared texture (slot ring of 3), signal shared fence
//   XR thread (own D3D12 queue; never touches Lichii's VkQueue)
//     -> wait shared fence, copy latest slot into the OpenXR swapchain, submit a quad layer.
#pragma once

#ifndef VK_NO_PROTOTYPES
#define VK_NO_PROTOTYPES
#endif
#include <vulkan/vulkan.h>
#include <vulkan/vk_layer.h>

#include <cstdint>
#include <memory>

namespace totkvr {

class SceneSplit;

struct TheaterDeviceInfo {
    VkDevice device = VK_NULL_HANDLE;
    PFN_vkGetDeviceProcAddr gdpa = nullptr; // next layer's
    PFN_vkSetDeviceLoaderData set_loader_data = nullptr;
    VkPhysicalDeviceMemoryProperties memory_props{};
    uint8_t luid[VK_LUID_SIZE]{};
    bool luid_valid = false;
};

class Theater {
public:
    static std::unique_ptr<Theater> Create(const TheaterDeviceInfo& info);
    virtual ~Theater() = default;

    virtual void OnQueue(VkQueue queue, uint32_t family) = 0;
    virtual void OnSwapchainCreated(VkSwapchainKHR swapchain, const VkSwapchainCreateInfoKHR& ci) = 0;
    virtual void OnSwapchainImages(VkSwapchainKHR swapchain, uint32_t count, const VkImage* images) = 0;
    virtual void OnSwapchainDestroyed(VkSwapchainKHR swapchain) = 0;

    // Called from vkQueuePresentKHR while Lichii holds its queue submit lock.
    virtual VkResult Present(VkQueue queue, const VkPresentInfoKHR* info,
                             PFN_vkQueuePresentKHR next) = 0;

    // The 3D/UI split tracker (split.h), or null if it couldn't load. Owned by the theater.
    virtual SceneSplit* Split() = 0;
};

// True on the XR thread. Vulkan objects the OpenXR runtime creates from there are passed through.
bool IsXrThread();

} // namespace totkvr
