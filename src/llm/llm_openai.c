/* OpenAI-compatible HTTP LLM backend (Ollama, llama.cpp, vLLM, LM Studio).
 * Compiled only when LLM_BACKEND=openai in build.conf.
 */
#include "llm.h"

#include <curl/curl.h>
#include <glib.h>
#include <json-glib/json-glib.h>
#include <stdio.h>
#include <string.h>

char *vox_llm_build_prompt(const VoxConfig *cfg, const char *app_profile) {
    g_autoptr(GString) s = g_string_new(
        "Rewrite this raw voice dictation into clean, natural text. "
        "Remove filler words (um, uh, like, yani, şey), fix grammar and punctuation, "
        "and apply mid-sentence self-corrections (e.g., \"wait no\", \"actually\", \"pardon\"). "
        "Preserve the original language (English or Turkish), technical terms, and tone. "
    );

    if (cfg && cfg->app_aware && app_profile) {
        if (g_strcmp0(app_profile, "code") == 0) {
            g_string_append(s, "Context: code editor — keep technical identifiers, filenames, and camelCase/snake_case exact. ");
        } else if (g_strcmp0(app_profile, "terminal") == 0) {
            g_string_append(s, "Context: terminal — keep wording concise and preserve CLI flags, paths, and commands accurately. ");
        } else if (g_strcmp0(app_profile, "chat") == 0) {
            g_string_append(s, "Context: chat app — keep the tone natural and conversational, avoid stiff formatting. ");
        }
    }

    if (cfg && cfg->vocabulary && cfg->vocabulary->len > 0) {
        g_string_append(s, "Preferred spellings for domain terms: ");
        for (guint i = 0; i < cfg->vocabulary->len; i++) {
            if (i > 0) g_string_append(s, ", ");
            g_string_append(s, (const char *)g_ptr_array_index(cfg->vocabulary, i));
        }
        g_string_append(s, ". ");
    }

    g_string_append(s, "Output ONLY the final cleaned text with no quotes, markdown, or commentary.");
    return g_string_free(g_steal_pointer(&s), FALSE);
}

static size_t curl_write_cb(char *ptr, size_t size, size_t nmemb, void *userdata) {
    GString *buf = (GString *)userdata;
    size_t total = size * nmemb;
    g_string_append_len(buf, ptr, (gssize)total);
    return total;
}

static char *openai_cleanup(const VoxConfig *cfg, const char *raw_text, const char *app_profile) {
    if (!cfg || !cfg->llm_url || !cfg->llm_model || !raw_text || !*raw_text) {
        return NULL;
    }

    g_autofree char *prompt = vox_llm_build_prompt(cfg, app_profile);

    /* Build JSON request payload cleanly using json-glib (safe UTF-8 escaping). */
    g_autoptr(JsonBuilder) b = json_builder_new();
    json_builder_begin_object(b);
    json_builder_set_member_name(b, "model");
    json_builder_add_string_value(b, cfg->llm_model);
    if (cfg->llm_disable_thinking) {
        json_builder_set_member_name(b, "reasoning_effort");
        json_builder_add_string_value(b, "none");
    }
    json_builder_set_member_name(b, "temperature");
    json_builder_add_double_value(b, 0.1);
    json_builder_set_member_name(b, "messages");
    json_builder_begin_array(b);

    json_builder_begin_object(b);
    json_builder_set_member_name(b, "role");
    json_builder_add_string_value(b, "system");
    json_builder_set_member_name(b, "content");
    json_builder_add_string_value(b, prompt);
    json_builder_end_object(b);

    json_builder_begin_object(b);
    json_builder_set_member_name(b, "role");
    json_builder_add_string_value(b, "user");
    json_builder_set_member_name(b, "content");
    json_builder_add_string_value(b, raw_text);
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

    /* Extract choices[0].message.content safely. */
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

    const char *content = json_object_get_string_member(msg, "content");
    if (!content) return NULL;

    char *out = g_strdup(content);
    g_strstrip(out);
    if (*out == '\0') {
        g_free(out);
        return NULL;
    }
    return out;
}

static bool openai_check_health(const VoxConfig *cfg, char *detail_out, size_t detail_cap) {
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
    snprintf(detail_out, detail_cap, "%s via %s in %.0f ms -> \"%s\"",
             cfg->llm_model, cfg->llm_url, ms, out);
    return true;
}

static const VoxLlmBackend kOpenAiBackend = {
    .name         = "openai",
    .cleanup      = openai_cleanup,
    .check_health = openai_check_health,
};

const VoxLlmBackend *vox_llm_backend(void) {
    return &kOpenAiBackend;
}
