/* Built-in native C17 llama.cpp LLM backend (compiled when LLM_BACKEND=llamacpp in build.conf).
 *
 * Delegates model residency, KV prefix caching, and GPU inference to the shared
 * pure-C17 `rosie_gemma_ctx` runtime so text LLM cleanup, Voice Edit, and native
 * Gemma 4 Audio ASR/preview all share ONE single resident model in VRAM!
 */
#include "llm.h"

#include "core/rosie_base.h"
#include "core/rosie_gemma_ctx.h"
#include "core/rosie_infer.h"
#include "core/rosie_prompt.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
#else
  #include <pthread.h>
#endif

typedef struct {
    RosieStr       accum;
    VoxLlmStreamCb on_partial;
    void          *ud;
} DictInferStream;

static void dict_infer_on_text(const char *delta, void *ud) {
    DictInferStream *ds = (DictInferStream *)ud;
    if (!ds || !delta || !*delta) return;
    rosie_str_append(&ds->accum, delta);
    if (ds->on_partial && ds->accum.data) ds->on_partial(ds->accum.data, ds->ud);
}

static char *try_remote_dictation_role(const VoxConfig *cfg,
                                       const char      *sys_prompt,
                                       const char      *user_prompt,
                                       float            temp,
                                       VoxLlmStreamCb   on_partial,
                                       void            *userdata) {
    static RosieMutex       g_dict_mu;
    static bool             g_dict_inited = false;
    static RosieInferRouter g_dict_rt;
#ifndef _WIN32
    static pthread_mutex_t  g_init_mu = PTHREAD_MUTEX_INITIALIZER;
    pthread_mutex_lock(&g_init_mu);
#endif
    if (!g_dict_inited) {
        rosie_mutex_init(&g_dict_mu);
        rosie_infer_router_init(&g_dict_rt, NULL, NULL, NULL);
        (void)rosie_model_registry_load(&g_dict_rt.reg, NULL);
        rosie_model_registry_sync_from_config(&g_dict_rt.reg, cfg);
        g_dict_inited = true;
    }
#ifndef _WIN32
    pthread_mutex_unlock(&g_init_mu);
#endif

    rosie_mutex_lock(&g_dict_mu);
    (void)rosie_model_registry_reload_if_changed(&g_dict_rt.reg);
    if (!rosie_infer_role_uses_remote(&g_dict_rt, ROSIE_MROLE_DICTATION)) {
        rosie_mutex_unlock(&g_dict_mu);
        return NULL;
    }

    DictInferStream ds;
    rosie_str_init(&ds.accum, 256u);
    ds.on_partial = on_partial;
    ds.ud         = userdata;

    RosieInferRequest ireq;
    memset(&ireq, 0, sizeof(ireq));
    ireq.system_prompt      = sys_prompt;
    ireq.user_prompt        = user_prompt;
    ireq.default_temp       = temp;
    ireq.default_max_tokens = 512;
    ireq.stream             = (on_partial != NULL);
    ireq.incognito          = (cfg && cfg->privacy_incognito);
    ireq.on_text            = on_partial ? dict_infer_on_text : NULL;
    ireq.cb_ud              = &ds;

    RosieInferResult ires;
    rosie_infer_result_init(&ires);
    bool ok = rosie_infer_run_role(&g_dict_rt, ROSIE_MROLE_DICTATION, &ireq, &ires);
    rosie_mutex_unlock(&g_dict_mu);
    rosie_str_clear(&ds.accum);

    char *out = NULL;
    if (ok && ires.text.data && ires.text.data[0]) {
        out = rosie_llm_sanitize_output(ires.text.data);
    }
    rosie_infer_result_clear(&ires);
    return out;
}

static char *llamacpp_cleanup(
    const VoxConfig *cfg,
    const char      *raw_text,
    const char      *app_profile,
    VoxLlmStreamCb   on_partial,
    void            *userdata
) {
    if (!cfg || !raw_text || !*raw_text) return NULL;
    if (cfg->cleanup_mode == ROSIE_CLEANUP_OFF) {
        char *copy = rosie_strdup(raw_text);
        return rosie_str_trim_inplace(copy);
    }
    char *prompt  = rosie_llm_build_cleanup_prompt(cfg, app_profile);
    char *wrapped = rosie_asprintf("<transcript>\n%s\n</transcript>", raw_text);
    char *out     = try_remote_dictation_role(cfg, prompt, wrapped, 0.0f, on_partial, userdata);
    if (!out) {
        out = rosie_gemma_generate_text(cfg, prompt, wrapped, 0.0f, 512, on_partial, userdata);
    }
    free(prompt);
    free(wrapped);
    return out;
}

static char *llamacpp_transform(
    const VoxConfig *cfg,
    const char      *selection,
    const char      *instruction,
    const char      *app_profile,
    VoxLlmStreamCb   on_partial,
    void            *userdata
) {
    if (!cfg || !selection || !*selection || !instruction || !*instruction) return NULL;
    char *sys  = rosie_llm_build_edit_prompt(cfg, app_profile);
    char *user = rosie_asprintf("Instruction: %s\n\nDraft text:\n%s", instruction, selection);
    char *out  = try_remote_dictation_role(cfg, sys, user, 0.1f, on_partial, userdata);
    if (!out) {
        out = rosie_gemma_generate_text(cfg, sys, user, 0.1f, 512, on_partial, userdata);
    }
    free(sys);
    free(user);
    return out;
}

typedef struct {
    char *gguf_path;
    char *mmproj_path;
    char *model;
    int   n_ctx;
    int   gpu_layers;
    bool  ram_offload;
    int   vram_reserve_mb;
    int   threads;
    bool  use_gpu;
    bool  want_audio;
} LlamaWarmupArgs;

static void run_warmup_job(LlamaWarmupArgs *a) {
    if (!a) return;
    RosieConfig tmp = {
        .llm_gguf_path       = a->gguf_path,
        .llm_mmproj_path     = a->mmproj_path,
        .llm_model           = a->model,
        .llm_n_ctx           = a->n_ctx,
        .llm_gpu_layers      = a->gpu_layers,
        .llm_ram_offload     = a->ram_offload,
        .llm_vram_reserve_mb = a->vram_reserve_mb,
        .llm_threads         = a->threads,
        .llm_use_gpu         = a->use_gpu,
    };
    (void)rosie_gemma_preload(&tmp, a->want_audio);
    free(a->gguf_path);
    free(a->mmproj_path);
    free(a->model);
    free(a);
}

#ifdef _WIN32
static DWORD WINAPI warmup_thread_win(LPVOID arg) {
    run_warmup_job((LlamaWarmupArgs *)arg);
    return 0;
}
#else
static void *warmup_thread_posix(void *arg) {
    run_warmup_job((LlamaWarmupArgs *)arg);
    return NULL;
}
#endif

static void llamacpp_warmup(const VoxConfig *cfg) {
    if (!cfg || cfg->cleanup_mode == ROSIE_CLEANUP_OFF) return;
    LlamaWarmupArgs *a = (LlamaWarmupArgs *)calloc(1, sizeof(LlamaWarmupArgs));
    if (!a) return;
    a->gguf_path   = cfg->llm_gguf_path ? rosie_strdup(cfg->llm_gguf_path) : NULL;
    a->mmproj_path = cfg->llm_mmproj_path ? rosie_strdup(cfg->llm_mmproj_path) : NULL;
    a->model       = cfg->llm_model ? rosie_strdup(cfg->llm_model) : rosie_strdup("gemma4:e4b");
    a->n_ctx           = cfg->llm_n_ctx;
    a->gpu_layers      = cfg->llm_gpu_layers;
    a->ram_offload     = cfg->llm_ram_offload;
    a->vram_reserve_mb = cfg->llm_vram_reserve_mb;
    a->threads         = cfg->llm_threads;
    a->use_gpu     = cfg->llm_use_gpu;
#ifdef ROSIE_HAS_MTMD
    a->want_audio  = true;
#else
    a->want_audio  = false;
#endif

#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, warmup_thread_win, a, 0, NULL);
    if (h) CloseHandle(h);
    else { free(a->gguf_path); free(a->mmproj_path); free(a->model); free(a); }
#else
    pthread_t tid;
    if (pthread_create(&tid, NULL, warmup_thread_posix, a) == 0) {
        pthread_detach(tid);
    } else {
        free(a->gguf_path);
        free(a->mmproj_path);
        free(a->model);
        free(a);
    }
#endif
}

static void llamacpp_unload(void) {
    rosie_gemma_unload();
}

static bool llamacpp_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    if (cfg->cleanup_mode == ROSIE_CLEANUP_OFF) {
        snprintf(detail_out, detail_cap, "cleanup_mode=off (built-in llama.cpp ready for Voice Edit)");
        return true;
    }
    char *path = rosie_gemma_resolve_model(cfg, NULL);
    if (!path || !rosie_fs_exists(path)) {
        snprintf(detail_out, detail_cap, "GGUF model missing: %s (set [llm] gguf_path or pull via Ollama)",
                 path ? path : "(null)");
        free(path);
        return false;
    }
    free(path);

    int64_t t_cold = rosie_time_monotonic_us();
    char *warm = llamacpp_cleanup(cfg, "hello volley", "prose", NULL, NULL);
    double cold_ms = (double)(rosie_time_monotonic_us() - t_cold) / 1000.0;
    if (!warm) {
        snprintf(detail_out, detail_cap, "built-in llama.cpp failed loading %s", cfg->llm_model);
        return false;
    }
    free(warm);

    int64_t t0 = rosie_time_monotonic_us();
    char *out = llamacpp_cleanup(
        cfg,
        "uhh tell him I'll push the PR at 5 wait no actually 6:30",
        "prose",
        NULL,
        NULL
    );
    double ms = (double)(rosie_time_monotonic_us() - t0) / 1000.0;
    if (!out) {
        snprintf(detail_out, detail_cap, "built-in llama.cpp failed running %s", cfg->llm_model);
        return false;
    }
    snprintf(detail_out, detail_cap,
             "native llama.cpp (%s) warm=%.0f ms (cold=%.0f ms) -> \"%s\"",
             cfg->llm_model, ms, cold_ms, out);
    free(out);
    return true;
}

static const VoxLlmBackend kLlamaCppBackend = {
    .name         = "llamacpp",
    .cleanup      = llamacpp_cleanup,
    .transform    = llamacpp_transform,
    .warmup       = llamacpp_warmup,
    .unload       = llamacpp_unload,
    .check_health = llamacpp_check_health,
};

const VoxLlmBackend *vox_llm_backend(void) {
    return &kLlamaCppBackend;
}
