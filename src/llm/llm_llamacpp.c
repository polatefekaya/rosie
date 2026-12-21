/* Built-in native C17 llama.cpp LLM backend (compiled when LLM_BACKEND=llamacpp in build.conf).
 *
 * Advantages over running an external Ollama daemon:
 *  - Shares the EXACT SAME libggml + Vulkan/CUDA/Metal runtime as built-in whisper.cpp.
 *  - Loads ONLY the text GGUF (skips Ollama's unused ~942 MB vision/audio mmproj weights!).
 *  - Tight 1536-token Q8_0 KV cache + System-Prompt KV Prefix Caching (skips re-prefilling the
 *    system prompt across consecutive dictations!).
 *  - Direct in-process token streaming into the 144 Hz HUD (zero HTTP/JSON/SSE overhead).
 *  - Deterministic <5 ms VRAM eviction via unload() (for on_demand_loading & Game Mode).
 *  - Zero GLib dependency: 100% portable C17 (Linux / Windows / macOS).
 */
#include "llm.h"

#include "core/volly_base.h"
#include "core/volly_prompt.h"

#include <ggml-backend.h>
#include <llama.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#ifdef __GLIBC__
  #include <malloc.h>
#endif

#ifdef _WIN32
  #define WIN32_LEAN_AND_MEAN
  #include <windows.h>
  static INIT_ONCE  g_llm_once = INIT_ONCE_STATIC_INIT;
  static VollyMutex g_llm_lock = {0};
  static BOOL CALLBACK llm_lock_init_cb(PINIT_ONCE o, PVOID p, PVOID *ctx) {
      (void)o; (void)p; (void)ctx;
      volly_mutex_init(&g_llm_lock);
      return TRUE;
  }
  static void ensure_llm_lock(void) {
      InitOnceExecuteOnce(&g_llm_once, llm_lock_init_cb, NULL, NULL);
  }
#else
  #include <pthread.h>
  static pthread_once_t g_llm_once = PTHREAD_ONCE_INIT;
  static VollyMutex     g_llm_lock = {0};
  static void llm_lock_init_cb(void) {
      volly_mutex_init(&g_llm_lock);
  }
  static void ensure_llm_lock(void) {
      pthread_once(&g_llm_once, llm_lock_init_cb);
  }
#endif

/* Resident llama.cpp state guarded by g_llm_lock. */
static struct llama_model   *g_model          = NULL;
static struct llama_context *g_ctx            = NULL;
static char                 *g_loaded_path    = NULL;
static int                   g_loaded_n_ctx   = 0;
static bool                  g_loaded_gpu     = false;
static bool                  g_backend_inited = false;

/* Prefix KV-cache tracking: keeps the tokenized prompt prefix hot across consecutive dictations! */
static llama_token          *g_cached_tokens  = NULL;
static size_t                g_cached_len     = 0;

static void llama_quiet_log(enum ggml_log_level level, const char *text, void *userdata) {
    (void)level;
    (void)text;
    (void)userdata;
}

static void reset_prefix_cache_locked(void) {
    free(g_cached_tokens);
    g_cached_tokens = NULL;
    g_cached_len    = 0;
}

/* Search Ollama's local manifest directory to reuse an already-pulled GGUF blob (text weights ONLY,
 * skipping the ~942 MB vision/audio mmproj layer!) so users don't have to download models twice.
 */
static char *resolve_ollama_blob_for_model(const char *model_spec) {
    if (!model_spec || !*model_spec) return NULL;

    /* Split "gemma4:e2b" -> repo="gemma4", tag="e2b" (default tag "latest"). */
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

        /* Find the layer with mediaType "application/vnd.ollama.image.model" (skips mmproj/projector!). */
        const char *marker = strstr(manifest, "application/vnd.ollama.image.model\"");
        if (marker) {
            const char *dig_key = strstr(marker, "\"digest\"");
            if (dig_key) {
                char *digest = volly_json_extract_string(dig_key, "digest");
                if (digest && volly_str_starts_with(digest, "sha256:")) {
                    char *blob = volly_asprintf("%s/blobs/sha256-%s", roots[i], digest + 7);
                    if (volly_fs_exists(blob)) {
                        resolved = blob;
                    } else {
                        free(blob);
                    }
                }
                free(digest);
            }
        }
        free(manifest);
    }

    free(home_ollama);
    free(repo);
    free(tag);
    return resolved;
}

/* Resolve GGUF model path:
 *  1. cfg->llm_gguf_path (explicit path)
 *  2. cfg->llm_model if it is already an absolute .gguf path
 *  3. ~/.local/share/volly/models/<model>.gguf (with ':' replaced by '-')
 *  4. Local Ollama text-only GGUF blob (zero re-download, zero mmproj bloat!)
 */
static char *resolve_gguf_path(const VollyConfig *cfg) {
    if (!cfg) return NULL;
    if (cfg->llm_gguf_path && *cfg->llm_gguf_path && volly_fs_exists(cfg->llm_gguf_path)) {
        return volly_strdup(cfg->llm_gguf_path);
    }
    const char *spec = (cfg->llm_model && *cfg->llm_model) ? cfg->llm_model : "gemma4:e2b";
    if (volly_fs_is_abs(spec) && volly_fs_exists(spec)) {
        return volly_strdup(spec);
    }

    /* Check ~/.local/share/volly/models/<sanitized>.gguf */
    char *sanitized = volly_strdup(spec);
    for (char *p = sanitized; p && *p; p++) {
        if (*p == ':' || *p == '/') *p = '-';
    }
    char *fname = volly_str_ends_with(sanitized, ".gguf")
        ? volly_strdup(sanitized)
        : volly_asprintf("%s.gguf", sanitized);
    free(sanitized);

    char *data_dir  = volly_user_data_dir();
    char *model_dir = volly_fs_join3(data_dir, "volly", "models");
    char *cand      = volly_fs_join(model_dir, fname);
    free(model_dir);
    free(data_dir);
    free(fname);

    if (volly_fs_exists(cand)) {
        return cand;
    }

    char *ollama_blob = resolve_ollama_blob_for_model(spec);
    if (ollama_blob) {
        free(cand);
        return ollama_blob;
    }

    return cand; /* return expected Volly path for helpful `volly doctor` hint */
}

static void unload_locked(void) {
    reset_prefix_cache_locked();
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
    g_loaded_n_ctx = 0;
    g_loaded_gpu   = false;
#ifdef __GLIBC__
    malloc_trim(0);
#endif
}

static bool ensure_loaded_locked(const VollyConfig *cfg) {
    char *path = resolve_gguf_path(cfg);
    if (!path || !volly_fs_exists(path)) {
        free(path);
        return false;
    }

    int  want_ctx = (cfg && cfg->llm_n_ctx >= 512) ? cfg->llm_n_ctx : 1536;
    bool want_gpu = cfg ? cfg->llm_use_gpu : true;

    if (g_model && g_ctx && volly_str_eq(g_loaded_path, path) &&
        g_loaded_n_ctx == want_ctx && g_loaded_gpu == want_gpu) {
        free(path);
        return true;
    }

    unload_locked();

    if (!g_backend_inited) {
        llama_log_set(llama_quiet_log, NULL);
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
        return false;
    }

    struct llama_context_params cparams = llama_context_default_params();
    cparams.n_ctx           = (uint32_t)want_ctx;
    cparams.n_batch         = 512;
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
        return false;
    }

    g_loaded_path  = path;
    g_loaded_n_ctx = want_ctx;
    g_loaded_gpu   = want_gpu;
    return true;
}

static char *format_chat_prompt(
    const struct llama_model *model,
    const VollyConfig        *cfg,
    const char               *system_prompt,
    const char               *user_content
) {
    char arch[64] = {0};
    llama_model_meta_val_str(model, "general.architecture", arch, sizeof(arch));

    /* Native Gemma 4 canonical turn format: omit <|think|> in system turn when disable_thinking=true. */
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

    /* Clean ChatML fallback if model GGUF lacks an embedded chat template. */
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

static char *llamacpp_generate(
    const VollyConfig *cfg,
    const char        *system_prompt,
    const char        *user_content,
    float              temperature,
    VoxLlmStreamCb     on_partial,
    void              *userdata
) {
    if (!cfg || !system_prompt || !user_content) return NULL;

    ensure_llm_lock();
    volly_mutex_lock(&g_llm_lock);

    if (!ensure_loaded_locked(cfg)) {
        volly_mutex_unlock(&g_llm_lock);
        return NULL;
    }

    const struct llama_vocab *vocab = llama_model_get_vocab(g_model);
    char *prompt = format_chat_prompt(g_model, cfg, system_prompt, user_content);
    if (!prompt) {
        volly_mutex_unlock(&g_llm_lock);
        return NULL;
    }

    int32_t prompt_len = (int32_t)strlen(prompt);
    int32_t n_tokens = -llama_tokenize(vocab, prompt, prompt_len, NULL, 0, true, true);
    if (n_tokens <= 0 || n_tokens >= g_loaded_n_ctx - 32) {
        free(prompt);
        volly_mutex_unlock(&g_llm_lock);
        return NULL;
    }

    llama_token *tokens = (llama_token *)malloc((size_t)n_tokens * sizeof(llama_token));
    if (!tokens) {
        free(prompt);
        volly_mutex_unlock(&g_llm_lock);
        return NULL;
    }
    int32_t actual = llama_tokenize(vocab, prompt, prompt_len, tokens, n_tokens, true, true);
    free(prompt);
    if (actual <= 0) {
        free(tokens);
        volly_mutex_unlock(&g_llm_lock);
        return NULL;
    }

    /* Prefix KV-cache reuse: find longest matching token prefix (typically the entire system prompt!)
     * and trim only the diverging suffix from sequence 0.
     */
    size_t common = 0;
    while (common < g_cached_len && common < (size_t)actual && g_cached_tokens[common] == tokens[common]) {
        common++;
    }
    /* Never leave 0 tokens to decode; step back 1 token if identical. */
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
        volly_mutex_unlock(&g_llm_lock);
        return NULL;
    }

    /* Decode only the uncached suffix tokens in batches of 512 using the modern extended batch API. */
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
        volly_mutex_unlock(&g_llm_lock);
        return NULL;
    }

    /* Save prompt tokens for next dictation's prefix KV-cache match. */
    free(g_cached_tokens);
    g_cached_tokens = tokens;
    g_cached_len    = (size_t)actual;

    /* Sampler: deterministic greedy at temp<=0.01, otherwise low-temp sampling. */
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
    int32_t max_gen = g_loaded_n_ctx - actual - 8;
    if (max_gen > 512) max_gen = 512;
    llama_pos cur_pos = (llama_pos)actual;

    for (int32_t step = 0; step < max_gen; step++) {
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

        if (!decode_tokens_ext(g_ctx, batch, &tok, 1, cur_pos++, true)) break;
    }

    llama_sampler_free(smpl);
    llama_batch_ext_free(batch);

    char *final_out = volly_llm_sanitize_output(accum.data);
    volly_str_clear(&accum);

    if (final_out && on_partial) {
        on_partial(final_out, userdata);
    }

    if (cfg->llm_on_demand_loading) {
        unload_locked();
    }

    volly_mutex_unlock(&g_llm_lock);
    return final_out;
}

static char *llamacpp_cleanup(
    const VoxConfig *cfg,
    const char      *raw_text,
    const char      *app_profile,
    VoxLlmStreamCb   on_partial,
    void            *userdata
) {
    if (!cfg || !raw_text || !*raw_text) return NULL;
    if (cfg->cleanup_mode == VOLLY_CLEANUP_OFF) {
        char *copy = volly_strdup(raw_text);
        return volly_str_trim_inplace(copy);
    }
    char *prompt  = volly_llm_build_cleanup_prompt(cfg, app_profile);
    char *wrapped = volly_asprintf("<transcript>\n%s\n</transcript>", raw_text);
    char *out     = llamacpp_generate(cfg, prompt, wrapped, 0.0f, on_partial, userdata);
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
    char *sys  = volly_llm_build_edit_prompt(cfg, app_profile);
    char *user = volly_asprintf("Instruction: %s\n\nDraft text:\n%s", instruction, selection);
    char *out  = llamacpp_generate(cfg, sys, user, 0.1f, on_partial, userdata);
    free(sys);
    free(user);
    return out;
}

typedef struct {
    char *gguf_path;
    char *model;
    int   n_ctx;
    int   gpu_layers;
    int   threads;
    bool  use_gpu;
} LlamaWarmupArgs;

static void run_warmup_job(LlamaWarmupArgs *a) {
    if (!a) return;
    VollyConfig tmp = {
        .llm_gguf_path  = a->gguf_path,
        .llm_model      = a->model,
        .llm_n_ctx      = a->n_ctx,
        .llm_gpu_layers = a->gpu_layers,
        .llm_threads    = a->threads,
        .llm_use_gpu    = a->use_gpu,
    };
    ensure_llm_lock();
    volly_mutex_lock(&g_llm_lock);
    (void)ensure_loaded_locked(&tmp);
    volly_mutex_unlock(&g_llm_lock);

    free(a->gguf_path);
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
    if (!cfg || cfg->cleanup_mode == VOLLY_CLEANUP_OFF) return;
    LlamaWarmupArgs *a = (LlamaWarmupArgs *)calloc(1, sizeof(LlamaWarmupArgs));
    if (!a) return;
    a->gguf_path  = cfg->llm_gguf_path ? volly_strdup(cfg->llm_gguf_path) : NULL;
    a->model      = cfg->llm_model ? volly_strdup(cfg->llm_model) : volly_strdup("gemma4:e2b");
    a->n_ctx      = cfg->llm_n_ctx;
    a->gpu_layers = cfg->llm_gpu_layers;
    a->threads    = cfg->llm_threads;
    a->use_gpu    = cfg->llm_use_gpu;

#ifdef _WIN32
    HANDLE h = CreateThread(NULL, 0, warmup_thread_win, a, 0, NULL);
    if (h) CloseHandle(h);
    else { free(a->gguf_path); free(a->model); free(a); }
#else
    pthread_t tid;
    if (pthread_create(&tid, NULL, warmup_thread_posix, a) == 0) {
        pthread_detach(tid);
    } else {
        free(a->gguf_path);
        free(a->model);
        free(a);
    }
#endif
}

static void llamacpp_unload(void) {
    ensure_llm_lock();
    volly_mutex_lock(&g_llm_lock);
    unload_locked();
    volly_mutex_unlock(&g_llm_lock);
}

static bool llamacpp_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    if (cfg->cleanup_mode == VOLLY_CLEANUP_OFF) {
        snprintf(detail_out, detail_cap, "cleanup_mode=off (built-in llama.cpp ready for Voice Edit)");
        return true;
    }
    char *path = resolve_gguf_path(cfg);
    if (!path || !volly_fs_exists(path)) {
        snprintf(detail_out, detail_cap, "GGUF model missing: %s (set [llm] gguf_path or pull via Ollama)",
                 path ? path : "(null)");
        free(path);
        return false;
    }
    free(path);

    /* Call 1 loads model + populates system-prompt KV prefix cache; Call 2 measures warm daemon latency! */
    int64_t t_cold = volly_time_monotonic_us();
    char *warm = llamacpp_cleanup(cfg, "hello volley", "prose", NULL, NULL);
    double cold_ms = (double)(volly_time_monotonic_us() - t_cold) / 1000.0;
    if (!warm) {
        snprintf(detail_out, detail_cap, "built-in llama.cpp failed loading %s", cfg->llm_model);
        return false;
    }
    free(warm);

    int64_t t0 = volly_time_monotonic_us();
    char *out = llamacpp_cleanup(
        cfg,
        "uhh tell him I'll push the PR at 5 wait no actually 6:30",
        "prose",
        NULL,
        NULL
    );
    double ms = (double)(volly_time_monotonic_us() - t0) / 1000.0;
    if (!out) {
        snprintf(detail_out, detail_cap, "built-in llama.cpp failed running %s", cfg->llm_model);
        return false;
    }
    snprintf(detail_out, detail_cap,
             "native llama.cpp (%s, ctx=%d, no mmproj) warm=%.0f ms (cold=%.0f ms) -> \"%s\"",
             cfg->llm_model, cfg->llm_n_ctx, ms, cold_ms, out);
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
