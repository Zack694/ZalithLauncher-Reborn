package org.lwjgl.sdl;

import org.lwjgl.PointerBuffer;
import org.lwjgl.system.FunctionProvider;
import org.lwjgl.system.JNI;
import org.lwjgl.system.MemoryStack;
import org.lwjgl.system.MemoryUtil;
import org.lwjgl.vulkan.KHRAndroidSurface;
import org.lwjgl.vulkan.KHRSurface;
import org.lwjgl.vulkan.VK;
import org.lwjgl.vulkan.VK10;
import org.lwjgl.vulkan.VkAllocationCallbacks;
import org.lwjgl.vulkan.VkAndroidSurfaceCreateInfoKHR;
import org.lwjgl.vulkan.VkInstance;
import org.lwjgl.vulkan.VkPhysicalDevice;

import javax.annotation.Nullable;
import java.nio.ByteBuffer;
import java.nio.LongBuffer;

public class SDLVulkan {

    public static final class Functions {
        public static final long Vulkan_LoadLibrary = 1L;
        public static final long Vulkan_GetVkGetInstanceProcAddr = 2L;
        public static final long Vulkan_UnloadLibrary = 3L;
        public static final long Vulkan_GetInstanceExtensions = 4L;
        public static final long Vulkan_CreateSurface = 5L;
        public static final long Vulkan_DestroySurface = 6L;
        public static final long Vulkan_GetPresentationSupport = 7L;

        private Functions() {}
    }

    private static final ByteBuffer EXT_KHR_SURFACE = MemoryUtil.memUTF8("VK_KHR_surface", true);
    private static final ByteBuffer EXT_KHR_ANDROID_SURFACE = MemoryUtil.memUTF8("VK_KHR_android_surface", true);
    private static final PointerBuffer REQUIRED_EXTENSIONS;

    static {
        REQUIRED_EXTENSIONS = MemoryUtil.memAllocPointer(2);
        REQUIRED_EXTENSIONS.put(0, MemoryUtil.memAddress(EXT_KHR_SURFACE));
        REQUIRED_EXTENSIONS.put(1, MemoryUtil.memAddress(EXT_KHR_ANDROID_SURFACE));
    }

    protected SDLVulkan() {
        throw new UnsupportedOperationException();
    }

    private static FunctionProvider ensureVulkanLoaded() {
        try {
            return VK.getFunctionProvider();
        } catch (IllegalStateException ignored) {
            try {
                VK.create();
                return VK.getFunctionProvider();
            } catch (Throwable t) {
                t.printStackTrace();
                return null;
            }
        }
    }

    public static boolean nSDL_Vulkan_LoadLibrary(long path) {
        FunctionProvider fp = ensureVulkanLoaded();
        if (fp == null) {
            return false;
        }
        long getInstanceProcAddr = fp.getFunctionAddress("vkGetInstanceProcAddr");
        if (getInstanceProcAddr == MemoryUtil.NULL) {
            return false;
        }
        try {
            System.loadLibrary("pojavexec");
            VK.getNativeWindowHandle();
        } catch (Throwable t) {
            t.printStackTrace();
        }
        return true;
    }

    public static boolean SDL_Vulkan_LoadLibrary(@Nullable ByteBuffer path) {
        return nSDL_Vulkan_LoadLibrary(MemoryUtil.memAddressSafe(path));
    }

    public static boolean SDL_Vulkan_LoadLibrary(@Nullable CharSequence path) {
        return nSDL_Vulkan_LoadLibrary(MemoryUtil.NULL);
    }

    public static long SDL_Vulkan_GetVkGetInstanceProcAddr() {
        FunctionProvider fp = ensureVulkanLoaded();
        if (fp == null) {
            return MemoryUtil.NULL;
        }
        return fp.getFunctionAddress("vkGetInstanceProcAddr");
    }

    public static void SDL_Vulkan_UnloadLibrary() {
        // Keep the Vulkan loader alive for the process lifetime on Android.
    }

    public static long nSDL_Vulkan_GetInstanceExtensions(long count) {
        if (count != MemoryUtil.NULL) {
            MemoryUtil.memPutInt(count, 2);
        }
        return REQUIRED_EXTENSIONS.address();
    }

    @Nullable
    public static PointerBuffer SDL_Vulkan_GetInstanceExtensions() {
        return REQUIRED_EXTENSIONS.duplicate();
    }

    private static long resolveAndroidWindow(long window) {
        try {
            System.loadLibrary("pojavexec");
            long nativeWin = VK.getNativeWindowHandle();
            if (nativeWin != MemoryUtil.NULL) {
                return nativeWin;
            }
        } catch (Throwable t) {
            t.printStackTrace();
        }
        return window;
    }

    public static boolean nSDL_Vulkan_CreateSurface(long window, long instance, long allocator, long surface) {
        FunctionProvider fp = ensureVulkanLoaded();
        if (fp == null || instance == MemoryUtil.NULL || surface == MemoryUtil.NULL) {
            return false;
        }
        long getInstanceProcAddr = fp.getFunctionAddress("vkGetInstanceProcAddr");
        if (getInstanceProcAddr == MemoryUtil.NULL) {
            return false;
        }
        try (MemoryStack stack = MemoryStack.stackPush()) {
            long createFn = JNI.callPPP(instance, MemoryUtil.memAddress(stack.ASCII("vkCreateAndroidSurfaceKHR")), getInstanceProcAddr);
            if (createFn == MemoryUtil.NULL) {
                System.err.println("SDLVulkan: vkCreateAndroidSurfaceKHR not found");
                return false;
            }
            long nativeWin = resolveAndroidWindow(window);
            if (nativeWin == MemoryUtil.NULL) {
                System.err.println("SDLVulkan: ANativeWindow handle is NULL");
                return false;
            }
            VkAndroidSurfaceCreateInfoKHR createInfo = VkAndroidSurfaceCreateInfoKHR.calloc(stack)
                .sType(KHRAndroidSurface.VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR)
                .window(nativeWin);
            int res = JNI.callPPPPI(instance, createInfo.address(), allocator, surface, createFn);
            if (res != VK10.VK_SUCCESS) {
                System.err.println("SDLVulkan: vkCreateAndroidSurfaceKHR failed with VkResult=" + res);
                return false;
            }
            return true;
        }
    }

    public static boolean SDL_Vulkan_CreateSurface(
        long window,
        VkInstance instance,
        @Nullable VkAllocationCallbacks allocator,
        LongBuffer surface
    ) {
        long nativeWin = resolveAndroidWindow(window);
        if (nativeWin == MemoryUtil.NULL) {
            System.err.println("SDLVulkan: ANativeWindow handle is NULL");
            return false;
        }
        try (MemoryStack stack = MemoryStack.stackPush()) {
            VkAndroidSurfaceCreateInfoKHR createInfo = VkAndroidSurfaceCreateInfoKHR.calloc(stack)
                .sType(KHRAndroidSurface.VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR)
                .window(nativeWin);
            int res = KHRAndroidSurface.vkCreateAndroidSurfaceKHR(instance, createInfo, allocator, surface);
            if (res != VK10.VK_SUCCESS) {
                System.err.println("SDLVulkan: vkCreateAndroidSurfaceKHR failed with VkResult=" + res);
                return false;
            }
            return true;
        }
    }

    public static boolean SDL_Vulkan_CreateSurface(
        long window,
        VkInstance instance,
        @Nullable VkAllocationCallbacks allocator,
        long[] surface
    ) {
        long nativeWin = resolveAndroidWindow(window);
        if (nativeWin == MemoryUtil.NULL) {
            System.err.println("SDLVulkan: ANativeWindow handle is NULL");
            return false;
        }
        try (MemoryStack stack = MemoryStack.stackPush()) {
            VkAndroidSurfaceCreateInfoKHR createInfo = VkAndroidSurfaceCreateInfoKHR.calloc(stack)
                .sType(KHRAndroidSurface.VK_STRUCTURE_TYPE_ANDROID_SURFACE_CREATE_INFO_KHR)
                .window(nativeWin);
            int res = KHRAndroidSurface.vkCreateAndroidSurfaceKHR(instance, createInfo, allocator, surface);
            if (res != VK10.VK_SUCCESS) {
                System.err.println("SDLVulkan: vkCreateAndroidSurfaceKHR failed with VkResult=" + res);
                return false;
            }
            return true;
        }
    }

    public static void nSDL_Vulkan_DestroySurface(long instance, long surface, long allocator) {
        FunctionProvider fp = ensureVulkanLoaded();
        if (fp == null || instance == MemoryUtil.NULL || surface == MemoryUtil.NULL) {
            return;
        }
        long getInstanceProcAddr = fp.getFunctionAddress("vkGetInstanceProcAddr");
        if (getInstanceProcAddr == MemoryUtil.NULL) {
            return;
        }
        try (MemoryStack stack = MemoryStack.stackPush()) {
            long destroyFn = JNI.callPPP(instance, MemoryUtil.memAddress(stack.ASCII("vkDestroySurfaceKHR")), getInstanceProcAddr);
            if (destroyFn != MemoryUtil.NULL) {
                JNI.callPJPV(instance, surface, allocator, destroyFn);
            }
        }
    }

    public static void SDL_Vulkan_DestroySurface(
        VkInstance instance,
        long surface,
        @Nullable VkAllocationCallbacks allocator
    ) {
        KHRSurface.vkDestroySurfaceKHR(instance, surface, allocator);
    }

    public static boolean nSDL_Vulkan_GetPresentationSupport(long instance, long physicalDevice, int queueFamilyIndex) {
        return true;
    }

    public static boolean SDL_Vulkan_GetPresentationSupport(
        VkInstance instance,
        VkPhysicalDevice physicalDevice,
        int queueFamilyIndex
    ) {
        return true;
    }
}
