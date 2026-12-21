/* OpenAI-compatible HTTP LLM backend (Ollama, llama.cpp, vLLM, LM Studio).
 * Compiled only when LLM_BACKEND=openai in build.conf.
 *
 * Key design choices:
 *  - Uses temperature=0.0 and explicit <transcript>...</transcript> delimiters so small
 *    local models never paraphrase, translate, alter technical terms, or answer spoken questions.
 *  - Supports Voice Edit (`transform`) for editing highlighted Wayland selections by voice.
 */
#include "llm.h"

#include <curl/curl.h>
#include <gio/gio.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>

char *vox_llm_build_prompt(const VoxConfig *cfg, const char *app_profile) {
    g_autoptr(GString) s = NULL;

    if (cfg && cfg->cleanup_mode == VOX_CLEANUP_MINIMAL) {
        s = g_string_new(
            "You are a minimal speech-to-text punctuation corrector. "
            "Fix only punctuation, capitalization, and obvious transcription typos inside <transcript>...</transcript>. "
            "Do NOT translate, paraphrase, add, remove, or reorder words. "
            "Preserve exact wording, mixed languages (e.g., English and Turkish), and technical terms verbatim. "
        );
    } else {
        s = g_string_new(
            "Clean up this raw speech-to-text dictation while keeping the speaker's exact meaning, wording, and language. "
            "Rules: "
            "1. Remove verbal fillers (um, uh, uhh, er, eee, hımm). "
            "2. Fix punctuation and capitalization. "
            "3. Apply explicit mid-sentence self-corrections by keeping only the speaker's final corrected choice (e.g., when the speaker says 'wait no', 'actually', 'pardon', or 'hayır'). "
            "4. NEVER translate between languages — keep English, Turkish, or mixed Turkish+English exactly as spoken. "
            "5. NEVER paraphrase, summarize, or answer questions — only clean the transcript itself. "
            "6. Preserve every technical term, filename, command, and identifier verbatim. "
        );
    }

    if (cfg && cfg->app_aware && app_profile) {
        if (g_strcmp0(app_profile, "code") == 0) {
            g_string_append(s, "Context: code editor — keep symbol names, filenames, flags, and casing exact. ");
        } else if (g_strcmp0(app_profile, "terminal") == 0) {
            g_string_append(s, "Context: terminal — preserve commands, paths, and CLI flags verbatim. ");
        } else if (g_strcmp0(app_profile, "chat") == 0) {
            g_string_append(s, "Context: chat — keep the speaker's natural casual phrasing intact. ");
        }
    }

    if (cfg && cfg->vocabulary && cfg->vocabulary->len > 0) {
        g_string_append(s, "Exact spelling reference for domain terms (use only if the speaker said that term): ");
        for (guint i = 0; i < cfg->vocabulary->len; i++) {
            if (i > 0) g_string_append(s, ", ");
            g_string_append(s, (const char *)g_ptr_array_index(cfg->vocabulary, i));
        }
        g_string_append(s, ". ");
    }

    g_string_append(s, "Output ONLY the final cleaned text with no <transcript> tags, quotes, markdown, or commentary.");
    return g_string_free(g_steal_pointer(&s), FALSE);
}

static size_t curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    GString *buf = (GString *)userdata;
    size_t total = size * nmemb;
    g_string_append_len(buf, ptr, (gssize)total);
    return total;
}

/* Strip accidental <think>...</think> blocks or wrapping <transcript> tags if a model emits them. */
static char *sanitize_llm_output(const char *content) {
    if (!content) return NULL;
    char *out = g_strdup(content);

    /* Remove any <think>...</think> reasoning blocks cleanly in-place. */
    for (;;) {
        char *open = strstr(out, "<think>");
        if (!open) break;
        char *close = strstr(open + 7, "</think>");
        if (close) {
            close += 8;
            memmove(open, close, strlen(close) + 1);
        } else {
            /* Unclosed <think> tag: discard trailing incomplete reasoning. */
            *open = '\0';
            break;
        }
    }

    g_strstrip(out);

    static const char *const kOpenTag  = "<transcript>";
    static const char *const kCloseTag = "</transcript>";
    if (g_str_has_prefix(out, kOpenTag) && g_str_has_suffix(out, kCloseTag)) {
        size_t open_len  = strlen(kOpenTag);
        size_t close_len = strlen(kCloseTag);
        size_t full_len  = strlen(out);
        if (full_len >= open_len + close_len) {
            char *inner = g_strndup(out + open_len, full_len - open_len - close_len);
            g_free(out);
            out = g_strstrip(inner);
        }
    }

    if (*out == '\0') {
        g_free(out);
        return NULL;
    }
    return out;
}

/* Shared OpenAI-compatible HTTP POST helper used by both cleanup() and transform(). */
static char *openai_chat_request(
    const VoxConfig *cfg,
    const char      *system_prompt,
    const char      *user_content,
    double           temperature
) {
    if (!cfg || !cfg->llm_url || !cfg->llm_model || !system_prompt || !user_content) {
        return NULL;
    }

    g_autoptr(JsonBuilder) b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "model");
    json_builder_add_string_value(b, cfg->llm_model);
    if (cfg->llm_disable_thinking) {
        json_builder_set_member_name(b, "reasoning_effort");
        json_builder_add_string_value(b, "none");
    }
    json_builder_set_member_name(b, "temperature");
    json_builder_add_double_value(b, temperature);
    json_builder_set_member_name(b, "messages");
    json_builder_begin_array(b);

    json_builder_begin_object(b);
    json_builder_set_member_name(b, "role");
    json_builder_add_string_value(b, "system");
    json_builder_set_member_name(b, "content");
    json_builder_add_string_value(b, system_prompt);
    json_builder_end_object(b);

    json_builder_begin_object(b);
    json_builder_set_member_name(b, "role");
    json_builder_add_string_value(b, "user");
    json_builder_set_member_name(b, "content");
    json_builder_add_string_value(b, user_content);
    json_builder_end_object(b);

    json_builder_end_array(b);
    json_builder_end_object(b);

    g_autoptr(JsonNode) root = json_builder_get_root(b);
    g_autoptr(JsonGenerator) gen = json_generator_new();
    json_generator_set_root(gen, root);
    g_autofree char *payload = json_generator_to_data(gen, NULL);

    CURL *curl = curl_easy_init();
    if (!curl) return NULL;

    g_autoptr(GString) response = g_string_new(NULL);
    struct curl_slist *headers = curl_slist_append(NULL, "Content-Type: application/json");

    curl_easy_setopt(curl, CURLOPT_URL, cfg->llm_url);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_write_cb);
    curl_easy_setopt(curl, CURLOPT_WRITEDATA, response);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, (long)cfg->llm_timeout_ms);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);

    CURLcode rc = curl_easy_perform(curl);
    long http_code = 0;
    curl_easy_getinfo(curl, CURLINFO_RESPONSE_CODE, &http_code);

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);

    if (rc != CURLE_OK || http_code < 200 || http_code >= 300 || response->len == 0) {
        return NULL;
    }

    g_autoptr(JsonParser) parser = json_parser_new();
    if (!json_parser_load_from_data(parser, response->str, (gssize)response->len, NULL)) {
        return NULL;
    }
    JsonNode *res_root = json_parser_get_root(parser);
    if (!res_root || !JSON_NODE_HOLDS_OBJECT(res_root)) return NULL;

    JsonObject *obj = json_node_get_object(res_root);
    if (!json_object_has_member(obj, "choices")) return NULL;
    JsonArray *choices = json_object_get_array_member(obj, "choices");
    if (!choices || json_array_get_length(choices) == 0) return NULL;

    JsonObject *first = json_array_get_object_element(choices, 0);
    if (!first || !json_object_has_member(first, "message")) return NULL;
    JsonObject *msg = json_object_get_object_member(first, "message");
    if (!msg || !json_object_has_member(msg, "content")) return NULL;

    return sanitize_llm_output(json_object_get_string_member(msg, "content"));
}

static char *openai_cleanup(const VoxConfig *cfg, const char *raw_text, const char *app_profile) {
    if (!cfg || !raw_text || !*raw_text) return NULL;
    if (cfg->cleanup_mode == VOX_CLEANUP_OFF) {
        char *copy = g_strdup(raw_text);
        g_strstrip(copy);
        return copy;
    }

    g_autofree char *prompt  = vox_llm_build_prompt(cfg, app_profile);
    g_autofree char *wrapped = g_strdup_printf("<transcript>\n%s\n</transcript>", raw_text);
    return openai_chat_request(cfg, prompt, wrapped, 0.0);
}

static char *openai_transform(
    const VoxConfig *cfg,
    const char      *selection,
    const char      *instruction,
    const char      *app_profile
) {
    if (!cfg || !selection || !*selection || !instruction || !*instruction) return NULL;

    g_autoptr(GString) sys = g_string_new(
        "You are a helpful text editing assistant. "
        "Edit the user's draft text according to their instruction and return ONLY the revised text, "
        "with no explanations, quotes, or commentary. "
    );
    if (cfg->app_aware && app_profile && g_strcmp0(app_profile, "code") == 0) {
        g_string_append(sys, "Context: code editor — output clean code without markdown fences unless asked. ");
    }

    g_autofree char *user = g_strdup_printf(
        "Instruction: %s\n\nDraft text:\n%s",
        instruction,
        selection
    );
    return openai_chat_request(cfg, sys->str, user, 0.1);
}

typedef struct {
    char *url;
    char *model;
} WarmupTaskData;

static void warmup_task_data_free(gpointer ptr) {
    WarmupTaskData *d = (WarmupTaskData *)ptr;
    if (!d) return;
    g_free(d->url);
    g_free(d->model);
    g_free(d);
}

static size_t curl_discard_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    (void)ptr;
    (void)userdata;
    return size * nmemb;
}

/* Worker thread: pre-loads the model into GPU VRAM while the user is speaking.
 * For Ollama endpoints, uses `/api/generate` with an empty prompt (0 tokens generated,
 * just loads weights & refreshes keep_alive). Falls back cleanly if not Ollama.
 */
static void warmup_thread_func(GTask *task, gpointer src, gpointer task_data, GCancellable *canc) {
    (void)task;
    (void)src;
    (void)canc;
    const WarmupTaskData *d = (const WarmupTaskData *)task_data;
    if (!d || !d->url || !d->model) return;

    /* Derive Ollama's `/api/generate` URL if configured URL ends in `/v1/chat/completions`. */
    const char *v1_suffix = strstr(d->url, "/v1/chat/completions");
    g_autofree char *target_url = NULL;
    g_autofree char *payload    = NULL;

    g_autoptr(JsonBuilder) b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "model");
    json_builder_add_string_value(b, d->model);

    if (v1_suffix) {
        g_autofree char *base = g_strndup(d->url, (size_t)(v1_suffix - d->url));
        target_url = g_strdup_printf("%s/api/generate", base);
        json_builder_set_member_name(b, "prompt");
        json_builder_add_string_value(b, "");
        json_builder_set_member_name(b, "stream");
        json_builder_add_boolean_value(b, FALSE);
        json_builder_set_member_name(b, "keep_alive");
        json_builder_add_string_value(b, "10m");
    } else {
        target_url = g_strdup(d->url);
        json_builder_set_member_name(b, "max_tokens");
        json_builder_add_int_value(b, 1);
        json_builder_set_member_name(b, "messages");
        json_builder_begin_array(b);
        json_builder_begin_object(b);
        json_builder_set_member_name(b, "role");
        json_builder_add_string_value(b, "user");
        json_builder_set_member_name(b, "content");
        json_builder_add_string_value(b, "hi");
        json_builder_end_object(b);
        json_builder_end_array(b);
    }
    json_builder_end_object(b);

    g_autoptr(JsonNode) root = json_builder_get_root(b);
    g_autoptr(JsonGenerator) gen = json_generator_new();
    json_generator_set_root(gen, root);
    payload = json_generator_to_data(gen, NULL);

    CURL *curl = curl_easy_init();
    if (!curl) return;

    struct curl_slist *headers = curl_slist_append(NULL, "Content-Type: application/json");
    curl_easy_setopt(curl, CURLOPT_URL, target_url);
    curl_easy_setopt(curl, CURLOPT_HTTPHEADER, headers);
    curl_easy_setopt(curl, CURLOPT_POSTFIELDS, payload);
    curl_easy_setopt(curl, CURLOPT_WRITEFUNCTION, curl_discard_cb);
    curl_easy_setopt(curl, CURLOPT_TIMEOUT_MS, 30000L);
    curl_easy_setopt(curl, CURLOPT_NOSIGNAL, 1L);
    (void)curl_easy_perform(curl);

    curl_slist_free_all(headers);
    curl_easy_cleanup(curl);
}

static void openai_warmup(const VoxConfig *cfg) {
    if (!cfg || cfg->cleanup_mode == VOX_CLEANUP_OFF || !cfg->llm_url || !cfg->llm_model) {
        return;
    }
    WarmupTaskData *d = g_new0(WarmupTaskData, 1);
    d->url   = g_strdup(cfg->llm_url);
    d->model = g_strdup(cfg->llm_model);

    g_autoptr(GTask) task = g_task_new(NULL, NULL, NULL, NULL);
    g_task_set_task_data(task, d, warmup_task_data_free);
    g_task_run_in_thread(task, warmup_thread_func);
}

static bool openai_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
    if (cfg->cleanup_mode == VOX_CLEANUP_OFF) {
        snprintf(detail_out, detail_cap, "cleanup_mode=off in config (Voice Edit still uses %s)", cfg->llm_model);
        return true;
    }
    int64_t t0 = g_get_monotonic_time();
    g_autofree char *out = openai_cleanup(
        cfg,
        "uhh tell him I'll push the PR at 5 wait no actually 6:30",
        "prose"
    );
    double ms = (double)(g_get_monotonic_time() - t0) / 1000.0;
    if (!out) {
        snprintf(detail_out, detail_cap, "failed calling %s (model=%s)", cfg->llm_url, cfg->llm_model);
        return false;
    }
    snprintf(detail_out, detail_cap, "%s (%s) in %.0f ms -> \"%s\"",
             cfg->llm_model, vox_cleanup_mode_name(cfg->cleanup_mode), ms, out);
    return true;
}

static const VoxLlmBackend kOpenAiBackend = {
    .name         = "openai",
    .cleanup      = openai_cleanup,
    .transform    = openai_transform,
    .warmup       = openai_warmup,
    .check_health = openai_check_health,
};

const VoxLlmBackend *vox_llm_backend(void) {
    return &kOpenAiBackend;
}
