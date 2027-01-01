#define VK_NO_PROTOTYPES
#define VK_USE_PLATFORM_ANDROID_KHR

#include <vulkan/vulkan.h>
#include <android/log.h>
#include <android/native_window.h>
#include <dlfcn.h>
#include <pthread.h>
#include <stdbool.h>
#include <stdint.h>
#include <string.h>

#include "environ/environ.h"

#define LOG_TAG "VkRecorderBridge"
#define LOGI(...) __android_log_print(ANDROID_LOG_INFO, LOG_TAG, __VA_ARGS__)
#define LOGW(...) __android_log_print(ANDROID_LOG_WARN, LOG_TAG, __VA_ARGS__)
#define LOGE(...) __android_log_print(ANDROID_LOG_ERROR, LOG_TAG, __VA_ARGS__)

#define EXTERNAL_API __attribute__((visibility("default"), used))

extern int vk_recorder_is_handoff_pending(void);
extern int vk_recorder_get_req_seq(void);
extern void vk_recorder_set_done_seq(int seq);
extern void vk_recorder_set_active(int active);

static PFN_vkGetInstanceProcAddr g_real_vkGetInstanceProcAddr = NULL;
static PFN_vkGetDeviceProcAddr g_real_vkGetDeviceProcAddr = NULL;

static PFN_vkCreateAndroidSurfaceKHR g_real_vkCreateAndroidSurfaceKHR = NULL;
static PFN_vkDestroySurfaceKHR g_real_vkDestroySurfaceKHR = NULL;
static PFN_vkGetPhysicalDeviceSurfaceSupportKHR g_real_vkGetPhysicalDeviceSurfaceSupportKHR = NULL;
static PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR g_real_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = NULL;
static PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR g_real_vkGetPhysicalDeviceSurfaceCapabilities2KHR = NULL;
static PFN_vkGetPhysicalDeviceSurfaceFormatsKHR g_real_vkGetPhysicalDeviceSurfaceFormatsKHR = NULL;
static PFN_vkGetPhysicalDeviceSurfaceFormats2KHR g_real_vkGetPhysicalDeviceSurfaceFormats2KHR = NULL;
static PFN_vkGetPhysicalDeviceSurfacePresentModesKHR g_real_vkGetPhysicalDeviceSurfacePresentModesKHR = NULL;

static PFN_vkCreateSwapchainKHR g_real_vkCreateSwapchainKHR = NULL;
static PFN_vkDestroySwapchainKHR g_real_vkDestroySwapchainKHR = NULL;
static PFN_vkAcquireNextImageKHR g_real_vkAcquireNextImageKHR = NULL;
static PFN_vkAcquireNextImage2KHR g_real_vkAcquireNextImage2KHR = NULL;
static PFN_vkQueuePresentKHR g_real_vkQueuePresentKHR = NULL;
static PFN_vkDeviceWaitIdle g_real_vkDeviceWaitIdle = NULL;

static pthread_mutex_t g_lock = PTHREAD_MUTEX_INITIALIZER;

typedef struct {
    VkInstance instance;
    VkSurfaceKHR app_surface;
    VkSurfaceKHR real_surface;
    ANativeWindow* bound_window;
    VkDevice device;
    VkSwapchainKHR active_swapchain;
    VkSwapchainKHR pre_destroyed_swapchain;
    bool has_surface;
} VkSurfaceState;

static VkSurfaceState g_state = {0};

EXTERNAL_API void vk_recorder_bridge_init(void* real_vulkan_handle) {
    if (!real_vulkan_handle) {
        LOGE("vk_recorder_bridge_init called with NULL handle");
        return;
    }
    PFN_vkGetInstanceProcAddr gipa =
        (PFN_vkGetInstanceProcAddr) dlsym(real_vulkan_handle, "vkGetInstanceProcAddr");
    if (!gipa) {
        LOGE("Failed to resolve vkGetInstanceProcAddr from real Vulkan handle");
        return;
    }
    pthread_mutex_lock(&g_lock);
    g_real_vkGetInstanceProcAddr = gipa;
    pthread_mutex_unlock(&g_lock);
    LOGI("Initialized with real vkGetInstanceProcAddr=%p", (void*) gipa);
}

static void resolve_instance_procs_locked(VkInstance instance) {
    if (!g_real_vkGetInstanceProcAddr || instance == VK_NULL_HANDLE) return;
    if (!g_real_vkCreateAndroidSurfaceKHR)
        g_real_vkCreateAndroidSurfaceKHR = (PFN_vkCreateAndroidSurfaceKHR)
            g_real_vkGetInstanceProcAddr(instance, "vkCreateAndroidSurfaceKHR");
    if (!g_real_vkDestroySurfaceKHR)
        g_real_vkDestroySurfaceKHR = (PFN_vkDestroySurfaceKHR)
            g_real_vkGetInstanceProcAddr(instance, "vkDestroySurfaceKHR");
    if (!g_real_vkGetPhysicalDeviceSurfaceSupportKHR)
        g_real_vkGetPhysicalDeviceSurfaceSupportKHR = (PFN_vkGetPhysicalDeviceSurfaceSupportKHR)
            g_real_vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceSupportKHR");
    if (!g_real_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
        g_real_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR)
            g_real_vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR");
    if (!g_real_vkGetPhysicalDeviceSurfaceCapabilities2KHR)
        g_real_vkGetPhysicalDeviceSurfaceCapabilities2KHR = (PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR)
            g_real_vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceCapabilities2KHR");
    if (!g_real_vkGetPhysicalDeviceSurfaceFormatsKHR)
        g_real_vkGetPhysicalDeviceSurfaceFormatsKHR = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR)
            g_real_vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceFormatsKHR");
    if (!g_real_vkGetPhysicalDeviceSurfaceFormats2KHR)
        g_real_vkGetPhysicalDeviceSurfaceFormats2KHR = (PFN_vkGetPhysicalDeviceSurfaceFormats2KHR)
            g_real_vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfaceFormats2KHR");
    if (!g_real_vkGetPhysicalDeviceSurfacePresentModesKHR)
        g_real_vkGetPhysicalDeviceSurfacePresentModesKHR = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR)
            g_real_vkGetInstanceProcAddr(instance, "vkGetPhysicalDeviceSurfacePresentModesKHR");
    if (!g_real_vkGetDeviceProcAddr)
        g_real_vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr)
            g_real_vkGetInstanceProcAddr(instance, "vkGetDeviceProcAddr");
    if (!g_real_vkDeviceWaitIdle)
        g_real_vkDeviceWaitIdle = (PFN_vkDeviceWaitIdle)
            g_real_vkGetInstanceProcAddr(instance, "vkDeviceWaitIdle");
}

static void resolve_device_procs_locked(VkDevice device) {
    if (!g_real_vkGetDeviceProcAddr || device == VK_NULL_HANDLE) return;
    PFN_vkDeviceWaitIdle dwi = (PFN_vkDeviceWaitIdle)
        g_real_vkGetDeviceProcAddr(device, "vkDeviceWaitIdle");
    if (dwi) g_real_vkDeviceWaitIdle = dwi;

    PFN_vkCreateSwapchainKHR csc = (PFN_vkCreateSwapchainKHR)
        g_real_vkGetDeviceProcAddr(device, "vkCreateSwapchainKHR");
    if (csc) g_real_vkCreateSwapchainKHR = csc;

    PFN_vkDestroySwapchainKHR dsc = (PFN_vkDestroySwapchainKHR)
        g_real_vkGetDeviceProcAddr(device, "vkDestroySwapchainKHR");
    if (dsc) g_real_vkDestroySwapchainKHR = dsc;

    PFN_vkAcquireNextImageKHR ani = (PFN_vkAcquireNextImageKHR)
        g_real_vkGetDeviceProcAddr(device, "vkAcquireNextImageKHR");
    if (ani) g_real_vkAcquireNextImageKHR = ani;

    PFN_vkAcquireNextImage2KHR ani2 = (PFN_vkAcquireNextImage2KHR)
        g_real_vkGetDeviceProcAddr(device, "vkAcquireNextImage2KHR");
    if (ani2) g_real_vkAcquireNextImage2KHR = ani2;

    PFN_vkQueuePresentKHR qp = (PFN_vkQueuePresentKHR)
        g_real_vkGetDeviceProcAddr(device, "vkQueuePresentKHR");
    if (qp) g_real_vkQueuePresentKHR = qp;
}

static void maybe_handoff_surface_locked(void) {
    if (!g_state.has_surface) return;
    if (!vk_recorder_is_handoff_pending()) return;

    int req_seq = vk_recorder_get_req_seq();
    ANativeWindow* target = pojav_environ ? pojav_environ->pojavWindow : NULL;
    if (target == NULL) {
        return;
    }
    if (target == g_state.bound_window) {
        vk_recorder_set_done_seq(req_seq);
        return;
    }

    LOGI("Performing Vulkan surface handoff: oldWin=%p -> newWin=%p (seq=%d)",
         (void*) g_state.bound_window, (void*) target, req_seq);

    if (g_state.device != VK_NULL_HANDLE && g_real_vkDeviceWaitIdle != NULL) {
        g_real_vkDeviceWaitIdle(g_state.device);
    }

    if (g_state.active_swapchain != VK_NULL_HANDLE &&
        g_state.device != VK_NULL_HANDLE &&
        g_real_vkDestroySwapchainKHR != NULL) {
        g_real_vkDestroySwapchainKHR(g_state.device, g_state.active_swapchain, NULL);
        g_state.pre_destroyed_swapchain = g_state.active_swapchain;
        g_state.active_swapchain = VK_NULL_HANDLE;
    }

    if (g_state.real_surface != VK_NULL_HANDLE &&
        g_state.instance != VK_NULL_HANDLE &&
        g_real_vkDestroySurfaceKHR != NULL) {
        g_real_vkDestroySurfaceKHR(g_state.instance, g_state.real_surface, NULL);
        g_state.real_surface = VK_NULL_HANDLE;
    }

    if (g_state.bound_window != NULL) {
        ANativeWindow_release(g_state.bound_window);
        g_state.bound_window = NULL;
    }

    ANativeWindow_acquire(target);
    VkAndroidSurfaceCreateInfoKHR ci;
    memset(&ci, 0, sizeof(ci));
    ci.sType = VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR;
    ci.window = target;

    VkSurfaceKHR new_surface = VK_NULL_HANDLE;
    VkResult res = g_real_vkCreateAndroidSurfaceKHR(g_state.instance, &ci, NULL, &new_surface);
    if (res == VK_SUCCESS && new_surface != VK_NULL_HANDLE) {
        g_state.real_surface = new_surface;
        g_state.bound_window = target;
        LOGI("Vulkan surface handoff complete: newSurface=0x%llx",
             (unsigned long long) new_surface);
    } else {
        ANativeWindow_release(target);
        LOGE("vkCreateAndroidSurfaceKHR failed during handoff: VkResult=%d", res);
    }

    vk_recorder_set_done_seq(req_seq);
}

static VkSurfaceKHR map_surface_for_query(VkSurfaceKHR surface) {
    pthread_mutex_lock(&g_lock);
    VkSurfaceKHR mapped = surface;
    if (g_state.has_surface && surface == g_state.app_surface) {
        maybe_handoff_surface_locked();
        if (g_state.real_surface != VK_NULL_HANDLE) {
            mapped = g_state.real_surface;
        }
    }
    pthread_mutex_unlock(&g_lock);
    return mapped;
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkCreateAndroidSurfaceKHR(
    VkInstance instance,
    const VkAndroidSurfaceCreateInfoKHR* pCreateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkSurfaceKHR* pSurface
) {
    pthread_mutex_lock(&g_lock);
    resolve_instance_procs_locked(instance);
    PFN_vkCreateAndroidSurfaceKHR real_fn = g_real_vkCreateAndroidSurfaceKHR;
    pthread_mutex_unlock(&g_lock);

    if (!real_fn) return VK_ERROR_EXTENSION_NOT_PRESENT;

    VkResult res = real_fn(instance, pCreateInfo, pAllocator, pSurface);
    if (res == VK_SUCCESS && pSurface && *pSurface != VK_NULL_HANDLE && pCreateInfo && pCreateInfo->window) {
        pthread_mutex_lock(&g_lock);
        if (g_state.bound_window != NULL) {
            ANativeWindow_release(g_state.bound_window);
        }
        g_state.instance = instance;
        g_state.app_surface = *pSurface;
        g_state.real_surface = *pSurface;
        g_state.bound_window = pCreateInfo->window;
        ANativeWindow_acquire(g_state.bound_window);
        g_state.has_surface = true;
        vk_recorder_set_done_seq(vk_recorder_get_req_seq());
        vk_recorder_set_active(1);
        pthread_mutex_unlock(&g_lock);
        LOGI("Tracked Android VkSurfaceKHR=0x%llx on window=%p",
             (unsigned long long) *pSurface, (void*) pCreateInfo->window);
    }
    return res;
}

static VKAPI_ATTR void VKAPI_CALL hook_vkDestroySurfaceKHR(
    VkInstance instance,
    VkSurfaceKHR surface,
    const VkAllocationCallbacks* pAllocator
) {
    pthread_mutex_lock(&g_lock);
    resolve_instance_procs_locked(instance);
    PFN_vkDestroySurfaceKHR real_fn = g_real_vkDestroySurfaceKHR;
    VkSurfaceKHR target_surface = surface;
    if (g_state.has_surface && surface == g_state.app_surface) {
        target_surface = g_state.real_surface;
        if (g_state.bound_window != NULL) {
            ANativeWindow_release(g_state.bound_window);
            g_state.bound_window = NULL;
        }
        g_state.app_surface = VK_NULL_HANDLE;
        g_state.real_surface = VK_NULL_HANDLE;
        g_state.active_swapchain = VK_NULL_HANDLE;
        g_state.pre_destroyed_swapchain = VK_NULL_HANDLE;
        g_state.has_surface = false;
        vk_recorder_set_active(0);
    }
    pthread_mutex_unlock(&g_lock);

    if (real_fn && target_surface != VK_NULL_HANDLE) {
        real_fn(instance, target_surface, pAllocator);
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkGetPhysicalDeviceSurfaceSupportKHR(
    VkPhysicalDevice physicalDevice,
    uint32_t queueFamilyIndex,
    VkSurfaceKHR surface,
    VkBool32* pSupported
) {
    VkSurfaceKHR real_surface = map_surface_for_query(surface);
    return g_real_vkGetPhysicalDeviceSurfaceSupportKHR(
        physicalDevice, queueFamilyIndex, real_surface, pSupported);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
    VkPhysicalDevice physicalDevice,
    VkSurfaceKHR surface,
    VkSurfaceCapabilitiesKHR* pSurfaceCapabilities
) {
    VkSurfaceKHR real_surface = map_surface_for_query(surface);
    return g_real_vkGetPhysicalDeviceSurfaceCapabilitiesKHR(
        physicalDevice, real_surface, pSurfaceCapabilities);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkGetPhysicalDeviceSurfaceCapabilities2KHR(
    VkPhysicalDevice physicalDevice,
    const VkPhysicalDeviceSurfaceInfo2KHR* pSurfaceInfo,
    VkSurfaceCapabilities2KHR* pSurfaceCapabilities
) {
    if (!pSurfaceInfo) {
        return g_real_vkGetPhysicalDeviceSurfaceCapabilities2KHR(
            physicalDevice, pSurfaceInfo, pSurfaceCapabilities);
    }
    VkPhysicalDeviceSurfaceInfo2KHR patched = *pSurfaceInfo;
    patched.surface = map_surface_for_query(patched.surface);
    return g_real_vkGetPhysicalDeviceSurfaceCapabilities2KHR(
        physicalDevice, &patched, pSurfaceCapabilities);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkGetPhysicalDeviceSurfaceFormatsKHR(
    VkPhysicalDevice physicalDevice,
    VkSurfaceKHR surface,
    uint32_t* pSurfaceFormatCount,
    VkSurfaceFormatKHR* pSurfaceFormats
) {
    VkSurfaceKHR real_surface = map_surface_for_query(surface);
    return g_real_vkGetPhysicalDeviceSurfaceFormatsKHR(
        physicalDevice, real_surface, pSurfaceFormatCount, pSurfaceFormats);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkGetPhysicalDeviceSurfaceFormats2KHR(
    VkPhysicalDevice physicalDevice,
    const VkPhysicalDeviceSurfaceInfo2KHR* pSurfaceInfo,
    uint32_t* pSurfaceFormatCount,
    VkSurfaceFormat2KHR* pSurfaceFormats
) {
    if (!pSurfaceInfo) {
        return g_real_vkGetPhysicalDeviceSurfaceFormats2KHR(
            physicalDevice, pSurfaceInfo, pSurfaceFormatCount, pSurfaceFormats);
    }
    VkPhysicalDeviceSurfaceInfo2KHR patched = *pSurfaceInfo;
    patched.surface = map_surface_for_query(patched.surface);
    return g_real_vkGetPhysicalDeviceSurfaceFormats2KHR(
        physicalDevice, &patched, pSurfaceFormatCount, pSurfaceFormats);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkGetPhysicalDeviceSurfacePresentModesKHR(
    VkPhysicalDevice physicalDevice,
    VkSurfaceKHR surface,
    uint32_t* pPresentModeCount,
    VkPresentModeKHR* pPresentModes
) {
    VkSurfaceKHR real_surface = map_surface_for_query(surface);
    return g_real_vkGetPhysicalDeviceSurfacePresentModesKHR(
        physicalDevice, real_surface, pPresentModeCount, pPresentModes);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkCreateSwapchainKHR(
    VkDevice device,
    const VkSwapchainCreateInfoKHR* pCreateInfo,
    const VkAllocationCallbacks* pAllocator,
    VkSwapchainKHR* pSwapchain
) {
    pthread_mutex_lock(&g_lock);
    resolve_device_procs_locked(device);
    PFN_vkCreateSwapchainKHR real_fn = g_real_vkCreateSwapchainKHR;
    VkSwapchainCreateInfoKHR patched;
    const VkSwapchainCreateInfoKHR* use_info = pCreateInfo;
    bool tracked = false;

    if (pCreateInfo && g_state.has_surface && pCreateInfo->surface == g_state.app_surface) {
        tracked = true;
        maybe_handoff_surface_locked();
        patched = *pCreateInfo;
        if (g_state.real_surface != VK_NULL_HANDLE) {
            patched.surface = g_state.real_surface;
        }
        if (patched.oldSwapchain != VK_NULL_HANDLE &&
            patched.oldSwapchain == g_state.pre_destroyed_swapchain) {
            patched.oldSwapchain = VK_NULL_HANDLE;
        }
        use_info = &patched;
    }
    pthread_mutex_unlock(&g_lock);

    if (!real_fn) return VK_ERROR_EXTENSION_NOT_PRESENT;

    VkResult res = real_fn(device, use_info, pAllocator, pSwapchain);
    if (res == VK_SUCCESS && tracked && pSwapchain && *pSwapchain != VK_NULL_HANDLE) {
        pthread_mutex_lock(&g_lock);
        g_state.device = device;
        g_state.active_swapchain = *pSwapchain;
        pthread_mutex_unlock(&g_lock);
    }
    return res;
}

static VKAPI_ATTR void VKAPI_CALL hook_vkDestroySwapchainKHR(
    VkDevice device,
    VkSwapchainKHR swapchain,
    const VkAllocationCallbacks* pAllocator
) {
    pthread_mutex_lock(&g_lock);
    resolve_device_procs_locked(device);
    PFN_vkDestroySwapchainKHR real_fn = g_real_vkDestroySwapchainKHR;
    if (swapchain != VK_NULL_HANDLE && swapchain == g_state.pre_destroyed_swapchain) {
        g_state.pre_destroyed_swapchain = VK_NULL_HANDLE;
        pthread_mutex_unlock(&g_lock);
        return;
    }
    if (swapchain != VK_NULL_HANDLE && swapchain == g_state.active_swapchain) {
        g_state.active_swapchain = VK_NULL_HANDLE;
    }
    pthread_mutex_unlock(&g_lock);

    if (real_fn && swapchain != VK_NULL_HANDLE) {
        real_fn(device, swapchain, pAllocator);
    }
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkAcquireNextImageKHR(
    VkDevice device,
    VkSwapchainKHR swapchain,
    uint64_t timeout,
    VkSemaphore semaphore,
    VkFence fence,
    uint32_t* pImageIndex
) {
    if (__builtin_expect(vk_recorder_is_handoff_pending() != 0, 0)) {
        return VK_ERROR_OUT_OF_DATE_KHR;
    }
    return g_real_vkAcquireNextImageKHR(device, swapchain, timeout, semaphore, fence, pImageIndex);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkAcquireNextImage2KHR(
    VkDevice device,
    const VkAcquireNextImageInfoKHR* pAcquireInfo,
    uint32_t* pImageIndex
) {
    if (__builtin_expect(vk_recorder_is_handoff_pending() != 0, 0)) {
        return VK_ERROR_OUT_OF_DATE_KHR;
    }
    return g_real_vkAcquireNextImage2KHR(device, pAcquireInfo, pImageIndex);
}

static VKAPI_ATTR VkResult VKAPI_CALL hook_vkQueuePresentKHR(
    VkQueue queue,
    const VkPresentInfoKHR* pPresentInfo
) {
    VkResult res = g_real_vkQueuePresentKHR(queue, pPresentInfo);
    if (__builtin_expect(vk_recorder_is_handoff_pending() != 0, 0)) {
        if (pPresentInfo && pPresentInfo->pResults) {
            for (uint32_t i = 0; i < pPresentInfo->swapchainCount; i++) {
                pPresentInfo->pResults[i] = VK_ERROR_OUT_OF_DATE_KHR;
            }
        }
        return VK_ERROR_OUT_OF_DATE_KHR;
    }
    return res;
}

static VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL hook_vkGetDeviceProcAddr(
    VkDevice device,
    const char* pName
) {
    if (!g_real_vkGetDeviceProcAddr || !pName) return NULL;
    PFN_vkVoidFunction real_fn = g_real_vkGetDeviceProcAddr(device, pName);
    if (!real_fn) return NULL;

    if (strcmp(pName, "vkCreateSwapchainKHR") == 0) {
        g_real_vkCreateSwapchainKHR = (PFN_vkCreateSwapchainKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkCreateSwapchainKHR;
    }
    if (strcmp(pName, "vkDestroySwapchainKHR") == 0) {
        g_real_vkDestroySwapchainKHR = (PFN_vkDestroySwapchainKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkDestroySwapchainKHR;
    }
    if (strcmp(pName, "vkAcquireNextImageKHR") == 0) {
        g_real_vkAcquireNextImageKHR = (PFN_vkAcquireNextImageKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkAcquireNextImageKHR;
    }
    if (strcmp(pName, "vkAcquireNextImage2KHR") == 0) {
        g_real_vkAcquireNextImage2KHR = (PFN_vkAcquireNextImage2KHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkAcquireNextImage2KHR;
    }
    if (strcmp(pName, "vkQueuePresentKHR") == 0) {
        g_real_vkQueuePresentKHR = (PFN_vkQueuePresentKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkQueuePresentKHR;
    }
    if (strcmp(pName, "vkDeviceWaitIdle") == 0) {
        g_real_vkDeviceWaitIdle = (PFN_vkDeviceWaitIdle) real_fn;
        return real_fn;
    }

    return real_fn;
}

EXTERNAL_API VKAPI_ATTR PFN_vkVoidFunction VKAPI_CALL vkGetInstanceProcAddr(
    VkInstance instance,
    const char* pName
) {
    if (!g_real_vkGetInstanceProcAddr || !pName) return NULL;
    PFN_vkVoidFunction real_fn = g_real_vkGetInstanceProcAddr(instance, pName);
    if (!real_fn) return NULL;

    if (strcmp(pName, "vkGetInstanceProcAddr") == 0) {
        return (PFN_vkVoidFunction) vkGetInstanceProcAddr;
    }
    if (strcmp(pName, "vkGetDeviceProcAddr") == 0) {
        g_real_vkGetDeviceProcAddr = (PFN_vkGetDeviceProcAddr) real_fn;
        return (PFN_vkVoidFunction) hook_vkGetDeviceProcAddr;
    }
    if (strcmp(pName, "vkCreateAndroidSurfaceKHR") == 0) {
        g_real_vkCreateAndroidSurfaceKHR = (PFN_vkCreateAndroidSurfaceKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkCreateAndroidSurfaceKHR;
    }
    if (strcmp(pName, "vkDestroySurfaceKHR") == 0) {
        g_real_vkDestroySurfaceKHR = (PFN_vkDestroySurfaceKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkDestroySurfaceKHR;
    }
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceSupportKHR") == 0) {
        g_real_vkGetPhysicalDeviceSurfaceSupportKHR = (PFN_vkGetPhysicalDeviceSurfaceSupportKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkGetPhysicalDeviceSurfaceSupportKHR;
    }
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceCapabilitiesKHR") == 0) {
        g_real_vkGetPhysicalDeviceSurfaceCapabilitiesKHR = (PFN_vkGetPhysicalDeviceSurfaceCapabilitiesKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkGetPhysicalDeviceSurfaceCapabilitiesKHR;
    }
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceCapabilities2KHR") == 0) {
        g_real_vkGetPhysicalDeviceSurfaceCapabilities2KHR = (PFN_vkGetPhysicalDeviceSurfaceCapabilities2KHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkGetPhysicalDeviceSurfaceCapabilities2KHR;
    }
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceFormatsKHR") == 0) {
        g_real_vkGetPhysicalDeviceSurfaceFormatsKHR = (PFN_vkGetPhysicalDeviceSurfaceFormatsKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkGetPhysicalDeviceSurfaceFormatsKHR;
    }
    if (strcmp(pName, "vkGetPhysicalDeviceSurfaceFormats2KHR") == 0) {
        g_real_vkGetPhysicalDeviceSurfaceFormats2KHR = (PFN_vkGetPhysicalDeviceSurfaceFormats2KHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkGetPhysicalDeviceSurfaceFormats2KHR;
    }
    if (strcmp(pName, "vkGetPhysicalDeviceSurfacePresentModesKHR") == 0) {
        g_real_vkGetPhysicalDeviceSurfacePresentModesKHR = (PFN_vkGetPhysicalDeviceSurfacePresentModesKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkGetPhysicalDeviceSurfacePresentModesKHR;
    }
    if (strcmp(pName, "vkCreateSwapchainKHR") == 0) {
        g_real_vkCreateSwapchainKHR = (PFN_vkCreateSwapchainKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkCreateSwapchainKHR;
    }
    if (strcmp(pName, "vkDestroySwapchainKHR") == 0) {
        g_real_vkDestroySwapchainKHR = (PFN_vkDestroySwapchainKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkDestroySwapchainKHR;
    }
    if (strcmp(pName, "vkAcquireNextImageKHR") == 0) {
        g_real_vkAcquireNextImageKHR = (PFN_vkAcquireNextImageKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkAcquireNextImageKHR;
    }
    if (strcmp(pName, "vkAcquireNextImage2KHR") == 0) {
        g_real_vkAcquireNextImage2KHR = (PFN_vkAcquireNextImage2KHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkAcquireNextImage2KHR;
    }
    if (strcmp(pName, "vkQueuePresentKHR") == 0) {
        g_real_vkQueuePresentKHR = (PFN_vkQueuePresentKHR) real_fn;
        return (PFN_vkVoidFunction) hook_vkQueuePresentKHR;
    }
    if (strcmp(pName, "vkDeviceWaitIdle") == 0) {
        g_real_vkDeviceWaitIdle = (PFN_vkDeviceWaitIdle) real_fn;
        return real_fn;
    }

    return real_fn;
}
