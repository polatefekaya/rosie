/* Pure C17 shared llama.cpp + libmtmd multimodal model context manager (zero GLib). */
#include "volly_gemma_ctx.h"

#include "volly_base.h"
#include "volly_prompt.h"

#include <ggml-backend.h>
#include <llama.h>
#ifdef VOLLY_HAS_MTMD
  #include <mtmd-helper.h>
  #include <mtmd.h>
#endif
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __GLIBC__
  #include <malloc.h>
#endif

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  static INIT_ONCE  g_ctx_once = INIT_ONCE_STATIC_INIT;
  static VollyMutex g_ctx_lock = {0};
  static BOOL CALLBACK ctx_lock_init_cb(PINIT_ONCE o, PVOID p, PVOID *ctx) {
      (void)o; (void)p; (void)ctx;
      volly_mutex_init(&g_ctx_lock);
      return TRUE;
  }
  static void ensure_ctx_lock(void) {
      InitOnceExecuteOnce(&g_ctx_once, ctx_lock_init_cb, NULL, NULL);
  }
#else
  #include <pthread.h>
  static pthread_once_t g_ctx_once = PTHREAD_ONCE_INIT;
  static VollyMutex     g_ctx_lock = {0};
  static void ctx_lock_init_cb(void) {
      volly_mutex_init(&g_ctx_lock);
  }
  static void ensure_ctx_lock(void) {
      pthread_once(&g_ctx_once, ctx_lock_init_cb);
  }
#endif

/* Resident shared state guarded by g_ctx_lock. */
static struct llama_model   *g_model          = NULL;
static struct llama_context *g_ctx            = NULL;
#ifdef VOLLY_HAS_MTMD
static mtmd_context         *g_mtmd           = NULL;
static char                 *g_loaded_mmproj  = NULL;
#endif
static char                 *g_loaded_path    = NULL;
static int                   g_loaded_n_ctx      = 0;
static int                   g_loaded_gpu_layers = -1;
static bool                  g_loaded_gpu        = false;
static bool                  g_backend_inited = false;

/* System-prompt KV prefix cache for fast consecutive text-only LLM calls. */
static llama_token          *g_cached_tokens  = NULL;
static size_t                g_cached_len     = 0;

/* Lock-free flag set by final ASR to preempt an in-flight preview decode on the next token. */
static atomic_bool           g_preempt_preview = false;

static void quiet_ggml_log(enum ggml_log_level level, const char *text, void *userdata) {
    (void)level;
    (void)text;
    (void)userdata;
}

static void reset_prefix_cache_locked(void) {
    free(g_cached_tokens);
    g_cached_tokens = NULL;
    g_cached_len    = 0;
}

/* Extract a digest blob path for a specific Ollama layer mediaType (e.g. model or projector). */
static char *extract_ollama_layer_blob(const char *root, const char *manifest, const char *media_type) {
    char *needle = volly_asprintf("\"%s\"", media_type);
    if (!needle) return NULL;
    const char *marker = strstr(manifest, needle);
    free(needle);
    if (!marker) return NULL;

    const char *dig_key = strstr(marker, "\"digest\"");
    if (!dig_key) return NULL;

    char *digest = volly_json_extract_string(dig_key, "digest");
    char *blob   = NULL;
    if (digest && volly_str_starts_with(digest, "sha256:")) {
        char *cand = volly_asprintf("%s/blobs/sha256-%s", root, digest + 7);
        if (cand && volly_fs_exists(cand)) {
            blob = cand;
        } else {
            free(cand);
        }
    }
    free(digest);
    return blob;
}

static char *resolve_ollama_blobs(const char *model_spec, char **mmproj_out) {
    if (mmproj_out) *mmproj_out = NULL;
    if (!model_spec || !*model_spec) return NULL;

    const char *colon = strchr(model_spec, ':');
    char *repo = colon ? volly_strndup(model_spec, (size_t)(colon - model_spec)) : volly_strdup(model_spec);
    char *tag  = (colon && colon[1]) ? volly_strdup(colon + 1) : volly_strdup("latest");

    const char *env_models = volly_env("OLLAMA_MODELS");
    const char *home       = volly_env("HOME");
    char *home_ollama      = home ? volly_fs_join(home, ".ollama/models") : NULL;
    const char *roots[]    = {
        env_models,
        "/mnt/cachy_storage/ollama/models",
        home_ollama,
        "/usr/share/ollama/.ollama/models",
        "/var/lib/ollama/.ollama/models",
    };

    char *resolved = NULL;
    for (size_t i = 0; i < VOLLY_ARRAY_LEN(roots) && !resolved; i++) {
        if (!roots[i] || !*roots[i]) continue;
        char *mpath = volly_asprintf("%s/manifests/registry.ollama.ai/library/%s/%s",
                                     roots[i], repo, tag);
        char *manifest = volly_fs_read_file(mpath, NULL);
        free(mpath);
        if (!manifest) continue;

        resolved = extract_ollama_layer_blob(roots[i], manifest, "application/vnd.ollama.image.model");
        if (resolved && mmproj_out) {
            *mmproj_out = extract_ollama_layer_blob(roots[i], manifest, "application/vnd.ollama.image.projector");
        }
        free(manifest);
    }

    free(home_ollama);
    free(repo);
    free(tag);
    return resolved;
}

char *volly_gemma_resolve_model(const VollyConfig *cfg, char **mmproj_out) {
    if (mmproj_out) *mmproj_out = NULL;
    if (!cfg) return NULL;

    if (mmproj_out && cfg->llm_mmproj_path && *cfg->llm_mmproj_path &&
        volly_fs_exists(cfg->llm_mmproj_path)) {
        *mmproj_out = volly_strdup(cfg->llm_mmproj_path);
    }

    if (cfg->llm_gguf_path && *cfg->llm_gguf_path && volly_fs_exists(cfg->llm_gguf_path)) {
        return volly_strdup(cfg->llm_gguf_path);
    }

    const char *spec = (cfg->llm_model && *cfg->llm_model) ? cfg->llm_model : "gemma4:e4b";
    if (volly_fs_is_abs(spec) && volly_fs_exists(spec)) {
        return volly_strdup(spec);
    }

    char *sanitized = volly_strdup(spec);
    for (char *p = sanitized; p && *p; p++) {
        if (*p == ':' || *p == '/') *p = '-';
    }
    char *fname = volly_str_ends_with(sanitized, ".gguf")
        ? volly_strdup(sanitized)
        : volly_asprintf("%s.gguf", sanitized);
    char *mm_fname = volly_asprintf("mmproj-%s.gguf", sanitized);
    free(sanitized);

    char *data_dir  = volly_user_data_dir();
    char *model_dir = volly_fs_join3(data_dir, "volly", "models");
    char *cand      = volly_fs_join(model_dir, fname);
    char *mm_cand   = volly_fs_join(model_dir, mm_fname);
    free(model_dir);
    free(data_dir);
    free(fname);
    free(mm_fname);

    if (volly_fs_exists(cand)) {
        if (mmproj_out && !*mmproj_out && volly_fs_exists(mm_cand)) {
            *mmproj_out = mm_cand;
        } else {
            free(mm_cand);
        }
        return cand;
    }
    free(mm_cand);

    char *ollama_mmproj = NULL;
    char *ollama_blob   = resolve_ollama_blobs(spec, (mmproj_out && !*mmproj_out) ? &ollama_mmproj : NULL);
    if (ollama_blob) {
        free(cand);
        if (mmproj_out && !*mmproj_out) {
            *mmproj_out = ollama_mmproj;
        } else {
            free(ollama_mmproj);
        }
        return ollama_blob;
    }
    free(ollama_mmproj);
    return cand; /* return expected Volly path for helpful `volly doctor` diagnostics */
}

static void unload_locked(void) {
    reset_prefix_cache_locked();
#ifdef VOLLY_HAS_MTMD
    if (g_mtmd) {
        mtmd_free(g_mtmd);
        g_mtmd = NULL;
    }
    free(g_loaded_mmproj);
    g_loaded_mmproj = NULL;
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
    g_loaded_path  = NULL;
    g_loaded_n_ctx      = 0;
    g_loaded_gpu_layers = -1;
    g_loaded_gpu        = false;
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

static bool ensure_loaded_locked(const VollyConfig *cfg, bool want_audio) {
    char *mmproj = NULL;
    char *path   = volly_gemma_resolve_model(cfg, want_audio ? &mmproj : NULL);
    if (!path || !volly_fs_exists(path)) {
        free(path);
        free(mmproj);
        return false;
    }

    int want_ctx = (cfg && cfg->llm_n_ctx >= 512) ? cfg->llm_n_ctx : 1536;
    if (want_audio && want_ctx < 8192) {
        /* 8192 tokens with Q8_0 KV cache uses only ~60 MiB on Gemma 4 and handles >90s audio cleanly. */
        want_ctx = 8192;
    }
    bool want_gpu    = cfg ? cfg->llm_use_gpu : true;
    int  want_layers = want_gpu ? ((cfg && cfg->llm_gpu_layers > 0) ? cfg->llm_gpu_layers : 99) : 0;

    bool text_matches = (g_model && g_ctx && volly_str_eq(g_loaded_path, path) &&
                         g_loaded_n_ctx >= want_ctx && g_loaded_gpu == want_gpu &&
                         g_loaded_gpu_layers == want_layers);
#ifdef VOLLY_HAS_MTMD
    bool audio_matches = (!want_audio) ||
                         (g_mtmd && mmproj && volly_str_eq(g_loaded_mmproj, mmproj));
#else
    bool audio_matches = !want_audio;
#endif

    if (text_matches && audio_matches) {
        free(path);
        free(mmproj);
        return true;
    }

#ifdef VOLLY_HAS_MTMD
    /* Fast path: text model is already loaded with sufficient context; attach mmproj without reloading GGUF! */
    if (text_matches && want_audio && !g_mtmd && mmproj && volly_fs_exists(mmproj)) {
        struct mtmd_context_params mp = mtmd_context_params_default();
        mp.use_gpu         = want_gpu;
        mp.print_timings   = false;
        mp.n_threads       = (cfg && cfg->llm_threads > 0) ? cfg->llm_threads : 4;
        mp.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
        mp.warmup          = true;
        mtmd_log_set(quiet_ggml_log, NULL);
        mtmd_helper_log_set(quiet_ggml_log, NULL);
        g_mtmd = mtmd_init_from_file(mmproj, g_model, mp);
        if (g_mtmd && mtmd_support_audio(g_mtmd)) {
            g_loaded_mmproj = mmproj;
            free(path);
            return true;
        }
        if (g_mtmd) {
            mtmd_free(g_mtmd);
            g_mtmd = NULL;
        }
        free(path);
        free(mmproj);
        return false;
    }
#endif

    unload_locked();

    if (!g_backend_inited) {
        llama_log_set(quiet_ggml_log, NULL);
#ifdef VOLLY_HAS_MTMD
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
    mparams.n_gpu_layers = want_gpu ? ((cfg && cfg->llm_gpu_layers > 0) ? cfg->llm_gpu_layers : 99) : 0;

    g_model = llama_model_load_from_file(path, mparams);
    if (!g_model) {
        free(path);
        free(mmproj);
        return false;
    }

    struct llama_context_params cparams = llama_context_default_params();
    cparams.n_ctx           = (uint32_t)want_ctx;
    cparams.n_batch         = want_audio ? 1024 : 512;
    cparams.n_ubatch        = want_audio ? 1024 : 512;
    cparams.type_k          = GGML_TYPE_Q8_0;
    cparams.type_v          = GGML_TYPE_Q8_0;
    cparams.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
    if (cfg && cfg->llm_threads > 0) {
        cparams.n_threads       = cfg->llm_threads;
        cparams.n_threads_batch = cfg->llm_threads;
    }

    g_ctx = llama_init_from_model(g_model, cparams);
    if (!g_ctx) {
        llama_model_free(g_model);
        g_model = NULL;
        free(path);
        free(mmproj);
        return false;
    }

    g_loaded_path  = path;
    g_loaded_n_ctx      = want_ctx;
    g_loaded_gpu_layers = want_layers;
    g_loaded_gpu        = want_gpu;

#ifdef VOLLY_HAS_MTMD
    if (want_audio) {
        if (!mmproj || !volly_fs_exists(mmproj)) {
            free(mmproj);
            return false;
        }
        struct mtmd_context_params mp = mtmd_context_params_default();
        mp.use_gpu         = want_gpu;
        mp.print_timings   = false;
        mp.n_threads       = (cfg && cfg->llm_threads > 0) ? cfg->llm_threads : 4;
        mp.flash_attn_type = LLAMA_FLASH_ATTN_TYPE_AUTO;
        mp.warmup          = true;
        g_mtmd = mtmd_init_from_file(mmproj, g_model, mp);
        if (!g_mtmd || !mtmd_support_audio(g_mtmd)) {
            if (g_mtmd) {
                mtmd_free(g_mtmd);
                g_mtmd = NULL;
            }
            free(mmproj);
            return false;
        }
        g_loaded_mmproj = mmproj;
        return true;
    }
#endif

    free(mmproj);
    return !want_audio;
}

static char *format_chat_prompt(
    const struct llama_model *model,
    const VollyConfig        *cfg,
    const char               *system_prompt,
    const char               *user_content
) {
    char arch[64] = {0};
    llama_model_meta_val_str(model, "general.architecture", arch, sizeof(arch));

    if (volly_str_starts_with(arch, "gemma4")) {
        bool want_think = (cfg && !cfg->llm_disable_thinking);
        return volly_asprintf(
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
                    return buf;
                }
                free(buf);
            }
        }
    }

    return volly_asprintf(
        "<|im_start|>system\n%s<|im_end|>\n<|im_start|>user\n%s<|im_end|>\n<|im_start|>assistant\n",
        system_prompt, user_content
    );
}

static bool decode_tokens_ext(
    struct llama_context   *ctx,
    struct llama_batch_ext *batch,
    const llama_token      *tokens,
    int32_t                 count,
    llama_pos               start_pos,
    bool                    want_last_logits
) {
    llama_batch_ext_clear(batch);
    for (int32_t i = 0; i < count; i++) {
        int32_t idx = llama_batch_ext_add_token(batch, 0, tokens[i]);
        if (idx < 0) return false;
        llama_pos pos = start_pos + (llama_pos)i;
        llama_batch_ext_set_pos(batch, idx, &pos);
        if (want_last_logits && i + 1 == count) {
            llama_batch_ext_set_output_logits(batch, idx, true);
        }
    }
    return llama_process(ctx, LLAMA_PROCESS_TYPE_DECODE, batch) == 0;
}

static char *sample_loop_locked(
    struct llama_batch_ext *batch,
    llama_pos               start_pos,
    float                   temperature,
    int                     max_gen,
    const atomic_bool      *cancel,
    bool                    is_preview,
    VollyGemmaStreamCb      on_partial,
    void                   *userdata
) {
    const struct llama_vocab *vocab = llama_model_get_vocab(g_model);

    struct llama_sampler_chain_params sparams = llama_sampler_chain_default_params();
    struct llama_sampler *smpl = llama_sampler_chain_init(sparams);
    if (temperature > 0.01f) {
        llama_sampler_chain_add(smpl, llama_sampler_init_temp(temperature));
        llama_sampler_chain_add(smpl, llama_sampler_init_dist(LLAMA_DEFAULT_SEED));
    } else {
        llama_sampler_chain_add(smpl, llama_sampler_init_greedy());
    }

    VollyStr accum;
    volly_str_init(&accum, 256);
    int64_t last_emit_us = 0;
    llama_pos cur_pos = start_pos;
    bool aborted = false;

    for (int32_t step = 0; step < max_gen; step++) {
        if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
            aborted = true;
            break;
        }
        llama_token tok = llama_sampler_sample(smpl, g_ctx, -1);
        if (llama_vocab_is_eog(vocab, tok)) break;

        char piece[256];
        int32_t n_piece = llama_token_to_piece(vocab, tok, piece, (int32_t)sizeof(piece), 0, false);
        if (n_piece > 0) {
            volly_str_append_len(&accum, piece, (size_t)n_piece);
            int64_t now = volly_time_monotonic_us();
            if (on_partial && (now - last_emit_us) >= 25000LL) {
                char *clean = volly_llm_sanitize_output(accum.data);
                if (clean && *clean) {
                    on_partial(clean, userdata);
                    last_emit_us = now;
                }
                free(clean);
            }
        }

        if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
            aborted = true;
            break;
        }
        if (!decode_tokens_ext(g_ctx, batch, &tok, 1, cur_pos++, true)) break;
    }

    llama_sampler_free(smpl);

    if (aborted) {
        volly_str_clear(&accum);
        return NULL;
    }

    char *final_out = volly_llm_sanitize_output(accum.data);
    volly_str_clear(&accum);

    if (final_out && on_partial) {
        on_partial(final_out, userdata);
    }
    return final_out;
}

bool volly_gemma_preload(const VollyConfig *cfg, bool want_audio) {
    ensure_ctx_lock();
    volly_mutex_lock(&g_ctx_lock);
    bool ok = ensure_loaded_locked(cfg, want_audio);
    volly_mutex_unlock(&g_ctx_lock);
    return ok;
}

char *volly_gemma_generate_text(
    const VollyConfig *cfg,
    const char        *system_prompt,
    const char        *user_content,
    float              temperature,
    int                max_tokens,
    VollyGemmaStreamCb on_partial,
    void              *userdata
) {
    if (!cfg || !system_prompt || !user_content) return NULL;

    ensure_ctx_lock();
    volly_mutex_lock(&g_ctx_lock);

    if (!ensure_loaded_locked(cfg, false)) {
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    const struct llama_vocab *vocab = llama_model_get_vocab(g_model);
    char *prompt = format_chat_prompt(g_model, cfg, system_prompt, user_content);
    if (!prompt) {
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    int32_t prompt_len = (int32_t)strlen(prompt);
    int32_t n_tokens = -llama_tokenize(vocab, prompt, prompt_len, NULL, 0, true, true);
    if (n_tokens <= 0 || n_tokens >= g_loaded_n_ctx - 32) {
        free(prompt);
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    llama_token *tokens = (llama_token *)malloc((size_t)n_tokens * sizeof(llama_token));
    if (!tokens) {
        free(prompt);
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }
    int32_t actual = llama_tokenize(vocab, prompt, prompt_len, tokens, n_tokens, true, true);
    free(prompt);
    if (actual <= 0) {
        free(tokens);
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    /* Prefix KV-cache reuse across consecutive text calls. */
    size_t common = 0;
    while (common < g_cached_len && common < (size_t)actual && g_cached_tokens[common] == tokens[common]) {
        common++;
    }
    if (common == (size_t)actual && common > 0) common--;

    llama_memory_t mem = llama_get_memory(g_ctx);
    if (common > 0) {
        if (!llama_memory_seq_rm(mem, 0, (llama_pos)common, -1)) {
            llama_memory_seq_rm(mem, 0, -1, -1);
            common = 0;
        }
    } else {
        llama_memory_seq_rm(mem, 0, -1, -1);
    }

    struct llama_batch_ext *batch = llama_batch_ext_init(g_ctx);
    if (!batch) {
        reset_prefix_cache_locked();
        free(tokens);
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    bool decode_ok = true;
    for (int32_t pos = (int32_t)common; pos < actual; pos += 512) {
        int32_t chunk = (actual - pos > 512) ? 512 : (actual - pos);
        bool is_last  = (pos + chunk >= actual);
        if (!decode_tokens_ext(g_ctx, batch, tokens + pos, chunk, (llama_pos)pos, is_last)) {
            decode_ok = false;
            break;
        }
    }

    if (!decode_ok) {
        llama_batch_ext_free(batch);
        reset_prefix_cache_locked();
        free(tokens);
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    free(g_cached_tokens);
    g_cached_tokens = tokens;
    g_cached_len    = (size_t)actual;

    int32_t max_gen = g_loaded_n_ctx - actual - 8;
    if (max_tokens > 0 && max_gen > max_tokens) max_gen = max_tokens;
    if (max_gen > 512) max_gen = 512;

    char *final_out = sample_loop_locked(
        batch, (llama_pos)actual, temperature, max_gen, NULL, false, on_partial, userdata
    );
    llama_batch_ext_free(batch);

    if (cfg->llm_on_demand_loading) {
        unload_locked();
    }

    volly_mutex_unlock(&g_ctx_lock);
    return final_out;
}

char *volly_gemma_generate_audio(
    const VollyConfig *cfg,
    const char        *system_prompt,
    const char        *user_hint,
    const float       *pcm_16k,
    size_t             n_samples,
    float              temperature,
    int                max_tokens,
    const atomic_bool *cancel,
    bool               is_preview,
    VollyGemmaStreamCb on_partial,
    void              *userdata,
    double            *encode_ms_out,
    double            *total_ms_out
) {
    if (encode_ms_out) *encode_ms_out = 0.0;
    if (total_ms_out)  *total_ms_out  = 0.0;
#ifndef VOLLY_HAS_MTMD
    (void)cfg; (void)system_prompt; (void)user_hint; (void)pcm_16k; (void)n_samples;
    (void)temperature; (void)max_tokens; (void)cancel; (void)is_preview;
    (void)on_partial; (void)userdata;
    return NULL;
#else
    if (!cfg || !system_prompt || !pcm_16k || n_samples == 0) return NULL;
    if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
        return NULL;
    }

    int64_t t_total0 = volly_time_monotonic_us();
    ensure_ctx_lock();
    volly_mutex_lock(&g_ctx_lock);

    if ((cancel && atomic_load((atomic_bool *)cancel)) || (is_preview && atomic_load(&g_preempt_preview))) {
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    if (!ensure_loaded_locked(cfg, true)) {
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    /* Reset KV cache cleanly before audio prefill (guarantees clean SWA/non-causal audio masks). */
    reset_prefix_cache_locked();
    llama_memory_t mem = llama_get_memory(g_ctx);
    llama_memory_seq_rm(mem, 0, -1, -1);

    const char *marker = mtmd_get_marker(g_mtmd);
    if (!marker || !*marker) marker = mtmd_default_marker();

    char *user_body = (user_hint && *user_hint)
        ? volly_asprintf("%s\n%s", marker, user_hint)
        : volly_strdup(marker);
    char *prompt = format_chat_prompt(g_model, cfg, system_prompt, user_body);
    free(user_body);
    if (!prompt) {
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    mtmd_bitmap *audio_bmp = mtmd_bitmap_init_from_audio(n_samples, pcm_16k);
    if (!audio_bmp) {
        free(prompt);
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    mtmd_input_chunks *chunks = mtmd_input_chunks_init();
    struct mtmd_input_text inp = {
        .text          = prompt,
        .text_len      = strlen(prompt),
        .add_special   = true,
        .parse_special = true,
    };
    const mtmd_bitmap *bmps[1] = { audio_bmp };
    int32_t tok_rc = mtmd_tokenize(g_mtmd, chunks, &inp, bmps, 1);
    mtmd_bitmap_free(audio_bmp);
    free(prompt);

    if (tok_rc != 0) {
        mtmd_input_chunks_free(chunks);
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    size_t total_in_tokens = mtmd_helper_get_n_tokens(chunks);
    if (total_in_tokens == 0 || (int)total_in_tokens >= g_loaded_n_ctx - 32) {
        mtmd_input_chunks_free(chunks);
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    int64_t t_enc0 = volly_time_monotonic_us();
    llama_pos new_n_past = 0;
    int32_t eval_rc = mtmd_helper_eval_chunks(
        g_mtmd, g_ctx, chunks, 0, 0, 1024, true, &new_n_past
    );
    double enc_ms = (double)(volly_time_monotonic_us() - t_enc0) / 1000.0;
    if (encode_ms_out) *encode_ms_out = enc_ms;
    mtmd_input_chunks_free(chunks);

    if (eval_rc != 0 ||
        (cancel && atomic_load((atomic_bool *)cancel)) ||
        (is_preview && atomic_load(&g_preempt_preview))) {
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    struct llama_batch_ext *batch = llama_batch_ext_init(g_ctx);
    if (!batch) {
        volly_mutex_unlock(&g_ctx_lock);
        return NULL;
    }

    int32_t max_gen = g_loaded_n_ctx - (int32_t)new_n_past - 8;
    if (max_tokens > 0 && max_gen > max_tokens) max_gen = max_tokens;
    if (max_gen > 1024) max_gen = 1024;
    if (max_gen < 1) max_gen = 1;

    char *final_out = sample_loop_locked(
        batch, new_n_past, temperature, max_gen, cancel, is_preview, on_partial, userdata
    );
    llama_batch_ext_free(batch);

    if (!is_preview && (cfg->asr_on_demand_loading || cfg->llm_on_demand_loading)) {
        unload_locked();
    }

    volly_mutex_unlock(&g_ctx_lock);
    if (total_ms_out) {
        *total_ms_out = (double)(volly_time_monotonic_us() - t_total0) / 1000.0;
    }
    return final_out;
#endif
}

void volly_gemma_set_preempt_preview(bool preempt) {
    atomic_store(&g_preempt_preview, preempt);
}

void volly_gemma_unload(void) {
    ensure_ctx_lock();
    volly_mutex_lock(&g_ctx_lock);
    unload_locked();
    volly_mutex_unlock(&g_ctx_lock);
}

bool volly_gemma_audio_available(const VollyConfig *cfg, char *detail_out, size_t detail_cap) {
#ifndef VOLLY_HAS_MTMD
    snprintf(detail_out, detail_cap, "libmtmd not compiled in (rebuild with ASR_BACKEND=gemma4)");
    return false;
#else
    char *mmproj = NULL;
    char *model  = volly_gemma_resolve_model(cfg, &mmproj);
    bool model_ok  = (model && volly_fs_exists(model));
    bool mmproj_ok = (mmproj && volly_fs_exists(mmproj));

    if (!model_ok) {
        snprintf(detail_out, detail_cap, "Gemma 4 GGUF missing for %s (run `ollama pull %s`)",
                 cfg && cfg->llm_model ? cfg->llm_model : "gemma4:e4b",
                 cfg && cfg->llm_model ? cfg->llm_model : "gemma4:e4b");
        free(model);
        free(mmproj);
        return false;
    }
    if (!mmproj_ok) {
        snprintf(detail_out, detail_cap, "Audio mmproj missing for %s (set [llm] mmproj_path or pull via Ollama)",
                 cfg && cfg->llm_model ? cfg->llm_model : "gemma4:e4b");
        free(model);
        free(mmproj);
        return false;
    }

    mtmd_log_set(quiet_ggml_log, NULL);
    struct mtmd_caps caps = mtmd_get_cap_from_file(mmproj);
    if (!caps.inp_audio) {
        snprintf(detail_out, detail_cap, "mmproj (%s) does not support audio input", mmproj);
        free(model);
        free(mmproj);
        return false;
    }

    snprintf(detail_out, detail_cap, "native Gemma 4 Audio (%s, libmtmd + Vulkan/GPU ready)",
             cfg && cfg->llm_model ? cfg->llm_model : "gemma4:e4b");
    free(model);
    free(mmproj);
    return true;
#endif
}
