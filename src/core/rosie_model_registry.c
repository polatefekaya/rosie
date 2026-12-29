/* Pure C17 Universal Pluggable Provider, Model & Role-Binding Registry
 * (`src/core/rosie_model_registry.c`).
 */
#include "core/rosie_model_registry.h"

#include <ctype.h>
#include <math.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/* =========================================================================
 * 1. Enum String Conversions
 * ========================================================================= */

const char *rosie_provider_driver_name(RosieProviderDriver d) {
    switch (d) {
        case ROSIE_DRV_LOCAL_LLAMACPP: return "local_llamacpp";
        case ROSIE_DRV_OPENAI_COMPAT:  return "openai_compat";
        case ROSIE_DRV_ANTHROPIC:      return "anthropic";
        case ROSIE_DRV_GEMINI:         return "gemini";
        default:                       return "openai_compat";
    }
}

RosieProviderDriver rosie_provider_driver_parse(const char *s) {
    if (!s || !*s) return ROSIE_DRV_OPENAI_COMPAT;
    if (rosie_str_ieq(s, "local") || rosie_str_ieq(s, "local_llamacpp") || rosie_str_ieq(s, "llamacpp")) {
        return ROSIE_DRV_LOCAL_LLAMACPP;
    }
    if (rosie_str_ieq(s, "anthropic") || rosie_str_ieq(s, "claude")) return ROSIE_DRV_ANTHROPIC;
    if (rosie_str_ieq(s, "gemini") || rosie_str_ieq(s, "google"))    return ROSIE_DRV_GEMINI;
    return ROSIE_DRV_OPENAI_COMPAT;
}

const char *rosie_privacy_zone_name(RosiePrivacyZone z) {
    switch (z) {
        case ROSIE_PRIV_LOCAL: return "local";
        case ROSIE_PRIV_LAN:   return "lan";
        case ROSIE_PRIV_CLOUD: return "cloud";
        default:               return "cloud";
    }
}

RosiePrivacyZone rosie_privacy_zone_parse(const char *s) {
    if (!s || !*s) return ROSIE_PRIV_CLOUD;
    if (rosie_str_ieq(s, "local")) return ROSIE_PRIV_LOCAL;
    if (rosie_str_ieq(s, "lan"))   return ROSIE_PRIV_LAN;
    return ROSIE_PRIV_CLOUD;
}

const char *rosie_thinking_mode_name(RosieThinkingMode m) {
    switch (m) {
        case ROSIE_THINK_OFF:    return "off";
        case ROSIE_THINK_LOW:    return "low";
        case ROSIE_THINK_MEDIUM: return "medium";
        case ROSIE_THINK_HIGH:   return "high";
        case ROSIE_THINK_AUTO:   return "auto";
        default:                 return "auto";
    }
}

RosieThinkingMode rosie_thinking_mode_parse(const char *s) {
    if (!s || !*s) return ROSIE_THINK_AUTO;
    if (rosie_str_ieq(s, "off") || rosie_str_ieq(s, "none") || rosie_str_ieq(s, "false") || strcmp(s, "0") == 0) {
        return ROSIE_THINK_OFF;
    }
    if (rosie_str_ieq(s, "low") || rosie_str_ieq(s, "minimal")) return ROSIE_THINK_LOW;
    if (rosie_str_ieq(s, "medium") || rosie_str_ieq(s, "med"))  return ROSIE_THINK_MEDIUM;
    if (rosie_str_ieq(s, "high") || rosie_str_ieq(s, "max"))    return ROSIE_THINK_HIGH;
    return ROSIE_THINK_AUTO;
}

const char *rosie_model_role_name(RosieModelRole r) {
    switch (r) {
        case ROSIE_MROLE_CHAT:      return "chat";
        case ROSIE_MROLE_AGENT:     return "agent";
        case ROSIE_MROLE_VISION:    return "vision";
        case ROSIE_MROLE_ESCALATE:  return "escalate";
        case ROSIE_MROLE_DICTATION: return "dictation";
        case ROSIE_MROLE_MEETING:   return "meeting";
        default:                    return "chat";
    }
}

bool rosie_model_role_parse(const char *s, RosieModelRole *out) {
    if (!s || !out) return false;
    if (rosie_str_ieq(s, "chat"))      { *out = ROSIE_MROLE_CHAT; return true; }
    if (rosie_str_ieq(s, "agent"))     { *out = ROSIE_MROLE_AGENT; return true; }
    if (rosie_str_ieq(s, "vision"))    { *out = ROSIE_MROLE_VISION; return true; }
    if (rosie_str_ieq(s, "escalate"))  { *out = ROSIE_MROLE_ESCALATE; return true; }
    if (rosie_str_ieq(s, "dictation")) { *out = ROSIE_MROLE_DICTATION; return true; }
    if (rosie_str_ieq(s, "meeting"))   { *out = ROSIE_MROLE_MEETING; return true; }
    return false;
}

const char *rosie_coord_space_name(RosieCoordSpace cs) {
    switch (cs) {
        case ROSIE_COORD_NORM_1000: return "norm_1000";
        case ROSIE_COORD_NORM_1:    return "norm_1";
        case ROSIE_COORD_PIXELS:    return "pixels";
        default:                    return "norm_1000";
    }
}

RosieCoordSpace rosie_coord_space_parse(const char *s) {
    if (!s || !*s) return ROSIE_COORD_NORM_1000;
    if (rosie_str_ieq(s, "norm_1") || rosie_str_ieq(s, "0..1")) return ROSIE_COORD_NORM_1;
    if (rosie_str_ieq(s, "pixels") || rosie_str_ieq(s, "px"))   return ROSIE_COORD_PIXELS;
    return ROSIE_COORD_NORM_1000;
}

static const char *thinking_wire_name(RosieThinkingWireStyle w) {
    switch (w) {
        case ROSIE_TWIRE_AUTO:          return "auto";
        case ROSIE_TWIRE_OPENAI_EFFORT: return "openai_effort";
        case ROSIE_TWIRE_QWEN_ENABLE:   return "qwen_enable";
        case ROSIE_TWIRE_ANTHROPIC:     return "anthropic";
        case ROSIE_TWIRE_GEMINI:        return "gemini";
        case ROSIE_TWIRE_NONE:          return "none";
        default:                        return "auto";
    }
}

static RosieThinkingWireStyle thinking_wire_parse(const char *s) {
    if (!s || !*s) return ROSIE_TWIRE_AUTO;
    if (rosie_str_ieq(s, "openai_effort")) return ROSIE_TWIRE_OPENAI_EFFORT;
    if (rosie_str_ieq(s, "qwen_enable"))   return ROSIE_TWIRE_QWEN_ENABLE;
    if (rosie_str_ieq(s, "anthropic"))     return ROSIE_TWIRE_ANTHROPIC;
    if (rosie_str_ieq(s, "gemini"))        return ROSIE_TWIRE_GEMINI;
    if (rosie_str_ieq(s, "none"))          return ROSIE_TWIRE_NONE;
    return ROSIE_TWIRE_AUTO;
}

static const char *img_detail_name(RosieImageDetail d) {
    switch (d) {
        case ROSIE_IMGDETAIL_LOW:  return "low";
        case ROSIE_IMGDETAIL_HIGH: return "high";
        default:                   return "auto";
    }
}

static RosieImageDetail img_detail_parse(const char *s) {
    if (!s || !*s) return ROSIE_IMGDETAIL_AUTO;
    if (rosie_str_ieq(s, "low"))  return ROSIE_IMGDETAIL_LOW;
    if (rosie_str_ieq(s, "high")) return ROSIE_IMGDETAIL_HIGH;
    return ROSIE_IMGDETAIL_AUTO;
}

static bool str_icontains(const char *hay, const char *needle) {
    if (!hay || !needle || !*needle) return false;
    size_t nlen = strlen(needle);
    for (const char *p = hay; *p; p++) {
        size_t i = 0u;
        while (i < nlen && p[i] &&
               tolower((unsigned char)p[i]) == tolower((unsigned char)needle[i])) {
            i++;
        }
        if (i == nlen) return true;
    }
    return false;
}

static void slugify_id(const char *src, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    size_t j = 0u;
    bool prev_dash = false;
    for (const char *p = src ? src : ""; *p && j + 1u < cap; p++) {
        unsigned char c = (unsigned char)*p;
        if (isalnum(c)) {
            out[j++] = (char)tolower(c);
            prev_dash = false;
        } else if ((c == '-' || c == '_' || c == '.' || c == ' ' || c == '/') && j > 0u && !prev_dash) {
            out[j++] = '-';
            prev_dash = true;
        }
    }
    while (j > 0u && out[j - 1u] == '-') j--;
    out[j] = '\0';
}

/* =========================================================================
 * 2. Defaults, Capabilities & Provider Templates
 * ========================================================================= */

void rosie_provider_init_defaults(RosieProvider *p) {
    if (!p) return;
    memset(p, 0, sizeof(*p));
    p->driver             = ROSIE_DRV_OPENAI_COMPAT;
    p->privacy_zone       = ROSIE_PRIV_CLOUD;
    p->connect_timeout_ms = 5000;
    p->read_timeout_ms    = 45000;
    p->max_retries        = 2;
    p->enabled            = true;
}

void rosie_model_spec_init_defaults(RosieModelSpec *m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->caps               = ROSIE_MCAP_STREAMING;
    m->thinking_mode      = ROSIE_THINK_AUTO;
    m->thinking_wire      = ROSIE_TWIRE_AUTO;
    m->temperature        = -1.0f;
    m->top_p              = 0.0f;
    m->seed               = -1;
    m->image_max_dim      = 1280;
    m->image_jpeg_quality = 80;
    m->image_detail       = ROSIE_IMGDETAIL_AUTO;
    m->coord_space        = ROSIE_COORD_NORM_1000;
    m->gpu_layers         = -2;
    rosie_strlcpy(m->kv_cache, "f16", sizeof(m->kv_cache));
    m->ram_offload        = true;
    m->idle_unload_secs   = 120;
}

uint32_t rosie_model_effective_caps(const RosieModelSpec *m) {
    if (!m) return 0u;
    uint32_t c = (m->caps & ~m->caps_override_mask) | (m->caps_override_vals & m->caps_override_mask);
    if ((m->unsupported_params & ROSIE_UPARAM_VISION) != 0u &&
        (m->caps_override_mask & ROSIE_MCAP_VISION) == 0u) {
        c &= ~ROSIE_MCAP_VISION;
    }
    return c;
}

bool rosie_provider_template_apply(RosieProvider *p, const char *template_id) {
    if (!p || !template_id || !*template_id) return false;
    rosie_provider_init_defaults(p);
    if (rosie_str_ieq(template_id, "cerebras")) {
        rosie_strlcpy(p->id, "cerebras", sizeof(p->id));
        rosie_strlcpy(p->name, "Cerebras", sizeof(p->name));
        p->driver = ROSIE_DRV_OPENAI_COMPAT;
        rosie_strlcpy(p->base_url, "https://api.cerebras.ai/v1", sizeof(p->base_url));
        rosie_strlcpy(p->api_key, "env:CEREBRAS_API_KEY", sizeof(p->api_key));
        p->privacy_zone = ROSIE_PRIV_CLOUD;
        return true;
    }
    if (rosie_str_ieq(template_id, "groq")) {
        rosie_strlcpy(p->id, "groq", sizeof(p->id));
        rosie_strlcpy(p->name, "Groq", sizeof(p->name));
        p->driver = ROSIE_DRV_OPENAI_COMPAT;
        rosie_strlcpy(p->base_url, "https://api.groq.com/openai/v1", sizeof(p->base_url));
        rosie_strlcpy(p->api_key, "env:GROQ_API_KEY", sizeof(p->api_key));
        p->privacy_zone = ROSIE_PRIV_CLOUD;
        return true;
    }
    if (rosie_str_ieq(template_id, "xai") || rosie_str_ieq(template_id, "grok")) {
        rosie_strlcpy(p->id, "xai", sizeof(p->id));
        rosie_strlcpy(p->name, "xAI (Grok)", sizeof(p->name));
        p->driver = ROSIE_DRV_OPENAI_COMPAT;
        rosie_strlcpy(p->base_url, "https://api.x.ai/v1", sizeof(p->base_url));
        rosie_strlcpy(p->api_key, "env:XAI_API_KEY", sizeof(p->api_key));
        p->privacy_zone = ROSIE_PRIV_CLOUD;
        return true;
    }
    if (rosie_str_ieq(template_id, "openrouter")) {
        rosie_strlcpy(p->id, "openrouter", sizeof(p->id));
        rosie_strlcpy(p->name, "OpenRouter", sizeof(p->name));
        p->driver = ROSIE_DRV_OPENAI_COMPAT;
        rosie_strlcpy(p->base_url, "https://openrouter.ai/api/v1", sizeof(p->base_url));
        rosie_strlcpy(p->api_key, "env:OPENROUTER_API_KEY", sizeof(p->api_key));
        rosie_strlcpy(p->extra_headers[0].key, "X-Title", sizeof(p->extra_headers[0].key));
        rosie_strlcpy(p->extra_headers[0].value, "Rosie", sizeof(p->extra_headers[0].value));
        p->extra_header_count = 1u;
        p->privacy_zone = ROSIE_PRIV_CLOUD;
        return true;
    }
    if (rosie_str_ieq(template_id, "openai")) {
        rosie_strlcpy(p->id, "openai", sizeof(p->id));
        rosie_strlcpy(p->name, "OpenAI", sizeof(p->name));
        p->driver = ROSIE_DRV_OPENAI_COMPAT;
        rosie_strlcpy(p->base_url, "https://api.openai.com/v1", sizeof(p->base_url));
        rosie_strlcpy(p->api_key, "env:OPENAI_API_KEY", sizeof(p->api_key));
        p->privacy_zone = ROSIE_PRIV_CLOUD;
        return true;
    }
    if (rosie_str_ieq(template_id, "anthropic")) {
        rosie_strlcpy(p->id, "anthropic", sizeof(p->id));
        rosie_strlcpy(p->name, "Anthropic", sizeof(p->name));
        p->driver = ROSIE_DRV_ANTHROPIC;
        rosie_strlcpy(p->base_url, "https://api.anthropic.com/v1", sizeof(p->base_url));
        rosie_strlcpy(p->api_key, "env:ANTHROPIC_API_KEY", sizeof(p->api_key));
        p->privacy_zone = ROSIE_PRIV_CLOUD;
        return true;
    }
    if (rosie_str_ieq(template_id, "gemini") || rosie_str_ieq(template_id, "google")) {
        rosie_strlcpy(p->id, "gemini", sizeof(p->id));
        rosie_strlcpy(p->name, "Google Gemini", sizeof(p->name));
        p->driver = ROSIE_DRV_GEMINI;
        rosie_strlcpy(p->base_url, "https://generativelanguage.googleapis.com/v1beta", sizeof(p->base_url));
        rosie_strlcpy(p->api_key, "env:GEMINI_API_KEY", sizeof(p->api_key));
        p->privacy_zone = ROSIE_PRIV_CLOUD;
        return true;
    }
    if (rosie_str_ieq(template_id, "ollama") || rosie_str_ieq(template_id, "vllm")) {
        rosie_strlcpy(p->id, "ollama", sizeof(p->id));
        rosie_strlcpy(p->name, "Ollama / Local Server", sizeof(p->name));
        p->driver = ROSIE_DRV_OPENAI_COMPAT;
        rosie_strlcpy(p->base_url, "http://127.0.0.1:11434/v1", sizeof(p->base_url));
        p->privacy_zone = ROSIE_PRIV_LOCAL;
        return true;
    }
    if (rosie_str_ieq(template_id, "custom")) {
        rosie_strlcpy(p->id, "custom", sizeof(p->id));
        rosie_strlcpy(p->name, "Custom Provider", sizeof(p->name));
        p->driver = ROSIE_DRV_OPENAI_COMPAT;
        rosie_strlcpy(p->base_url, "https://api.example.com/v1", sizeof(p->base_url));
        p->privacy_zone = ROSIE_PRIV_CLOUD;
        return true;
    }
    return false;
}

/* =========================================================================
 * 3. Layer 1: Zero-VRAM Pure-C17 GGUF Binary Header KV Reader
 * ========================================================================= */

static bool gguf_read_exact(FILE *f, void *dst, size_t n) {
    return fread(dst, 1u, n, f) == n;
}

static bool gguf_read_u32(FILE *f, uint32_t *out) {
    uint8_t b[4];
    if (!gguf_read_exact(f, b, 4u)) return false;
    *out = (uint32_t)b[0] | ((uint32_t)b[1] << 8) | ((uint32_t)b[2] << 16) | ((uint32_t)b[3] << 24);
    return true;
}

static bool gguf_read_u64(FILE *f, uint64_t *out) {
    uint8_t b[8];
    if (!gguf_read_exact(f, b, 8u)) return false;
    *out = (uint64_t)b[0]        | ((uint64_t)b[1] << 8)  | ((uint64_t)b[2] << 16) | ((uint64_t)b[3] << 24) |
           ((uint64_t)b[4] << 32) | ((uint64_t)b[5] << 40) | ((uint64_t)b[6] << 48) | ((uint64_t)b[7] << 56);
    return true;
}

static bool gguf_read_str(FILE *f, char *out, size_t cap) {
    uint64_t len = 0u;
    if (!gguf_read_u64(f, &len) || len > (16u * 1024u * 1024u)) return false;
    if (out && cap > 0u) {
        size_t take = (len < (uint64_t)(cap - 1u)) ? (size_t)len : (cap - 1u);
        if (take > 0u && !gguf_read_exact(f, out, take)) return false;
        out[take] = '\0';
        if (len > take) {
            if (fseek(f, (long)(len - take), SEEK_CUR) != 0) return false;
        }
    } else if (len > 0u) {
        if (fseek(f, (long)len, SEEK_CUR) != 0) return false;
    }
    return true;
}

static bool gguf_skip_value(FILE *f, uint32_t vtype, int depth) {
    if (depth > 4) return false;
    switch (vtype) {
        case 0: case 1: case 7: /* u8, i8, bool */
            return fseek(f, 1L, SEEK_CUR) == 0;
        case 2: case 3: /* u16, i16 */
            return fseek(f, 2L, SEEK_CUR) == 0;
        case 4: case 5: case 6: /* u32, i32, f32 */
            return fseek(f, 4L, SEEK_CUR) == 0;
        case 10: case 11: case 12: /* u64, i64, f64 */
            return fseek(f, 8L, SEEK_CUR) == 0;
        case 8: /* string */
            return gguf_read_str(f, NULL, 0u);
        case 9: { /* array */
            uint32_t elem_type = 0u;
            uint64_t count = 0u;
            if (!gguf_read_u32(f, &elem_type) || !gguf_read_u64(f, &count)) return false;
            if (count > 2000000u) return false;
            /* Fast skip for fixed-size scalar arrays */
            size_t fixed = 0u;
            if (elem_type == 0 || elem_type == 1 || elem_type == 7) fixed = 1u;
            else if (elem_type == 2 || elem_type == 3) fixed = 2u;
            else if (elem_type == 4 || elem_type == 5 || elem_type == 6) fixed = 4u;
            else if (elem_type == 10 || elem_type == 11 || elem_type == 12) fixed = 8u;
            if (fixed > 0u) {
                return fseek(f, (long)(count * fixed), SEEK_CUR) == 0;
            }
            for (uint64_t i = 0u; i < count; i++) {
                if (!gguf_skip_value(f, elem_type, depth + 1)) return false;
            }
            return true;
        }
        default:
            return false;
    }
}

static bool gguf_scan_one(const char *path, RosieGgufInfo *out, bool is_mmproj) {
    if (!path || !*path || !out) return false;
    FILE *f = fopen(path, "rb");
    if (!f) return false;

    char magic[4];
    uint32_t ver = 0u;
    uint64_t n_tensors = 0u, n_kv = 0u;
    if (!gguf_read_exact(f, magic, 4u) || memcmp(magic, "GGUF", 4u) != 0 ||
        !gguf_read_u32(f, &ver) || ver < 2u || ver > 4u ||
        !gguf_read_u64(f, &n_tensors) || !gguf_read_u64(f, &n_kv)) {
        fclose(f);
        return false;
    }
    (void)n_tensors;
    if (!is_mmproj) {
        out->valid   = true;
        out->version = ver;
    }
    if (n_kv > 4096u) n_kv = 4096u;

    for (uint64_t i = 0u; i < n_kv; i++) {
        char key[160];
        uint32_t vtype = 0u;
        if (!gguf_read_str(f, key, sizeof(key)) || !gguf_read_u32(f, &vtype)) break;

        if (!is_mmproj && strcmp(key, "general.architecture") == 0 && vtype == 8u) {
            if (!gguf_read_str(f, out->architecture, sizeof(out->architecture))) break;
            continue;
        }
        if (!is_mmproj && strcmp(key, "general.name") == 0 && vtype == 8u) {
            if (!gguf_read_str(f, out->model_name, sizeof(out->model_name))) break;
            continue;
        }
        if (!is_mmproj && strstr(key, ".context_length") != NULL &&
            (vtype == 4u || vtype == 5u || vtype == 10u || vtype == 11u)) {
            if (vtype == 4u || vtype == 5u) {
                uint32_t v = 0u;
                if (!gguf_read_u32(f, &v)) break;
                if (v > 0u && v <= 2000000u) out->context_length = (int)v;
            } else {
                uint64_t v = 0u;
                if (!gguf_read_u64(f, &v)) break;
                if (v > 0u && v <= 2000000u) out->context_length = (int)v;
            }
            continue;
        }
        if (!is_mmproj && strcmp(key, "tokenizer.chat_template") == 0 && vtype == 8u) {
            char tpl[2048];
            if (!gguf_read_str(f, tpl, sizeof(tpl))) break;
            if (strstr(tpl, "<think>") || strstr(tpl, "<|thought|>") || strstr(tpl, "enable_thinking")) {
                out->has_thinking_template = true;
            }
            continue;
        }
        if (strcmp(key, "clip.has_vision_encoder") == 0 && vtype == 7u) {
            uint8_t b = 0u;
            if (!gguf_read_exact(f, &b, 1u)) break;
            if (b != 0u) out->has_vision_encoder = true;
            continue;
        }
        if (strcmp(key, "clip.has_audio_encoder") == 0 && vtype == 7u) {
            uint8_t b = 0u;
            if (!gguf_read_exact(f, &b, 1u)) break;
            if (b != 0u) out->has_audio_encoder = true;
            continue;
        }
        if (!gguf_skip_value(f, vtype, 0)) break;
    }

    fclose(f);
    return true;
}

bool rosie_gguf_introspect_file(const char    *gguf_path,
                                const char    *mmproj_path_opt,
                                RosieGgufInfo *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!gguf_scan_one(gguf_path, out, false)) return false;
    if (mmproj_path_opt && mmproj_path_opt[0]) {
        (void)gguf_scan_one(mmproj_path_opt, out, true);
    }
    return out->valid;
}

/* =========================================================================
 * 4. Layer 3: Model Family Heuristics (Clean Data-Driven Defaults)
 * ========================================================================= */

void rosie_model_apply_family_defaults(RosieModelSpec *m, const RosieProvider *prov_opt) {
    if (!m) return;
    const char *id = m->model_id;
    const char *fam = m->family;
    RosieProviderDriver drv = prov_opt ? prov_opt->driver : ROSIE_DRV_OPENAI_COMPAT;

    m->caps |= ROSIE_MCAP_STREAMING;

    /* Vision heuristics (explicit mmproj or standard VLM naming) */
    if (m->mmproj_path[0] ||
        str_icontains(id, "vision") || str_icontains(id, "-vl") || str_icontains(id, "vl-") ||
        str_icontains(id, "vl_") || str_icontains(id, "gpt-4o") || str_icontains(id, "gpt-4.1") ||
        str_icontains(id, "gpt-5") || str_icontains(id, "claude-3") || str_icontains(id, "claude-4") ||
        str_icontains(id, "claude-sonnet") || str_icontains(id, "claude-opus") || str_icontains(id, "claude-haiku") ||
        str_icontains(id, "gemini-2") || str_icontains(id, "gemini-3") || str_icontains(id, "grok-2-vision") ||
        str_icontains(id, "grok-4") || str_icontains(id, "ui-tars") || str_icontains(id, "pixtral") ||
        str_icontains(id, "llama-4-scout") || str_icontains(id, "llama-4-maverick") ||
        str_icontains(id, "gemma-4") || str_icontains(id, "gemma4")) {
        m->caps |= ROSIE_MCAP_VISION;
    }

    /* Family-specific thinking wire, temp-exclusion & coordinate normalization */
    if (str_icontains(id, "qwen3") || str_icontains(id, "qwen-3") || str_icontains(id, "qwq") ||
        str_icontains(fam, "qwen3")) {
        if (!m->family[0]) rosie_strlcpy(m->family, "qwen3", sizeof(m->family));
        m->caps |= ROSIE_MCAP_THINKING | ROSIE_MCAP_JSON_MODE | ROSIE_MCAP_TOOL_CALLS;
        if (m->thinking_wire == ROSIE_TWIRE_AUTO) {
            m->thinking_wire = (drv == ROSIE_DRV_OPENAI_COMPAT && prov_opt && str_icontains(prov_opt->base_url, "cerebras"))
                                   ? ROSIE_TWIRE_OPENAI_EFFORT
                                   : ROSIE_TWIRE_QWEN_ENABLE;
        }
        if (str_icontains(id, "-vl") || str_icontains(id, "vision") || (m->caps & ROSIE_MCAP_VISION)) {
            m->caps |= ROSIE_MCAP_GROUNDING;
            m->coord_space = ROSIE_COORD_NORM_1000;
        }
    } else if (str_icontains(id, "deepseek-r1") || str_icontains(id, "deepseek-reasoner")) {
        if (!m->family[0]) rosie_strlcpy(m->family, "deepseek-r1", sizeof(m->family));
        m->caps |= ROSIE_MCAP_THINKING;
        if (m->thinking_wire == ROSIE_TWIRE_AUTO) m->thinking_wire = ROSIE_TWIRE_NONE;
    } else if (strncmp(id, "o1", 2u) == 0 || strncmp(id, "o3", 2u) == 0 || strncmp(id, "o4", 2u) == 0 ||
               str_icontains(id, "/o1") || str_icontains(id, "/o3") || str_icontains(id, "/o4") ||
               str_icontains(id, "gpt-5") || str_icontains(id, "gpt-oss")) {
        if (!m->family[0]) rosie_strlcpy(m->family, "openai-reasoning", sizeof(m->family));
        m->caps |= ROSIE_MCAP_THINKING | ROSIE_MCAP_JSON_MODE | ROSIE_MCAP_TOOL_CALLS;
        m->thinking_forbids_temp = true;
        if (m->thinking_wire == ROSIE_TWIRE_AUTO) m->thinking_wire = ROSIE_TWIRE_OPENAI_EFFORT;
        m->coord_space = ROSIE_COORD_PIXELS;
    } else if (str_icontains(id, "claude")) {
        if (!m->family[0]) rosie_strlcpy(m->family, "claude", sizeof(m->family));
        m->caps |= ROSIE_MCAP_THINKING | ROSIE_MCAP_TOOL_CALLS | ROSIE_MCAP_VISION;
        m->thinking_forbids_temp = true;
        m->image_max_dim = 1568;
        m->coord_space = ROSIE_COORD_PIXELS;
        if (m->thinking_wire == ROSIE_TWIRE_AUTO) {
            m->thinking_wire = (drv == ROSIE_DRV_ANTHROPIC) ? ROSIE_TWIRE_ANTHROPIC : ROSIE_TWIRE_OPENAI_EFFORT;
        }
    } else if (str_icontains(id, "gemini")) {
        if (!m->family[0]) rosie_strlcpy(m->family, "gemini", sizeof(m->family));
        m->caps |= ROSIE_MCAP_VISION | ROSIE_MCAP_AUDIO_IN | ROSIE_MCAP_JSON_MODE | ROSIE_MCAP_TOOL_CALLS | ROSIE_MCAP_GROUNDING;
        if (str_icontains(id, "2.5") || str_icontains(id, "3") || str_icontains(id, "thinking")) {
            m->caps |= ROSIE_MCAP_THINKING;
        }
        m->coord_space = ROSIE_COORD_NORM_1000;
        if (m->thinking_wire == ROSIE_TWIRE_AUTO) {
            m->thinking_wire = (drv == ROSIE_DRV_GEMINI) ? ROSIE_TWIRE_GEMINI : ROSIE_TWIRE_OPENAI_EFFORT;
        }
    } else if (str_icontains(id, "grok")) {
        if (!m->family[0]) rosie_strlcpy(m->family, "grok", sizeof(m->family));
        m->caps |= ROSIE_MCAP_JSON_MODE | ROSIE_MCAP_TOOL_CALLS;
        if (str_icontains(id, "mini") || str_icontains(id, "reasoning") || str_icontains(id, "grok-4")) {
            m->caps |= ROSIE_MCAP_THINKING;
            if (m->thinking_wire == ROSIE_TWIRE_AUTO) m->thinking_wire = ROSIE_TWIRE_OPENAI_EFFORT;
        }
    } else if (str_icontains(id, "gemma4") || str_icontains(id, "gemma-4") || str_icontains(fam, "gemma4")) {
        if (!m->family[0]) rosie_strlcpy(m->family, "gemma4", sizeof(m->family));
        m->caps |= ROSIE_MCAP_THINKING | ROSIE_MCAP_AUDIO_IN | ROSIE_MCAP_VISION;
        m->coord_space = ROSIE_COORD_NORM_1000;
    } else if (str_icontains(id, "llama")) {
        if (!m->family[0]) rosie_strlcpy(m->family, "llama", sizeof(m->family));
        m->caps |= ROSIE_MCAP_JSON_MODE | ROSIE_MCAP_TOOL_CALLS;
    }

    if (m->context_window <= 0) {
        m->context_window = (drv == ROSIE_DRV_LOCAL_LLAMACPP) ? 8192 : 128000;
    }
}

/* =========================================================================
 * 5. Layer 4: Declarative Adaptive Control List (NO "Text" button!)
 * ========================================================================= */

static void push_ctrl(RosieModelControl *out, size_t *n, size_t cap,
                      const char *key, const char *label, const char *hint,
                      RosieControlWidget w, RosieControlTier tier,
                      const char *val, const char *opts,
                      double mn, double mx, double step) {
    if (!out || !n || *n >= cap) return;
    RosieModelControl *c = &out[(*n)++];
    memset(c, 0, sizeof(*c));
    rosie_strlcpy(c->key, key, sizeof(c->key));
    rosie_strlcpy(c->label, label, sizeof(c->label));
    rosie_strlcpy(c->hint, hint ? hint : "", sizeof(c->hint));
    c->widget  = w;
    c->tier    = tier;
    rosie_strlcpy(c->value, val ? val : "", sizeof(c->value));
    rosie_strlcpy(c->options, opts ? opts : "", sizeof(c->options));
    c->min_val = mn;
    c->max_val = mx;
    c->step    = step;
}

size_t rosie_model_build_controls(const RosieModelRegistry *reg,
                                  const RosieModelSpec     *model,
                                  bool                      include_advanced,
                                  RosieModelControl        *out,
                                  size_t                    out_cap) {
    if (!model || !out || out_cap == 0u) return 0u;
    const RosieProvider *prov = reg ? rosie_model_registry_find_provider_c(reg, model->provider_id) : NULL;
    RosieProviderDriver drv = prov ? prov->driver : ROSIE_DRV_OPENAI_COMPAT;
    uint32_t caps = rosie_model_effective_caps(model);
    size_t n = 0u;
    char vbuf[64];

    /* --- BASIC TIER (Tailored strictly to THIS model's capabilities & driver!) --- */

    /* 1. Thinking Mode — shown ONLY if model supports thinking */
    if ((caps & ROSIE_MCAP_THINKING) != 0u) {
        push_ctrl(out, &n, out_cap, "thinking_mode", "Thinking",
                  "Reasoning depth before answering (hidden from speech)",
                  ROSIE_CTRL_ENUM, ROSIE_CTIER_BASIC,
                  rosie_thinking_mode_name(model->thinking_mode),
                  "off|low|medium|high|auto", 0.0, 4.0, 1.0);
        if (model->thinking_mode != ROSIE_THINK_OFF &&
            (model->thinking_wire == ROSIE_TWIRE_ANTHROPIC || model->thinking_wire == ROSIE_TWIRE_GEMINI)) {
            snprintf(vbuf, sizeof(vbuf), "%d", model->thinking_budget);
            push_ctrl(out, &n, out_cap, "thinking_budget", "Think Budget",
                      "Max reasoning tokens (0 = provider default)",
                      ROSIE_CTRL_INT, ROSIE_CTIER_BASIC, vbuf, "", 0.0, 32768.0, 512.0);
        }
    }

    /* 2. Temperature — auto-hidden when active reasoning forbids it OR learned 400 rejection! */
    bool temp_blocked = ((model->unsupported_params & ROSIE_UPARAM_TEMPERATURE) != 0u) ||
                        (model->thinking_forbids_temp && (caps & ROSIE_MCAP_THINKING) != 0u &&
                         model->thinking_mode != ROSIE_THINK_OFF);
    if (!temp_blocked) {
        snprintf(vbuf, sizeof(vbuf), "%.2f", (double)(model->temperature < 0.0f ? 0.3f : model->temperature));
        push_ctrl(out, &n, out_cap, "temperature", "Temperature",
                  "Lower = deterministic & exact, higher = creative",
                  ROSIE_CTRL_FLOAT, ROSIE_CTIER_BASIC, vbuf, "", 0.0, 2.0, 0.05);
    }

    /* 3. Max Tokens */
    snprintf(vbuf, sizeof(vbuf), "%d", model->max_tokens);
    push_ctrl(out, &n, out_cap, "max_tokens", "Max Tokens",
              "Output token limit (0 = role default)",
              ROSIE_CTRL_INT, ROSIE_CTIER_BASIC, vbuf, "", 0.0, 32768.0, 128.0);

    /* 4. Vision Controls — shown ONLY when model has Vision capability */
    if ((caps & ROSIE_MCAP_VISION) != 0u) {
        snprintf(vbuf, sizeof(vbuf), "%d", model->image_max_dim);
        push_ctrl(out, &n, out_cap, "image_max_dim", "Image Edge",
                  "Max screenshot width/height sent to Vision model",
                  ROSIE_CTRL_ENUM, ROSIE_CTIER_BASIC, vbuf, "768|1024|1280|1568|1920|2560", 0.0, 5.0, 1.0);
        push_ctrl(out, &n, out_cap, "image_detail", "Image Detail",
                  "Vision detail level (low = faster, high = dense UI)",
                  ROSIE_CTRL_ENUM, ROSIE_CTIER_BASIC, img_detail_name(model->image_detail),
                  "auto|low|high", 0.0, 2.0, 1.0);
        push_ctrl(out, &n, out_cap, "coord_space", "Coordinates",
                  "Click coordinate format expected from this VLM",
                  ROSIE_CTRL_ENUM, ROSIE_CTIER_BASIC, rosie_coord_space_name(model->coord_space),
                  "norm_1000|norm_1|pixels", 0.0, 2.0, 1.0);
    }

    /* 5. Local GGUF Controls — shown ONLY for local_llamacpp driver */
    if (drv == ROSIE_DRV_LOCAL_LLAMACPP) {
        snprintf(vbuf, sizeof(vbuf), "%d", model->gpu_layers);
        push_ctrl(out, &n, out_cap, "gpu_layers", "GPU Layers",
                  "-2 = Auto VRAM fit, -1 = All GPU, 0 = CPU",
                  ROSIE_CTRL_INT, ROSIE_CTIER_BASIC, vbuf, "", -2.0, 200.0, 1.0);
        push_ctrl(out, &n, out_cap, "kv_cache", "KV Cache",
                  "Attention cache precision",
                  ROSIE_CTRL_ENUM, ROSIE_CTIER_BASIC, model->kv_cache[0] ? model->kv_cache : "f16",
                  "f16|q8_0|q4_0", 0.0, 2.0, 1.0);
        snprintf(vbuf, sizeof(vbuf), "%d", model->idle_unload_secs);
        push_ctrl(out, &n, out_cap, "idle_unload_secs", "Idle Unload",
                  "Seconds before freeing VRAM when idle (0 = keep)",
                  ROSIE_CTRL_INT, ROSIE_CTIER_BASIC, vbuf, "", 0.0, 3600.0, 30.0);
    }

    if (!include_advanced) return n;

    /* --- ADVANCED TIER (Granular atomic controls + optional capability overrides — NEVER "Text"!) --- */

    if ((model->unsupported_params & ROSIE_UPARAM_TOP_P) == 0u) {
        snprintf(vbuf, sizeof(vbuf), "%.2f", (double)model->top_p);
        push_ctrl(out, &n, out_cap, "top_p", "Top-P",
                  "Nucleus sampling cutoff (0 = provider default)",
                  ROSIE_CTRL_FLOAT, ROSIE_CTIER_ADVANCED, vbuf, "", 0.0, 1.0, 0.05);
    }
    if ((model->unsupported_params & ROSIE_UPARAM_SEED) == 0u) {
        snprintf(vbuf, sizeof(vbuf), "%d", model->seed);
        push_ctrl(out, &n, out_cap, "seed", "Seed",
                  "Deterministic seed (-1 = random)",
                  ROSIE_CTRL_INT, ROSIE_CTIER_ADVANCED, vbuf, "", -1.0, 2147483647.0, 1.0);
    }
    if ((caps & ROSIE_MCAP_VISION) != 0u && drv != ROSIE_DRV_LOCAL_LLAMACPP) {
        snprintf(vbuf, sizeof(vbuf), "%d", model->image_jpeg_quality);
        push_ctrl(out, &n, out_cap, "image_jpeg_quality", "JPEG Quality",
                  "Compression quality for cloud vision screenshots",
                  ROSIE_CTRL_INT, ROSIE_CTIER_ADVANCED, vbuf, "", 40.0, 95.0, 5.0);
    }
    if ((caps & ROSIE_MCAP_THINKING) != 0u) {
        push_ctrl(out, &n, out_cap, "thinking_wire", "Think Protocol",
                  "Wire parameter style for reasoning control",
                  ROSIE_CTRL_ENUM, ROSIE_CTIER_ADVANCED, thinking_wire_name(model->thinking_wire),
                  "auto|openai_effort|qwen_enable|anthropic|gemini|none", 0.0, 5.0, 1.0);
    }
    snprintf(vbuf, sizeof(vbuf), "%d", model->context_window);
    push_ctrl(out, &n, out_cap, "context_window", "Context Window",
              "Max input + output context tokens",
              ROSIE_CTRL_INT, ROSIE_CTIER_ADVANCED, vbuf, "", 1024.0, 2000000.0, 1024.0);
    snprintf(vbuf, sizeof(vbuf), "%d", model->timeout_ms);
    push_ctrl(out, &n, out_cap, "timeout_ms", "Timeout (ms)",
              "Per-model request timeout (0 = inherit provider)",
              ROSIE_CTRL_INT, ROSIE_CTIER_ADVANCED, vbuf, "", 0.0, 300000.0, 1000.0);

    /* Optional capability overrides (strictly Vision / Thinking / JSON — NEVER Text!) */
    push_ctrl(out, &n, out_cap, "cap_vision", "Vision Input",
              "Override auto-detected image/screenshot support",
              ROSIE_CTRL_TOGGLE, ROSIE_CTIER_ADVANCED,
              (caps & ROSIE_MCAP_VISION) ? "true" : "false", "", 0.0, 1.0, 1.0);
    push_ctrl(out, &n, out_cap, "cap_thinking", "Reasoning",
              "Override auto-detected thinking/reasoning support",
              ROSIE_CTRL_TOGGLE, ROSIE_CTIER_ADVANCED,
              (caps & ROSIE_MCAP_THINKING) ? "true" : "false", "", 0.0, 1.0, 1.0);
    push_ctrl(out, &n, out_cap, "cap_json", "Strict JSON",
              "Override auto-detected structured JSON output support",
              ROSIE_CTRL_TOGGLE, ROSIE_CTIER_ADVANCED,
              (caps & ROSIE_MCAP_JSON_MODE) ? "true" : "false", "", 0.0, 1.0, 1.0);

    /* Universal escape hatch for any exotic provider parameter */
    push_ctrl(out, &n, out_cap, "extra_params_json", "Extra JSON Params",
              "Optional JSON object merged into API request body",
              ROSIE_CTRL_JSON, ROSIE_CTIER_ADVANCED,
              model->extra_params_json, "", 0.0, 0.0, 0.0);

    return n;
}

static bool parse_bool_val(const char *s) {
    return s && (rosie_str_ieq(s, "true") || strcmp(s, "1") == 0 || rosie_str_ieq(s, "yes") || rosie_str_ieq(s, "on"));
}

bool rosie_model_apply_control(RosieModelSpec *m, const char *key, const char *value) {
    if (!m || !key || !*key || !value) return false;
    if (strcmp(key, "thinking_mode") == 0) {
        m->thinking_mode = rosie_thinking_mode_parse(value);
        return true;
    }
    if (strcmp(key, "thinking_budget") == 0) {
        int v = atoi(value);
        m->thinking_budget = (v < 0) ? 0 : (v > 65536 ? 65536 : v);
        return true;
    }
    if (strcmp(key, "thinking_wire") == 0) {
        m->thinking_wire = thinking_wire_parse(value);
        return true;
    }
    if (strcmp(key, "temperature") == 0) {
        float v = (float)strtod(value, NULL);
        m->temperature = (v < -1.0f) ? -1.0f : (v > 2.0f ? 2.0f : v);
        return true;
    }
    if (strcmp(key, "top_p") == 0) {
        float v = (float)strtod(value, NULL);
        m->top_p = (v < 0.0f) ? 0.0f : (v > 1.0f ? 1.0f : v);
        return true;
    }
    if (strcmp(key, "max_tokens") == 0) {
        int v = atoi(value);
        m->max_tokens = (v < 0) ? 0 : (v > 131072 ? 131072 : v);
        return true;
    }
    if (strcmp(key, "context_window") == 0) {
        int v = atoi(value);
        m->context_window = (v < 1024) ? 1024 : (v > 2000000 ? 2000000 : v);
        return true;
    }
    if (strcmp(key, "seed") == 0) {
        m->seed = atoi(value);
        return true;
    }
    if (strcmp(key, "timeout_ms") == 0) {
        int v = atoi(value);
        m->timeout_ms = (v < 0) ? 0 : (v > 300000 ? 300000 : v);
        return true;
    }
    if (strcmp(key, "image_max_dim") == 0) {
        int v = atoi(value);
        m->image_max_dim = (v < 256) ? 256 : (v > 4096 ? 4096 : v);
        return true;
    }
    if (strcmp(key, "image_jpeg_quality") == 0) {
        int v = atoi(value);
        m->image_jpeg_quality = (v < 30) ? 30 : (v > 98 ? 98 : v);
        return true;
    }
    if (strcmp(key, "image_detail") == 0) {
        m->image_detail = img_detail_parse(value);
        return true;
    }
    if (strcmp(key, "coord_space") == 0) {
        m->coord_space = rosie_coord_space_parse(value);
        return true;
    }
    if (strcmp(key, "gpu_layers") == 0) {
        m->gpu_layers = atoi(value);
        return true;
    }
    if (strcmp(key, "kv_cache") == 0) {
        if (rosie_str_ieq(value, "f16") || rosie_str_ieq(value, "q8_0") || rosie_str_ieq(value, "q4_0")) {
            rosie_strlcpy(m->kv_cache, value, sizeof(m->kv_cache));
            return true;
        }
        return false;
    }
    if (strcmp(key, "idle_unload_secs") == 0) {
        int v = atoi(value);
        m->idle_unload_secs = (v < 0) ? 0 : (v > 86400 ? 86400 : v);
        return true;
    }
    if (strcmp(key, "cap_vision") == 0) {
        m->caps_override_mask |= ROSIE_MCAP_VISION;
        if (parse_bool_val(value)) m->caps_override_vals |= ROSIE_MCAP_VISION;
        else m->caps_override_vals &= ~ROSIE_MCAP_VISION;
        return true;
    }
    if (strcmp(key, "cap_thinking") == 0) {
        m->caps_override_mask |= ROSIE_MCAP_THINKING;
        if (parse_bool_val(value)) m->caps_override_vals |= ROSIE_MCAP_THINKING;
        else m->caps_override_vals &= ~ROSIE_MCAP_THINKING;
        return true;
    }
    if (strcmp(key, "cap_json") == 0) {
        m->caps_override_mask |= ROSIE_MCAP_JSON_MODE;
        if (parse_bool_val(value)) m->caps_override_vals |= ROSIE_MCAP_JSON_MODE;
        else m->caps_override_vals &= ~ROSIE_MCAP_JSON_MODE;
        return true;
    }
    if (strcmp(key, "extra_params_json") == 0) {
        const char *p = value;
        while (*p == ' ' || *p == '\t' || *p == '\r' || *p == '\n') p++;
        if (*p == '\0') {
            m->extra_params_json[0] = '\0';
            return true;
        }
        if (*p != '{') return false;
        size_t len = strlen(p);
        while (len > 0u && (p[len - 1u] == ' ' || p[len - 1u] == '\t' || p[len - 1u] == '\r' || p[len - 1u] == '\n')) len--;
        if (len < 2u || p[len - 1u] != '}' || len >= sizeof(m->extra_params_json)) return false;
        memcpy(m->extra_params_json, p, len);
        m->extra_params_json[len] = '\0';
        return true;
    }
    return false;
}

/* =========================================================================
 * 6. Layer 1: Provider `/models` JSON Parser (OpenAI/OpenRouter/Groq/xAI/Ollama/Gemini)
 * ========================================================================= */

static const char *skip_json_obj(const char *p) {
    if (!p || *p != '{') return p;
    int depth = 0;
    bool in_str = false;
    for (; *p; p++) {
        if (*p == '"' && (p == NULL || *(p - 1) != '\\')) {
            /* Count preceding backslashes properly */
            int bs = 0;
            for (const char *b = p - 1; *b == '\\'; b--) bs++;
            if ((bs & 1) == 0) in_str = !in_str;
        } else if (!in_str) {
            if (*p == '{') depth++;
            else if (*p == '}') {
                depth--;
                if (depth == 0) return p + 1;
            }
        }
    }
    return p;
}

size_t rosie_model_parse_provider_models_json(RosieProviderDriver driver,
                                              const char         *provider_id,
                                              const char         *json,
                                              RosieModelSpec     *out,
                                              size_t              out_cap) {
    if (!json || !*json || !out || out_cap == 0u) return 0u;
    const char *arr = NULL;
    if (driver == ROSIE_DRV_GEMINI) {
        arr = strstr(json, "\"models\"");
    } else {
        arr = strstr(json, "\"data\"");
        if (!arr) arr = strstr(json, "\"models\"");
    }
    const char *p = arr ? strchr(arr, '[') : strchr(json, '[');
    if (!p) return 0u;
    p++;

    size_t count = 0u;
    while (*p && count < out_cap) {
        while (*p && *p != '{' && *p != ']') p++;
        if (*p != '{') break;
        const char *obj_end = skip_json_obj(p);
        size_t olen = (size_t)(obj_end - p);
        if (olen < 2u || olen > 32768u) { p = obj_end; continue; }

        char *obj = (char *)malloc(olen + 1u);
        if (!obj) break;
        memcpy(obj, p, olen);
        obj[olen] = '\0';

        char mid[160] = "";
        if (!rosie_json_get_str(obj, "id", mid, sizeof(mid))) {
            (void)rosie_json_get_str(obj, "name", mid, sizeof(mid));
        }
        if (driver == ROSIE_DRV_GEMINI && strncmp(mid, "models/", 7u) == 0) {
            memmove(mid, mid + 7u, strlen(mid + 7u) + 1u);
        }

        if (mid[0]) {
            RosieModelSpec *m = &out[count];
            rosie_model_spec_init_defaults(m);
            rosie_strlcpy(m->provider_id, provider_id ? provider_id : "", sizeof(m->provider_id));
            rosie_strlcpy(m->model_id, mid, sizeof(m->model_id));

            char dname[64] = "";
            if (rosie_json_get_str(obj, "displayName", dname, sizeof(dname)) ||
                rosie_json_get_str(obj, "name", dname, sizeof(dname))) {
                rosie_strlcpy(m->display_name, dname, sizeof(m->display_name));
            } else {
                rosie_strlcpy(m->display_name, mid, sizeof(m->display_name));
            }

            char raw_slug[256];
            snprintf(raw_slug, sizeof(raw_slug), "%.48s-%.160s", provider_id ? provider_id : "m", mid);
            slugify_id(raw_slug, m->id, sizeof(m->id));

            int64_t ctx_len = 0;
            if (rosie_json_get_int(obj, "context_length", &ctx_len) ||
                rosie_json_get_int(obj, "context_window", &ctx_len) ||
                rosie_json_get_int(obj, "inputTokenLimit", &ctx_len)) {
                if (ctx_len >= 1024 && ctx_len <= 4000000) m->context_window = (int)ctx_len;
            }
            int64_t max_out = 0;
            if (rosie_json_get_int(obj, "outputTokenLimit", &max_out) ||
                rosie_json_get_int(obj, "max_completion_tokens", &max_out)) {
                if (max_out >= 128 && max_out <= 131072) m->max_tokens = (int)max_out;
            }

            /* Rich metadata inspection (OpenRouter / xAI / Ollama / Gemini) */
            if (strstr(obj, "\"image\"") && (strstr(obj, "input_modalities") || strstr(obj, "modality"))) {
                m->caps |= ROSIE_MCAP_VISION;
            }
            if (strstr(obj, "\"audio\"") && strstr(obj, "input_modalities")) {
                m->caps |= ROSIE_MCAP_AUDIO_IN;
            }
            if (strstr(obj, "\"reasoning\"") || strstr(obj, "\"include_reasoning\"") ||
                strstr(obj, "\"thinking\"")) {
                m->caps |= ROSIE_MCAP_THINKING;
            }
            if (strstr(obj, "\"structured_outputs\"") || strstr(obj, "\"response_format\"")) {
                m->caps |= ROSIE_MCAP_JSON_MODE;
            }
            if (strstr(obj, "\"tools\"")) {
                m->caps |= ROSIE_MCAP_TOOL_CALLS;
            }

            RosieProvider tmp_p;
            rosie_provider_init_defaults(&tmp_p);
            tmp_p.driver = driver;
            rosie_model_apply_family_defaults(m, &tmp_p);
            count++;
        }

        free(obj);
        p = obj_end;
    }
    return count;
}

/* =========================================================================
 * 7. Registry Init, CRUD, Re-binding & Secrets Hygiene
 * ========================================================================= */

static void ensure_builtin_local_provider(RosieModelRegistry *reg) {
    if (!reg) return;
    if (rosie_model_registry_find_provider(reg, "local")) return;
    RosieProvider p;
    rosie_provider_init_defaults(&p);
    rosie_strlcpy(p.id, "local", sizeof(p.id));
    rosie_strlcpy(p.name, "Local (llama.cpp)", sizeof(p.name));
    p.driver       = ROSIE_DRV_LOCAL_LLAMACPP;
    p.privacy_zone = ROSIE_PRIV_LOCAL;
    p.builtin      = true;
    p.enabled      = true;
    (void)rosie_model_registry_upsert_provider(reg, &p);
}

void rosie_model_registry_init(RosieModelRegistry *reg) {
    if (!reg) return;
    memset(reg, 0, sizeof(*reg));
    for (size_t i = 0u; i < ROSIE_MROLE_COUNT; i++) {
        reg->bindings[i].override_thinking = -1;
        reg->bindings[i].override_temp     = -1.0f;
    }
    ensure_builtin_local_provider(reg);
}

char *rosie_model_registry_default_path(void) {
    char *cdir = rosie_user_config_dir();
    if (!cdir) return NULL;
    char *p = rosie_fs_join3(cdir, "rosie", "models.json");
    free(cdir);
    return p;
}

RosieProvider *rosie_model_registry_find_provider(RosieModelRegistry *reg, const char *id) {
    if (!reg || !id || !*id) return NULL;
    for (size_t i = 0u; i < reg->provider_count; i++) {
        if (rosie_str_ieq(reg->providers[i].id, id)) return &reg->providers[i];
    }
    return NULL;
}

const RosieProvider *rosie_model_registry_find_provider_c(const RosieModelRegistry *reg, const char *id) {
    return rosie_model_registry_find_provider((RosieModelRegistry *)reg, id);
}

bool rosie_model_registry_upsert_provider(RosieModelRegistry *reg, const RosieProvider *p) {
    if (!reg || !p || !p->name[0]) return false;
    RosieProvider copy = *p;
    if (!copy.id[0]) slugify_id(copy.name, copy.id, sizeof(copy.id));
    if (!copy.id[0]) return false;
    if (copy.connect_timeout_ms <= 0) copy.connect_timeout_ms = 5000;
    if (copy.read_timeout_ms <= 0)    copy.read_timeout_ms = 45000;
    if (copy.max_retries < 0)         copy.max_retries = 0;
    if (copy.max_retries > 5)         copy.max_retries = 5;

    RosieProvider *existing = rosie_model_registry_find_provider(reg, copy.id);
    if (existing) {
        /* Preserve existing secret if UI sent back masked placeholder or empty when unchanged */
        if (strstr(copy.api_key, "\xE2\x80\xA2\xE2\x80\xA2") != NULL) {
            rosie_strlcpy(copy.api_key, existing->api_key, sizeof(copy.api_key));
        }
        copy.builtin = existing->builtin;
        *existing = copy;
        return true;
    }
    if (reg->provider_count >= ROSIE_MAX_PROVIDERS) return false;
    reg->providers[reg->provider_count++] = copy;
    return true;
}

bool rosie_model_registry_delete_provider(RosieModelRegistry *reg, const char *id) {
    if (!reg || !id || !*id) return false;
    for (size_t i = 0u; i < reg->provider_count; i++) {
        if (rosie_str_ieq(reg->providers[i].id, id)) {
            if (reg->providers[i].builtin) return false; /* Never delete built-in local provider */
            for (size_t j = i + 1u; j < reg->provider_count; j++) {
                reg->providers[j - 1u] = reg->providers[j];
            }
            reg->provider_count--;
            return true;
        }
    }
    return false;
}

RosieModelSpec *rosie_model_registry_find_model(RosieModelRegistry *reg, const char *id) {
    if (!reg || !id || !*id) return NULL;
    for (size_t i = 0u; i < reg->model_count; i++) {
        if (rosie_str_ieq(reg->models[i].id, id)) return &reg->models[i];
    }
    return NULL;
}

const RosieModelSpec *rosie_model_registry_find_model_c(const RosieModelRegistry *reg, const char *id) {
    return rosie_model_registry_find_model((RosieModelRegistry *)reg, id);
}

bool rosie_model_registry_upsert_model(RosieModelRegistry *reg, const RosieModelSpec *m) {
    if (!reg || !m || !m->model_id[0] || !m->provider_id[0]) return false;
    const RosieProvider *prov = rosie_model_registry_find_provider_c(reg, m->provider_id);
    if (!prov) return false;

    RosieModelSpec copy = *m;
    if (!copy.display_name[0]) rosie_strlcpy(copy.display_name, copy.model_id, sizeof(copy.display_name));
    if (!copy.id[0]) {
        char raw[128];
        snprintf(raw, sizeof(raw), "%s-%s", copy.provider_id, copy.display_name);
        slugify_id(raw, copy.id, sizeof(copy.id));
    }
    if (!copy.id[0]) return false;

    /* Layer 1 GGUF auto-introspection when local file exists on disk! */
    if (prov->driver == ROSIE_DRV_LOCAL_LLAMACPP && rosie_fs_exists(copy.model_id)) {
        RosieGgufInfo gi;
        if (rosie_gguf_introspect_file(copy.model_id, copy.mmproj_path, &gi)) {
            if (gi.architecture[0] && !copy.family[0]) {
                rosie_strlcpy(copy.family, gi.architecture, sizeof(copy.family));
            }
            if (gi.context_length > 0 && copy.context_window <= 0) {
                copy.context_window = gi.context_length;
            }
            if (gi.has_thinking_template) copy.caps |= ROSIE_MCAP_THINKING;
            if (gi.has_vision_encoder)    copy.caps |= ROSIE_MCAP_VISION | ROSIE_MCAP_GROUNDING;
            if (gi.has_audio_encoder)     copy.caps |= ROSIE_MCAP_AUDIO_IN;
        }
    }
    rosie_model_apply_family_defaults(&copy, prov);

    RosieModelSpec *existing = rosie_model_registry_find_model(reg, copy.id);
    if (existing) {
        copy.builtin = existing->builtin;
        *existing = copy;
        return true;
    }
    if (reg->model_count >= ROSIE_MAX_MODELS) return false;
    reg->models[reg->model_count++] = copy;
    return true;
}

bool rosie_model_registry_delete_model(RosieModelRegistry *reg, const char *id) {
    if (!reg || !id || !*id) return false;
    for (size_t i = 0u; i < reg->model_count; i++) {
        if (rosie_str_ieq(reg->models[i].id, id)) {
            if (reg->models[i].builtin) return false;
            for (size_t j = i + 1u; j < reg->model_count; j++) {
                reg->models[j - 1u] = reg->models[j];
            }
            reg->model_count--;
            /* Clean dangling bindings cleanly */
            for (size_t r = 0u; r < ROSIE_MROLE_COUNT; r++) {
                if (rosie_str_ieq(reg->bindings[r].primary_model_id, id)) {
                    reg->bindings[r].primary_model_id[0] = '\0';
                }
                size_t keep = 0u;
                for (size_t f = 0u; f < reg->bindings[r].fallback_count; f++) {
                    if (!rosie_str_ieq(reg->bindings[r].fallback_ids[f], id)) {
                        if (keep != f) {
                            rosie_strlcpy(reg->bindings[r].fallback_ids[keep],
                                          reg->bindings[r].fallback_ids[f],
                                          sizeof(reg->bindings[r].fallback_ids[keep]));
                        }
                        keep++;
                    }
                }
                reg->bindings[r].fallback_count = keep;
            }
            return true;
        }
    }
    return false;
}

bool rosie_model_registry_rebind_model_provider(RosieModelRegistry *reg,
                                              const char         *model_id,
                                              const char         *new_provider_id) {
    if (!reg || !model_id || !new_provider_id) return false;
    RosieModelSpec *m = rosie_model_registry_find_model(reg, model_id);
    const RosieProvider *p = rosie_model_registry_find_provider_c(reg, new_provider_id);
    if (!m || !p || m->builtin) return false;
    rosie_strlcpy(m->provider_id, p->id, sizeof(m->provider_id));
    /* Reset learned wire rejections & re-apply family defaults for the new provider */
    m->unsupported_params = 0u;
    m->thinking_wire      = ROSIE_TWIRE_AUTO;
    m->probed             = false;
    rosie_model_apply_family_defaults(m, p);
    return true;
}

bool rosie_model_registry_set_binding(RosieModelRegistry     *reg,
                                      RosieModelRole          role,
                                      const RosieRoleBinding *binding,
                                      char                   *err_out,
                                      size_t                  err_cap) {
    if (err_out && err_cap > 0u) err_out[0] = '\0';
    if (!reg || !binding || role >= ROSIE_MROLE_COUNT) return false;

    if (binding->primary_model_id[0]) {
        const RosieModelSpec *m = rosie_model_registry_find_model_c(reg, binding->primary_model_id);
        if (!m) {
            if (err_out) snprintf(err_out, err_cap, "unknown model '%s'", binding->primary_model_id);
            return false;
        }
        if (role == ROSIE_MROLE_VISION && (rosie_model_effective_caps(m) & ROSIE_MCAP_VISION) == 0u) {
            if (err_out) {
                snprintf(err_out, err_cap, "model '%s' does not have Vision capability", m->display_name);
            }
            return false;
        }
    }
    for (size_t i = 0u; i < binding->fallback_count && i < ROSIE_MAX_FALLBACKS; i++) {
        if (!binding->fallback_ids[i][0]) continue;
        const RosieModelSpec *fm = rosie_model_registry_find_model_c(reg, binding->fallback_ids[i]);
        if (!fm) {
            if (err_out) snprintf(err_out, err_cap, "unknown fallback model '%s'", binding->fallback_ids[i]);
            return false;
        }
        if (role == ROSIE_MROLE_VISION && (rosie_model_effective_caps(fm) & ROSIE_MCAP_VISION) == 0u) {
            if (err_out) {
                snprintf(err_out, err_cap, "fallback '%s' does not have Vision capability", fm->display_name);
            }
            return false;
        }
    }

    reg->bindings[role] = *binding;
    if (reg->bindings[role].fallback_count > ROSIE_MAX_FALLBACKS) {
        reg->bindings[role].fallback_count = ROSIE_MAX_FALLBACKS;
    }
    return true;
}

bool rosie_provider_resolve_api_key(const RosieProvider *p, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return false;
    out[0] = '\0';
    if (!p || !p->api_key[0]) return false;
    if (strncmp(p->api_key, "env:", 4u) == 0) {
        const char *var = p->api_key + 4;
        const char *val = rosie_env(var);
        if (!val || !*val) return false;
        rosie_strlcpy(out, val, out_cap);
        return true;
    }
    rosie_strlcpy(out, p->api_key, out_cap);
    return true;
}

void rosie_provider_mask_api_key(const char *raw, char *out, size_t out_cap) {
    if (!out || out_cap == 0u) return;
    out[0] = '\0';
    if (!raw || !*raw) return;
    if (strncmp(raw, "env:", 4u) == 0) {
        rosie_strlcpy(out, raw, out_cap);
        return;
    }
    size_t len = strlen(raw);
    if (len <= 8u) {
        rosie_strlcpy(out, "\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2", out_cap);
        return;
    }
    snprintf(out, out_cap, "%.4s\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2\xE2\x80\xA2%s", raw, raw + len - 4u);
}

/* =========================================================================
 * 8. Legacy Config Migration & Built-In Local Models
 * ========================================================================= */

void rosie_model_registry_sync_from_config(RosieModelRegistry *reg, const RosieConfig *cfg) {
    if (!reg) return;
    ensure_builtin_local_provider(reg);

    /* Ensure built-in local default models always exist as rock-solid fallbacks */
    if (!rosie_model_registry_find_model(reg, "local-brain")) {
        RosieModelSpec m;
        rosie_model_spec_init_defaults(&m);
        rosie_strlcpy(m.id, "local-brain", sizeof(m.id));
        rosie_strlcpy(m.display_name, "Local Brain (GGUF)", sizeof(m.display_name));
        rosie_strlcpy(m.provider_id, "local", sizeof(m.provider_id));
        rosie_strlcpy(m.model_id,
                      (cfg && cfg->agent_brain_model && cfg->agent_brain_model[0] &&
                       !rosie_str_ieq(cfg->agent_brain_model, "off"))
                          ? cfg->agent_brain_model
                          : ((cfg && cfg->llm_model && cfg->llm_model[0]) ? cfg->llm_model : "gemma4:e4b"),
                      sizeof(m.model_id));
        m.caps = ROSIE_MCAP_STREAMING | ROSIE_MCAP_VISION | ROSIE_MCAP_THINKING | ROSIE_MCAP_JSON_MODE;
        m.builtin = true;
        if (cfg) {
            m.gpu_layers       = cfg->llm_gpu_layers;
            m.ram_offload      = cfg->llm_ram_offload;
            m.idle_unload_secs = cfg->llm_idle_unload_secs;
            if (cfg->llm_kv_cache && cfg->llm_kv_cache[0]) {
                rosie_strlcpy(m.kv_cache, cfg->llm_kv_cache, sizeof(m.kv_cache));
            }
            m.thinking_mode = cfg->llm_chat_thinking ? ROSIE_THINK_LOW : ROSIE_THINK_OFF;
        }
        (void)rosie_model_registry_upsert_model(reg, &m);
    }

    if (!rosie_model_registry_find_model(reg, "local-vision")) {
        RosieModelSpec m;
        rosie_model_spec_init_defaults(&m);
        rosie_strlcpy(m.id, "local-vision", sizeof(m.id));
        rosie_strlcpy(m.display_name, "Local Vision (VLM)", sizeof(m.display_name));
        rosie_strlcpy(m.provider_id, "local", sizeof(m.provider_id));
        rosie_strlcpy(m.model_id,
                      (cfg && cfg->agent_vision_model && cfg->agent_vision_model[0])
                          ? cfg->agent_vision_model : "auto",
                      sizeof(m.model_id));
        m.caps = ROSIE_MCAP_STREAMING | ROSIE_MCAP_VISION | ROSIE_MCAP_GROUNDING;
        m.coord_space = ROSIE_COORD_NORM_1000;
        m.builtin = true;
        (void)rosie_model_registry_upsert_model(reg, &m);
    }

    if (!rosie_model_registry_find_model(reg, "local-dictation")) {
        RosieModelSpec m;
        rosie_model_spec_init_defaults(&m);
        rosie_strlcpy(m.id, "local-dictation", sizeof(m.id));
        rosie_strlcpy(m.display_name, "Local Dictation (Gemma 4)", sizeof(m.display_name));
        rosie_strlcpy(m.provider_id, "local", sizeof(m.provider_id));
        rosie_strlcpy(m.model_id,
                      (cfg && cfg->llm_model && cfg->llm_model[0]) ? cfg->llm_model : "gemma4:e4b",
                      sizeof(m.model_id));
        m.caps = ROSIE_MCAP_STREAMING | ROSIE_MCAP_AUDIO_IN | ROSIE_MCAP_VISION;
        m.thinking_mode = ROSIE_THINK_OFF;
        m.temperature   = 0.0f;
        m.builtin       = true;
        (void)rosie_model_registry_upsert_model(reg, &m);
    }

    /* Default unbound roles cleanly to built-in local models */
    if (!reg->bindings[ROSIE_MROLE_CHAT].primary_model_id[0]) {
        rosie_strlcpy(reg->bindings[ROSIE_MROLE_CHAT].primary_model_id, "local-brain", 64u);
    }
    if (!reg->bindings[ROSIE_MROLE_AGENT].primary_model_id[0]) {
        rosie_strlcpy(reg->bindings[ROSIE_MROLE_AGENT].primary_model_id, "local-brain", 64u);
    }
    if (!reg->bindings[ROSIE_MROLE_VISION].primary_model_id[0]) {
        rosie_strlcpy(reg->bindings[ROSIE_MROLE_VISION].primary_model_id, "local-vision", 64u);
    }
    if (!reg->bindings[ROSIE_MROLE_DICTATION].primary_model_id[0]) {
        rosie_strlcpy(reg->bindings[ROSIE_MROLE_DICTATION].primary_model_id, "local-dictation", 64u);
    }
    if (!reg->bindings[ROSIE_MROLE_MEETING].primary_model_id[0]) {
        rosie_strlcpy(reg->bindings[ROSIE_MROLE_MEETING].primary_model_id, "local-brain", 64u);
    }

    /* Seamless migration of legacy [agent] escalate_url / escalate_model / escalate_api_key */
    if (cfg && cfg->agent_escalate_url && cfg->agent_escalate_url[0] &&
        cfg->agent_escalate_model && cfg->agent_escalate_model[0] &&
        !rosie_model_registry_find_provider(reg, "legacy-escalate")) {
        RosieProvider ep;
        rosie_provider_init_defaults(&ep);
        rosie_strlcpy(ep.id, "legacy-escalate", sizeof(ep.id));
        rosie_strlcpy(ep.name, "Escalation API", sizeof(ep.name));
        ep.driver = ROSIE_DRV_OPENAI_COMPAT;
        rosie_strlcpy(ep.base_url, cfg->agent_escalate_url, sizeof(ep.base_url));
        if (cfg->agent_escalate_api_key && cfg->agent_escalate_api_key[0]) {
            rosie_strlcpy(ep.api_key, cfg->agent_escalate_api_key, sizeof(ep.api_key));
        }
        if (rosie_model_registry_upsert_provider(reg, &ep)) {
            RosieModelSpec em;
            rosie_model_spec_init_defaults(&em);
            rosie_strlcpy(em.id, "legacy-escalate-model", sizeof(em.id));
            rosie_strlcpy(em.display_name, cfg->agent_escalate_model, sizeof(em.display_name));
            rosie_strlcpy(em.provider_id, "legacy-escalate", sizeof(em.provider_id));
            rosie_strlcpy(em.model_id, cfg->agent_escalate_model, sizeof(em.model_id));
            if (rosie_model_registry_upsert_model(reg, &em) &&
                !reg->bindings[ROSIE_MROLE_ESCALATE].primary_model_id[0]) {
                rosie_strlcpy(reg->bindings[ROSIE_MROLE_ESCALATE].primary_model_id, em.id, 64u);
            }
        }
    }
}

/* =========================================================================
 * 9. Atomic 0600 JSON Serialization & Masked Public JSON
 * ========================================================================= */

static void append_json_kv_str(RosieStr *sb, bool *first, const char *k, const char *v) {
    if (!*first) rosie_str_append_char(sb, ',');
    *first = false;
    rosie_str_append_fmt(sb, "\"%s\":\"", k);
    rosie_json_append_escaped(sb, v ? v : "");
    rosie_str_append_char(sb, '"');
}

static void append_json_kv_int(RosieStr *sb, bool *first, const char *k, long long v) {
    if (!*first) rosie_str_append_char(sb, ',');
    *first = false;
    rosie_str_append_fmt(sb, "\"%s\":%lld", k, v);
}

static void append_json_kv_bool(RosieStr *sb, bool *first, const char *k, bool v) {
    if (!*first) rosie_str_append_char(sb, ',');
    *first = false;
    rosie_str_append_fmt(sb, "\"%s\":%s", k, v ? "true" : "false");
}

static void append_json_kv_float(RosieStr *sb, bool *first, const char *k, double v) {
    /* Locale-safe integer/decimal formatting (immune to LC_NUMERIC=tr_TR.UTF-8 commas!) */
    if (!*first) rosie_str_append_char(sb, ',');
    *first = false;
    bool neg = (v < 0.0);
    double av = neg ? -v : v;
    long long scaled = (long long)(av * 1000.0 + 0.5);
    rosie_str_append_fmt(sb, "\"%s\":%s%lld.%03lld", k, neg ? "-" : "", scaled / 1000LL, scaled % 1000LL);
}

static void serialize_registry_json(const RosieModelRegistry *reg, RosieStr *sb, bool mask_secrets) {
    rosie_str_append(sb, "{\"version\":1,\"providers\":[");
    for (size_t i = 0u; i < reg->provider_count; i++) {
        const RosieProvider *p = &reg->providers[i];
        if (i > 0u) rosie_str_append_char(sb, ',');
        rosie_str_append_char(sb, '{');
        bool f = true;
        append_json_kv_str(sb, &f, "id", p->id);
        append_json_kv_str(sb, &f, "name", p->name);
        append_json_kv_str(sb, &f, "driver", rosie_provider_driver_name(p->driver));
        append_json_kv_str(sb, &f, "base_url", p->base_url);
        if (mask_secrets) {
            char masked[64];
            rosie_provider_mask_api_key(p->api_key, masked, sizeof(masked));
            append_json_kv_str(sb, &f, "api_key_masked", masked);
            append_json_kv_bool(sb, &f, "has_api_key", p->api_key[0] != '\0');
        } else {
            append_json_kv_str(sb, &f, "api_key", p->api_key);
        }
        append_json_kv_str(sb, &f, "privacy_zone", rosie_privacy_zone_name(p->privacy_zone));
        append_json_kv_bool(sb, &f, "allow_vault_to_cloud", p->allow_vault_to_cloud);
        append_json_kv_int(sb, &f, "connect_timeout_ms", p->connect_timeout_ms);
        append_json_kv_int(sb, &f, "read_timeout_ms", p->read_timeout_ms);
        append_json_kv_int(sb, &f, "max_retries", p->max_retries);
        append_json_kv_bool(sb, &f, "enabled", p->enabled);
        append_json_kv_bool(sb, &f, "builtin", p->builtin);
        rosie_str_append(sb, ",\"extra_headers\":[");
        for (size_t h = 0u; h < p->extra_header_count && h < ROSIE_MAX_EXTRA_HEADERS; h++) {
            if (h > 0u) rosie_str_append_char(sb, ',');
            rosie_str_append(sb, "{\"key\":\"");
            rosie_json_append_escaped(sb, p->extra_headers[h].key);
            rosie_str_append(sb, "\",\"value\":\"");
            rosie_json_append_escaped(sb, p->extra_headers[h].value);
            rosie_str_append(sb, "\"}");
        }
        rosie_str_append(sb, "]}");
    }

    rosie_str_append(sb, "],\"models\":[");
    for (size_t i = 0u; i < reg->model_count; i++) {
        const RosieModelSpec *m = &reg->models[i];
        if (i > 0u) rosie_str_append_char(sb, ',');
        rosie_str_append_char(sb, '{');
        bool f = true;
        append_json_kv_str(sb, &f, "id", m->id);
        append_json_kv_str(sb, &f, "display_name", m->display_name);
        append_json_kv_str(sb, &f, "provider_id", m->provider_id);
        append_json_kv_str(sb, &f, "model_id", m->model_id);
        append_json_kv_str(sb, &f, "mmproj_path", m->mmproj_path);
        append_json_kv_str(sb, &f, "family", m->family);
        append_json_kv_int(sb, &f, "caps", (long long)m->caps);
        append_json_kv_int(sb, &f, "effective_caps", (long long)rosie_model_effective_caps(m));
        append_json_kv_int(sb, &f, "caps_override_mask", (long long)m->caps_override_mask);
        append_json_kv_int(sb, &f, "caps_override_vals", (long long)m->caps_override_vals);
        append_json_kv_int(sb, &f, "unsupported_params", (long long)m->unsupported_params);
        append_json_kv_str(sb, &f, "thinking_mode", rosie_thinking_mode_name(m->thinking_mode));
        append_json_kv_int(sb, &f, "thinking_budget", m->thinking_budget);
        append_json_kv_str(sb, &f, "thinking_wire", thinking_wire_name(m->thinking_wire));
        append_json_kv_bool(sb, &f, "thinking_forbids_temp", m->thinking_forbids_temp);
        append_json_kv_float(sb, &f, "temperature", (double)m->temperature);
        append_json_kv_float(sb, &f, "top_p", (double)m->top_p);
        append_json_kv_int(sb, &f, "max_tokens", m->max_tokens);
        append_json_kv_int(sb, &f, "context_window", m->context_window);
        append_json_kv_int(sb, &f, "seed", m->seed);
        append_json_kv_float(sb, &f, "presence_penalty", (double)m->presence_penalty);
        append_json_kv_float(sb, &f, "frequency_penalty", (double)m->frequency_penalty);
        append_json_kv_int(sb, &f, "timeout_ms", m->timeout_ms);
        append_json_kv_int(sb, &f, "image_max_dim", m->image_max_dim);
        append_json_kv_int(sb, &f, "image_jpeg_quality", m->image_jpeg_quality);
        append_json_kv_str(sb, &f, "image_detail", img_detail_name(m->image_detail));
        append_json_kv_str(sb, &f, "coord_space", rosie_coord_space_name(m->coord_space));
        append_json_kv_int(sb, &f, "gpu_layers", m->gpu_layers);
        append_json_kv_str(sb, &f, "kv_cache", m->kv_cache);
        append_json_kv_bool(sb, &f, "ram_offload", m->ram_offload);
        append_json_kv_int(sb, &f, "idle_unload_secs", m->idle_unload_secs);
        append_json_kv_str(sb, &f, "extra_params_json", m->extra_params_json);
        append_json_kv_bool(sb, &f, "probed", m->probed);
        append_json_kv_bool(sb, &f, "last_probe_ok", m->last_probe_ok);
        append_json_kv_int(sb, &f, "last_ttft_ms", m->last_ttft_ms);
        append_json_kv_str(sb, &f, "last_probe_note", m->last_probe_note);
        append_json_kv_bool(sb, &f, "builtin", m->builtin);

        if (mask_secrets) {
            /* Include adaptive control descriptors directly so Android/UI renders identically! */
            RosieModelControl ctrls[ROSIE_MAX_MODEL_CONTROLS];
            size_t nc = rosie_model_build_controls(reg, m, true, ctrls, ROSIE_MAX_MODEL_CONTROLS);
            rosie_str_append(sb, ",\"controls\":[");
            for (size_t c = 0u; c < nc; c++) {
                if (c > 0u) rosie_str_append_char(sb, ',');
                rosie_str_append_char(sb, '{');
                bool cf = true;
                append_json_kv_str(sb, &cf, "key", ctrls[c].key);
                append_json_kv_str(sb, &cf, "label", ctrls[c].label);
                append_json_kv_str(sb, &cf, "hint", ctrls[c].hint);
                append_json_kv_int(sb, &cf, "widget", (long long)ctrls[c].widget);
                append_json_kv_int(sb, &cf, "tier", (long long)ctrls[c].tier);
                append_json_kv_str(sb, &cf, "value", ctrls[c].value);
                append_json_kv_str(sb, &cf, "options", ctrls[c].options);
                rosie_str_append_char(sb, '}');
            }
            rosie_str_append_char(sb, ']');
        }
        rosie_str_append_char(sb, '}');
    }

    rosie_str_append(sb, "],\"bindings\":{");
    for (size_t r = 0u; r < ROSIE_MROLE_COUNT; r++) {
        const RosieRoleBinding *b = &reg->bindings[r];
        if (r > 0u) rosie_str_append_char(sb, ',');
        rosie_str_append_fmt(sb, "\"%s\":{", rosie_model_role_name((RosieModelRole)r));
        bool f = true;
        append_json_kv_str(sb, &f, "primary_model_id", b->primary_model_id);
        append_json_kv_int(sb, &f, "override_thinking", b->override_thinking);
        append_json_kv_float(sb, &f, "override_temp", (double)b->override_temp);
        append_json_kv_int(sb, &f, "override_max_tokens", b->override_max_tokens);
        rosie_str_append(sb, ",\"fallback_ids\":[");
        for (size_t k = 0u; k < b->fallback_count && k < ROSIE_MAX_FALLBACKS; k++) {
            if (k > 0u) rosie_str_append_char(sb, ',');
            rosie_str_append_char(sb, '"');
            rosie_json_append_escaped(sb, b->fallback_ids[k]);
            rosie_str_append_char(sb, '"');
        }
        rosie_str_append(sb, "]}");
    }
    rosie_str_append(sb, "}}");
}

void rosie_model_registry_to_public_json(const RosieModelRegistry *reg, RosieStr *out) {
    if (!reg || !out) return;
    serialize_registry_json(reg, out, true);
}

bool rosie_model_registry_save(const RosieModelRegistry *reg, const char *path_opt) {
    if (!reg) return false;
    char *own = NULL;
    const char *path = path_opt;
    if (!path || !*path) {
        if (reg->file_path[0]) path = reg->file_path;
        else { own = rosie_model_registry_default_path(); path = own; }
    }
    if (!path || !*path) { free(own); return false; }

    char *dir = rosie_fs_dirname(path);
    if (dir) { (void)rosie_fs_mkdir_p(dir); free(dir); }

    RosieStr sb;
    rosie_str_init(&sb, 4096u);
    serialize_registry_json(reg, &sb, false);
    bool ok = rosie_fs_write_atomic_mode(path, sb.data ? sb.data : "{}", sb.len, 0600u);
    rosie_str_clear(&sb);
    free(own);
    return ok;
}

static bool json_get_float_locale_safe(const char *obj, const char *key, float *out) {
    const char *v = rosie_json_find_key_shallow(obj, key);
    if (!v || !out) return false;
    while (*v == ' ' || *v == '\t') v++;
    if (*v != '-' && !isdigit((unsigned char)*v)) return false;
    bool neg = false;
    if (*v == '-') { neg = true; v++; }
    double acc = 0.0;
    while (isdigit((unsigned char)*v)) { acc = acc * 10.0 + (double)(*v - '0'); v++; }
    if (*v == '.') {
        v++;
        double scale = 0.1;
        while (isdigit((unsigned char)*v)) { acc += (double)(*v - '0') * scale; scale *= 0.1; v++; }
    }
    *out = (float)(neg ? -acc : acc);
    return true;
}

bool rosie_model_registry_load(RosieModelRegistry *reg, const char *path_opt) {
    if (!reg) return false;
    char *own = NULL;
    const char *path = path_opt;
    if (!path || !*path) {
        own = rosie_model_registry_default_path();
        path = own;
    }
    rosie_model_registry_init(reg);
    if (path && *path) rosie_strlcpy(reg->file_path, path, sizeof(reg->file_path));

    if (!path || !*path || !rosie_fs_exists(path)) {
        free(own);
        return false;
    }

    char *raw = rosie_fs_read_file(path, NULL);
    if (!raw) { free(own); return false; }
    reg->last_mtime_us = rosie_fs_mtime_us(path);

    /* 1. Parse providers[] */
    const char *pk = rosie_json_find_key_shallow(raw, "providers");
    if (pk) {
        const char *p = strchr(pk, '[');
        if (p) {
            p++;
            while (*p) {
                while (*p && *p != '{' && *p != ']') p++;
                if (*p != '{') break;
                const char *end = skip_json_obj(p);
                size_t len = (size_t)(end - p);
                char *obj = (char *)malloc(len + 1u);
                if (!obj) break;
                memcpy(obj, p, len);
                obj[len] = '\0';

                RosieProvider pr;
                rosie_provider_init_defaults(&pr);
                char drv_s[32] = "", pz_s[32] = "";
                int64_t iv = 0;
                (void)rosie_json_get_str(obj, "id", pr.id, sizeof(pr.id));
                (void)rosie_json_get_str(obj, "name", pr.name, sizeof(pr.name));
                if (rosie_json_get_str(obj, "driver", drv_s, sizeof(drv_s))) pr.driver = rosie_provider_driver_parse(drv_s);
                (void)rosie_json_get_str(obj, "base_url", pr.base_url, sizeof(pr.base_url));
                (void)rosie_json_get_str(obj, "api_key", pr.api_key, sizeof(pr.api_key));
                if (rosie_json_get_str(obj, "privacy_zone", pz_s, sizeof(pz_s))) pr.privacy_zone = rosie_privacy_zone_parse(pz_s);
                (void)rosie_json_get_bool(obj, "allow_vault_to_cloud", &pr.allow_vault_to_cloud);
                if (rosie_json_get_int(obj, "connect_timeout_ms", &iv)) pr.connect_timeout_ms = (int)iv;
                if (rosie_json_get_int(obj, "read_timeout_ms", &iv))    pr.read_timeout_ms = (int)iv;
                if (rosie_json_get_int(obj, "max_retries", &iv))        pr.max_retries = (int)iv;
                (void)rosie_json_get_bool(obj, "enabled", &pr.enabled);
                (void)rosie_json_get_bool(obj, "builtin", &pr.builtin);

                const char *hk = rosie_json_find_key_shallow(obj, "extra_headers");
                if (hk) {
                    const char *hp = strchr(hk, '[');
                    if (hp) {
                        hp++;
                        while (*hp && pr.extra_header_count < ROSIE_MAX_EXTRA_HEADERS) {
                            while (*hp && *hp != '{' && *hp != ']') hp++;
                            if (*hp != '{') break;
                            const char *hend = skip_json_obj(hp);
                            size_t hlen = (size_t)(hend - hp);
                            char *hobj = (char *)malloc(hlen + 1u);
                            if (!hobj) break;
                            memcpy(hobj, hp, hlen);
                            hobj[hlen] = '\0';
                            RosieKvHeader *kv = &pr.extra_headers[pr.extra_header_count];
                            if (rosie_json_get_str(hobj, "key", kv->key, sizeof(kv->key)) && kv->key[0]) {
                                (void)rosie_json_get_str(hobj, "value", kv->value, sizeof(kv->value));
                                pr.extra_header_count++;
                            }
                            free(hobj);
                            hp = hend;
                        }
                    }
                }

                if (pr.name[0]) (void)rosie_model_registry_upsert_provider(reg, &pr);
                free(obj);
                p = end;
            }
        }
    }

    /* 2. Parse models[] */
    const char *mk = rosie_json_find_key_shallow(raw, "models");
    if (mk) {
        const char *p = strchr(mk, '[');
        if (p) {
            p++;
            while (*p) {
                while (*p && *p != '{' && *p != ']') p++;
                if (*p != '{') break;
                const char *end = skip_json_obj(p);
                size_t len = (size_t)(end - p);
                char *obj = (char *)malloc(len + 1u);
                if (!obj) break;
                memcpy(obj, p, len);
                obj[len] = '\0';

                RosieModelSpec m;
                rosie_model_spec_init_defaults(&m);
                char sbuf[32] = "";
                int64_t iv = 0;
                (void)rosie_json_get_str(obj, "id", m.id, sizeof(m.id));
                (void)rosie_json_get_str(obj, "display_name", m.display_name, sizeof(m.display_name));
                (void)rosie_json_get_str(obj, "provider_id", m.provider_id, sizeof(m.provider_id));
                (void)rosie_json_get_str(obj, "model_id", m.model_id, sizeof(m.model_id));
                (void)rosie_json_get_str(obj, "mmproj_path", m.mmproj_path, sizeof(m.mmproj_path));
                (void)rosie_json_get_str(obj, "family", m.family, sizeof(m.family));
                if (rosie_json_get_int(obj, "caps", &iv))               m.caps = (uint32_t)iv;
                if (rosie_json_get_int(obj, "caps_override_mask", &iv)) m.caps_override_mask = (uint32_t)iv;
                if (rosie_json_get_int(obj, "caps_override_vals", &iv)) m.caps_override_vals = (uint32_t)iv;
                if (rosie_json_get_int(obj, "unsupported_params", &iv)) m.unsupported_params = (uint32_t)iv;
                if (rosie_json_get_str(obj, "thinking_mode", sbuf, sizeof(sbuf))) m.thinking_mode = rosie_thinking_mode_parse(sbuf);
                if (rosie_json_get_int(obj, "thinking_budget", &iv))    m.thinking_budget = (int)iv;
                if (rosie_json_get_str(obj, "thinking_wire", sbuf, sizeof(sbuf))) m.thinking_wire = thinking_wire_parse(sbuf);
                (void)rosie_json_get_bool(obj, "thinking_forbids_temp", &m.thinking_forbids_temp);
                (void)json_get_float_locale_safe(obj, "temperature", &m.temperature);
                (void)json_get_float_locale_safe(obj, "top_p", &m.top_p);
                if (rosie_json_get_int(obj, "max_tokens", &iv))         m.max_tokens = (int)iv;
                if (rosie_json_get_int(obj, "context_window", &iv))     m.context_window = (int)iv;
                if (rosie_json_get_int(obj, "seed", &iv))               m.seed = (int)iv;
                (void)json_get_float_locale_safe(obj, "presence_penalty", &m.presence_penalty);
                (void)json_get_float_locale_safe(obj, "frequency_penalty", &m.frequency_penalty);
                if (rosie_json_get_int(obj, "timeout_ms", &iv))         m.timeout_ms = (int)iv;
                if (rosie_json_get_int(obj, "image_max_dim", &iv))      m.image_max_dim = (int)iv;
                if (rosie_json_get_int(obj, "image_jpeg_quality", &iv)) m.image_jpeg_quality = (int)iv;
                if (rosie_json_get_str(obj, "image_detail", sbuf, sizeof(sbuf))) m.image_detail = img_detail_parse(sbuf);
                if (rosie_json_get_str(obj, "coord_space", sbuf, sizeof(sbuf)))  m.coord_space = rosie_coord_space_parse(sbuf);
                if (rosie_json_get_int(obj, "gpu_layers", &iv))         m.gpu_layers = (int)iv;
                (void)rosie_json_get_str(obj, "kv_cache", m.kv_cache, sizeof(m.kv_cache));
                (void)rosie_json_get_bool(obj, "ram_offload", &m.ram_offload);
                if (rosie_json_get_int(obj, "idle_unload_secs", &iv))   m.idle_unload_secs = (int)iv;
                (void)rosie_json_get_str(obj, "extra_params_json", m.extra_params_json, sizeof(m.extra_params_json));
                (void)rosie_json_get_bool(obj, "probed", &m.probed);
                (void)rosie_json_get_bool(obj, "last_probe_ok", &m.last_probe_ok);
                if (rosie_json_get_int(obj, "last_ttft_ms", &iv))       m.last_ttft_ms = (int)iv;
                (void)rosie_json_get_str(obj, "last_probe_note", m.last_probe_note, sizeof(m.last_probe_note));
                (void)rosie_json_get_bool(obj, "builtin", &m.builtin);

                if (m.model_id[0] && m.provider_id[0] && m.id[0]) {
                    /* Preserve exact user-saved fields on disk reload without family-default clobbering */
                    RosieModelSpec *ex = rosie_model_registry_find_model(reg, m.id);
                    if (ex) {
                        *ex = m;
                    } else if (reg->model_count < ROSIE_MAX_MODELS) {
                        reg->models[reg->model_count++] = m;
                    }
                }
                free(obj);
                p = end;
            }
        }
    }

    /* 3. Parse bindings{} */
    const char *bk = rosie_json_find_key_shallow(raw, "bindings");
    if (bk) {
        const char *bstart = strchr(bk, '{');
        if (bstart) {
            const char *bend = skip_json_obj(bstart);
            size_t blen = (size_t)(bend - bstart);
            char *bjson = (char *)malloc(blen + 1u);
            if (bjson) {
                memcpy(bjson, bstart, blen);
                bjson[blen] = '\0';
                for (size_t r = 0u; r < ROSIE_MROLE_COUNT; r++) {
                    const char *rk = rosie_json_find_key_shallow(bjson, rosie_model_role_name((RosieModelRole)r));
                    if (!rk) continue;
                    const char *rstart = strchr(rk, '{');
                    if (!rstart) continue;
                    const char *rend = skip_json_obj(rstart);
                    size_t rlen = (size_t)(rend - rstart);
                    char *robj = (char *)malloc(rlen + 1u);
                    if (!robj) continue;
                    memcpy(robj, rstart, rlen);
                    robj[rlen] = '\0';

                    RosieRoleBinding rb;
                    memset(&rb, 0, sizeof(rb));
                    rb.override_thinking = -1;
                    rb.override_temp     = -1.0f;
                    int64_t iv = 0;
                    (void)rosie_json_get_str(robj, "primary_model_id", rb.primary_model_id, sizeof(rb.primary_model_id));
                    if (rosie_json_get_int(robj, "override_thinking", &iv))   rb.override_thinking = (int)iv;
                    (void)json_get_float_locale_safe(robj, "override_temp", &rb.override_temp);
                    if (rosie_json_get_int(robj, "override_max_tokens", &iv)) rb.override_max_tokens = (int)iv;

                    const char *fk = rosie_json_find_key_shallow(robj, "fallback_ids");
                    if (fk) {
                        const char *fp = strchr(fk, '[');
                        if (fp) {
                            fp++;
                            while (*fp && *fp != ']' && rb.fallback_count < ROSIE_MAX_FALLBACKS) {
                                while (*fp && *fp != '"' && *fp != ']') fp++;
                                if (*fp != '"') break;
                                char fid[64] = "";
                                if (rosie_json_parse_string_buf(fp, fid, sizeof(fid)) && fid[0]) {
                                    rosie_strlcpy(rb.fallback_ids[rb.fallback_count++], fid, 64u);
                                }
                                fp++;
                                while (*fp && *fp != '"') {
                                    if (*fp == '\\' && fp[1]) fp++;
                                    fp++;
                                }
                                if (*fp == '"') fp++;
                            }
                        }
                    }
                    reg->bindings[r] = rb;
                    free(robj);
                }
                free(bjson);
            }
        }
    }

    ensure_builtin_local_provider(reg);
    free(raw);
    free(own);
    return true;
}

bool rosie_model_registry_reload_if_changed(RosieModelRegistry *reg) {
    if (!reg || !reg->file_path[0]) return false;
    int64_t mt = rosie_fs_mtime_us(reg->file_path);
    if (mt <= 0 || mt == reg->last_mtime_us) return false;
    char saved_path[512];
    rosie_strlcpy(saved_path, reg->file_path, sizeof(saved_path));
    return rosie_model_registry_load(reg, saved_path);
}
