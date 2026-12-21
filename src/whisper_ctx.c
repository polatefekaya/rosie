/* Shared thread-safe whisper.cpp model context manager (Vulkan/CUDA/Metal/CPU). */
#include "whisper_ctx.h"

#include <ggml-backend.h>
#include <glib.h>
#include <stdio.h>
#include <string.h>

static GMutex                  g_ctx_lock;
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

char *vox_whisper_resolve_model(const char *spec) {
    if (!spec || !*spec) return NULL;
    if (g_path_is_absolute(spec)) return g_strdup(spec);

    const char *data_dir = g_get_user_data_dir();
    g_autofree char *fname = g_str_has_suffix(spec, ".bin")
        ? g_strdup(spec)
        : g_strdup_printf("ggml-%s.bin", spec);

    /* Prefer ~/.local/share/volly/models/, falling back to ~/.local/share/voxtype/models/. */
    char *volly_path = g_build_filename(data_dir, "volly", "models", fname, NULL);
    if (g_file_test(volly_path, G_FILE_TEST_EXISTS)) return volly_path;

    char *voxtype_path = g_build_filename(data_dir, "voxtype", "models", fname, NULL);
    if (g_file_test(voxtype_path, G_FILE_TEST_EXISTS)) {
        g_free(volly_path);
        return voxtype_path;
    }
    g_free(voxtype_path);
    return volly_path; /* return canonical Volly path for helpful doctor/error messages */
}

const char *vox_whisper_gpu_device_name(void) {
    g_mutex_lock(&g_ctx_lock);
    ggml_backend_dev_t dev = find_gpu_dev_locked();
    const char *name = dev ? ggml_backend_dev_name(dev) : NULL;
    g_mutex_unlock(&g_ctx_lock);
    return name;
}

struct whisper_context *vox_whisper_ctx_lock_and_get(const char *model_path, bool use_gpu) {
    if (!model_path || !g_file_test(model_path, G_FILE_TEST_EXISTS)) return NULL;

    g_mutex_lock(&g_ctx_lock);

    if (g_shared_ctx && g_strcmp0(g_loaded_path, model_path) == 0 && g_loaded_gpu == use_gpu) {
        return g_shared_ctx; /* caller holds g_ctx_lock until vox_whisper_ctx_unlock() */
    }

    if (g_shared_ctx) {
        whisper_free(g_shared_ctx);
        g_shared_ctx = NULL;
    }
    g_clear_pointer(&g_loaded_path, g_free);

    whisper_log_set(whisper_quiet_log, NULL);
    ensure_ggml_loaded_locked();
    if (ggml_backend_dev_count() == 0) {
        g_mutex_unlock(&g_ctx_lock);
        return NULL;
    }
    if (use_gpu && !find_gpu_dev_locked()) {
        g_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    struct whisper_context_params cparams = whisper_context_default_params();
    cparams.use_gpu    = use_gpu;
    cparams.flash_attn = use_gpu;

    g_shared_ctx = whisper_init_from_file_with_params(model_path, cparams);
    if (!g_shared_ctx) {
        g_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    g_loaded_path = g_strdup(model_path);
    g_loaded_gpu  = use_gpu;
    return g_shared_ctx; /* caller holds g_ctx_lock */
}

void vox_whisper_ctx_unlock(void) {
    g_mutex_unlock(&g_ctx_lock);
}

void vox_whisper_ctx_unload(void) {
    g_mutex_lock(&g_ctx_lock);
    if (g_shared_ctx) {
        whisper_free(g_shared_ctx);
        g_shared_ctx = NULL;
    }
    g_clear_pointer(&g_loaded_path, g_free);
    g_loaded_gpu = false;
    g_mutex_unlock(&g_ctx_lock);
}
