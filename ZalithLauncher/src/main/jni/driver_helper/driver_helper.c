//
// Created by Vera-Firefly on 17.01.2025.
// Upgraded with ZL2 custom Vulkan driver diagnostics & loader support.
//
#include <EGL/egl.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stdio.h>
#include <string.h>
#include <stdlib.h>
#include <dlfcn.h>
#include <android/dlext.h>
#include "nsbypass.h"
#include "GL/gl.h"

#define DEFAULT_DRIVER_LIB "libvulkan_freedreno.so"

static char g_driver_error[256];

static void setDriverError(const char* fmt, ...) {
    va_list args;
    va_start(args, fmt);
    vsnprintf(g_driver_error, sizeof(g_driver_error), fmt, args);
    va_end(args);
}

const char* getCustomDriverError(void) {
    return g_driver_error;
}

#ifdef ADRENO_POSSIBLE

static bool checkDriverGpuFamily(const char* vendor, const char* renderer, const char* gpu_family) {
    if (!vendor || !renderer)
        return false;
    if (gpu_family && strcmp(gpu_family, "mali") == 0)
        return strcmp(vendor, "ARM") == 0 && strstr(renderer, "Mali") != NULL;
    if (gpu_family && strcmp(gpu_family, "any") == 0)
        return true;
    return strcmp(vendor, "Qualcomm") == 0 && strstr(renderer, "Adreno") != NULL;
}

bool checkAdrenoGraphics(const char* gpu_family) {
    EGLDisplay eglDisplay = eglGetDisplay(EGL_DEFAULT_DISPLAY);
    if (eglDisplay == EGL_NO_DISPLAY || eglInitialize(eglDisplay, NULL, NULL) != EGL_TRUE)
        return false;

    EGLint egl_attributes[] = {
        EGL_BLUE_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_RED_SIZE, 8,
        EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 24, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_NONE
    };

    EGLint num_configs = 0;
    if (eglChooseConfig(eglDisplay, egl_attributes, NULL, 0, &num_configs) != EGL_TRUE || num_configs == 0) {
        return false;
    }

    EGLConfig eglConfig;
    eglChooseConfig(eglDisplay, egl_attributes, &eglConfig, 1, &num_configs);

    const EGLint egl_context_attributes[] = { EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE };
    EGLContext context = eglCreateContext(eglDisplay, eglConfig, EGL_NO_CONTEXT, egl_context_attributes);
    if (context == EGL_NO_CONTEXT) {
        return false;
    }

    if (eglMakeCurrent(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, context) != EGL_TRUE) {
        eglDestroyContext(eglDisplay, context);
        return false;
    }

    const char* vendor = (const char*)glGetString(GL_VENDOR);
    const char* renderer = (const char*)glGetString(GL_RENDERER);

    bool matches = checkDriverGpuFamily(vendor, renderer, gpu_family);
    if (!matches) {
        setDriverError("device GPU (vendor: %s, renderer: %s) does not match driver GPU family '%s'",
                       vendor ? vendor : "unknown", renderer ? renderer : "unknown",
                       (gpu_family && *gpu_family) ? gpu_family : "adreno");
    }

    eglMakeCurrent(eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
    eglDestroyContext(eglDisplay, context);
    // Do not call eglTerminate(eglDisplay) on EGL_DEFAULT_DISPLAY as it is shared process-wide.

    return matches;
}

void* loadCustomVulkan(const char* driver_lib, const char* native_dir, const char* cache_dir, const char* gpu_family) {
    g_driver_error[0] = '\0';

    if (!checkAdrenoGraphics(gpu_family)) {
        if (g_driver_error[0] == '\0')
            setDriverError("unable to query the device GPU");
        return NULL;
    }

    if (!native_dir || !*native_dir) {
        setDriverError("DRIVER_PATH is empty");
        return NULL;
    }

    if (!linker_ns_load(native_dir)) {
        setDriverError("failed to create driver namespace for %s", native_dir);
        return NULL;
    }

    void* linkerhook = linker_ns_dlopen("liblinkerhook.so", RTLD_LOCAL | RTLD_NOW);
    if (!linkerhook) {
        setDriverError("failed to load liblinkerhook.so: %s", dlerror() ? dlerror() : "unknown");
        return NULL;
    }

    const char* target_driver = (driver_lib && *driver_lib) ? driver_lib : DEFAULT_DRIVER_LIB;
    void* turnip_driver_handle = linker_ns_dlopen(target_driver, RTLD_LOCAL | RTLD_NOW);
    if (!turnip_driver_handle) {
        setDriverError("failed to load %s: %s", target_driver, dlerror() ? dlerror() : "unknown");
        dlclose(linkerhook);
        return NULL;
    }

    void* dl_android = linker_ns_dlopen("libdl_android.so", RTLD_LOCAL | RTLD_LAZY);
    if (!dl_android) {
        setDriverError("failed to load libdl_android.so");
        dlclose(linkerhook);
        dlclose(turnip_driver_handle);
        return NULL;
    }

    void* android_get_exported_namespace = dlsym(dl_android, "android_get_exported_namespace");
    void (*linkerhookPassHandles)(void*, void*, void*) = dlsym(linkerhook, "linker_hook_set_handles");

    if (!linkerhookPassHandles || !android_get_exported_namespace) {
        setDriverError("failed to resolve linkerhook / android_get_exported_namespace");
        dlclose(dl_android);
        dlclose(linkerhook);
        dlclose(turnip_driver_handle);
        return NULL;
    }

    linkerhookPassHandles(turnip_driver_handle, android_dlopen_ext, android_get_exported_namespace);

    void* libvulkan = linker_ns_dlopen_unique(cache_dir, "libvulkan.so", RTLD_LOCAL | RTLD_NOW);
    if (!libvulkan) {
        setDriverError("failed to load private libvulkan.so via linkerhook");
        dlclose(dl_android);
        dlclose(linkerhook);
        dlclose(turnip_driver_handle);
        return NULL;
    }

    return libvulkan;
}

void* loadTurnipVulkan() {
    return loadCustomVulkan(getenv("DRIVER_LIB"), getenv("DRIVER_PATH"), getenv("TMPDIR"), getenv("DRIVER_GPU"));
}

#endif
