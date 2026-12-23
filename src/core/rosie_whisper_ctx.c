/* Pure C17 implementation of shared thread-safe whisper.cpp model context manager (zero GLib). */
#include "rosie_whisper_ctx.h"

#include "rosie_base.h"

#include <ggml-backend.h>
#include <stdlib.h>
#include <string.h>
#ifdef __GLIBC__
  #include <malloc.h>
#endif

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  static INIT_ONCE  g_lock_once = INIT_ONCE_STATIC_INIT;
  static RosieMutex g_ctx_lock  = {0};
  static BOOL CALLBACK init_lock_cb(PINIT_ONCE o, PVOID p, PVOID *ctx) {
      (void)o; (void)p; (void)ctx;
      rosie_mutex_init(&g_ctx_lock);
      return TRUE;
  }
  static void ensure_lock_ready(void) {
      InitOnceExecuteOnce(&g_lock_once, init_lock_cb, NULL, NULL);
  }
#else
  #include <pthread.h>
  static pthread_once_t g_lock_once = PTHREAD_ONCE_INIT;
  static RosieMutex     g_ctx_lock  = {0};
  static void init_lock_cb(void) {
      rosie_mutex_init(&g_ctx_lock);
  }
  static void ensure_lock_ready(void) {
      pthread_once(&g_lock_once, init_lock_cb);
  }
#endif

static struct whisper_context *g_shared_ctx  = NULL;
static char                   *g_loaded_path = NULL;
static bool                    g_loaded_gpu  = false;
static bool                    g_ggml_loaded = false;

static void whisper_quiet_log(enum ggml_log_level level, const char *text, void *userdata) {
    (void)level;
    (void)text;
    (void)userdata;
}

static void ensure_ggml_loaded_locked(void) {
    if (!g_ggml_loaded) {
        ggml_backend_load_all();
        if (ggml_backend_dev_count() == 0) {
            ggml_backend_load_all_from_path("/usr/lib/ggml");
        }
        g_ggml_loaded = true;
    }
}

static ggml_backend_dev_t find_gpu_dev_locked(void) {
    ensure_ggml_loaded_locked();
    ggml_backend_dev_t dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_GPU);
    if (!dev) dev = ggml_backend_dev_by_type(GGML_BACKEND_DEVICE_TYPE_IGPU);
    return dev;
}

char *rosie_whisper_resolve_model(const char *spec) {
    if (!spec || !*spec) return NULL;
    if (rosie_fs_is_abs(spec)) return rosie_strdup(spec);

    char *data_dir = rosie_user_data_dir();
    char *fname = rosie_str_ends_with(spec, ".bin")
        ? rosie_strdup(spec)
        : rosie_asprintf("ggml-%s.bin", spec);

    char *rosie_dir  = rosie_fs_join3(data_dir, "rosie", "models");
    char *rosie_path = rosie_fs_join(rosie_dir, fname);
    free(rosie_dir);
    if (rosie_fs_exists(rosie_path)) {
        free(fname);
        free(data_dir);
        return rosie_path;
    }

    char *legacy_dir  = rosie_fs_join3(data_dir, "voxtype", "models");
    char *legacy_path = rosie_fs_join(legacy_dir, fname);
    free(legacy_dir);
    free(fname);
    free(data_dir);

    if (rosie_fs_exists(legacy_path)) {
        free(rosie_path);
        return legacy_path;
    }
    free(legacy_path);
    return rosie_path;
}

const char *rosie_whisper_gpu_device_name(void) {
    ensure_lock_ready();
    rosie_mutex_lock(&g_ctx_lock);
    ggml_backend_dev_t dev = find_gpu_dev_locked();
    const char *name = dev ? ggml_backend_dev_name(dev) : NULL;
    rosie_mutex_unlock(&g_ctx_lock);
    return name;
}

struct whisper_context *rosie_whisper_ctx_lock_and_get(const char *model_path, bool use_gpu) {
    if (!model_path || !rosie_fs_exists(model_path)) return NULL;

    ensure_lock_ready();
    rosie_mutex_lock(&g_ctx_lock);

    if (g_shared_ctx && rosie_str_eq(g_loaded_path, model_path) && g_loaded_gpu == use_gpu) {
        return g_shared_ctx; /* caller holds g_ctx_lock until rosie_whisper_ctx_unlock() */
    }

    if (g_shared_ctx) {
        whisper_free(g_shared_ctx);
        g_shared_ctx = NULL;
    }
    free(g_loaded_path);
    g_loaded_path = NULL;

    whisper_log_set(whisper_quiet_log, NULL);
    ensure_ggml_loaded_locked();
    if (ggml_backend_dev_count() == 0) {
        rosie_mutex_unlock(&g_ctx_lock);
        return NULL;
    }
    if (use_gpu && !find_gpu_dev_locked()) {
        rosie_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    struct whisper_context_params cparams = whisper_context_default_params();
    cparams.use_gpu    = use_gpu;
    cparams.flash_attn = use_gpu;

    g_shared_ctx = whisper_init_from_file_with_params(model_path, cparams);
    if (!g_shared_ctx) {
        rosie_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    g_loaded_path = rosie_strdup(model_path);
    g_loaded_gpu  = use_gpu;
    return g_shared_ctx;
}

void rosie_whisper_ctx_unlock(void) {
    ensure_lock_ready();
    rosie_mutex_unlock(&g_ctx_lock);
}

void rosie_whisper_ctx_unload(void) {
    ensure_lock_ready();
    rosie_mutex_lock(&g_ctx_lock);
    if (g_shared_ctx) {
        whisper_free(g_shared_ctx);
        g_shared_ctx = NULL;
    }
    free(g_loaded_path);
    g_loaded_path = NULL;
    g_loaded_gpu  = false;
#ifdef __GLIBC__
    malloc_trim(0);
#endif
    rosie_mutex_unlock(&g_ctx_lock);
}
