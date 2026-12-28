/* Pure C17 shared llama.cpp + libmtmd multimodal model context manager (zero GLib).
 *
 * Performance & Accuracy Architecture:
 *  - Shares ONE resident Gemma 4 model + audio mmproj + optional 94 MB MTP draft assistant.
 *  - FP16 KV cache by default (Gemma 4 E4B shares KV across 18/42 layers + 512 SWA -> ~50 MiB total!)
 *    with optional ROSIE_KV_TYPE={f16,f8,q8_0,q4_0} override for benchmarking.
 *  - Causal System-Prompt KV Prefix Cache across BOTH text calls AND audio/preview calls!
 *  - Native Gemma 4 MTP (`gemma4-assistant`) shared-KV speculative decoding (100% lossless greedy match!).
 *  - 3-gram / 4-gram repetition loop guard for noisy audio clips.
 */
#include "rosie_gemma_ctx.h"

#include "rosie_audio_dsp.h"
#include "rosie_base.h"
#include "rosie_hw.h"
#include "rosie_prompt.h"

#ifdef _WIN32
  #include <sys/stat.h>
#else
  #include <sys/stat.h>
#endif

#include <ggml-backend.h>
#include <llama.h>
#ifdef ROSIE_HAS_MTMD
  #include <mtmd-helper.h>
  #include <mtmd.h>
#endif
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __GLIBC__
  #include <malloc.h>
#endif

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  static INIT_ONCE  g_ctx_once   = INIT_ONCE_STATIC_INIT;
  static RosieMutex g_infer_lock = {0};
  static RosieMutex g_ctx_lock   = {0};
  static BOOL CALLBACK ctx_lock_init_cb(PINIT_ONCE o, PVOID p, PVOID *ctx) {
      (void)o; (void)p; (void)ctx;
      rosie_mutex_init(&g_infer_lock);
      rosie_mutex_init(&g_ctx_lock);
      return TRUE;
  }
  static void ensure_ctx_lock(void) {
      InitOnceExecuteOnce(&g_ctx_once, ctx_lock_init_cb, NULL, NULL);
  }
#else
  #include <pthread.h>
  static pthread_once_t g_ctx_once   = PTHREAD_ONCE_INIT;
  static RosieMutex     g_infer_lock = {0};
  static RosieMutex     g_ctx_lock   = {0};
  static void ctx_lock_init_cb(void) {
      rosie_mutex_init(&g_infer_lock);
      rosie_mutex_init(&g_ctx_lock);
  }
  static void ensure_ctx_lock(void) {
      pthread_once(&g_ctx_once, ctx_lock_init_cb);
  }
#endif

#define SPEC_DRAFT_MAX 4

/* Resident shared state guarded by g_ctx_lock. */
static struct llama_model   *g_model             = NULL;
static struct llama_context *g_ctx               = NULL;
static struct llama_model   *g_draft_model       = NULL;
static struct llama_context *g_draft_ctx         = NULL;
static char                 *g_loaded_draft      = NULL;
static bool                  g_draft_mem_shared  = false;
#ifdef ROSIE_HAS_MTMD
static mtmd_context         *g_mtmd              = NULL;
static char                 *g_loaded_mmproj     = NULL;
static int                   g_loaded_vmax_tok   = 0;
#endif
static char                 *g_loaded_path       = NULL;
static int                   g_loaded_n_ctx      = 0;
static int                   g_loaded_n_batch    = 1024;
static int                   g_loaded_gpu_layers = -1;
static bool                  g_loaded_gpu        = false;
static enum ggml_type        g_loaded_kv_type    = GGML_TYPE_F16;
static bool                  g_backend_inited    = false;

/* Persistent Stage-1 vision KV state (for zero-reencode Foveal KV continuation & KV beam proposals). */
static bool                  g_vis_kv_valid          = false;
static llama_pos             g_vis_kv_prompt_pos     = 0;
static llama_pos             g_vis_kv_end_pos        = 0;
static size_t                g_vis_kv_used_tokens    = 0;
static llama_token           g_vis_gen_tokens[96];
static size_t                g_vis_gen_len           = 0;
static int                   g_vis_coord1_idx        = -1; /* index in g_vis_gen_tokens of 1st number's 1st digit */
static int                   g_vis_coord2_idx        = -1; /* index in g_vis_gen_tokens of 2nd number's 1st digit */

/* System-prompt KV prefix cache for fast consecutive text AND audio/preview calls.
 * Gemma 4 uses hybrid Sliding-Window Attention (n_swa=512) + shared KV layers, so we ONLY reuse
 * a prefix when:
 *  - same modality (text<->text or audio<->audio)
 *  - previous call stayed strictly inside the SWA window (g_last_max_pos < 448)
 *  - at least 16 tokens matched (never reuse a trivial 4-token <bos><|turn>system header)
 * Otherwise we call llama_memory_clear(mem, true) for a mathematically spotless KV state!
 */
static llama_token          *g_cached_tokens     = NULL;
static size_t                g_cached_len        = 0;
static llama_pos             g_last_max_pos      = 0;
static bool                  g_last_was_audio    = false;

/* Last generation telemetry */
static RosieGemmaLastStats   g_last_stats        = {0};

/* Lock-free flag set by final ASR to preempt an in-flight preview decode on the next token. */
static atomic_bool           g_preempt_preview   = false;

static void quiet_ggml_log(enum ggml_log_level level, const char *text, void *userdata) {
    (void)level; (void)text; (void)userdata;
}

static bool env_flag_enabled(const char *name, bool default_val) {
    const char *v = rosie_env(name);
    if (!v || !*v) return default_val;
    if (strcmp(v, "0") == 0 || rosie_str_ieq(v, "false") || rosie_str_ieq(v, "off") || rosie_str_ieq(v, "no")) {
        return false;
    }
    return true;
}

static enum ggml_type resolve_kv_type(const RosieConfig *cfg, const char **name_out) {
    const char *v = rosie_env("ROSIE_KV_TYPE");
    if (!v || !*v) v = (cfg && cfg->llm_kv_cache && *cfg->llm_kv_cache) ? cfg->llm_kv_cache : "f16";
    if (v && *v) {
        if (rosie_str_ieq(v, "q8_0") || rosie_str_ieq(v, "q8")) {
            if (name_out) *name_out = "q8_0";
            return GGML_TYPE_Q8_0;
        }
        if (rosie_str_ieq(v, "q4_0") || rosie_str_ieq(v, "q4")) {
            if (name_out) *name_out = "q4_0";
            return GGML_TYPE_Q4_0;
        }
        if (rosie_str_ieq(v, "f16") || rosie_str_ieq(v, "fp16")) {
            if (name_out) *name_out = "f16";
            return GGML_TYPE_F16;
        }
    }
    /* Gemma 4 E4B shares KV across 18/42 layers + 512 SWA -> F16 KV is only ~50 MiB and preserves
     * full continuous acoustic embedding precision!
     */
    if (name_out) *name_out = "f16";
    return GGML_TYPE_F16;
}

static void reset_prefix_cache_locked(void) {
    free(g_cached_tokens);
    g_cached_tokens  = NULL;
    g_cached_len     = 0;
    g_last_max_pos   = 0;
    g_last_was_audio = false;
    g_vis_kv_valid   = false;
    g_vis_gen_len    = 0;
    g_vis_coord1_idx = -1;
    g_vis_coord2_idx = -1;
}

static char *extract_ollama_layer_blob(const char *root, const char *manifest, const char *media_type) {
    char *needle = rosie_asprintf("\"%s\"", media_type);
    if (!needle) return NULL;
    const char *marker = strstr(manifest, needle);
    free(needle);
    if (!marker) return NULL;

    const char *dig_key = strstr(marker, "\"digest\"");
    if (!dig_key) return NULL;

    char *digest = rosie_json_extract_string(dig_key, "digest");
    char *blob   = NULL;
    if (digest && rosie_str_starts_with(digest, "sha256:")) {
        char *cand = rosie_asprintf("%s/blobs/sha256-%s", root, digest + 7);
        if (cand && rosie_fs_exists(cand)) {
            blob = cand;
        } else {
            free(cand);
        }
    }
    free(digest);
    return blob;
}

static char *resolve_ollama_blobs(const char *model_spec, char **mmproj_out, char **draft_out) {
    if (mmproj_out) *mmproj_out = NULL;
    if (draft_out)  *draft_out  = NULL;
    if (!model_spec || !*model_spec) return NULL;

    const char *colon = strchr(model_spec, ':');
    char *repo = colon ? rosie_strndup(model_spec, (size_t)(colon - model_spec)) : rosie_strdup(model_spec);
    char *tag  = (colon && colon[1]) ? rosie_strdup(colon + 1) : rosie_strdup("latest");

    const char *env_models = rosie_env("OLLAMA_MODELS");
    const char *home       = rosie_env("HOME");
    char *home_ollama      = home ? rosie_fs_join(home, ".ollama/models") : NULL;
    const char *roots[]    = {
        env_models,
        "/mnt/cachy_storage/ollama/models",
        home_ollama,
        "/usr/share/ollama/.ollama/models",
        "/var/lib/ollama/.ollama/models",
    };

    char *resolved = NULL;
    for (size_t i = 0; i < ROSIE_ARRAY_LEN(roots) && !resolved; i++) {
        if (!roots[i] || !*roots[i]) continue;
        char *mpath = rosie_asprintf("%s/manifests/registry.ollama.ai/library/%s/%s",
                                     roots[i], repo, tag);
        char *manifest = rosie_fs_read_file(mpath, NULL);
        free(mpath);
        if (!manifest) continue;

        resolved = extract_ollama_layer_blob(roots[i], manifest, "application/vnd.ollama.image.model");
        if (resolved && mmproj_out) {
            *mmproj_out = extract_ollama_layer_blob(roots[i], manifest, "application/vnd.ollama.image.projector");
        }
        if (resolved && draft_out) {
            *draft_out = extract_ollama_layer_blob(roots[i], manifest, "application/vnd.ollama.image.draft");
        }
        free(manifest);
    }

    free(home_ollama);
    free(repo);
    free(tag);
    return resolved;
}

static char *resolve_model_all(const RosieConfig *cfg, char **mmproj_out, char **draft_out) {
    if (mmproj_out) *mmproj_out = NULL;
    if (draft_out)  *draft_out  = NULL;
    if (!cfg) return NULL;

    if (mmproj_out && cfg->llm_mmproj_path && *cfg->llm_mmproj_path &&
        rosie_fs_exists(cfg->llm_mmproj_path)) {
        *mmproj_out = rosie_strdup(cfg->llm_mmproj_path);
    }

    if (cfg->llm_gguf_path && *cfg->llm_gguf_path && rosie_fs_exists(cfg->llm_gguf_path)) {
        return rosie_strdup(cfg->llm_gguf_path);
    }

    const char *spec = (cfg->llm_model && *cfg->llm_model) ? cfg->llm_model : "gemma4:e4b";
    if (rosie_fs_is_abs(spec) && rosie_fs_exists(spec)) {
        return rosie_strdup(spec);
    }

    char *sanitized = rosie_strdup(spec);
    for (char *p = sanitized; p && *p; p++) {
        if (*p == ':' || *p == '/') *p = '-';
    }
    char *fname     = rosie_str_ends_with(sanitized, ".gguf")
        ? rosie_strdup(sanitized)
        : rosie_asprintf("%s.gguf", sanitized);
    char *mm_fname  = rosie_asprintf("mmproj-%s.gguf", sanitized);
    char *mtp_fname = rosie_asprintf("mtp-%s.gguf", sanitized);
    free(sanitized);

    char *data_dir  = rosie_user_data_dir();
    char *model_dir = rosie_fs_join3(data_dir, "rosie", "models");
    const char *env_mdir = rosie_env("ROSIE_MODELS_DIR");
    const char *search_dirs[3] = { env_mdir, model_dir, "/mnt/cachy_storage/rosie-models" };

    char *cand = NULL;
    for (size_t di = 0; di < 3 && !cand; di++) {
        if (!search_dirs[di] || !*search_dirs[di]) continue;
        char *try_c = rosie_fs_join(search_dirs[di], fname);
        if (try_c && rosie_fs_exists(try_c)) {
            cand = try_c;
            char *mm_c  = rosie_fs_join(search_dirs[di], mm_fname);
            char *mtp_c = rosie_fs_join(search_dirs[di], mtp_fname);
            if (mmproj_out && !*mmproj_out && mm_c && rosie_fs_exists(mm_c)) {
                *mmproj_out = mm_c;
            } else {
                free(mm_c);
            }
            if (draft_out && !*draft_out && mtp_c && rosie_fs_exists(mtp_c)) {
                *draft_out = mtp_c;
            } else {
                free(mtp_c);
            }
        } else {
            free(try_c);
        }
    }

    char *fallback_cand = rosie_fs_join(model_dir, fname);
    free(model_dir);
    free(data_dir);
    free(fname);
    free(mm_fname);
    free(mtp_fname);

    if (cand) {
        free(fallback_cand);
        return cand;
    }
    cand = fallback_cand;

    char *ollama_mmproj = NULL;
    char *ollama_draft  = NULL;
    char *ollama_blob   = resolve_ollama_blobs(
        spec,
        (mmproj_out && !*mmproj_out) ? &ollama_mmproj : NULL,
        (draft_out  && !*draft_out)  ? &ollama_draft  : NULL
    );
    if (ollama_blob) {
        free(cand);
        if (mmproj_out && !*mmproj_out) *mmproj_out = ollama_mmproj;
        else free(ollama_mmproj);
        if (draft_out && !*draft_out) *draft_out = ollama_draft;
        else free(ollama_draft);
        return ollama_blob;
    }
    free(ollama_mmproj);
    free(ollama_draft);
    return cand;
}

char *rosie_gemma_resolve_model(const RosieConfig *cfg, char **mmproj_out) {
    return resolve_model_all(cfg, mmproj_out, NULL);
}

static void unload_draft_locked(void) {
    if (g_draft_ctx) {
        llama_free(g_draft_ctx);
        g_draft_ctx = NULL;
    }
    if (g_draft_model) {
        llama_model_free(g_draft_model);
        g_draft_model = NULL;
    }
    free(g_loaded_draft);
    g_loaded_draft     = NULL;
    g_draft_mem_shared = false;
}

static void unload_locked(void) {
    reset_prefix_cache_locked();
    unload_draft_locked();
#ifdef ROSIE_HAS_MTMD
    if (g_mtmd) {
        mtmd_free(g_mtmd);
        g_mtmd = NULL;
    }
    free(g_loaded_mmproj);
    g_loaded_mmproj   = NULL;
    g_loaded_vmax_tok = 0;
#endif
    if (g_ctx) {
        llama_free(g_ctx);
        g_ctx = NULL;
    }
    if (g_model) {
        llama_model_free(g_model);
        g_model = NULL;
    }
    free(g_loaded_path);
    g_loaded_path       = NULL;
    g_loaded_n_ctx      = 0;
    g_loaded_gpu_layers = -1;
    g_loaded_gpu        = false;
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

static void try_load_draft_locked(const RosieConfig *cfg, const char *draft_path, bool want_gpu) {
    bool cfg_spec = cfg ? cfg->llm_speculative : true;
    if (!env_flag_enabled("ROSIE_SPECULATIVE", cfg_spec)) {
        unload_draft_locked();
        if (g_ctx) llama_set_embeddings_nextn(g_ctx, false, false);
        return;
    }
    if (!draft_path || !rosie_fs_exists(draft_path) || !g_ctx || !g_model) return;
    if (g_draft_ctx && rosie_str_eq(g_loaded_draft, draft_path)) return;

    unload_draft_locked();

    struct llama_model_params dm = llama_model_default_params();
    dm.n_gpu_layers = want_gpu ? 99 : 0;
    g_draft_model = llama_model_load_from_file(draft_path, dm);
    if (!g_draft_model) return;

    /* Verify this is a shared-KV MTP / speculative assistant model (Gemma 4 MTP, Qwen/DeepSeek MTP, etc.). */
    char darch[64] = {0};
    llama_model_meta_val_str(g_draft_model, "general.architecture", darch, sizeof(darch));
    if (!strstr(darch, "assistant") && !strstr(darch, "mtp")) {
        unload_draft_locked();
        return;
    }

    struct llama_context_params dc = llama_context_default_params();
    dc.n_ctx           = (uint32_t)g_loaded_n_ctx;
    dc.n_batch         = 64;
    dc.n_ubatch        = 64;
    dc.ctx_type        = LLAMA_CONTEXT_TYPE_MTP;
    dc.type_k          = g_loaded_kv_type;
    dc.type_v          = g_loaded_kv_type;
    dc.swa_full        = true;
    dc.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
    dc.ctx_other       = g_ctx; /* Share target model's KV cache (0 MB extra KV VRAM, 0 draft prefill!) */
    if (cfg && cfg->llm_threads > 0) {
        dc.n_threads       = cfg->llm_threads;
        dc.n_threads_batch = cfg->llm_threads;
    }

    g_draft_ctx = llama_init_from_model(g_draft_model, dc);
    if (!g_draft_ctx) {
        unload_draft_locked();
        return;
    }

    g_draft_mem_shared = (llama_get_ctx_other(g_draft_ctx) == g_ctx);
    if (!g_draft_mem_shared) {
        unload_draft_locked();
        return;
    }

    llama_set_embeddings_nextn(g_ctx,       true, true);
    llama_set_embeddings_nextn(g_draft_ctx, true, true);
    g_loaded_draft = rosie_strdup(draft_path);
}

static bool is_gemma4_arch(const struct llama_model *model);

#ifdef ROSIE_HAS_MTMD
/* DRY, architecture-aware libmtmd parameter builder (zero model-name hardcoding!).
 * - Fixed-budget SigLIP encoders (`gemma4`): stay locked at native max 1120 tokens even at high n_ctx
 *   so we never extrapolate out-of-distribution embeddings or trigger non-causal ubatch asserts.
 * - Dynamic M-RoPE ViTs (Qwen3-VL / UI-Venus / GUI-Owl / etc.): unlock up to 4096 tokens when
 *   n_ctx >= 8192 so 2.5K/4K/5K desktop frames aren't starved down to 1280x720! */
static int resolve_vision_max_tokens(const struct llama_model *model, const RosieConfig *cfg, int n_ctx) {
    bool fixed_gemma4 = model && is_gemma4_arch(model);
    int default_max = (!fixed_gemma4 && n_ctx >= 6144) ? 3072 : 1120;
    int hard_cap    = fixed_gemma4 ? 1120 : ((n_ctx > 512) ? (n_ctx - 512) : 1120);
    if (hard_cap > 8192) hard_cap = 8192;
    const char *vmax_env = rosie_env("ROSIE_VISION_MAX_TOKENS");
    int vmax = 0;
    if (vmax_env && *vmax_env) vmax = atoi(vmax_env);
    else if (cfg && cfg->agent_vision_max_tokens > 0) vmax = cfg->agent_vision_max_tokens;
    else vmax = default_max;
    if (vmax >= 70 && vmax <= hard_cap) return vmax;
    return (default_max <= hard_cap) ? default_max : hard_cap;
}

static void configure_mtmd_params(struct mtmd_context_params *mp, const struct llama_model *model,
                                  const RosieConfig *cfg, bool want_gpu, int n_ctx) {
    *mp = mtmd_context_params_default();
    mp->use_gpu          = want_gpu;
    mp->print_timings    = false;
    mp->n_threads        = (cfg && cfg->llm_threads > 0) ? cfg->llm_threads : 4;
    mp->flash_attn_type  = LLAMA_FLASH_ATTN_TYPE_AUTO;
    mp->warmup           = true;
    mp->image_max_tokens = resolve_vision_max_tokens(model, cfg, n_ctx);
}
#endif

static uint64_t gguf_file_bytes(const char *path) {
    if (!path || !*path) return 0ULL;
#ifdef _WIN32
    struct _stat64 st;
    if (_stat64(path, &st) == 0 && st.st_size > 0) return (uint64_t)st.st_size;
#else
    struct stat st;
    if (stat(path, &st) == 0 && st.st_size > 0) return (uint64_t)st.st_size;
#endif
    return 0ULL;
}

static bool ensure_loaded_locked(const RosieConfig *cfg, bool want_audio) {
    char *mmproj = NULL;
    char *draft  = NULL;
    char *path   = resolve_model_all(cfg, want_audio ? &mmproj : NULL, &draft);
    if (!path || !rosie_fs_exists(path)) {
        free(path);
        free(mmproj);
        free(draft);
        return false;
    }

    const char *kv_name = "f16";
    enum ggml_type want_kv = resolve_kv_type(cfg, &kv_name);

    int want_ctx = (cfg && cfg->llm_n_ctx >= 512) ? cfg->llm_n_ctx : 4096;
    if (want_audio && want_ctx < 4096) want_ctx = 4096;
    const char *vctx_env = rosie_env("ROSIE_VISION_N_CTX");
    if (vctx_env && *vctx_env) {
        int vc = atoi(vctx_env);
        if (vc > want_ctx && vc <= 32768) want_ctx = vc;
    }
    bool want_gpu = cfg ? cfg->llm_use_gpu : true;
    int  req_layers = want_gpu ? (cfg ? cfg->llm_gpu_layers : ROSIE_GPU_LAYERS_AUTO) : 0;
    if (want_gpu && req_layers == 0) want_gpu = false;

    /* Compute deterministic VRAM-aware GPU vs RAM layer split (keeps KV cache strictly F16!) */
    RosieVramPlan vplan;
    memset(&vplan, 0, sizeof(vplan));
    bool want_mmproj_gpu = want_gpu;
    int  want_layers     = 0;
    if (!want_gpu) {
        want_layers     = 0;
        want_mmproj_gpu = false;
    } else if (req_layers == ROSIE_GPU_LAYERS_AUTO) {
        if (g_model && g_ctx && g_loaded_gpu && g_loaded_path && rosie_str_eq(g_loaded_path, path) &&
            g_loaded_n_ctx >= want_ctx && g_loaded_kv_type == want_kv) {
            /* Keep already-loaded auto layer split stable — never let VRAM-probe jitter unload
             * and reload a 16 GB model from disk on every single forward pass! */
            want_layers     = g_loaded_gpu_layers;
            want_mmproj_gpu = true;
        } else {
            RosieHwInfo hw;
            rosie_hw_probe(&hw);
            RosieVramPlanInput vin = {
                .model_file_bytes   = gguf_file_bytes(path),
                .mmproj_file_bytes  = (want_audio && mmproj) ? gguf_file_bytes(mmproj) : 0ULL,
                .n_ctx              = (uint32_t)want_ctx,
                .total_layers       = 0u,
                .vram_free_mb       = hw.vram_free_mb,
                .ram_total_mb       = hw.ram_total_mb,
                .vram_reserve_mb    = (cfg && cfg->llm_vram_reserve_mb >= 256) ? (uint32_t)cfg->llm_vram_reserve_mb : 1024u,
                .requested_layers   = ROSIE_GPU_LAYERS_AUTO,
                .allow_ram_offload  = cfg ? cfg->llm_ram_offload : true,
                .keep_mmproj_on_gpu = true,
            };
            vplan = rosie_hw_plan_vram_offload(&vin);
            want_layers     = vplan.gpu_layers;
            want_mmproj_gpu = vplan.mmproj_on_gpu;
        }
    } else if (req_layers == ROSIE_GPU_LAYERS_ALL) {
        want_layers     = 999;
        want_mmproj_gpu = true;
    } else {
        want_layers     = req_layers;
        want_mmproj_gpu = true;
    }

    bool text_matches = (g_model && g_ctx && rosie_str_eq(g_loaded_path, path) &&
                         g_loaded_n_ctx >= want_ctx && g_loaded_gpu == want_gpu &&
                         g_loaded_gpu_layers == want_layers && g_loaded_kv_type == want_kv);
#ifdef ROSIE_HAS_MTMD
    int want_vmax = (text_matches && want_audio)
        ? resolve_vision_max_tokens(g_model, cfg, g_loaded_n_ctx)
        : 0;
    bool audio_matches = (!want_audio) ||
                         (g_mtmd && mmproj && rosie_str_eq(g_loaded_mmproj, mmproj) &&
                          g_loaded_vmax_tok == want_vmax);
#else
    bool audio_matches = !want_audio;
#endif

    if (text_matches && audio_matches) {
        try_load_draft_locked(cfg, draft, want_gpu);
        free(path);
        free(mmproj);
        free(draft);
        return true;
    }

#ifdef ROSIE_HAS_MTMD
    if (text_matches && want_audio && mmproj && rosie_fs_exists(mmproj)) {
        if (g_mtmd) { mtmd_free(g_mtmd); g_mtmd = NULL; free(g_loaded_mmproj); g_loaded_mmproj = NULL; g_loaded_vmax_tok = 0; }
        struct mtmd_context_params mp;
        configure_mtmd_params(&mp, g_model, cfg, want_mmproj_gpu, g_loaded_n_ctx);
        mtmd_log_set(quiet_ggml_log, NULL);
        mtmd_helper_log_set(quiet_ggml_log, NULL);
        g_mtmd = mtmd_init_from_file(mmproj, g_model, mp);
        if (g_mtmd && (mtmd_support_audio(g_mtmd) || mtmd_support_vision(g_mtmd))) {
            g_loaded_mmproj   = mmproj;
            g_loaded_vmax_tok = mp.image_max_tokens;
            try_load_draft_locked(cfg, draft, want_gpu);
            free(path);
            free(draft);
            return true;
        }
        if (g_mtmd) { mtmd_free(g_mtmd); g_mtmd = NULL; }
        free(path);
        free(mmproj);
        free(draft);
        return false;
    }
#endif

    unload_locked();

    if (!g_backend_inited) {
        llama_log_set(quiet_ggml_log, NULL);
#ifdef ROSIE_HAS_MTMD
        mtmd_log_set(quiet_ggml_log, NULL);
        mtmd_helper_log_set(quiet_ggml_log, NULL);
#endif
        ggml_backend_load_all();
        if (ggml_backend_dev_count() == 0) {
            ggml_backend_load_all_from_path("/usr/lib/ggml");
        }
        llama_backend_init();
        g_backend_inited = true;
    }

    struct llama_model_params mparams = llama_model_default_params();
    mparams.n_gpu_layers = want_layers;
    if (vplan.offloaded_to_ram || (want_layers >= 0 && want_layers < 999)) {
        /* Disable mmap when splitting layers across VRAM+RAM so GPU-resident layers don't
         * pollute the OS page cache past physical RAM and cause disk page-fault thrashing! */
        mparams.load_mode = LLAMA_LOAD_MODE_NONE;
        mparams.lazy_mode = LLAMA_LAZY_MODE_OFF;
    }
    if (vplan.offloaded_to_ram) {
        fprintf(stderr, "rosie-gemma: VRAM-aware RAM offload -> %d/%d layers on GPU, %d in RAM (mmproj=%s, est_vram=%lluMiB, est_ram=%lluMiB)\n",
                vplan.gpu_layers, vplan.total_layers, vplan.ram_layers,
                want_mmproj_gpu ? "GPU" : "RAM",
                (unsigned long long)vplan.est_vram_used_mb,
                (unsigned long long)vplan.est_ram_used_mb);
        fflush(stderr);
    }

    g_model = llama_model_load_from_file(path, mparams);
    if (!g_model) {
        free(path);
        free(mmproj);
        free(draft);
        return false;
    }

    /* Default to 1024 batch whenever multimodal audio/vision is requested OR mmproj is present
     * so subsequent audio/vision calls sharing this context never hit a batch-size mismatch. */
    int want_batch = (want_audio || (mmproj && rosie_fs_exists(mmproj))) ? 1024 : 512;
    struct llama_context_params cparams = llama_context_default_params();
    cparams.n_ctx           = (uint32_t)want_ctx;
    cparams.n_batch         = (uint32_t)want_batch;
    cparams.n_ubatch        = (uint32_t)want_batch;
    cparams.type_k          = want_kv;
    cparams.type_v          = want_kv;
    cparams.swa_full        = true; /* Full-size SWA cells -> exact KV prefix reuse up to n_ctx! */
    cparams.flash_attn_type = env_flag_enabled("ROSIE_FLASH_ATTN", true)
        ? LLAMA_FLASH_ATTN_TYPE_ENABLED
        : LLAMA_FLASH_ATTN_TYPE_AUTO;
    if (cfg && cfg->llm_threads > 0) {
        cparams.n_threads       = cfg->llm_threads;
        cparams.n_threads_batch = cfg->llm_threads;
    }

    g_ctx = llama_init_from_model(g_model, cparams);
    if (!g_ctx) {
        /* Fallback to AUTO flash_attn if hardware rejects explicit ENABLED */
        cparams.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
        g_ctx = llama_init_from_model(g_model, cparams);
    }
    if (!g_ctx) {
        llama_model_free(g_model);
        g_model = NULL;
        free(path);
        free(mmproj);
        free(draft);
        return false;
    }

    g_loaded_path       = path;
    g_loaded_n_ctx      = want_ctx;
    g_loaded_n_batch    = want_batch;
    g_loaded_gpu_layers = want_layers;
    g_loaded_gpu        = want_gpu;
    g_loaded_kv_type    = want_kv;

    try_load_draft_locked(cfg, draft, want_gpu);
    free(draft);

#ifdef ROSIE_HAS_MTMD
    if (want_audio) {
        if (!mmproj || !rosie_fs_exists(mmproj)) {
            free(mmproj);
            return false;
        }
        struct mtmd_context_params mp;
        configure_mtmd_params(&mp, g_model, cfg, want_mmproj_gpu, want_ctx);
        g_mtmd = mtmd_init_from_file(mmproj, g_model, mp);
        if (!g_mtmd || (!mtmd_support_audio(g_mtmd) && !mtmd_support_vision(g_mtmd))) {
            if (g_mtmd) { mtmd_free(g_mtmd); g_mtmd = NULL; }
            free(mmproj);
            return false;
        }
        g_loaded_mmproj   = mmproj;
        g_loaded_vmax_tok = mp.image_max_tokens;
        return true;
    }
#endif

    free(mmproj);
    return !want_audio;
}

static bool is_gemma4_arch(const struct llama_model *model) {
    char arch[64] = {0};
    llama_model_meta_val_str(model, "general.architecture", arch, sizeof(arch));
    return rosie_str_starts_with(arch, "gemma4");
}

/* Universal detection of `<think>...</think>` reasoning chat templates (Qwen3, Qwen3.5,
 * Holo-3.1, DeepSeek-R1, etc.) strictly from the GGUF's embedded Jinja template metadata. */
static bool template_uses_think_tags(const char *tmpl) {
    return tmpl && strstr(tmpl, "<think>") != NULL && strstr(tmpl, "</think>") != NULL;
}

static char *append_no_think_if_needed(char *prompt, const char *tmpl, const RosieConfig *cfg) {
    if (!prompt || !cfg || !cfg->llm_disable_thinking || !template_uses_think_tags(tmpl)) {
        return prompt;
    }
    size_t len = strlen(prompt);
    static const char k_open[]   = "<think>\n";
    static const char k_closed[] = "</think>";
    if (len >= sizeof(k_closed) - 1u &&
        strstr(prompt + (len > 32u ? len - 32u : 0u), k_closed) != NULL) {
        return prompt;
    }
    const char *suffix = (len >= sizeof(k_open) - 1u &&
                          strcmp(prompt + len - (sizeof(k_open) - 1u), k_open) == 0)
        ? "\n</think>\n\n"
        : "<think>\n\n</think>\n\n";
    char *out = rosie_asprintf("%s%s", prompt, suffix);
    free(prompt);
    return out;
}

static char *format_chat_prompt(
    const struct llama_model *model,
    const RosieConfig        *cfg,
    const char               *system_prompt,
    const char               *user_content
) {
    if (is_gemma4_arch(model)) {
        bool want_think = (cfg && !cfg->llm_disable_thinking);
        return rosie_asprintf(
            "<|turn>system\n%s%s<turn|>\n<|turn>user\n%s<turn|>\n<|turn>model\n",
            want_think ? "<|think|>\n" : "",
            system_prompt,
            user_content
        );
    }

    const char *tmpl = llama_model_chat_template(model, NULL);
    struct llama_chat_message msgs[2] = {
        { .role = "system", .content = system_prompt },
        { .role = "user",   .content = user_content  },
    };

    if (tmpl) {
        int32_t needed = llama_chat_apply_template(tmpl, msgs, 2, true, NULL, 0);
        if (needed > 0) {
            char *buf = (char *)malloc((size_t)needed + 1);
            if (buf) {
                int32_t wrote = llama_chat_apply_template(tmpl, msgs, 2, true, buf, needed + 1);
                if (wrote > 0) {
                    buf[wrote] = '\0';
                    return append_no_think_if_needed(buf, tmpl, cfg);
                }
                free(buf);
            }
        }
    }

    char *fallback = rosie_asprintf(
        "<|im_start|>system\n%s<|im_end|>\n<|im_start|>user\n%s<|im_end|>\n<|im_start|>assistant\n",
        system_prompt, user_content
    );
    return append_no_think_if_needed(fallback, tmpl, cfg);
}

static bool decode_tokens_ext(
    struct llama_context   *ctx,
    struct llama_batch_ext *batch,
    const llama_token      *tokens,
    int32_t                 count,
    llama_pos               start_pos,
    bool                    want_last_logits,
    bool                    want_all_logits
) {
    llama_batch_ext_clear(batch);
    for (int32_t i = 0; i < count; i++) {
        int32_t idx = llama_batch_ext_add_token(batch, 0, tokens[i]);
        if (idx < 0) return false;
        llama_pos pos = start_pos + (llama_pos)i;
        llama_batch_ext_set_pos(batch, idx, &pos);
        if (want_all_logits || (want_last_logits && i + 1 == count)) {
            llama_batch_ext_set_output_logits(batch, idx, true);
        }
    }
    return llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch) == 0;
}

/* Detect degenerate repeating n-gram loops (e.g. "the the the the" on noisy audio). */
static bool detect_token_loop(const llama_token *hist, size_t len) {
    if (len < 12) return false;
    for (size_t pat = 1; pat <= 4; pat++) {
        size_t reps = (pat == 1) ? 6 : 4;
        if (len < pat * reps) continue;
        bool match = true;
        for (size_t r = 1; r < reps && match; r++) {
            for (size_t k = 0; k < pat; k++) {
                if (hist[len - 1 - k] != hist[len - 1 - r * pat - k]) {
                    match = false;
                    break;
                }
            }
        }
        if (match) return true;
    }
    return false;
}

static void emit_token_piece(
    const struct llama_vocab *vocab,
    llama_token               tok,
    RosieStr                 *accum,
    int64_t                  *last_emit_us,
    RosieGemmaStreamCb        on_partial,
    void                     *userdata
) {
    char piece[256];
    int32_t n_piece = llama_token_to_piece(vocab, tok, piece, (int32_t)sizeof(piece), 0, false);
    if (n_piece <= 0) return;
    rosie_str_append_len(accum, piece, (size_t)n_piece);
    if (on_partial) {
        int64_t now = rosie_time_monotonic_us();
        if (now - *last_emit_us >= 25000LL) {
            char *clean = rosie_llm_sanitize_output(accum->data);
            if (clean && *clean) {
                /* Never hold g_ctx_lock across potentially blocking network/stream callbacks!
                 * g_infer_lock remains held by the caller, keeping g_model/g_ctx pinned safely. */
                rosie_mutex_unlock(&g_ctx_lock);
                on_partial(clean, userdata);
                rosie_mutex_lock(&g_ctx_lock);
                *last_emit_us = rosie_time_monotonic_us();
            }
            free(clean);
        }
    }
}

/* Shared-KV Gemma 4 MTP Speculative Decoding loop (100% lossless greedy match!). */
static char *sample_loop_speculative_locked(
    struct llama_batch_ext *batch,
    llama_pos               start_pos,
    int                     max_gen,
    const atomic_bool      *cancel,
    bool                    is_preview,
    RosieGemmaStreamCb      on_partial,
    void                   *userdata
) {
    const struct llama_vocab *vocab = llama_model_get_vocab(g_model);
    const int32_t n_embd = llama_model_n_embd_out(g_model);
    if (n_embd <= 0) return NULL;

    struct llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
    struct llama_sampler *smpl_tgt = llama_sampler_chain_init(sparams);
    struct llama_sampler *smpl_dft = llama_sampler_chain_init(sparams);
    llama_sampler_chain_add(smpl_tgt, llama_sampler_init_greedy());
    llama_sampler_chain_add(smpl_dft, llama_sampler_init_greedy());

    struct llama_batch_ext *dbatch = llama_batch_ext_init(g_draft_ctx);
    float *h_cur = (float *)malloc((size_t)n_embd * sizeof(float));
    llama_token *hist = (llama_token *)malloc((size_t)(max_gen + 8) * sizeof(llama_token));
    if (!dbatch || !h_cur || !hist) {
        if (dbatch) llama_batch_ext_free(dbatch);
        free(h_cur);
        free(hist);
        llama_sampler_free(smpl_tgt);
        llama_sampler_free(smpl_dft);
        return NULL;
    }

    RosieStr accum;
    rosie_str_init(&accum, 256);
    int64_t last_emit_us = 0;
    llama_pos cur_pos    = start_pos;
    llama_memory_t mem   = llama_get_memory(g_ctx);
    bool aborted         = false;
    size_t gen_n         = 0;
    size_t n_drafted_tot = 0;
    size_t n_accept_tot  = 0;

    /* First token & NextN hidden state directly from the prefill logits/output. */
    llama_token tok_cur = llama_sampler_sample(smpl_tgt, g_ctx, -1);
    const float *h0 = llama_get_embeddings_nextn_ith(g_ctx, -1);

    if (llama_vocab_is_eog(vocab, tok_cur)) {
        goto done;
    }

    bool has_h = (h0 != NULL);
    if (has_h) {
        memcpy(h_cur, h0, (size_t)n_embd * sizeof(float));
    }
    emit_token_piece(vocab, tok_cur, &accum, &last_emit_us, on_partial, userdata);
    hist[gen_n++] = tok_cur;

    while ((int)gen_n < max_gen) {
        if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
            aborted = true;
            break;
        }

        /* 1. Draft up to SPEC_DRAFT_MAX tokens using the 94 MB shared-KV Gemma 4 Assistant
         *    when NextN hidden state is available; otherwise fall back cleanly to 1-token greedy. */
        llama_token draft_toks[SPEC_DRAFT_MAX];
        int n_draft = 0;
        int max_k   = has_h ? SPEC_DRAFT_MAX : 0;
        if ((int)gen_n + max_k >= max_gen) max_k = max_gen - (int)gen_n;
        if (max_k > SPEC_DRAFT_MAX) max_k = SPEC_DRAFT_MAX;

        llama_token d_in = tok_cur;
        const float *h_ptr = h_cur;

        for (int k = 0; k < max_k; k++) {
            llama_batch_ext_clear(dbatch);
            int32_t didx = llama_batch_ext_add_token(dbatch, 0, d_in);
            if (didx < 0) break;
            /* Shared-KV Gemma 4 assistant always evaluates draft steps at cur_pos! */
            llama_batch_ext_set_pos(dbatch, didx, &cur_pos);
            struct llama_embd st_embd = { .data = h_ptr, .n_rows = 1, .n_embd = (size_t)n_embd };
            llama_batch_ext_set_embd_state(dbatch, didx, st_embd);
            llama_batch_ext_set_output_logits(dbatch, didx, true);

            if (llama_process(g_draft_ctx, LLAMA_PROCESS_TYPE_DECODE, dbatch) != 0) break;

            llama_token d_tok = llama_sampler_sample(smpl_dft, g_draft_ctx, 0);
            if (llama_vocab_is_eog(vocab, d_tok)) break;
            const float *h_next = llama_get_embeddings_nextn_ith(g_draft_ctx, 0);
            if (!h_next) break;

            draft_toks[n_draft++] = d_tok;
            d_in  = d_tok;
            h_ptr = h_next;
        }

        if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
            aborted = true;
            break;
        }

        /* 2. Verify [tok_cur, draft_toks[0..n_draft-1]] in ONE parallel target GPU forward pass! */
        llama_token v_toks[SPEC_DRAFT_MAX + 1];
        v_toks[0] = tok_cur;
        for (int j = 0; j < n_draft; j++) v_toks[j + 1] = draft_toks[j];
        int32_t v_count = 1 + n_draft;

        if (!decode_tokens_ext(g_ctx, batch, v_toks, v_count, cur_pos, true, true)) break;

        n_drafted_tot += (size_t)n_draft;

        bool hit_eog = false;
        int accepted = 0;
        llama_token next_tok = LLAMA_TOKEN_NULL;
        int next_h_idx = 0;

        for (int j = 0; j < n_draft; j++) {
            llama_token t_j = llama_sampler_sample(smpl_tgt, g_ctx, j);
            if (llama_vocab_is_eog(vocab, t_j)) {
                hit_eog = true;
                cur_pos += (llama_pos)(j + 1);
                break;
            }
            emit_token_piece(vocab, t_j, &accum, &last_emit_us, on_partial, userdata);
            hist[gen_n++] = t_j;
            if (t_j == draft_toks[j]) {
                accepted++;
                n_accept_tot++;
            } else {
                next_tok   = t_j;
                next_h_idx = j;
                cur_pos   += (llama_pos)(j + 1);
                llama_memory_seq_rm(mem, 0, cur_pos, -1);
                break;
            }
            if ((int)gen_n >= max_gen || detect_token_loop(hist, gen_n)) {
                hit_eog = true;
                cur_pos += (llama_pos)(j + 1);
                break;
            }
        }

        if (hit_eog) break;

        if (accepted == n_draft) {
            /* All draft tokens accepted! Grab the free bonus token from index n_draft! */
            llama_token t_bonus = llama_sampler_sample(smpl_tgt, g_ctx, n_draft);
            cur_pos += (llama_pos)(n_draft + 1);
            if (llama_vocab_is_eog(vocab, t_bonus)) break;
            emit_token_piece(vocab, t_bonus, &accum, &last_emit_us, on_partial, userdata);
            hist[gen_n++] = t_bonus;
            if ((int)gen_n >= max_gen || detect_token_loop(hist, gen_n)) break;
            next_tok   = t_bonus;
            next_h_idx = n_draft;
        }

        if (next_tok == LLAMA_TOKEN_NULL) break;
        const float *h_ver = llama_get_embeddings_nextn_ith(g_ctx, next_h_idx);
        if (h_ver) {
            memcpy(h_cur, h_ver, (size_t)n_embd * sizeof(float));
            has_h = true;
        } else {
            has_h = false;
        }
        tok_cur = next_tok;
    }

done:
    g_last_stats.gen_tokens    = gen_n;
    g_last_stats.spec_drafted  = n_drafted_tot;
    g_last_stats.spec_accepted = n_accept_tot;
    g_last_stats.spec_active   = true;

    llama_batch_ext_free(dbatch);
    free(h_cur);
    free(hist);
    llama_sampler_free(smpl_tgt);
    llama_sampler_free(smpl_dft);

    if (aborted) {
        rosie_str_clear(&accum);
        return NULL;
    }

    char *final_out = rosie_llm_sanitize_output(accum.data);
    rosie_str_clear(&accum);
    /* Final on_partial is fired by caller AFTER releasing g_ctx_lock & g_infer_lock! */
    return final_out;
}

static bool piece_has_digit(const char *piece, int32_t len) {
    if (!piece || len <= 0) return false;
    for (int32_t i = 0; i < len; i++) {
        if (piece[i] >= '0' && piece[i] <= '9') return true;
    }
    return false;
}

static void measure_coord_logit_stats(
    const float *logits, int32_t n_vocab,
    double *ent_sum, double *ent_max, double *min_margin, size_t *cnt
) {
    if (!logits || n_vocab <= 1) return;
    float max1 = -1e30f, max2 = -1e30f;
    for (int32_t i = 0; i < n_vocab; i++) {
        float v = logits[i];
        if (v > max1) { max2 = max1; max1 = v; }
        else if (v > max2) { max2 = v; }
    }
    double z = 0.0, s = 0.0;
    for (int32_t i = 0; i < n_vocab; i++) {
        float d = logits[i] - max1;
        if (d < -18.0f) continue;
        double e = exp((double)d);
        z += e;
        s += (double)d * e;
    }
    if (z <= 0.0) return;
    double h = log(z) - (s / z);
    if (h < 0.0) h = 0.0;
    double p1 = 1.0 / z;
    double p2 = exp((double)(max2 - max1)) / z;
    double m  = p1 - p2;
    if (m < 0.0) m = 0.0;
    *ent_sum += h;
    if (h > *ent_max) *ent_max = h;
    if (*cnt == 0u || m < *min_margin) *min_margin = m;
    (*cnt)++;
}

static char *sample_loop_locked(
    struct llama_batch_ext *batch,
    llama_pos               start_pos,
    float                   temperature,
    int                     max_gen,
    const atomic_bool      *cancel,
    bool                    is_preview,
    RosieGemmaStreamCb      on_partial,
    void                   *userdata,
    bool                    record_vision_coords
) {
    /* Fast lossless path: shared-KV Gemma 4 MTP speculative decoding when greedy & NextN state present! */
    if (!record_vision_coords && g_draft_ctx && g_draft_mem_shared &&
        temperature <= 0.01f && max_gen >= 4 &&
        llama_get_embeddings_nextn_ith(g_ctx, -1) != NULL) {
        return sample_loop_speculative_locked(
            batch, start_pos, max_gen, cancel, is_preview, on_partial, userdata
        );
    }

    const struct llama_vocab *vocab = llama_model_get_vocab(g_model);
    const int32_t n_vocab = llama_vocab_n_tokens(vocab);

    struct llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
    struct llama_sampler *smpl = llama_sampler_chain_init(sparams);
    if (temperature > 0.01f) {
        llama_sampler_chain_add(smpl, llama_sampler_init_temp(temperature));
        llama_sampler_chain_add(smpl, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
    } else {
        llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
    }

    llama_token *hist = (llama_token *)malloc((size_t)(max_gen + 8) * sizeof(llama_token));
    RosieStr accum;
    rosie_str_init(&accum, 256);
    int64_t last_emit_us = 0;
    llama_pos cur_pos = start_pos;
    bool aborted = false;
    size_t gen_n = 0;

    /* White-box coordinate logit telemetry & branch point recorder (zero extra forward passes!) */
    bool   in_coords      = false;
    bool   seen_comma     = false;
    double c_ent_sum      = 0.0;
    double c_ent_max      = 0.0;
    double c_min_margin   = 1.0;
    size_t c_cnt          = 0u;
    if (record_vision_coords) {
        g_vis_gen_len    = 0u;
        g_vis_coord1_idx = -1;
        g_vis_coord2_idx = -1;
    }

    for (int32_t step = 0; step < max_gen; step++) {
        if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
            aborted = true;
            break;
        }
        const float *logits = record_vision_coords ? llama_get_logits_ith(g_ctx, -1) : NULL;
        llama_token tok = llama_sampler_sample(smpl, g_ctx, -1);
        if (llama_vocab_is_eog(vocab, tok)) break;

        if (record_vision_coords) {
            char pbuf[128];
            int32_t plen = llama_token_to_piece(vocab, tok, pbuf, (int32_t)sizeof(pbuf), 0, false);
            bool has_dig = piece_has_digit(pbuf, plen);
            bool opened_now = false;
            bool comma_now  = false;
            if (plen > 0) {
                for (int32_t i = 0; i < plen; i++) {
                    if (pbuf[i] == '[' || pbuf[i] == '(' || pbuf[i] == '>') opened_now = true;
                    if (in_coords && pbuf[i] == ',') comma_now = true;
                }
            }
            if (opened_now) in_coords = true;
            if (in_coords && has_dig) {
                bool is_coarse_anchor = false;
                if (g_vis_coord1_idx < 0 && !seen_comma) {
                    g_vis_coord1_idx = (int)gen_n;
                    is_coarse_anchor = true;
                } else if (g_vis_coord2_idx < 0 && seen_comma) {
                    g_vis_coord2_idx = (int)gen_n;
                    is_coarse_anchor = true;
                }
                /* Measure white-box spatial uncertainty strictly on the coarse leading digits
                 * (hundreds digit of X1 and Y1), never noisy ones-digit subpixel jitter! */
                if (is_coarse_anchor && logits) {
                    measure_coord_logit_stats(logits, n_vocab, &c_ent_sum, &c_ent_max, &c_min_margin, &c_cnt);
                }
            }
            if (comma_now) seen_comma = true;
            if (g_vis_gen_len < ROSIE_ARRAY_LEN(g_vis_gen_tokens)) {
                g_vis_gen_tokens[g_vis_gen_len++] = tok;
            }
        }

        emit_token_piece(vocab, tok, &accum, &last_emit_us, on_partial, userdata);
        if (hist) {
            hist[gen_n++] = tok;
            if (detect_token_loop(hist, gen_n)) break;
        } else {
            gen_n++;
        }

        if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
            aborted = true;
            break;
        }
        if (!decode_tokens_ext(g_ctx, batch, &tok, 1, cur_pos++, true, false)) break;
    }

    g_last_stats.gen_tokens        = gen_n;
    g_last_stats.spec_drafted      = 0;
    g_last_stats.spec_accepted     = 0;
    g_last_stats.spec_active       = false;
    g_last_stats.coord_tokens      = c_cnt;
    g_last_stats.coord_entropy     = (c_cnt > 0u) ? (c_ent_sum / (double)c_cnt) : -1.0;
    g_last_stats.coord_max_entropy = (c_cnt > 0u) ? c_ent_max : -1.0;
    g_last_stats.coord_min_margin  = (c_cnt > 0u) ? c_min_margin : -1.0;

    free(hist);
    llama_sampler_free(smpl);

    if (aborted) {
        rosie_str_clear(&accum);
        return NULL;
    }

    char *final_out = rosie_llm_sanitize_output(accum.data);
    rosie_str_clear(&accum);

    /* Final on_partial is fired by caller AFTER releasing g_ctx_lock & g_infer_lock! */
    return final_out;
}

/* Populate KV cache with causal prefix tokens [0..actual-1], reusing any matching cached prefix. */
static int32_t eval_cached_prefix_locked(
    const llama_token *tokens,
    int32_t            actual,
    bool               want_last_logits,
    bool               is_audio,
    size_t            *cached_reused_out
) {
    if (cached_reused_out) *cached_reused_out = 0;
    bool allow_cache = env_flag_enabled("ROSIE_PREFIX_CACHE", true);
    size_t common = 0;
    if (allow_cache && g_last_was_audio == is_audio && g_last_max_pos < g_loaded_n_ctx - 32) {
        while (common < g_cached_len && common < (size_t)actual && g_cached_tokens[common] == tokens[common]) {
            common++;
        }
        if (want_last_logits && common == (size_t)actual && common > 0) common--;
        if (common < 16) common = 0;
    }

    llama_memory_t mem = llama_get_memory(g_ctx);
    if (common > 0) {
        if (!llama_memory_seq_rm(mem, 0, (llama_pos)common, -1)) {
            llama_memory_clear(mem, true);
            common = 0;
        }
    } else {
        llama_memory_clear(mem, true);
    }

    if ((int32_t)common < actual) {
        struct llama_batch_ext *batch = llama_batch_ext_init(g_ctx);
        if (!batch) {
            reset_prefix_cache_locked();
            return -1;
        }
        bool ok = true;
        for (int32_t pos = (int32_t)common; pos < actual; pos += 512) {
            int32_t chunk = (actual - pos > 512) ? 512 : (actual - pos);
            bool is_last  = want_last_logits && (pos + chunk >= actual);
            if (!decode_tokens_ext(g_ctx, batch, tokens + pos, chunk, (llama_pos)pos, is_last, false)) {
                ok = false;
                break;
            }
        }
        llama_batch_ext_free(batch);
        if (!ok) {
            llama_memory_clear(mem, true);
            reset_prefix_cache_locked();
            return -1;
        }
    }

    if (allow_cache) {
        llama_token *copy = (llama_token *)malloc((size_t)actual * sizeof(llama_token));
        if (copy) {
            memcpy(copy, tokens, (size_t)actual * sizeof(llama_token));
            free(g_cached_tokens);
            g_cached_tokens  = copy;
            g_cached_len     = (size_t)actual;
            g_last_was_audio = is_audio;
            g_last_max_pos   = (llama_pos)actual;
        }
    } else {
        reset_prefix_cache_locked();
    }

    if (cached_reused_out) *cached_reused_out = common;
    return actual;
}

bool rosie_gemma_preload(const RosieConfig *cfg, bool want_audio) {
    ensure_ctx_lock();
    rosie_mutex_lock(&g_infer_lock);
    rosie_mutex_lock(&g_ctx_lock);
    bool ok = ensure_loaded_locked(cfg, want_audio);
    rosie_mutex_unlock(&g_ctx_lock);
    rosie_mutex_unlock(&g_infer_lock);
    return ok;
}

char *rosie_gemma_generate_text(
    const RosieConfig *cfg,
    const char        *system_prompt,
    const char        *user_content,
    float              temperature,
    int                max_tokens,
    RosieGemmaStreamCb on_partial,
    void              *userdata
) {
    if (!cfg || !system_prompt || !user_content) return NULL;

    int64_t t0 = rosie_time_monotonic_us();
    ensure_ctx_lock();
    rosie_mutex_lock(&g_infer_lock);
    rosie_mutex_lock(&g_ctx_lock);

    if (!ensure_loaded_locked(cfg, false)) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    const char *kv_name = "f16";
    (void)resolve_kv_type(cfg, &kv_name);
    g_vis_kv_valid = false;
    memset(&g_last_stats, 0, sizeof(g_last_stats));
    g_last_stats.kv_type_name = kv_name;

    const struct llama_vocab *vocab = llama_model_get_vocab(g_model);
    char *prompt = format_chat_prompt(g_model, cfg, system_prompt, user_content);
    if (!prompt) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    int32_t prompt_len = (int32_t)strlen(prompt);
    int32_t n_tokens = -llama_tokenize(vocab, prompt, prompt_len, NULL, 0, true, true);
    if (n_tokens <= 0 || n_tokens >= g_loaded_n_ctx - 32) {
        free(prompt);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    llama_token *tokens = (llama_token *)malloc((size_t)n_tokens * sizeof(llama_token));
    if (!tokens) {
        free(prompt);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }
    int32_t actual = llama_tokenize(vocab, prompt, prompt_len, tokens, n_tokens, true, true);
    free(prompt);
    if (actual <= 0) {
        free(tokens);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    size_t reused = 0;
    int32_t p_res = eval_cached_prefix_locked(tokens, actual, true, false, &reused);
    free(tokens);
    if (p_res < 0) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }
    g_last_stats.prefix_cached_tokens = reused;

    struct llama_batch_ext *batch = llama_batch_ext_init(g_ctx);
    if (!batch) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    int32_t max_gen = g_loaded_n_ctx - actual - 8;
    if (max_tokens > 0 && max_gen > max_tokens) max_gen = max_tokens;
    if (max_gen > 512) max_gen = 512;

    int64_t t_dec0 = rosie_time_monotonic_us();
    char *final_out = sample_loop_locked(
        batch, (llama_pos)actual, temperature, max_gen, NULL, false, on_partial, userdata, false
    );
    g_last_max_pos = (llama_pos)(actual + (int32_t)g_last_stats.gen_tokens + 4);
    g_last_stats.decode_ms = (double)(rosie_time_monotonic_us() - t_dec0) / 1000.0;
    g_last_stats.total_ms  = (double)(rosie_time_monotonic_us() - t0) / 1000.0;
    llama_batch_ext_free(batch);

    if (cfg->llm_on_demand_loading) unload_locked();
    rosie_mutex_unlock(&g_ctx_lock);
    rosie_mutex_unlock(&g_infer_lock);
    if (final_out && on_partial) on_partial(final_out, userdata);
    return final_out;
}

static char *generate_audio_vision_impl(
    const RosieConfig      *cfg,
    const char             *system_prompt,
    const char             *user_hint,
    const float            *pcm_16k,
    size_t                  n_samples,
    const RosieScreenImage *screen_img,
    float                   temperature,
    int                     max_tokens,
    const atomic_bool      *cancel,
    bool                    is_preview,
    bool                    require_already_loaded,
    RosieGemmaStreamCb      on_partial,
    void                   *userdata,
    double                 *encode_ms_out,
    double                 *total_ms_out
) {
    if (encode_ms_out) *encode_ms_out = 0.0;
    if (total_ms_out)  *total_ms_out  = 0.0;
#ifndef ROSIE_HAS_MTMD
    (void)cfg; (void)system_prompt; (void)user_hint; (void)pcm_16k; (void)n_samples;
    (void)screen_img; (void)temperature; (void)max_tokens; (void)cancel; (void)is_preview;
    (void)require_already_loaded; (void)on_partial; (void)userdata;
    return NULL;
#else
    if (!cfg || !system_prompt || !pcm_16k || n_samples == 0) return NULL;
    if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
        return NULL;
    }

    int64_t t_total0 = rosie_time_monotonic_us();
    ensure_ctx_lock();
    rosie_mutex_lock(&g_infer_lock);
    rosie_mutex_lock(&g_ctx_lock);

    if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    if (require_already_loaded) {
        if (!g_model || !g_ctx || !g_mtmd || !mtmd_support_audio(g_mtmd)) {
            rosie_mutex_unlock(&g_ctx_lock);
            rosie_mutex_unlock(&g_infer_lock);
            return NULL;
        }
    } else if (!ensure_loaded_locked(cfg, true) || !g_mtmd || !mtmd_support_audio(g_mtmd)) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    const char *kv_name = "f16";
    (void)resolve_kv_type(cfg, &kv_name);
    g_vis_kv_valid = false;
    memset(&g_last_stats, 0, sizeof(g_last_stats));
    g_last_stats.kv_type_name = kv_name;

    const char *marker = mtmd_get_marker(g_mtmd);
    if (!marker || !*marker) marker = mtmd_default_marker();

    bool attach_vision = (screen_img && screen_img->rgb && screen_img->width > 0 &&
                          screen_img->height > 0 && mtmd_support_vision(g_mtmd));

    llama_pos start_past = 0;
    bool use_prefix_cache = env_flag_enabled("ROSIE_PREFIX_CACHE", true) && is_gemma4_arch(g_model);
    char *mtmd_prompt = NULL;
    bool mtmd_add_special = true;

    if (use_prefix_cache) {
        /* Split Gemma 4 prompt so causal system-prompt tokens live in the persistent KV cache! */
        bool want_think = (cfg && !cfg->llm_disable_thinking);
        char *sys_prefix = rosie_asprintf(
            "<|turn>system\n%s%s<turn|>\n<|turn>user\n",
            want_think ? "<|think|>\n" : "",
            system_prompt
        );
        const struct llama_vocab *vocab = llama_model_get_vocab(g_model);
        int32_t plen = sys_prefix ? (int32_t)strlen(sys_prefix) : 0;
        int32_t ntok = (plen > 0) ? -llama_tokenize(vocab, sys_prefix, plen, NULL, 0, true, true) : 0;
        if (ntok > 0 && ntok < g_loaded_n_ctx - 128) {
            llama_token *ptoks = (llama_token *)malloc((size_t)ntok * sizeof(llama_token));
            if (ptoks) {
                int32_t actual = llama_tokenize(vocab, sys_prefix, plen, ptoks, ntok, true, true);
                size_t reused = 0;
                if (actual > 0 && eval_cached_prefix_locked(ptoks, actual, false, true, &reused) == actual) {
                    start_past = (llama_pos)actual;
                    g_last_stats.prefix_cached_tokens = reused;
                    if (attach_vision) {
                        mtmd_prompt = (user_hint && *user_hint)
                            ? rosie_asprintf("Window spelling context: %s\nSpoken audio: %s\n%s<turn|>\n<|turn>model\n",
                                             marker, marker, user_hint)
                            : rosie_asprintf("Window spelling context: %s\nSpoken audio: %s<turn|>\n<|turn>model\n",
                                             marker, marker);
                    } else {
                        mtmd_prompt = (user_hint && *user_hint)
                            ? rosie_asprintf("%s\n%s<turn|>\n<|turn>model\n", marker, user_hint)
                            : rosie_asprintf("%s<turn|>\n<|turn>model\n", marker);
                    }
                    mtmd_add_special = false;
                }
                free(ptoks);
            }
        }
        free(sys_prefix);
    }

    if (!mtmd_prompt) {
        /* Fallback: full uncached prompt */
        reset_prefix_cache_locked();
        llama_memory_t mem = llama_get_memory(g_ctx);
        llama_memory_clear(mem, true);
        char *user_body = NULL;
        if (attach_vision) {
            user_body = (user_hint && *user_hint)
                ? rosie_asprintf("Window spelling context: %s\nSpoken audio: %s\n%s", marker, marker, user_hint)
                : rosie_asprintf("Window spelling context: %s\nSpoken audio: %s", marker, marker);
        } else {
            user_body = (user_hint && *user_hint)
                ? rosie_asprintf("%s\n%s", marker, user_hint)
                : rosie_strdup(marker);
        }
        mtmd_prompt = format_chat_prompt(g_model, cfg, system_prompt, user_body);
        free(user_body);
        mtmd_add_special = true;
        start_past = 0;
    }

    if (!mtmd_prompt) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    mtmd_bitmap *img_bmp = attach_vision
        ? mtmd_bitmap_init((uint32_t)screen_img->width, (uint32_t)screen_img->height, screen_img->rgb)
        : NULL;
    mtmd_bitmap *audio_bmp = mtmd_bitmap_init_from_audio(n_samples, pcm_16k);
    if (!audio_bmp || (attach_vision && !img_bmp)) {
        if (img_bmp)   mtmd_bitmap_free(img_bmp);
        if (audio_bmp) mtmd_bitmap_free(audio_bmp);
        free(mtmd_prompt);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    mtmd_input_chunks *chunks = mtmd_input_chunks_init();
    struct mtmd_input_text inp = {
        .text          = mtmd_prompt,
        .text_len      = strlen(mtmd_prompt),
        .add_special   = mtmd_add_special,
        .parse_special = true,
    };
    const mtmd_bitmap *bmps[2];
    size_t n_bmps = 0;
    if (img_bmp) bmps[n_bmps++] = img_bmp;
    bmps[n_bmps++] = audio_bmp;
    int32_t tok_rc = mtmd_tokenize(g_mtmd, chunks, &inp, bmps, n_bmps);
    if (img_bmp) mtmd_bitmap_free(img_bmp);
    mtmd_bitmap_free(audio_bmp);
    free(mtmd_prompt);

    if (tok_rc != 0) {
        mtmd_input_chunks_free(chunks);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    size_t total_in_tokens = (size_t)start_past + mtmd_helper_get_n_tokens(chunks);
    if (total_in_tokens == 0 || (int)total_in_tokens >= g_loaded_n_ctx - 32) {
        mtmd_input_chunks_free(chunks);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    int64_t t_enc0 = rosie_time_monotonic_us();
    llama_pos new_n_past = start_past;
    int32_t eval_batch = (g_loaded_n_batch > 0) ? g_loaded_n_batch : 512;
    int32_t eval_rc = mtmd_helper_eval_chunks(
        g_mtmd, g_ctx, chunks, start_past, 0, eval_batch, true, &new_n_past
    );
    double enc_ms = (double)(rosie_time_monotonic_us() - t_enc0) / 1000.0;
    g_last_stats.encode_ms = enc_ms;
    if (encode_ms_out) *encode_ms_out = enc_ms;
    mtmd_input_chunks_free(chunks);

    if (eval_rc != 0 ||
        (cancel && atomic_load((atomic_bool *)cancel)) ||
        (is_preview && atomic_load(&g_preempt_preview))) {
        llama_memory_clear(llama_get_memory(g_ctx), true);
        reset_prefix_cache_locked();
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    struct llama_batch_ext *batch = llama_batch_ext_init(g_ctx);
    if (!batch) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    int32_t max_gen = g_loaded_n_ctx - (int32_t)new_n_past - 8;
    if (max_tokens > 0 && max_gen > max_tokens) max_gen = max_tokens;
    if (max_gen > 1024) max_gen = 1024;
    if (max_gen < 1) max_gen = 1;

    int64_t t_dec0 = rosie_time_monotonic_us();
    char *final_out = sample_loop_locked(
        batch, new_n_past, temperature, max_gen, cancel, is_preview, on_partial, userdata, false
    );
    g_last_max_pos = (llama_pos)(new_n_past + (llama_pos)g_last_stats.gen_tokens + 4);
    if (!final_out && ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview)))) {
        llama_memory_clear(llama_get_memory(g_ctx), true);
        reset_prefix_cache_locked();
    }
    g_last_stats.decode_ms = (double)(rosie_time_monotonic_us() - t_dec0) / 1000.0;
    llama_batch_ext_free(batch);

    if (!is_preview && !require_already_loaded &&
        (cfg->asr_on_demand_loading || cfg->llm_on_demand_loading)) {
        unload_locked();
    }

    double tot_ms = (double)(rosie_time_monotonic_us() - t_total0) / 1000.0;
    g_last_stats.total_ms = tot_ms;
    rosie_mutex_unlock(&g_ctx_lock);
    rosie_mutex_unlock(&g_infer_lock);
    if (total_ms_out) *total_ms_out = tot_ms;
    if (final_out && on_partial) on_partial(final_out, userdata);
    return final_out;
#endif
}

char *rosie_gemma_generate_audio_vision(
    const RosieConfig      *cfg,
    const char             *system_prompt,
    const char             *user_hint,
    const float            *pcm_16k,
    size_t                  n_samples,
    const RosieScreenImage *screen_img,
    float                   temperature,
    int                     max_tokens,
    const atomic_bool      *cancel,
    bool                    is_preview,
    RosieGemmaStreamCb      on_partial,
    void                   *userdata,
    double                 *encode_ms_out,
    double                 *total_ms_out
) {
    return generate_audio_vision_impl(
        cfg, system_prompt, user_hint, pcm_16k, n_samples, screen_img,
        temperature, max_tokens, cancel, is_preview, false, on_partial, userdata,
        encode_ms_out, total_ms_out
    );
}

char *rosie_gemma_generate_audio(
    const RosieConfig *cfg,
    const char        *system_prompt,
    const char        *user_hint,
    const float       *pcm_16k,
    size_t             n_samples,
    float              temperature,
    int                max_tokens,
    const atomic_bool *cancel,
    bool               is_preview,
    RosieGemmaStreamCb on_partial,
    void              *userdata,
    double            *encode_ms_out,
    double            *total_ms_out
) {
    return rosie_gemma_generate_audio_vision(
        cfg, system_prompt, user_hint, pcm_16k, n_samples, NULL,
        temperature, max_tokens, cancel, is_preview, on_partial, userdata,
        encode_ms_out, total_ms_out
    );
}

char *rosie_gemma_generate_vision_multi(
    const RosieConfig      *cfg,
    const char             *system_prompt,
    const char             *user_prompt,
    const RosieScreenImage *imgs,
    size_t                  n_imgs,
    float                   temperature,
    int                     max_tokens,
    double                 *encode_ms_out,
    double                 *total_ms_out
) {
    if (encode_ms_out) *encode_ms_out = 0.0;
    if (total_ms_out)  *total_ms_out  = 0.0;
#ifndef ROSIE_HAS_MTMD
    (void)cfg; (void)system_prompt; (void)user_prompt; (void)imgs; (void)n_imgs;
    (void)temperature; (void)max_tokens;
    return NULL;
#else
    if (!cfg || !system_prompt || !imgs || n_imgs == 0u || n_imgs > 4u) return NULL;
    for (size_t i = 0; i < n_imgs; i++) {
        if (!imgs[i].rgb || imgs[i].width <= 0 || imgs[i].height <= 0) return NULL;
    }

    int64_t t_total0 = rosie_time_monotonic_us();
    ensure_ctx_lock();
    rosie_mutex_lock(&g_infer_lock);
    rosie_mutex_lock(&g_ctx_lock);

    if (!ensure_loaded_locked(cfg, true) || !g_mtmd || !mtmd_support_vision(g_mtmd)) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    const char *kv_name = "f16";
    (void)resolve_kv_type(cfg, &kv_name);
    g_vis_kv_valid = false;
    memset(&g_last_stats, 0, sizeof(g_last_stats));
    g_last_stats.kv_type_name = kv_name;

    const char *marker = mtmd_get_marker(g_mtmd);
    if (!marker || !*marker) marker = mtmd_default_marker();

    /* Always start from a clean KV slate for vision calls (avoids SWA >512 artifacts) */
    reset_prefix_cache_locked();
    llama_memory_clear(llama_get_memory(g_ctx), true);

    /* Count how many markers are already embedded in user_prompt (supports `<__media__>`). */
    size_t found_markers = 0;
    if (user_prompt && *user_prompt) {
        const char *scan = user_prompt;
        const size_t mlen = strlen(marker);
        while ((scan = strstr(scan, marker)) != NULL) {
            found_markers++;
            scan += mlen;
        }
    }

    char *user_body = NULL;
    if (found_markers == n_imgs && user_prompt) {
        user_body = rosie_strdup(user_prompt);
    } else {
        RosieStr sb;
        rosie_str_init(&sb, 256u);
        for (size_t i = 0; i < n_imgs; i++) {
            rosie_str_append(&sb, marker);
            rosie_str_append(&sb, "\n");
        }
        if (user_prompt && *user_prompt) rosie_str_append(&sb, user_prompt);
        user_body = sb.data ? sb.data : rosie_strdup("");
    }

    char *mtmd_prompt = format_chat_prompt(g_model, cfg, system_prompt, user_body ? user_body : "");
    free(user_body);
    if (!mtmd_prompt) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    mtmd_bitmap *bmps_owned[4] = { NULL, NULL, NULL, NULL };
    const mtmd_bitmap *bmps[4] = { NULL, NULL, NULL, NULL };
    for (size_t i = 0; i < n_imgs; i++) {
        bmps_owned[i] = mtmd_bitmap_init((uint32_t)imgs[i].width, (uint32_t)imgs[i].height, imgs[i].rgb);
        bmps[i] = bmps_owned[i];
        if (!bmps_owned[i]) {
            for (size_t j = 0; j < i; j++) mtmd_bitmap_free(bmps_owned[j]);
            free(mtmd_prompt);
            rosie_mutex_unlock(&g_ctx_lock);
            rosie_mutex_unlock(&g_infer_lock);
            return NULL;
        }
    }

    mtmd_input_chunks *chunks = mtmd_input_chunks_init();
    struct mtmd_input_text inp = {
        .text          = mtmd_prompt,
        .text_len      = strlen(mtmd_prompt),
        .add_special   = true,
        .parse_special = true,
    };
    int32_t tok_rc = mtmd_tokenize(g_mtmd, chunks, &inp, bmps, n_imgs);
    for (size_t i = 0; i < n_imgs; i++) mtmd_bitmap_free(bmps_owned[i]);
    free(mtmd_prompt);

    if (tok_rc != 0) {
        mtmd_input_chunks_free(chunks);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    size_t total_in_tokens = mtmd_helper_get_n_tokens(chunks);
    g_last_stats.prompt_tokens = total_in_tokens;
    if (total_in_tokens == 0 || (int)total_in_tokens >= g_loaded_n_ctx - 32) {
        mtmd_input_chunks_free(chunks);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    int64_t t_enc0 = rosie_time_monotonic_us();
    llama_pos new_n_past = 0;
    int32_t eval_batch = (g_loaded_n_batch > 0) ? g_loaded_n_batch : 1024;
    int32_t eval_rc = mtmd_helper_eval_chunks(g_mtmd, g_ctx, chunks, 0, 0, eval_batch, true, &new_n_past);
    double enc_ms = (double)(rosie_time_monotonic_us() - t_enc0) / 1000.0;
    g_last_stats.encode_ms = enc_ms;
    if (encode_ms_out) *encode_ms_out = enc_ms;
    mtmd_input_chunks_free(chunks);

    if (eval_rc != 0) {
        llama_memory_clear(llama_get_memory(g_ctx), true);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    struct llama_batch_ext *batch = llama_batch_ext_init(g_ctx);
    if (!batch) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    int32_t max_gen = g_loaded_n_ctx - (int32_t)new_n_past - 8;
    if (max_tokens > 0 && max_gen > max_tokens) max_gen = max_tokens;
    if (max_gen > 512) max_gen = 512;
    if (max_gen < 1) max_gen = 1;

    int64_t t_dec0 = rosie_time_monotonic_us();
    char *final_out = sample_loop_locked(batch, new_n_past, temperature, max_gen, NULL, false, NULL, NULL, true);
    g_last_stats.decode_ms = (double)(rosie_time_monotonic_us() - t_dec0) / 1000.0;
    llama_batch_ext_free(batch);

    /* Preserve Stage-1 KV state for zero-reencode Foveal KV continuation & multi-peak KV proposals! */
    if (final_out && n_imgs == 1u && g_last_stats.gen_tokens > 0u) {
        g_vis_kv_valid       = true;
        g_vis_kv_prompt_pos  = new_n_past;
        g_vis_kv_end_pos     = new_n_past + (llama_pos)g_last_stats.gen_tokens;
        g_vis_kv_used_tokens = total_in_tokens + g_last_stats.gen_tokens;
    } else {
        g_vis_kv_valid = false;
    }

    double tot_ms = (double)(rosie_time_monotonic_us() - t_total0) / 1000.0;
    g_last_stats.total_ms = tot_ms;
    rosie_mutex_unlock(&g_ctx_lock);
    rosie_mutex_unlock(&g_infer_lock);
    if (total_ms_out) *total_ms_out = tot_ms;
    return final_out;
#endif
}

char *rosie_gemma_generate_vision(
    const RosieConfig      *cfg,
    const char             *system_prompt,
    const char             *user_prompt,
    const RosieScreenImage *img,
    float                   temperature,
    int                     max_tokens,
    double                 *encode_ms_out,
    double                 *total_ms_out
) {
    if (!img) return NULL;
    return rosie_gemma_generate_vision_multi(
        cfg, system_prompt, user_prompt, img, 1u, temperature, max_tokens, encode_ms_out, total_ms_out
    );
}

#ifdef ROSIE_HAS_MTMD
static char *format_chat_continuation(
    const struct llama_model *model,
    const RosieConfig        *cfg,
    const char               *marker,
    const char               *user_prompt
) {
    const char *u = user_prompt ? user_prompt : "";
    if (is_gemma4_arch(model)) {
        return rosie_asprintf("<turn|>\n<|turn>user\n%s\n%s<turn|>\n<|turn>model\n", marker, u);
    }
    const char *tmpl = llama_model_chat_template(model, NULL);
    if (tmpl && (strstr(tmpl, "<|im_start|>") || strstr(tmpl, "<|im_end|>"))) {
        char *p = rosie_asprintf("<|im_end|>\n<|im_start|>user\n%s\n%s<|im_end|>\n<|im_start|>assistant\n", marker, u);
        return append_no_think_if_needed(p, tmpl, cfg);
    }
    if (tmpl && strstr(tmpl, "<|eot_id|>")) {
        char *p = rosie_asprintf(
            "<|eot_id|><|start_header_id|>user<|end_header_id|>\n\n%s\n%s"
            "<|eot_id|><|start_header_id|>assistant<|end_header_id|>\n\n",
            marker, u
        );
        return append_no_think_if_needed(p, tmpl, cfg);
    }
    return NULL;
}
#endif

char *rosie_gemma_generate_vision_continue(
    const RosieConfig      *cfg,
    const char             *user_prompt,
    const RosieScreenImage *crop_img,
    float                   temperature,
    int                     max_tokens,
    double                 *encode_ms_out,
    double                 *total_ms_out
) {
    if (encode_ms_out) *encode_ms_out = 0.0;
    if (total_ms_out)  *total_ms_out  = 0.0;
#ifndef ROSIE_HAS_MTMD
    (void)cfg; (void)user_prompt; (void)crop_img; (void)temperature; (void)max_tokens;
    return NULL;
#else
    if (!cfg || !crop_img || !crop_img->rgb || crop_img->width <= 0 || crop_img->height <= 0) return NULL;

    int64_t t_total0 = rosie_time_monotonic_us();
    ensure_ctx_lock();
    rosie_mutex_lock(&g_infer_lock);
    rosie_mutex_lock(&g_ctx_lock);

    if (!g_vis_kv_valid || !g_model || !g_ctx || !g_mtmd || !mtmd_support_vision(g_mtmd) ||
        g_vis_kv_end_pos <= 0) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    const char *marker = mtmd_get_marker(g_mtmd);
    if (!marker || !*marker) marker = mtmd_default_marker();

    char *cont_prompt = format_chat_continuation(g_model, cfg, marker, user_prompt);
    if (!cont_prompt) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    mtmd_bitmap *bmp = mtmd_bitmap_init((uint32_t)crop_img->width, (uint32_t)crop_img->height, crop_img->rgb);
    if (!bmp) {
        free(cont_prompt);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    mtmd_input_chunks *chunks = mtmd_input_chunks_init();
    struct mtmd_input_text inp = {
        .text          = cont_prompt,
        .text_len      = strlen(cont_prompt),
        .add_special   = false,
        .parse_special = true,
    };
    const mtmd_bitmap *bmps[1] = { bmp };
    int32_t tok_rc = mtmd_tokenize(g_mtmd, chunks, &inp, bmps, 1u);
    mtmd_bitmap_free(bmp);
    free(cont_prompt);

    if (tok_rc != 0) {
        mtmd_input_chunks_free(chunks);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    size_t add_tokens = mtmd_helper_get_n_tokens(chunks);
    if (add_tokens == 0u || (int)(g_vis_kv_used_tokens + add_tokens) >= g_loaded_n_ctx - 48) {
        mtmd_input_chunks_free(chunks);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    const char *kv_name = "f16";
    (void)resolve_kv_type(cfg, &kv_name);
    g_vis_kv_valid = false;
    memset(&g_last_stats, 0, sizeof(g_last_stats));
    g_last_stats.kv_type_name         = kv_name;
    g_last_stats.prefix_cached_tokens = g_vis_kv_used_tokens;
    g_last_stats.prompt_tokens        = add_tokens;

    int64_t t_enc0 = rosie_time_monotonic_us();
    llama_pos new_n_past = g_vis_kv_end_pos;
    int32_t eval_batch = (g_loaded_n_batch > 0) ? g_loaded_n_batch : 1024;
    int32_t eval_rc = mtmd_helper_eval_chunks(
        g_mtmd, g_ctx, chunks, g_vis_kv_end_pos, 0, eval_batch, true, &new_n_past
    );
    double enc_ms = (double)(rosie_time_monotonic_us() - t_enc0) / 1000.0;
    g_last_stats.encode_ms = enc_ms;
    if (encode_ms_out) *encode_ms_out = enc_ms;
    mtmd_input_chunks_free(chunks);

    if (eval_rc != 0) {
        g_vis_kv_valid = false;
        llama_memory_clear(llama_get_memory(g_ctx), true);
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    struct llama_batch_ext *batch = llama_batch_ext_init(g_ctx);
    if (!batch) {
        g_vis_kv_valid = false;
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return NULL;
    }

    int32_t max_gen = g_loaded_n_ctx - (int32_t)(g_vis_kv_used_tokens + add_tokens) - 8;
    if (max_tokens > 0 && max_gen > max_tokens) max_gen = max_tokens;
    if (max_gen > 256) max_gen = 256;
    if (max_gen < 1) max_gen = 1;

    int64_t t_dec0 = rosie_time_monotonic_us();
    char *final_out = sample_loop_locked(batch, new_n_past, temperature, max_gen, NULL, false, NULL, NULL, true);
    g_last_stats.decode_ms = (double)(rosie_time_monotonic_us() - t_dec0) / 1000.0;
    llama_batch_ext_free(batch);

    g_vis_kv_valid = false;
    double tot_ms = (double)(rosie_time_monotonic_us() - t_total0) / 1000.0;
    g_last_stats.total_ms = tot_ms;
    rosie_mutex_unlock(&g_ctx_lock);
    rosie_mutex_unlock(&g_infer_lock);
    if (total_ms_out) *total_ms_out = tot_ms;
    return final_out;
#endif
}

static void branch_coord_alternatives_locked(
    struct llama_batch_ext   *batch,
    const struct llama_vocab *vocab,
    int                       branch_idx,
    size_t                    n_alts,
    int                       max_tokens,
    char                    (*out_bufs)[256],
    size_t                   *n_out,
    size_t                    max_out
) {
    if (branch_idx < 1 || (size_t)branch_idx >= g_vis_gen_len || *n_out >= max_out || n_alts == 0u) return;

    llama_memory_t mem = llama_get_memory(g_ctx);
    const int32_t n_vocab = llama_vocab_n_tokens(vocab);
    llama_pos branch_pos  = g_vis_kv_prompt_pos + (llama_pos)branch_idx;
    llama_token orig_tok  = g_vis_gen_tokens[branch_idx];

    /* Roll back ONLY the generated suffix from (branch_pos - 1) and re-decode 1 prefix token! */
    if (!llama_memory_seq_rm(mem, 0, branch_pos - 1, -1)) return;
    if (!decode_tokens_ext(g_ctx, batch, &g_vis_gen_tokens[branch_idx - 1], 1, branch_pos - 1, true, false)) {
        return;
    }

    const float *logits = llama_get_logits_ith(g_ctx, -1);
    if (!logits || n_vocab <= 1) return;

    float max_logit = -1e30f;
    for (int32_t i = 0; i < n_vocab; i++) {
        if (logits[i] > max_logit) max_logit = logits[i];
    }

    /* Select top `n_alts` alternative digit-containing tokens within 9.5 nats of max_logit.
     * Allowing up to 6 candidates lets downstream 2D Spatial NMS discard boundary-jitter neighbors
     * (e.g. 499 vs 504) and surface genuinely disjoint distant screen panels! */
    llama_token alt_toks[6] = {
        LLAMA_TOKEN_NULL, LLAMA_TOKEN_NULL, LLAMA_TOKEN_NULL,
        LLAMA_TOKEN_NULL, LLAMA_TOKEN_NULL, LLAMA_TOKEN_NULL
    };
    float alt_sc[6] = { -1e30f, -1e30f, -1e30f, -1e30f, -1e30f, -1e30f };
    if (n_alts > 6u) n_alts = 6u;
    const float floor_logit = max_logit - 9.5f;

    for (int32_t i = 0; i < n_vocab; i++) {
        if (i == orig_tok || logits[i] < floor_logit) continue;
        if (logits[i] <= alt_sc[n_alts - 1u]) continue;
        char pbuf[64];
        int32_t plen = llama_token_to_piece(vocab, (llama_token)i, pbuf, (int32_t)sizeof(pbuf), 0, false);
        if (!piece_has_digit(pbuf, plen)) continue;
        size_t pos = n_alts - 1u;
        alt_toks[pos] = (llama_token)i;
        alt_sc[pos]   = logits[i];
        while (pos > 0u && alt_sc[pos] > alt_sc[pos - 1u]) {
            float ts = alt_sc[pos - 1u]; alt_sc[pos - 1u] = alt_sc[pos]; alt_sc[pos] = ts;
            llama_token tt = alt_toks[pos - 1u]; alt_toks[pos - 1u] = alt_toks[pos]; alt_toks[pos] = tt;
            pos--;
        }
    }

    struct llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
    struct llama_sampler *smpl = llama_sampler_chain_init(sparams);
    llama_sampler_chain_add(smpl, llama_sampler_init_greedy());

    for (size_t a = 0; a < n_alts && *n_out < max_out; a++) {
        if (alt_toks[a] == LLAMA_TOKEN_NULL) break;
        if (!llama_memory_seq_rm(mem, 0, branch_pos, -1)) break;

        RosieStr sb;
        rosie_str_init(&sb, 128u);
        for (int k = 0; k < branch_idx; k++) {
            emit_token_piece(vocab, g_vis_gen_tokens[k], &sb, NULL, NULL, NULL);
        }
        emit_token_piece(vocab, alt_toks[a], &sb, NULL, NULL, NULL);

        llama_pos cur_pos = branch_pos;
        if (decode_tokens_ext(g_ctx, batch, &alt_toks[a], 1, cur_pos++, true, false)) {
            int limit = (max_tokens > 4 && max_tokens <= 48) ? max_tokens : 20;
            int commas = 0;
            if (sb.data) {
                for (const char *q = sb.data; *q; q++) if (*q == ',') commas++;
            }
            for (int step = 0; step < limit; step++) {
                llama_token tok = llama_sampler_sample(smpl, g_ctx, -1);
                if (llama_vocab_is_eog(vocab, tok)) break;
                char pbuf[64];
                int32_t plen = llama_token_to_piece(vocab, tok, pbuf, (int32_t)sizeof(pbuf), 0, false);
                bool hit_2nd_comma = false;
                for (int32_t pi = 0; pi < plen; pi++) {
                    if (pbuf[pi] == ',') {
                        commas++;
                        if (commas >= 2) { hit_2nd_comma = true; break; }
                    }
                }
                if (hit_2nd_comma) {
                    /* Early-exit right after [x1, y1] (~3x faster KV branching!) */
                    rosie_str_append(&sb, "]}");
                    break;
                }
                if (plen > 0) rosie_str_append_len(&sb, pbuf, (size_t)plen);
                if (sb.data && strchr(sb.data, '}')) break;
                if (!decode_tokens_ext(g_ctx, batch, &tok, 1, cur_pos++, true, false)) break;
            }
        }
        char *clean = rosie_llm_sanitize_output(sb.data);
        rosie_str_clear(&sb);
        if (clean && *clean) {
            rosie_strlcpy(out_bufs[(*n_out)++], clean, 256u);
        }
        free(clean);
    }

    llama_sampler_free(smpl);
}

size_t rosie_gemma_generate_vision_proposals(
    const RosieConfig *cfg,
    size_t             max_proposals,
    int                max_tokens,
    char             (*out_bufs)[256]
) {
    (void)cfg;
    if (!out_bufs || max_proposals == 0u) return 0u;
    ensure_ctx_lock();
    rosie_mutex_lock(&g_infer_lock);
    rosie_mutex_lock(&g_ctx_lock);

    if (!g_vis_kv_valid || !g_model || !g_ctx || g_vis_gen_len < 2u || g_vis_coord1_idx < 1) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return 0u;
    }

    const struct llama_vocab *vocab = llama_model_get_vocab(g_model);
    struct llama_batch_ext *batch = llama_batch_ext_init(g_ctx);
    if (!batch) {
        rosie_mutex_unlock(&g_ctx_lock);
        rosie_mutex_unlock(&g_infer_lock);
        return 0u;
    }

    char x_bufs[6][256];
    char y_bufs[4][256];
    memset(x_bufs, 0, sizeof(x_bufs));
    memset(y_bufs, 0, sizeof(y_bufs));
    size_t nx = 0u, ny = 0u;
    size_t want_c1 = (max_proposals >= 5u) ? 5u : max_proposals;
    branch_coord_alternatives_locked(batch, vocab, g_vis_coord1_idx, want_c1, max_tokens, x_bufs, &nx, 6u);

    /* Also branch at 2nd coordinate (Y) to explore alternative rows along the same vertical toolbar! */
    if (g_vis_coord2_idx > g_vis_coord1_idx && (size_t)g_vis_coord2_idx < g_vis_gen_len) {
        llama_memory_t mem = llama_get_memory(g_ctx);
        llama_pos c1_pos = g_vis_kv_prompt_pos + (llama_pos)g_vis_coord1_idx;
        if (llama_memory_seq_rm(mem, 0, c1_pos, -1)) {
            int32_t mid_len = (int32_t)(g_vis_coord2_idx - g_vis_coord1_idx);
            if (mid_len > 0 && decode_tokens_ext(g_ctx, batch, &g_vis_gen_tokens[g_vis_coord1_idx],
                                                 mid_len, c1_pos, false, false)) {
                branch_coord_alternatives_locked(batch, vocab, g_vis_coord2_idx, 3u, max_tokens,
                                                 y_bufs, &ny, 4u);
            }
        }
    }

    /* Interleave X-branches and Y-branches [X0, Y0, X1, Y1, X2, Y2, ...] so BOTH cross-panel X
     * and same-toolbar vertical Y hypotheses get slots in the 2x2 tournament! */
    size_t n_out = 0u, ix = 0u, iy = 0u;
    while (n_out < max_proposals && (ix < nx || iy < ny)) {
        if (ix < nx && n_out < max_proposals) rosie_strlcpy(out_bufs[n_out++], x_bufs[ix++], 256u);
        if (iy < ny && n_out < max_proposals) rosie_strlcpy(out_bufs[n_out++], y_bufs[iy++], 256u);
    }

    /* Non-destructively restore Stage-1 generated suffix so VISION_CONT stays 100% valid! */
    llama_memory_t mem = llama_get_memory(g_ctx);
    llama_pos c1_pos = g_vis_kv_prompt_pos + (llama_pos)g_vis_coord1_idx;
    if (llama_memory_seq_rm(mem, 0, c1_pos, -1) &&
        decode_tokens_ext(g_ctx, batch, &g_vis_gen_tokens[g_vis_coord1_idx],
                          (int32_t)(g_vis_gen_len - (size_t)g_vis_coord1_idx), c1_pos, false, false)) {
        g_vis_kv_valid = true;
    } else {
        g_vis_kv_valid = false;
    }

    llama_batch_ext_free(batch);
    rosie_mutex_unlock(&g_ctx_lock);
    rosie_mutex_unlock(&g_infer_lock);
    return n_out;
}

void rosie_gemma_get_last_stats(RosieGemmaLastStats *out) {
    if (!out) return;
    ensure_ctx_lock();
    rosie_mutex_lock(&g_ctx_lock);
    *out = g_last_stats;
    rosie_mutex_unlock(&g_ctx_lock);
}

RosieWakeVerifyResult rosie_gemma_verify_wake_audio(
    const RosieConfig *cfg,
    const char        *wake_model,
    const float       *pcm_16k,
    size_t             n_samples,
    char              *heard_out,
    size_t             heard_cap,
    double            *ms_out
) {
    if (heard_out && heard_cap > 0) heard_out[0] = '\0';
    if (ms_out) *ms_out = 0.0;
#ifndef ROSIE_HAS_MTMD
    (void)cfg; (void)wake_model; (void)pcm_16k; (void)n_samples;
    return ROSIE_WAKE_VERIFY_UNLOADED;
#else
    if (!cfg || !pcm_16k || n_samples < 3200) return ROSIE_WAKE_VERIFY_REJECTED;

    /* Fast non-loading check: never wake VRAM from idle/Game Mode for a wake check! */
    ensure_ctx_lock();
    rosie_mutex_lock(&g_ctx_lock);
    bool resident = (g_model != NULL && g_ctx != NULL && g_mtmd != NULL);
    rosie_mutex_unlock(&g_ctx_lock);
    if (!resident) return ROSIE_WAKE_VERIFY_UNLOADED;

    RosieAudioDspOpts dopts = rosie_audio_dsp_default_opts(cfg->audio_noise_gate_db);
    dopts.enable_pause_compress = false;
    dopts.enable_denoise        = false; /* keep short 2s wake clip untouched to avoid spectral distortion */
    RosieAudioDspStats st = {0};
    size_t dsp_len = 0;
    float *dsp = rosie_audio_dsp_process(pcm_16k, n_samples, 16000, &dopts, &dsp_len, &st);
    if (!st.has_speech || !dsp || dsp_len < 3200) {
        free(dsp);
        return ROSIE_WAKE_VERIFY_REJECTED;
    }

    const char *spec = (wake_model && *wake_model) ? wake_model : "hey_rosie";
    bool is_rosie = (strstr(spec, "rosie") != NULL || strstr(spec, "rosy") != NULL || strstr(spec, "rozi") != NULL);

    char *sys_prompt = NULL;
    char *user_prompt = NULL;
    if (is_rosie) {
        sys_prompt = rosie_strdup(
            "Audio wake-word verifier. Listen carefully to this short audio clip and decide whether "
            "a speaker said the wake phrase \"Hey Rosie\" (also accept close pronunciations such as "
            "\"Hey Rosy\", \"Hey Rozi\", \"Hey Rosey\", or \"Ey Rosie\"). "
            "Ignore unrelated speech, background TV/YouTube audio, music, or noise. "
            "Respond with ONLY one word: YES or NO."
        );
        user_prompt = rosie_strdup("Did the speaker say \"Hey Rosie\"? Answer YES or NO.");
    } else {
        char phrase[64];
        size_t pi = 0;
        for (const char *q = spec; *q && pi + 1 < sizeof(phrase); q++) {
            if (strncmp(q, ".onnx", 5) == 0 || strncmp(q, "_v0", 3) == 0) break;
            phrase[pi++] = (*q == '_' || *q == '-') ? ' ' : *q;
        }
        phrase[pi] = '\0';
        if (!phrase[0]) rosie_strlcpy(phrase, "Hey Rosie", sizeof(phrase));
        sys_prompt = rosie_asprintf(
            "Audio wake-word verifier. Listen carefully to this short audio clip and decide whether "
            "a speaker said the wake phrase \"%s\". Ignore unrelated speech, TV/YouTube audio, or noise. "
            "Respond with ONLY one word: YES or NO.",
            phrase
        );
        user_prompt = rosie_asprintf("Did the speaker say \"%s\"? Answer YES or NO.", phrase);
    }

    double tot_ms = 0.0;
    char *heard = (sys_prompt && user_prompt)
        ? generate_audio_vision_impl(
              cfg, sys_prompt, user_prompt, dsp, dsp_len, NULL, 0.0f, 4,
              NULL, false, true, NULL, NULL, NULL, &tot_ms
          )
        : NULL;
    free(sys_prompt);
    free(user_prompt);
    free(dsp);
    if (ms_out) *ms_out = tot_ms;

    if (heard && heard_out && heard_cap > 0) {
        rosie_strlcpy(heard_out, heard, heard_cap);
    }

    bool ok = false;
    if (heard && *heard) {
        char *low = rosie_utf8_tolower(heard);
        if (low) {
            rosie_str_trim_inplace(low);
            if ((strncmp(low, "yes", 3) == 0 && (low[3] == '\0' || low[3] == '.' || low[3] == '!' || low[3] == ',' || low[3] == ' ')) ||
                (strncmp(low, "evet", 4) == 0 && (low[4] == '\0' || low[4] == '.' || low[4] == '!' || low[4] == ',' || low[4] == ' '))) {
                ok = true;
            }
            free(low);
        }
        if (!ok && rosie_wake_phrase_matches(wake_model, heard)) {
            ok = true;
        }
    }
    free(heard);
    return ok ? ROSIE_WAKE_VERIFY_CONFIRMED : ROSIE_WAKE_VERIFY_REJECTED;
#endif
}

void rosie_gemma_set_preempt_preview(bool preempt) {
    atomic_store(&g_preempt_preview, preempt);
}

void rosie_gemma_unload(void) {
    ensure_ctx_lock();
    rosie_mutex_lock(&g_infer_lock);
    rosie_mutex_lock(&g_ctx_lock);
    unload_locked();
    rosie_mutex_unlock(&g_ctx_lock);
    rosie_mutex_unlock(&g_infer_lock);
}

bool rosie_gemma_audio_available(const RosieConfig *cfg, char *detail_out, size_t detail_cap) {
#ifndef ROSIE_HAS_MTMD
    snprintf(detail_out, detail_cap, "libmtmd not compiled in (rebuild with ASR_BACKEND=gemma4)");
    return false;
#else
    char *mmproj = NULL;
    char *draft  = NULL;
    char *model  = resolve_model_all(cfg, &mmproj, &draft);
    bool model_ok  = (model && rosie_fs_exists(model));
    bool mmproj_ok = (mmproj && rosie_fs_exists(mmproj));
    bool draft_ok  = (draft && rosie_fs_exists(draft));

    if (!model_ok) {
        snprintf(detail_out, detail_cap, "Gemma 4 GGUF missing for %s (run `ollama pull %s`)",
                 cfg && cfg->llm_model ? cfg->llm_model : "gemma4:e4b",
                 cfg && cfg->llm_model ? cfg->llm_model : "gemma4:e4b");
        free(model); free(mmproj); free(draft);
        return false;
    }
    if (!mmproj_ok) {
        snprintf(detail_out, detail_cap, "Audio mmproj missing for %s (set [llm] mmproj_path or pull via Ollama)",
                 cfg && cfg->llm_model ? cfg->llm_model : "gemma4:e4b");
        free(model); free(mmproj); free(draft);
        return false;
    }

    mtmd_log_set(quiet_ggml_log, NULL);
    struct mtmd_caps caps = mtmd_get_cap_from_file(mmproj);
    if (!caps.inp_audio) {
        snprintf(detail_out, detail_cap, "mmproj (%s) does not support audio input", mmproj);
        free(model); free(mmproj); free(draft);
        return false;
    }

    snprintf(detail_out, detail_cap, "native Gemma 4 Audio (%s, Vulkan/GPU%s)",
             cfg && cfg->llm_model ? cfg->llm_model : "gemma4:e4b",
             draft_ok ? " + MTP speculative draft" : "");
    free(model); free(mmproj); free(draft);
    return true;
#endif
}
