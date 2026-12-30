/* Pure C17 Portable Vector Math & Pluggable Semantic Embedders implementation. */
#include "core/rosie_embedder.h"
#include "core/rosie_db.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* ---------- 1. Portable Vector Math ---------- */

float rosie_vec_l2_normalize_f32(float *v, uint32_t dim) {
    if (!v || dim == 0u) return 0.0f;
    double ss = 0.0;
    for (uint32_t i = 0u; i < dim; i++) {
        double x = (double)v[i];
        ss += x * x;
    }
    if (ss <= 1e-18) return 0.0f;
    float norm = (float)sqrt(ss);
    float inv  = 1.0f / norm;
    for (uint32_t i = 0u; i < dim; i++) {
        v[i] *= inv;
    }
    return norm;
}

float rosie_vec_cosine_f32(const float *a, const float *b, uint32_t dim) {
    if (!a || !b || dim == 0u) return 0.0f;
    float dot = 0.0f, na = 0.0f, nb = 0.0f;
    uint32_t i = 0u;
    for (; i + 3u < dim; i += 4u) {
        float a0 = a[i], a1 = a[i + 1u], a2 = a[i + 2u], a3 = a[i + 3u];
        float b0 = b[i], b1 = b[i + 1u], b2 = b[i + 2u], b3 = b[i + 3u];
        dot += a0 * b0 + a1 * b1 + a2 * b2 + a3 * b3;
        na  += a0 * a0 + a1 * a1 + a2 * a2 + a3 * a3;
        nb  += b0 * b0 + b1 * b1 + b2 * b2 + b3 * b3;
    }
    for (; i < dim; i++) {
        dot += a[i] * b[i];
        na  += a[i] * a[i];
        nb  += b[i] * b[i];
    }
    if (na <= 1e-12f || nb <= 1e-12f) return 0.0f;
    return dot / sqrtf(na * nb);
}

/* ---------- 2. Pure-C17 Spectral Character N-Gram + Word-Hash Embedder ---------- */

static uint64_t fnv1a_bytes(const char *s, size_t n, uint64_t seed) {
    uint64_t h = 14695981039346656037ULL ^ seed;
    for (size_t i = 0u; i < n; i++) {
        h ^= (uint64_t)(unsigned char)s[i];
        h *= 1099511628211ULL;
    }
    return h;
}

static void hash_accum(float *vec, uint32_t dim, uint64_t h, float weight) {
    uint32_t bucket = (uint32_t)(h % (uint64_t)dim);
    float sign      = ((h >> 32) & 1ULL) ? 1.0f : -1.0f;
    vec[bucket] += sign * weight;
    /* Second orthogonal projection for lower collision variance */
    uint64_t h2     = (h ^ (h >> 33)) * 0xff51afd7ed558ccdULL;
    uint32_t b2     = (uint32_t)(h2 % (uint64_t)dim);
    float sign2     = ((h2 >> 31) & 1ULL) ? 1.0f : -1.0f;
    vec[b2] += sign2 * (weight * 0.5f);
}

static bool spectral_embed_fn(void *ctx, const char *text, float *vec_out, uint32_t dim) {
    (void)ctx;
    if (!text || !vec_out || dim == 0u) return false;
    memset(vec_out, 0, (size_t)dim * sizeof(float));

    char *folded = rosie_db_fold_utf8(text);
    if (!folded) return false;

    const char *p = folded;
    size_t tokens = 0u;
    while (*p && tokens < 1024u) {
        while (*p && !isalnum((unsigned char)*p)) p++;
        if (!*p) break;
        const char *st = p;
        while (*p && (isalnum((unsigned char)*p) || *p == '_')) p++;
        size_t len = (size_t)(p - st);
        if (len < 2u) continue;
        tokens++;

        /* Whole word feature (highest weight) */
        hash_accum(vec_out, dim, fnv1a_bytes(st, len, 0xA11CEu), 1.6f);

        /* Word stem prefix (first 4..5 chars for Turkish/English morphological sharing!) */
        if (len >= 5u) {
            hash_accum(vec_out, dim, fnv1a_bytes(st, 4u, 0x57E3u), 0.9f);
            hash_accum(vec_out, dim, fnv1a_bytes(st, 5u, 0x57E5u), 1.0f);
        }

        /* Character 3-grams (typo & inflection resilience) */
        for (size_t i = 0u; i + 3u <= len; i++) {
            hash_accum(vec_out, dim, fnv1a_bytes(st + i, 3u, 0x36AAu), 0.55f);
        }
        /* Character 4-grams */
        for (size_t i = 0u; i + 4u <= len; i++) {
            hash_accum(vec_out, dim, fnv1a_bytes(st + i, 4u, 0x46BBu), 0.45f);
        }
    }
    free(folded);

    if (tokens == 0u) return false;
    return rosie_vec_l2_normalize_f32(vec_out, dim) > 0.0f;
}

void rosie_embedder_spectral_init(RosieEmbedder *out) {
    if (!out) return;
    out->name  = "spectral-ngram-64";
    out->dim   = ROSIE_EMBED_SPECTRAL_DIM;
    out->ctx   = NULL;
    out->embed = spectral_embed_fn;
}

/* ---------- 3. OpenAI-Compatible HTTP `/v1/embeddings` Embedder ---------- */

bool rosie_embed_parse_openai_json(const char *json,
                                   float *vec_out,
                                   uint32_t max_dim,
                                   uint32_t *dim_out) {
    if (dim_out) *dim_out = 0u;
    if (!json || !vec_out || max_dim == 0u) return false;

    const char *p = strstr(json, "\"embedding\"");
    if (!p) return false;
    p = strchr(p + 11, '[');
    if (!p) return false;
    p++;

    uint32_t count = 0u;
    while (*p && count < max_dim) {
        while (*p && (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n' || *p == ',')) p++;
        if (*p == ']' || *p == '\0') break;
        char *endp = NULL;
        double v = strtod(p, &endp);
        if (!endp || endp == p) break;
        vec_out[count++] = (float)v;
        p = endp;
    }
    if (count == 0u) return false;
    (void)rosie_vec_l2_normalize_f32(vec_out, count);
    if (dim_out) *dim_out = count;
    return true;
}

static bool http_embed_fn(void *ctx, const char *text, float *vec_out, uint32_t dim) {
    RosieHttpEmbedder *he = (RosieHttpEmbedder *)ctx;
    if (!he || !text || !*text || !vec_out || dim == 0u) return false;

    int64_t now_s = rosie_time_wall_secs();
    if (he->cooldown_until_s > now_s) {
        if (he->fallback_spectral) return spectral_embed_fn(NULL, text, vec_out, dim);
        return false;
    }
    if (!he->transport || !he->endpoint_url[0]) {
        if (he->fallback_spectral) return spectral_embed_fn(NULL, text, vec_out, dim);
        return false;
    }

    /* Truncate input cleanly to 6000 bytes so embedding context never overflows */
    char snippet[6000];
    rosie_strlcpy(snippet, text, sizeof(snippet));
    rosie_utf8_truncate_inplace(snippet, sizeof(snippet) - 1u);

    RosieStr body;
    rosie_str_init(&body, strlen(snippet) + 128u);
    rosie_str_append(&body, "{\"model\":\"");
    rosie_json_append_escaped(&body, he->model[0] ? he->model : "nomic-embed-text");
    rosie_str_append(&body, "\",\"input\":\"");
    rosie_json_append_escaped(&body, snippet);
    rosie_str_append(&body, "\"}");

    RosieHttpHeader hdrs[2];
    size_t nh = 0u;
    hdrs[nh].name  = "Content-Type";
    hdrs[nh].value = "application/json";
    nh++;
    char auth_val[256] = "";
    if (he->api_key[0]) {
        snprintf(auth_val, sizeof(auth_val), "Bearer %s", he->api_key);
        hdrs[nh].name  = "Authorization";
        hdrs[nh].value = auth_val;
        nh++;
    }

    RosieHttpRequest req = {
        .method             = "POST",
        .url                = he->endpoint_url,
        .headers            = hdrs,
        .header_count       = nh,
        .body               = body.data ? body.data : "{}",
        .body_len           = body.len,
        .connect_timeout_ms = 2000,
        .timeout_ms         = 8000
    };
    RosieHttpResponse res;
    rosie_http_response_init(&res);
    bool sent = rosie_http_send(he->transport, &req, &res);
    rosie_str_clear(&body);

    bool ok = false;
    if (sent && res.status_code >= 200 && res.status_code < 300 && res.body.data) {
        uint32_t parsed_dim = 0u;
        ok = rosie_embed_parse_openai_json(res.body.data, vec_out, dim, &parsed_dim) &&
             parsed_dim == dim;
    }
    rosie_http_response_clear(&res);

    if (!ok) {
        he->cooldown_until_s = now_s + 60;
        if (he->fallback_spectral) return spectral_embed_fn(NULL, text, vec_out, dim);
        return false;
    }
    return true;
}

bool rosie_http_embedder_init(RosieHttpEmbedder *he,
                              const char *endpoint_url,
                              const char *model,
                              const char *api_key_opt,
                              uint32_t dim,
                              RosieHttpTransport *transport_opt) {
    if (!he || !endpoint_url || !*endpoint_url || dim == 0u || dim > ROSIE_EMBED_MAX_DIM) return false;
    memset(he, 0, sizeof(*he));
    rosie_strlcpy(he->endpoint_url, endpoint_url, sizeof(he->endpoint_url));
    rosie_strlcpy(he->model, (model && *model) ? model : "nomic-embed-text", sizeof(he->model));
    if (api_key_opt && *api_key_opt) rosie_strlcpy(he->api_key, api_key_opt, sizeof(he->api_key));
    he->dim = dim;
    if (transport_opt) {
        he->transport      = transport_opt;
        he->owns_transport = false;
    } else {
        he->transport      = rosie_http_transport_native_new();
        he->owns_transport = (he->transport != NULL);
    }
    he->fallback_spectral = false;
    return he->transport != NULL;
}

void rosie_http_embedder_clear(RosieHttpEmbedder *he) {
    if (!he) return;
    if (he->owns_transport && he->transport) {
        rosie_http_transport_free(he->transport);
    }
    rosie_secure_zero(he->api_key, sizeof(he->api_key));
    memset(he, 0, sizeof(*he));
}

void rosie_http_embedder_as_vtable(RosieHttpEmbedder *he, RosieEmbedder *out) {
    if (!he || !out) return;
    out->name  = he->model[0] ? he->model : "http-embeddings";
    out->dim   = he->dim;
    out->ctx   = he;
    out->embed = http_embed_fn;
}
