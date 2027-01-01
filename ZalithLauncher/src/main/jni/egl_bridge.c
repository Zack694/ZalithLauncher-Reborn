#include <sys/resource.h>
#include <jni.h>
#include <assert.h>
#include <dlfcn.h>

#include <stdbool.h>
#include <stdatomic.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/types.h>
#include <unistd.h>

#include <EGL/egl.h>
#include <GL/osmesa.h>
#include "ctxbridges/egl_loader.h"
#include "ctxbridges/osmesa_loader.h"
#include "ctxbridges/renderer_config.h"
#include "ctxbridges/virgl_bridge.h"
#include "driver_helper/nsbypass.h"

#ifdef GLES_TEST
#include <GLES2/gl2.h>
#endif

#include <android/native_window.h>
#include <android/native_window_jni.h>
#include <android/rect.h>
#include <string.h>
#include <environ/environ.h>
#include <android/dlext.h>
#include <time.h>
#include "utils.h"
#include "ctxbridges/bridge_tbl.h"
#include "ctxbridges/osm_bridge.h"

#define GLFW_CLIENT_API 0x22001
/* Consider GLFW_NO_API as Vulkan API */
#define GLFW_NO_API 0
#define GLFW_OPENGL_API 0x30001

// This means that the function is an external API and that it will be used
#define EXTERNAL_API __attribute__((used))
// This means that you are forced to have this function/variable for ABI compatibility
#define ABI_COMPAT __attribute__((unused))

EGLConfig config;
struct PotatoBridge potatoBridge;

void* loadCustomVulkan(const char* driver_lib, const char* native_dir, const char* cache_dir, const char* gpu_family);
const char* getCustomDriverError(void);
void* loadTurnipVulkan();
void calculateFPS();
void bigcore_set_affinity();

EXTERNAL_API void pojavTerminate() {
    printf("EGLBridge: Terminating\n");

    switch (pojav_environ->config_renderer) {
        case RENDERER_GL4ES: {
            eglMakeCurrent_p(potatoBridge.eglDisplay, EGL_NO_SURFACE, EGL_NO_SURFACE, EGL_NO_CONTEXT);
            eglDestroySurface_p(potatoBridge.eglDisplay, potatoBridge.eglSurface);
            eglDestroyContext_p(potatoBridge.eglDisplay, potatoBridge.eglContext);
            eglTerminate_p(potatoBridge.eglDisplay);
            eglReleaseThread_p();

            potatoBridge.eglContext = EGL_NO_CONTEXT;
            potatoBridge.eglDisplay = EGL_NO_DISPLAY;
            potatoBridge.eglSurface = EGL_NO_SURFACE;
        } break;

            //case RENDERER_VIRGL:
        case RENDERER_VK_ZINK: {
            // Nothing to do here
        } break;
    }
}

static atomic_int g_vk_recorder_active = 0;
static atomic_int g_vk_handoff_req_seq = 0;
static atomic_int g_vk_handoff_done_seq = 0;

EXTERNAL_API void vk_recorder_set_active(int active) {
    atomic_store_explicit(&g_vk_recorder_active, active ? 1 : 0, memory_order_release);
}

EXTERNAL_API int vk_recorder_is_handoff_pending(void) {
    if (atomic_load_explicit(&g_vk_recorder_active, memory_order_acquire) == 0) {
        return 0;
    }
    int req = atomic_load_explicit(&g_vk_handoff_req_seq, memory_order_acquire);
    int done = atomic_load_explicit(&g_vk_handoff_done_seq, memory_order_acquire);
    return req != done ? 1 : 0;
}

EXTERNAL_API int vk_recorder_get_req_seq(void) {
    return atomic_load_explicit(&g_vk_handoff_req_seq, memory_order_acquire);
}

EXTERNAL_API void vk_recorder_set_done_seq(int seq) {
    atomic_store_explicit(&g_vk_handoff_done_seq, seq, memory_order_release);
}

EXTERNAL_API JNIEXPORT jboolean JNICALL
Java_net_kdt_pojavlaunch_utils_JREUtils_awaitVulkanHandoff(ABI_COMPAT JNIEnv *env, ABI_COMPAT jclass clazz, jint timeoutMs) {
    if (atomic_load_explicit(&g_vk_recorder_active, memory_order_acquire) == 0) {
        return JNI_FALSE;
    }
    int target = atomic_load_explicit(&g_vk_handoff_req_seq, memory_order_acquire);
    int waited = 0;
    while (waited < timeoutMs) {
        if (atomic_load_explicit(&g_vk_handoff_done_seq, memory_order_acquire) == target) {
            return JNI_TRUE;
        }
        usleep(5000);
        waited += 5;
    }
    return atomic_load_explicit(&g_vk_handoff_done_seq, memory_order_acquire) == target ? JNI_TRUE : JNI_FALSE;
}

JNIEXPORT void JNICALL Java_net_kdt_pojavlaunch_utils_JREUtils_setupBridgeWindow(JNIEnv* env, ABI_COMPAT jclass clazz, jobject surface) {
    ANativeWindow* prev = pojav_environ->pojavWindow;
    pojav_environ->pojavWindow = ANativeWindow_fromSurface(env, surface);
    if (br_setup_window) br_setup_window();
    if (pojav_environ->pojavWindow != prev &&
        atomic_load_explicit(&g_vk_recorder_active, memory_order_acquire) != 0) {
        atomic_fetch_add_explicit(&g_vk_handoff_req_seq, 1, memory_order_acq_rel);
    }
}

JNIEXPORT void JNICALL
Java_net_kdt_pojavlaunch_utils_JREUtils_releaseBridgeWindow(ABI_COMPAT JNIEnv *env, ABI_COMPAT jclass clazz) {
    ANativeWindow_release(pojav_environ->pojavWindow);
}

EXTERNAL_API void* pojavGetCurrentContext() {
    if (pojav_environ->config_renderer == RENDERER_VIRGL)
        return virglGetCurrentContext();

    if (br_get_current == NULL) return NULL;
    return br_get_current();
}

static void set_vulkan_ptr(void* ptr) {
    char envval[64];
    sprintf(envval, "%"PRIxPTR, (uintptr_t)ptr);
    setenv("VULKAN_PTR", envval, 1);
}

void load_vulkan() {
    const char* zinkPreferSystemDriver = getenv("POJAV_ZINK_PREFER_SYSTEM_DRIVER");
    int deviceApiLevel = android_get_device_api_level();
    if ((zinkPreferSystemDriver == NULL || strcmp(zinkPreferSystemDriver, "1") != 0) && deviceApiLevel >= 28) {
#ifdef ADRENO_POSSIBLE
        const char* driver_lib = getenv("DRIVER_LIB");
        const char* driver_gpu = getenv("DRIVER_GPU");
        const char* native_dir = getenv("DRIVER_PATH");
        const char* cache_dir = getenv("TMPDIR");
        void* result = loadCustomVulkan(driver_lib, native_dir, cache_dir, driver_gpu);
        if (result != NULL)
        {
            printf("DriverSupp: Loaded custom Vulkan driver (%s), loader address: %p\n",
                   (driver_lib && *driver_lib) ? driver_lib : "libvulkan_freedreno.so", result);
            set_vulkan_ptr(result);
            return;
        }
        const char* driverError = getCustomDriverError();
        printf("DriverSupp: Custom Vulkan driver not used, falling back to system loader: %s\n",
               (driverError && *driverError) ? driverError : "unknown reason");
#endif
    }

    printf("OSMDroid: Loading Vulkan regularly...\n");
    void* vulkanPtr = dlopen("libvulkan.so", RTLD_LAZY | RTLD_LOCAL);
    printf("OSMDroid: Loaded Vulkan, ptr=%p\n", vulkanPtr);
    set_vulkan_ptr(vulkanPtr);
}

int pojavInitOpenGL() {
    if (pojav_environ->config_renderer == RENDERER_VULKAN) {
        printf("EGLBridge: Vulkan backend active, skipping OpenGL/EGL init\n");
        return 0;
    }

    const char *forceVsync = getenv("FORCE_VSYNC");
    if (forceVsync != NULL && !strcmp(forceVsync, "true"))
        pojav_environ->force_vsync = true;

    const char *renderer = getenv("POJAV_RENDERER");
    if (renderer == NULL) renderer = "opengles2";

    if (!strncmp("opengles", renderer, 8))
    {
        pojav_environ->config_renderer = RENDERER_GL4ES;
        set_gl_bridge_tbl();
    }

    if (!strcmp(renderer, "custom_gallium"))
    {
        pojav_environ->config_renderer = RENDERER_VK_ZINK;
        load_vulkan();
        set_osm_bridge_tbl();
    }

    if (!strcmp(renderer, "vulkan_zink"))
    {
        pojav_environ->config_renderer = RENDERER_VK_ZINK;
        load_vulkan();
        setenv("GALLIUM_DRIVER", "zink", 1);
        set_osm_bridge_tbl();
    }

    if (!strcmp(renderer, "gallium_freedreno"))
    {
        pojav_environ->config_renderer = RENDERER_VK_ZINK;
        setenv("MESA_LOADER_DRIVER_OVERRIDE", "kgsl", 1);
        setenv("GALLIUM_DRIVER", "freedreno", 1);
        set_osm_bridge_tbl();
    }

    if (!strcmp(renderer, "gallium_panfrost"))
    {
        pojav_environ->config_renderer = RENDERER_VK_ZINK;
        setenv("GALLIUM_DRIVER", "panfrost", 1);
        setenv("MESA_DISK_CACHE_SINGLE_FILE", "1", 1);
        set_osm_bridge_tbl();
    }

    if (!strcmp(renderer, "gallium_virgl"))
    {
        pojav_environ->config_renderer = RENDERER_VIRGL;
        setenv("GALLIUM_DRIVER", "virpipe", 1);
        setenv("OSMESA_NO_FLUSH_FRONTBUFFER", "1", false);
        setenv("MESA_GL_VERSION_OVERRIDE", "4.3", 1);
        setenv("MESA_GLSL_VERSION_OVERRIDE", "430", 1);
        if (!strcmp(getenv("OSMESA_NO_FLUSH_FRONTBUFFER"), "1"))
            printf("VirGL: OSMesa buffer flush is DISABLED!\n");
        loadSymbolsVirGL();
        virglInit();
        return 0;
    }

    if (br_init()) br_setup_window();

    return 0;
}

EXTERNAL_API int pojavInit() {
    ANativeWindow_acquire(pojav_environ->pojavWindow);
    pojav_environ->savedWidth = ANativeWindow_getWidth(pojav_environ->pojavWindow);
    pojav_environ->savedHeight = ANativeWindow_getHeight(pojav_environ->pojavWindow);
    ANativeWindow_setBuffersGeometry(pojav_environ->pojavWindow,pojav_environ->savedWidth,pojav_environ->savedHeight,AHARDWAREBUFFER_FORMAT_R8G8B8X8_UNORM);
    pojavInitOpenGL();
    return 1;
}

EXTERNAL_API void pojavSetWindowHint(int hint, int value) {
    if (hint != GLFW_CLIENT_API) return;
    switch (value) {
        case GLFW_NO_API:
            pojav_environ->config_renderer = RENDERER_VULKAN;
            /* Nothing to do: initialization is handled in Java-side */
            // pojavInitVulkan();
            break;
        case GLFW_OPENGL_API: {
            const char *renderer = getenv("POJAV_RENDERER");
            if (renderer != NULL && !strncmp("opengles", renderer, 8)) {
                pojav_environ->config_renderer = RENDERER_GL4ES;
            } else if (renderer != NULL && !strcmp(renderer, "vulkan_zink")) {
                pojav_environ->config_renderer = RENDERER_VK_ZINK;
            }
            /* Nothing to do: initialization is called in pojavCreateContext */
            // pojavInitOpenGL();
            break;
        }
        default:
            printf("GLFW: Unimplemented API 0x%x\n", value);
            abort();
    }
}

EXTERNAL_API void pojavSwapBuffers() {
    calculateFPS();

    if (pojav_environ->config_renderer == RENDERER_VK_ZINK
     || pojav_environ->config_renderer == RENDERER_GL4ES)
    {
        br_swap_buffers();
    }

    if (pojav_environ->config_renderer == RENDERER_VIRGL)
    {
        virglSwapBuffers();
    }

}

EXTERNAL_API void pojavMakeCurrent(void* window) {
    static __thread bool s_render_thread_pinned = false;
    if (window != NULL && !s_render_thread_pinned) {
        s_render_thread_pinned = true;
        if (getenv("POJAV_BIG_CORE_AFFINITY") != NULL) {
            bigcore_set_affinity();
            // Render-thread priority boost (PRIORITY_DISPLAY), applied once per thread
            setpriority(PRIO_PROCESS, 0, -8);
        }
    }

    if (pojav_environ->config_renderer == RENDERER_VK_ZINK
     || pojav_environ->config_renderer == RENDERER_GL4ES)
    {
        br_make_current((basic_render_window_t*)window);
    }

    if (pojav_environ->config_renderer == RENDERER_VIRGL)
    {
        virglMakeCurrent(window);
    }

}

EXTERNAL_API void* pojavCreateContext(void* contextSrc) {
    if (pojav_environ->config_renderer == RENDERER_VULKAN)
        return (void *) pojav_environ->pojavWindow;

    if (pojav_environ->config_renderer == RENDERER_VIRGL)
        return virglCreateContext(contextSrc);

    return br_init_context((basic_render_window_t*)contextSrc);
}

void* maybe_load_vulkan() {
    // We use the env var because
    // 1. it's easier to do that
    // 2. it won't break if something will try to load vulkan and osmesa simultaneously
    if(getenv("VULKAN_PTR") == NULL) load_vulkan();
    return (void*) strtoul(getenv("VULKAN_PTR"), NULL, 0x10);
}

static int frameCount = 0;
static int fps = 0;
static time_t lastTime = 0;

void calculateFPS() {
    frameCount++;
    time_t currentTime = time(NULL);

    if (currentTime != lastTime) {
        lastTime = currentTime;
        fps = frameCount;
        frameCount = 0;
    }
}

EXTERNAL_API JNIEXPORT void JNICALL
Java_org_lwjgl_vulkan_VK_updateFps(ABI_COMPAT JNIEnv *env, ABI_COMPAT jclass thiz) {
    calculateFPS();
}

EXTERNAL_API JNIEXPORT jint JNICALL
Java_org_lwjgl_glfw_CallbackBridge_getCurrentFps(JNIEnv *env, jclass clazz) {
    return fps;
}

EXTERNAL_API JNIEXPORT jlong JNICALL
Java_org_lwjgl_vulkan_VK_getVulkanDriverHandle(ABI_COMPAT JNIEnv *env, ABI_COMPAT jclass thiz) {
    printf("EGLBridge: LWJGL-side Vulkan loader requested the Vulkan handle\n");
    void* real_vk = maybe_load_vulkan();
    if (real_vk != NULL) {
        void* bridge = dlopen("libvk_recorder_bridge.so", RTLD_LAZY | RTLD_LOCAL);
        if (bridge != NULL) {
            void (*init_fn)(void*) = (void (*)(void*)) dlsym(bridge, "vk_recorder_bridge_init");
            if (init_fn != NULL) {
                init_fn(real_vk);
                printf("EGLBridge: Vulkan recorder handoff bridge active\n");
                return (jlong)(uintptr_t) bridge;
            }
        }
    }
    return (jlong)(uintptr_t) real_vk;
}

EXTERNAL_API JNIEXPORT jlong JNICALL
Java_org_lwjgl_vulkan_VK_getNativeWindowHandle(ABI_COMPAT JNIEnv *env, ABI_COMPAT jclass thiz) {
    pojav_environ->config_renderer = RENDERER_VULKAN;
    return (jlong)(uintptr_t) pojav_environ->pojavWindow;
}

EXTERNAL_API void pojavSwapInterval(int interval) {
    if (pojav_environ->config_renderer == RENDERER_VK_ZINK
     || pojav_environ->config_renderer == RENDERER_GL4ES)
    {
        br_swap_interval(interval);
    }

    if (pojav_environ->config_renderer == RENDERER_VIRGL)
    {
        virglSwapInterval(interval);
    }

}

