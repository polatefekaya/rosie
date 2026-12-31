/* Pure C17 Rosie Wire Protocol v1 (VWP1) binary encoder & decoder. */
#include "rosie_vwp.h"

#include <stdlib.h>
#include <string.h>

/* ---------- Growable byte buffer ---------- */

void vwp_buf_init(VwpBuf *b, size_t initial_cap) {
    if (!b) return;
    b->data = NULL;
    b->len  = 0;
    b->cap  = 0;
    if (initial_cap > 0) {
        b->data = (uint8_t *)malloc(initial_cap);
        if (b->data) b->cap = initial_cap;
    }
}

void vwp_buf_reset(VwpBuf *b) {
    if (b) b->len = 0;
}

void vwp_buf_clear(VwpBuf *b) {
    if (!b) return;
    free(b->data);
    b->data = NULL;
    b->len  = 0;
    b->cap  = 0;
}

static bool buf_reserve(VwpBuf *b, size_t extra) {
    if (!b) return false;
    if (extra > VWP_MAX_FRAME_BYTES || b->len > VWP_MAX_FRAME_BYTES - extra) return false;
    size_t need = b->len + extra;
    if (need <= b->cap) return true;
    size_t next = b->cap ? b->cap * 2 : 128;
    while (next < need) next *= 2;
    if (next > VWP_MAX_FRAME_BYTES) next = need;
    uint8_t *nb = (uint8_t *)realloc(b->data, next);
    if (!nb) return false;
    b->data = nb;
    b->cap  = next;
    return true;
}

static bool put_u8(VwpBuf *b, uint8_t v) {
    if (!buf_reserve(b, 1)) return false;
    b->data[b->len++] = v;
    return true;
}

static bool put_u16(VwpBuf *b, uint16_t v) {
    if (!buf_reserve(b, 2)) return false;
    b->data[b->len++] = (uint8_t)(v & 0xFFu);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xFFu);
    return true;
}

static bool put_u32(VwpBuf *b, uint32_t v) {
    if (!buf_reserve(b, 4)) return false;
    b->data[b->len++] = (uint8_t)(v & 0xFFu);
    b->data[b->len++] = (uint8_t)((v >> 8) & 0xFFu);
    b->data[b->len++] = (uint8_t)((v >> 16) & 0xFFu);
    b->data[b->len++] = (uint8_t)((v >> 24) & 0xFFu);
    return true;
}

static bool put_u64(VwpBuf *b, uint64_t v) {
    if (!buf_reserve(b, 8)) return false;
    for (int i = 0; i < 8; i++) {
        b->data[b->len++] = (uint8_t)((v >> (i * 8)) & 0xFFu);
    }
    return true;
}

static bool put_i64(VwpBuf *b, int64_t sv) {
    return put_u64(b, (uint64_t)sv);
}

static bool put_bytes(VwpBuf *b, const void *src, size_t n) {
    if (n == 0) return true;
    if (!src || !buf_reserve(b, n)) return false;
    memcpy(b->data + b->len, src, n);
    b->len += n;
    return true;
}

static bool put_str_u8(VwpBuf *b, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n > 255u) n = 255u;
    return put_u8(b, (uint8_t)n) && put_bytes(b, s, n);
}

static bool put_str_u16(VwpBuf *b, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n > 65535u) n = 65535u;
    return put_u16(b, (uint16_t)n) && put_bytes(b, s, n);
}

static bool put_str_u32(VwpBuf *b, const char *s) {
    size_t n = s ? strlen(s) : 0;
    if (n > VWP_MAX_FRAME_BYTES) return false;
    return put_u32(b, (uint32_t)n) && put_bytes(b, s, n);
}

static bool put_header(VwpBuf *b, VwpMsgType type, uint16_t flags, uint32_t seq) {
    vwp_buf_reset(b);
    return put_u8(b, VWP_VERSION) &&
           put_u8(b, (uint8_t)type) &&
           put_u16(b, flags) &&
           put_u32(b, seq);
}

/* ---------- Bounds-checked binary reader ---------- */

typedef struct {
    const uint8_t *p;
    size_t         pos;
    size_t         len;
} VwpReader;

static bool get_u8(VwpReader *r, uint8_t *out) {
    if (r->len - r->pos < 1) return false;
    *out = r->p[r->pos++];
    return true;
}

static bool get_u16(VwpReader *r, uint16_t *out) {
    if (r->len - r->pos < 2) return false;
    *out = (uint16_t)r->p[r->pos] | ((uint16_t)r->p[r->pos + 1] << 8);
    r->pos += 2;
    return true;
}

static bool get_u32(VwpReader *r, uint32_t *out) {
    if (r->len - r->pos < 4) return false;
    *out = (uint32_t)r->p[r->pos] |
           ((uint32_t)r->p[r->pos + 1] << 8) |
           ((uint32_t)r->p[r->pos + 2] << 16) |
           ((uint32_t)r->p[r->pos + 3] << 24);
    r->pos += 4;
    return true;
}

static bool get_u64(VwpReader *r, uint64_t *out) {
    if (r->len - r->pos < 8) return false;
    uint64_t v = 0;
    for (int i = 0; i < 8; i++) {
        v |= ((uint64_t)r->p[r->pos + (size_t)i]) << (i * 8);
    }
    r->pos += 8;
    *out = v;
    return true;
}

static bool get_i64(VwpReader *r, int64_t *out) {
    uint64_t v = 0;
    if (!get_u64(r, &v)) return false;
    *out = (int64_t)v;
    return true;
}

static bool get_bytes_fixed(VwpReader *r, uint8_t *dst, size_t n) {
    if (r->len - r->pos < n) return false;
    if (n > 0) memcpy(dst, r->p + r->pos, n);
    r->pos += n;
    return true;
}

static bool get_str_fixed(VwpReader *r, size_t n, char *dst, size_t cap) {
    if (r->len - r->pos < n) return false;
    if (cap > 0) {
        size_t copy = (n < cap - 1) ? n : (cap - 1);
        if (copy > 0) memcpy(dst, r->p + r->pos, copy);
        dst[copy] = '\0';
    }
    r->pos += n;
    return true;
}

static bool get_str_u8_fixed(VwpReader *r, char *dst, size_t cap) {
    uint8_t n = 0;
    return get_u8(r, &n) && get_str_fixed(r, n, dst, cap);
}

static bool get_str_u16_fixed(VwpReader *r, char *dst, size_t cap) {
    uint16_t n = 0;
    return get_u16(r, &n) && get_str_fixed(r, n, dst, cap);
}

static bool get_str_fixed_strict(VwpReader *r, size_t n, char *dst, size_t cap) {
    if (r->len - r->pos < n) return false;
    if (cap == 0u || n >= cap) return false;
    if (n > 0u && memchr(r->p + r->pos, '\0', n) != NULL) return false;
    if (n > 0u) memcpy(dst, r->p + r->pos, n);
    dst[n] = '\0';
    r->pos += n;
    return true;
}

static bool get_str_u8_fixed_strict(VwpReader *r, char *dst, size_t cap) {
    uint8_t n = 0;
    return get_u8(r, &n) && get_str_fixed_strict(r, n, dst, cap);
}

static bool get_str_u16_fixed_strict(VwpReader *r, char *dst, size_t cap) {
    uint16_t n = 0;
    return get_u16(r, &n) && get_str_fixed_strict(r, n, dst, cap);
}

static bool get_str_u16_heap(VwpReader *r, char **out) {
    uint16_t n = 0;
    if (!get_u16(r, &n) || r->len - r->pos < n) return false;
    char *s = (char *)malloc((size_t)n + 1);
    if (!s) return false;
    if (n > 0) memcpy(s, r->p + r->pos, n);
    s[n] = '\0';
    r->pos += n;
    *out = s;
    return true;
}

static bool get_str_u32_heap(VwpReader *r, char **out, bool empty_as_null) {
    uint32_t n = 0;
    if (!get_u32(r, &n) || n > VWP_MAX_FRAME_BYTES || r->len - r->pos < n) return false;
    if (n == 0 && empty_as_null) {
        *out = NULL;
        return true;
    }
    char *s = (char *)malloc((size_t)n + 1);
    if (!s) return false;
    if (n > 0) memcpy(s, r->p + r->pos, n);
    s[n] = '\0';
    r->pos += n;
    *out = s;
    return true;
}

/* ---------- Header & message cleanup ---------- */

bool vwp_decode_header(const uint8_t *frame, size_t len, VwpHeader *hdr_out) {
    if (!frame || !hdr_out || len < VWP_HDR_SIZE) return false;
    VwpReader r = { .p = frame, .pos = 0, .len = len };
    if (!get_u8(&r, &hdr_out->version) ||
        !get_u8(&r, &hdr_out->type) ||
        !get_u16(&r, &hdr_out->flags) ||
        !get_u32(&r, &hdr_out->seq)) {
        return false;
    }
    return hdr_out->version == VWP_VERSION;
}

void vwp_start_clear(VwpStartMsg *m) {
    if (!m) return;
    free(m->edit_selection);
    m->edit_selection = NULL;
}

void vwp_preview_clear(VwpPreviewMsg *m) {
    if (!m) return;
    if (m->words) {
        for (uint16_t i = 0; i < m->word_count; i++) free(m->words[i].text);
        free(m->words);
    }
    m->words           = NULL;
    m->word_count      = 0;
    m->committed_words = 0;
}

void vwp_final_clear(VwpFinalMsg *m) {
    if (!m) return;
    free(m->final_text); m->final_text = NULL;
    free(m->paste_text); m->paste_text = NULL;
}

void vwp_hist_data_clear(VwpHistDataMsg *m) {
    if (!m) return;
    if (m->items) {
        for (uint16_t i = 0; i < m->count; i++) free(m->items[i].text);
        free(m->items);
    }
    m->items = NULL;
    m->count = 0;
}

void vwp_llm_req_clear(VwpLlmReqMsg *m) {
    if (!m) return;
    free(m->sys_prompt);  m->sys_prompt  = NULL;
    free(m->user_prompt); m->user_prompt = NULL;
    free(m->image_bytes); m->image_bytes = NULL;
    m->image_len = 0;
}

void vwp_llm_resp_clear(VwpLlmRespMsg *m) {
    if (!m) return;
    free(m->text); m->text = NULL;
}

void vwp_tts_req_clear(VwpTtsReqMsg *m) {
    if (!m) return;
    free(m->text); m->text = NULL;
}

void vwp_tts_audio_clear(VwpTtsAudioMsg *m) {
    if (!m) return;
    free(m->audio_bytes); m->audio_bytes = NULL;
    m->audio_len = 0;
}

void vwp_agent_cmd_clear(VwpAgentCmdMsg *m) {
    if (!m) return;
    free(m->arg); m->arg = NULL;
}

void vwp_chat_req_clear(VwpChatReqMsg *m) {
    if (!m) return;
    free(m->text); m->text = NULL;
}

void vwp_chat_resp_clear(VwpChatRespMsg *m) {
    if (!m) return;
    free(m->say); m->say = NULL;
}

void vwp_vault_resp_clear(VwpVaultRespMsg *m) {
    if (!m) return;
    free(m->results); m->results = NULL;
}

void vwp_screen_audio_clear(VwpScreenAudioMsg *m) {
    if (!m) return;
    free(m->data);
    memset(m, 0, sizeof(*m));
}

void vwp_clipboard_clear(VwpClipboardMsg *m) {
    if (!m) return;
    free(m->text);
    memset(m, 0, sizeof(*m));
}

/* ---------- Encoders ---------- */

bool vwp_encode_auth(VwpBuf *out, uint32_t seq, const char *token, const char *device_name) {
    return put_header(out, VWP_MSG_AUTH, 0, seq) &&
           put_str_u16(out, token ? token : "") &&
           put_str_u16(out, device_name ? device_name : "");
}

bool vwp_encode_hello(VwpBuf *out, uint32_t seq, const VwpHelloMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_HELLO, 0, seq) &&
           put_u8(out, m->status) &&
           put_u8(out, m->caps) &&
           put_u8(out, m->cleanup_mode) &&
           put_u8(out, m->ext_caps) &&
           put_str_u16(out, m->model) &&
           put_str_u8(out, m->primary_lang) &&
           put_str_u8(out, m->secondary_lang) &&
           put_str_u8(out, m->active_lang);
}

bool vwp_encode_start(VwpBuf *out, uint32_t seq, uint16_t flags, const VwpStartMsg *m) {
    if (!m) return false;
    bool ok = put_header(out, VWP_MSG_START, flags, seq) &&
              put_u8(out, m->codec) &&
              put_u8(out, m->cleanup_mode) &&
              put_u8(out, m->preview_enabled) &&
              put_u8(out, m->commands_enabled) &&
              put_u16(out, m->sample_rate ? m->sample_rate : 16000u) &&
              put_str_u8(out, m->lang) &&
              put_str_u8(out, m->app_profile) &&
              put_str_u32(out, m->edit_selection ? m->edit_selection : "");
    if (ok && m->cursor_context[0]) {
        ok = put_str_u16(out, m->cursor_context);
    }
    return ok;
}

bool vwp_encode_audio(VwpBuf *out, uint32_t seq, const uint8_t *payload, size_t payload_len) {
    return put_header(out, VWP_MSG_AUDIO, 0, seq) &&
           put_bytes(out, payload, payload_len);
}

bool vwp_encode_simple(VwpBuf *out, VwpMsgType type, uint16_t flags, uint32_t seq) {
    return put_header(out, type, flags, seq);
}

bool vwp_encode_preview(VwpBuf *out, uint32_t seq, uint16_t committed_words,
                        const VwpPreviewWord *words, uint16_t word_count) {
    if (!put_header(out, VWP_MSG_PREVIEW, 0, seq) ||
        !put_u16(out, committed_words) ||
        !put_u16(out, word_count)) {
        return false;
    }
    for (uint16_t i = 0; i < word_count; i++) {
        if (!put_u8(out, words[i].loudness) ||
            !put_str_u16(out, words[i].text ? words[i].text : "")) {
            return false;
        }
    }
    return true;
}

bool vwp_encode_stage(VwpBuf *out, uint32_t seq, VwpStageId stage, uint8_t level_u8, const char *detail) {
    return put_header(out, VWP_MSG_STAGE, 0, seq) &&
           put_u8(out, (uint8_t)stage) &&
           put_u8(out, level_u8) &&
           put_str_u16(out, detail ? detail : "");
}

bool vwp_encode_delta(VwpBuf *out, uint32_t seq, const char *text, size_t text_len) {
    return put_header(out, VWP_MSG_DELTA, 0, seq) &&
           put_bytes(out, text, text_len);
}

bool vwp_encode_final(VwpBuf *out, uint32_t seq, const VwpFinalMsg *m) {
    if (!m) return false;
    uint16_t flags = (uint16_t)((m->auto_submit ? VWP_FLAG_SUBMIT : 0u) |
                                (m->desktop_delivered ? VWP_FLAG_DESKTOP_MIC : 0u));
    return put_header(out, VWP_MSG_FINAL, flags, seq) &&
           put_u8(out, m->action) &&
           put_str_u8(out, m->history_tag) &&
           put_str_u8(out, m->next_lang) &&
           put_str_u32(out, m->final_text ? m->final_text : "") &&
           put_str_u32(out, m->paste_text ? m->paste_text : "");
}

bool vwp_encode_lang(VwpBuf *out, uint32_t seq, VwpLangOp op, const char *lang) {
    return put_header(out, VWP_MSG_LANG, 0, seq) &&
           put_u8(out, (uint8_t)op) &&
           put_str_u8(out, lang ? lang : "");
}

bool vwp_encode_hist_req(VwpBuf *out, uint32_t seq, int64_t since_ts, uint16_t limit) {
    return put_header(out, VWP_MSG_HIST_REQ, 0, seq) &&
           put_i64(out, since_ts) &&
           put_u16(out, limit);
}

bool vwp_encode_hist_data(VwpBuf *out, uint32_t seq, const VwpHistItem *items, uint16_t count) {
    if (!put_header(out, VWP_MSG_HIST_DATA, 0, seq) || !put_u16(out, count)) return false;
    for (uint16_t i = 0; i < count; i++) {
        if (!put_i64(out, items[i].ts) ||
            !put_str_u8(out, items[i].profile) ||
            !put_str_u32(out, items[i].text ? items[i].text : "")) {
            return false;
        }
    }
    return true;
}

bool vwp_encode_ping(VwpBuf *out, uint32_t seq, int64_t client_us) {
    return put_header(out, VWP_MSG_PING, 0, seq) && put_i64(out, client_us);
}

bool vwp_encode_pong(VwpBuf *out, uint32_t seq, int64_t client_us, int64_t server_wall_ms) {
    return put_header(out, VWP_MSG_PONG, 0, seq) &&
           put_i64(out, client_us) &&
           put_i64(out, server_wall_ms);
}

bool vwp_encode_error(VwpBuf *out, uint32_t seq, uint16_t code, const char *msg) {
    return put_header(out, VWP_MSG_ERROR, 0, seq) &&
           put_u16(out, code) &&
           put_str_u16(out, msg ? msg : "");
}

bool vwp_encode_llm_req(VwpBuf *out, uint32_t seq, const VwpLlmReqMsg *m) {
    if (!m) return false;
    uint32_t ilen = (m->image_bytes && m->image_len > 0u) ? m->image_len : 0u;
    return put_header(out, VWP_MSG_LLM_REQ, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u16(out, m->max_tokens) &&
           put_str_u32(out, m->sys_prompt ? m->sys_prompt : "") &&
           put_str_u32(out, m->user_prompt ? m->user_prompt : "") &&
           put_u32(out, ilen) &&
           (ilen == 0u || put_bytes(out, m->image_bytes, ilen));
}

bool vwp_encode_llm_resp(VwpBuf *out, uint32_t seq, uint32_t req_id, bool ok, const char *text) {
    return put_header(out, VWP_MSG_LLM_RESP, 0, seq) &&
           put_u32(out, req_id) &&
           put_u8(out, ok ? 1u : 0u) &&
           put_str_u32(out, text ? text : "");
}

bool vwp_encode_tts_req(VwpBuf *out, uint32_t seq, const VwpTtsReqMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_TTS_REQ, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u16(out, m->speed_x100 ? m->speed_x100 : 100u) &&
           put_str_u8(out, m->lang) &&
           put_str_u8(out, m->voice) &&
           put_str_u32(out, m->text ? m->text : "");
}

bool vwp_encode_tts_audio(VwpBuf *out, uint32_t seq, const VwpTtsAudioMsg *m) {
    if (!m) return false;
    uint32_t alen = (m->audio_bytes && m->audio_len > 0u) ? m->audio_len : 0u;
    return put_header(out, VWP_MSG_TTS_AUDIO, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u8(out, m->ok ? 1u : 0u) &&
           put_u8(out, m->codec ? m->codec : (uint8_t)VWP_CODEC_PCM16) &&
           put_u32(out, m->sample_rate) &&
           put_u32(out, alen) &&
           (alen == 0u || put_bytes(out, m->audio_bytes, alen));
}

bool vwp_encode_agent_cmd(VwpBuf *out, uint32_t seq, uint32_t req_id, const char *cmd, const char *arg) {
    return put_header(out, VWP_MSG_AGENT_CMD, 0, seq) &&
           put_u32(out, req_id) &&
           put_str_u8(out, cmd ? cmd : "") &&
           put_str_u32(out, arg ? arg : "");
}

bool vwp_encode_agent_snap(VwpBuf *out, uint32_t seq, const VwpAgentSnapMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_AGENT_SNAP, 0, seq) &&
           put_u8(out, m->state) &&
           put_u8(out, m->phase) &&
           put_u16(out, m->step) &&
           put_u16(out, m->max_steps) &&
           put_str_u8(out, m->channel) &&
           put_str_u16(out, m->status_line) &&
           put_str_u16(out, m->prompt_text) &&
           put_str_u16(out, m->last_notice);
}

bool vwp_encode_chat_req(VwpBuf *out, uint32_t seq, const VwpChatReqMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_CHAT_REQ, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u8(out, m->op) &&
           put_str_u8(out, m->lang) &&
           put_str_u32(out, m->text ? m->text : "");
}

bool vwp_encode_chat_resp(VwpBuf *out, uint32_t seq, const VwpChatRespMsg *m) {
    if (!m) return false;
    uint8_t flags = (uint8_t)((m->end_chat ? VWP_CHAT_RESP_END_CHAT : 0u) |
                              (m->look_cursor ? VWP_CHAT_RESP_LOOK_CURSOR : 0u));
    return put_header(out, VWP_MSG_CHAT_RESP, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u8(out, m->ok ? 1u : 0u) &&
           put_u8(out, flags) &&
           put_str_u32(out, m->say ? m->say : "") &&
           put_str_u16(out, m->task) &&
           put_str_u16(out, m->steer);
}

bool vwp_encode_chat_snap(VwpBuf *out, uint32_t seq, const VwpChatSnapMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_CHAT_SNAP, 0, seq) &&
           put_u8(out, m->active ? 1u : 0u) &&
           put_u8(out, m->phase) &&
           put_u8(out, m->task_running ? 1u : 0u) &&
           put_u32(out, m->seq) &&
           put_u16(out, m->turn_count) &&
           put_str_u16(out, m->last_user) &&
           put_str_u16(out, m->last_rosie) &&
           put_str_u16(out, m->active_task);
}

/* ---------- Milestone 66 (VWP1.2): PQ-E2EE & Satellite/Mobile encoders ---------- */

bool vwp_encode_pq_init(VwpBuf *out, uint32_t seq, const VwpPqInitMsg *m) {
    if (!m) return false;
    uint16_t expected_len = 0;
    if (m->kind == (uint8_t)VWP_PQ_INIT_SERVER) {
        expected_len = (uint16_t)VWP_PQ_PK_BYTES;
    } else if (m->kind == (uint8_t)VWP_PQ_INIT_CLIENT) {
        expected_len = (uint16_t)VWP_PQ_CT_BYTES;
    } else {
        return false;
    }
    if (m->data_len != expected_len) return false;
    return put_header(out, VWP_MSG_PQ_INIT, 0, seq) &&
           put_u8(out, m->kind) &&
           put_u8(out, 0u) &&
           put_u16(out, expected_len) &&
           put_bytes(out, m->nonce, VWP_PQ_NONCE_BYTES) &&
           put_bytes(out, m->data, expected_len);
}

bool vwp_encode_pq_init_server(VwpBuf *out, uint32_t seq,
                               const uint8_t pk[VWP_PQ_PK_BYTES],
                               const uint8_t server_nonce[VWP_PQ_NONCE_BYTES]) {
    if (!pk || !server_nonce) return false;
    return put_header(out, VWP_MSG_PQ_INIT, 0, seq) &&
           put_u8(out, (uint8_t)VWP_PQ_INIT_SERVER) &&
           put_u8(out, 0u) &&
           put_u16(out, (uint16_t)VWP_PQ_PK_BYTES) &&
           put_bytes(out, server_nonce, VWP_PQ_NONCE_BYTES) &&
           put_bytes(out, pk, VWP_PQ_PK_BYTES);
}

bool vwp_encode_pq_init_client(VwpBuf *out, uint32_t seq,
                               const uint8_t ct[VWP_PQ_CT_BYTES],
                               const uint8_t client_nonce[VWP_PQ_NONCE_BYTES]) {
    if (!ct || !client_nonce) return false;
    return put_header(out, VWP_MSG_PQ_INIT, 0, seq) &&
           put_u8(out, (uint8_t)VWP_PQ_INIT_CLIENT) &&
           put_u8(out, 0u) &&
           put_u16(out, (uint16_t)VWP_PQ_CT_BYTES) &&
           put_bytes(out, client_nonce, VWP_PQ_NONCE_BYTES) &&
           put_bytes(out, ct, VWP_PQ_CT_BYTES);
}

bool vwp_encode_pq_enc(VwpBuf *out, uint32_t seq, uint64_t counter,
                       const uint8_t *ciphertext, size_t ciphertext_len,
                       const uint8_t tag[VWP_PQ_TAG_BYTES]) {
    if (!tag || (ciphertext_len > 0u && !ciphertext)) return false;
    return put_header(out, VWP_MSG_PQ_ENC, 0, seq) &&
           put_u64(out, counter) &&
           put_bytes(out, ciphertext, ciphertext_len) &&
           put_bytes(out, tag, VWP_PQ_TAG_BYTES);
}

bool vwp_encode_sat_hello(VwpBuf *out, uint32_t seq, const VwpSatHelloMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_SAT_HELLO, 0, seq) &&
           put_str_u8(out, m->room) &&
           put_str_u8(out, m->hw_class) &&
           put_u32(out, m->sat_caps) &&
           put_u16(out, m->display_w) &&
           put_u16(out, m->display_h);
}

bool vwp_encode_speaker_ctx(VwpBuf *out, uint32_t seq, const VwpSpeakerCtxMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_SPEAKER_CTX, 0, seq) &&
           put_str_u8(out, m->speaker_name) &&
           put_u8(out, m->role) &&
           put_u8(out, m->halo) &&
           put_u8(out, m->is_co_speaker ? 1u : 0u) &&
           put_str_u8(out, m->lang);
}

bool vwp_encode_orb_state(VwpBuf *out, uint32_t seq, const VwpOrbStateMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_ORB_STATE, 0, seq) &&
           put_u8(out, m->phase) &&
           put_u8(out, m->halo) &&
           put_u8(out, m->rms_lo_u8) &&
           put_u8(out, m->rms_hi_u8) &&
           put_str_u8(out, m->caption);
}

bool vwp_encode_approval_req(VwpBuf *out, uint32_t seq, const VwpApprovalReqMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_APPROVAL_REQ, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_str_u8(out, m->action) &&
           put_str_u16(out, m->target) &&
           put_str_u16(out, m->detail) &&
           put_str_u8(out, m->tier2_code);
}

bool vwp_encode_approval_resp(VwpBuf *out, uint32_t seq, const VwpApprovalRespMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_APPROVAL_RESP, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u8(out, m->approved ? 1u : 0u) &&
           put_str_u8(out, m->code);
}

bool vwp_encode_vault_query(VwpBuf *out, uint32_t seq, const VwpVaultQueryMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_VAULT_QUERY, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_str_u16(out, m->query);
}

bool vwp_encode_vault_resp(VwpBuf *out, uint32_t seq, const VwpVaultRespMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_VAULT_RESP, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u8(out, m->ok ? 1u : 0u) &&
           put_str_u32(out, m->results ? m->results : "");
}

void vwp_vault_blob_req_clear(VwpVaultBlobReqMsg *m) {
    if (!m) return;
    free(m->data);
    m->data = NULL;
    m->data_len = 0u;
}

void vwp_vault_blob_resp_clear(VwpVaultBlobRespMsg *m) {
    if (!m) return;
    free(m->data);
    m->data = NULL;
    m->data_len = 0u;
}

bool vwp_encode_vault_blob_req(VwpBuf *out, uint32_t seq, const VwpVaultBlobReqMsg *m) {
    if (!m) return false;
    if (m->data_len > 0u && !m->data) return false;
    if (m->data_len > VWP_MAX_FRAME_BYTES - 2048u) return false;
    return put_header(out, VWP_MSG_VAULT_BLOB_REQ, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u8(out, m->op) &&
           put_u64(out, m->offset) &&
           put_u64(out, m->total_size) &&
           put_str_u16(out, m->meta_json) &&
           put_u32(out, m->data_len) &&
           (m->data_len == 0u || put_bytes(out, m->data, m->data_len));
}

bool vwp_encode_vault_blob_resp(VwpBuf *out, uint32_t seq, const VwpVaultBlobRespMsg *m) {
    if (!m) return false;
    if (m->data_len > 0u && !m->data) return false;
    if (m->data_len > VWP_MAX_FRAME_BYTES - 2048u) return false;
    return put_header(out, VWP_MSG_VAULT_BLOB_RESP, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u8(out, m->op) &&
           put_u8(out, m->ok ? 1u : 0u) &&
           put_u64(out, m->offset) &&
           put_u64(out, m->total_size) &&
           put_str_u16(out, m->meta_json) &&
           put_u32(out, m->data_len) &&
           (m->data_len == 0u || put_bytes(out, m->data, m->data_len));
}

void vwp_screen_frame_clear(VwpScreenFrameMsg *m) {
    if (!m) return;
    free(m->data);
    m->data     = NULL;
    m->data_len = 0u;
}

bool vwp_encode_screen_ctrl(VwpBuf *out, uint32_t seq, const VwpScreenCtrlMsg *m) {
    if (!m) return false;
    bool ok = put_header(out, VWP_MSG_SCREEN_CTRL, 0, seq) &&
              put_u8(out, m->op) &&
              put_u8(out, m->target_fps) &&
              put_u8(out, m->quality) &&
              put_u8(out, m->flags) &&
              put_u16(out, m->max_dim) &&
              put_u64(out, m->win_id);
    if (ok && (m->min_bitrate_kbps > 0u || m->max_bitrate_kbps > 0u ||
               m->client_w > 0u || m->client_h > 0u ||
               m->net_profile > 0u || m->display_mode > 0u)) {
        ok = put_u32(out, m->min_bitrate_kbps) && put_u32(out, m->max_bitrate_kbps);
        if (ok && (m->client_w > 0u || m->client_h > 0u ||
                   m->net_profile > 0u || m->display_mode > 0u)) {
            ok = put_u16(out, m->client_w) && put_u16(out, m->client_h);
            if (ok && (m->net_profile > 0u || m->display_mode > 0u)) {
                ok = put_u8(out, m->net_profile) && put_u8(out, m->display_mode);
            }
        }
    }
    return ok;
}

bool vwp_encode_screen_frame(VwpBuf *out, uint32_t seq, const VwpScreenFrameMsg *m) {
    if (!m) return false;
    if (m->data_len > 0u && !m->data) return false;
    if (m->data_len > VWP_MAX_FRAME_BYTES - 128u) return false;
    return put_header(out, VWP_MSG_SCREEN_FRAME, 0, seq) &&
           put_u32(out, m->frame_seq) &&
           put_u8(out, m->flags) &&
           put_u8(out, m->codec) &&
           put_u16(out, m->src_w) &&
           put_u16(out, m->src_h) &&
           put_u16(out, m->stream_w) &&
           put_u16(out, m->stream_h) &&
           put_u16(out, m->rect_x) &&
           put_u16(out, m->rect_y) &&
           put_u16(out, m->rect_w) &&
           put_u16(out, m->rect_h) &&
           put_u16(out, m->cursor_x) &&
           put_u16(out, m->cursor_y) &&
           put_u64(out, m->capture_ts_us) &&
           put_u32(out, m->encode_us) &&
           put_u32(out, m->data_len) &&
           (m->data_len == 0u || put_bytes(out, m->data, m->data_len));
}

bool vwp_encode_screen_ack(VwpBuf *out, uint32_t seq, const VwpScreenAckMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_SCREEN_ACK, 0, seq) &&
           put_u32(out, m->acked_seq) &&
           put_u32(out, m->decode_us) &&
           put_u8(out, m->suggested_fps) &&
           put_u8(out, m->flags);
}

bool vwp_encode_remote_input(VwpBuf *out, uint32_t seq, const VwpRemoteInputMsg *m) {
    if (!m) return false;
    return put_header(out, VWP_MSG_REMOTE_INPUT, 0, seq) &&
           put_u32(out, m->req_id) &&
           put_u8(out, m->kind) &&
           put_u8(out, m->button) &&
           put_u16(out, m->x_norm) &&
           put_u16(out, m->y_norm) &&
           put_u16(out, m->x2_norm) &&
           put_u16(out, m->y2_norm) &&
           put_u16(out, (uint16_t)m->dx) &&
           put_u16(out, (uint16_t)m->dy) &&
           put_u64(out, m->win_id) &&
           put_str_u16(out, m->text);
}

bool vwp_encode_screen_windows(VwpBuf *out, uint32_t seq, const VwpScreenWindowsMsg *m) {
    if (!m) return false;
    uint16_t cnt = m->count > VWP_SCREEN_MAX_WINDOWS ? (uint16_t)VWP_SCREEN_MAX_WINDOWS : m->count;
    if (!put_header(out, VWP_MSG_SCREEN_WINDOWS, 0, seq) || !put_u16(out, cnt)) return false;
    for (uint16_t i = 0u; i < cnt; i++) {
        const VwpScreenWindowItem *it = &m->items[i];
        if (!put_u64(out, it->win_id) ||
            !put_u8(out, it->focused ? 1u : 0u) ||
            !put_u16(out, (uint16_t)it->x) ||
            !put_u16(out, (uint16_t)it->y) ||
            !put_u16(out, it->w) ||
            !put_u16(out, it->h) ||
            !put_str_u8(out, it->app_id) ||
            !put_str_u8(out, it->title)) {
            return false;
        }
    }
    return true;
}

bool vwp_encode_media_setup(VwpBuf *out, uint32_t seq, const VwpMediaSetupMsg *m) {
    if (!m) return false;
    bool ok = put_header(out, VWP_MSG_MEDIA_SETUP, 0, seq) &&
              put_u8(out, m->codec_mask) &&
              put_u8(out, m->codec_pref) &&
              put_u8(out, m->flags) &&
              put_u8(out, m->audio_codec) &&
              put_u16(out, m->udp_port) &&
              put_u32(out, m->udp_session_id) &&
              put_bytes(out, m->udp_key, 32u);
    if (ok && (m->lan_ip[0] != '\0' || m->usb_ip[0] != '\0')) {
        ok = put_str_u8(out, m->lan_ip);
        if (ok && m->usb_ip[0] != '\0') {
            ok = put_str_u8(out, m->usb_ip);
        }
    }
    return ok;
}

bool vwp_encode_screen_audio(VwpBuf *out, uint32_t seq, const VwpScreenAudioMsg *m) {
    if (!m) return false;
    if (m->data_len > 0u && !m->data) return false;
    if (m->data_len > 65536u) return false;
    return put_header(out, VWP_MSG_SCREEN_AUDIO, 0, seq) &&
           put_u32(out, m->audio_seq) &&
           put_u16(out, m->sample_rate) &&
           put_u8(out, m->channels) &&
           put_u8(out, m->codec) &&
           put_u32(out, m->data_len) &&
           (m->data_len == 0u || put_bytes(out, m->data, m->data_len));
}

bool vwp_encode_clipboard(VwpBuf *out, uint32_t seq, const VwpClipboardMsg *m) {
    if (!m) return false;
    if (m->text_len > 0u && !m->text) return false;
    if (m->text_len > 65536u) return false;
    return put_header(out, VWP_MSG_CLIPBOARD, 0, seq) &&
           put_u8(out, m->op) &&
           put_u32(out, m->text_len) &&
           (m->text_len == 0u || put_bytes(out, (const uint8_t *)m->text, m->text_len));
}

/* ---------- Decoders ---------- */

bool vwp_decode_auth(const uint8_t *payload, size_t len, VwpAuthMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_str_u16_fixed_strict(&r, out->token, sizeof(out->token)) &&
           get_str_u16_fixed(&r, out->device_name, sizeof(out->device_name));
}

bool vwp_decode_hello(const uint8_t *payload, size_t len, VwpHelloMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u8(&r, &out->status) &&
           get_u8(&r, &out->caps) &&
           get_u8(&r, &out->cleanup_mode) &&
           get_u8(&r, &out->ext_caps) &&
           get_str_u16_fixed(&r, out->model, sizeof(out->model)) &&
           get_str_u8_fixed(&r, out->primary_lang, sizeof(out->primary_lang)) &&
           get_str_u8_fixed(&r, out->secondary_lang, sizeof(out->secondary_lang)) &&
           get_str_u8_fixed(&r, out->active_lang, sizeof(out->active_lang));
}

bool vwp_decode_start(const uint8_t *payload, size_t len, VwpStartMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u8(&r, &out->codec) ||
        !get_u8(&r, &out->cleanup_mode) ||
        !get_u8(&r, &out->preview_enabled) ||
        !get_u8(&r, &out->commands_enabled) ||
        !get_u16(&r, &out->sample_rate) ||
        !get_str_u8_fixed(&r, out->lang, sizeof(out->lang)) ||
        !get_str_u8_fixed(&r, out->app_profile, sizeof(out->app_profile)) ||
        !get_str_u32_heap(&r, &out->edit_selection, true)) {
        vwp_start_clear(out);
        return false;
    }
    if (r.pos < r.len) {
        if (!get_str_u16_fixed(&r, out->cursor_context, sizeof(out->cursor_context))) {
            out->cursor_context[0] = '\0';
        }
    }
    return true;
}

bool vwp_decode_preview(const uint8_t *payload, size_t len, VwpPreviewMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint16_t committed = 0, count = 0;
    if (!get_u16(&r, &committed) || !get_u16(&r, &count)) return false;
    if (count > 2048u) return false;
    out->committed_words = committed;
    if (count == 0) return true;
    out->words = (VwpPreviewWord *)calloc(count, sizeof(VwpPreviewWord));
    if (!out->words) return false;
    out->word_count = count;
    for (uint16_t i = 0; i < count; i++) {
        if (!get_u8(&r, &out->words[i].loudness) || !get_str_u16_heap(&r, &out->words[i].text)) {
            vwp_preview_clear(out);
            return false;
        }
    }
    return true;
}

bool vwp_decode_stage(const uint8_t *payload, size_t len, VwpStageMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u8(&r, &out->stage) &&
           get_u8(&r, &out->level_u8) &&
           get_str_u16_fixed(&r, out->detail, sizeof(out->detail));
}

bool vwp_decode_final(uint16_t flags, const uint8_t *payload, size_t len, VwpFinalMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    out->auto_submit       = (flags & VWP_FLAG_SUBMIT) != 0;
    out->desktop_delivered = (flags & VWP_FLAG_DESKTOP_MIC) != 0;
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u8(&r, &out->action) ||
        !get_str_u8_fixed(&r, out->history_tag, sizeof(out->history_tag)) ||
        !get_str_u8_fixed(&r, out->next_lang, sizeof(out->next_lang)) ||
        !get_str_u32_heap(&r, &out->final_text, true) ||
        !get_str_u32_heap(&r, &out->paste_text, true)) {
        vwp_final_clear(out);
        return false;
    }
    return true;
}

bool vwp_decode_lang(const uint8_t *payload, size_t len, VwpLangMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u8(&r, &out->op) && get_str_u8_fixed(&r, out->lang, sizeof(out->lang));
}

bool vwp_decode_hist_req(const uint8_t *payload, size_t len, VwpHistReqMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_i64(&r, &out->since_ts) && get_u16(&r, &out->limit);
}

bool vwp_decode_hist_data(const uint8_t *payload, size_t len, VwpHistDataMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint16_t count = 0;
    if (!get_u16(&r, &count) || count > 1000u) return false;
    if (count == 0) return true;
    out->items = (VwpHistItem *)calloc(count, sizeof(VwpHistItem));
    if (!out->items) return false;
    out->count = count;
    for (uint16_t i = 0; i < count; i++) {
        if (!get_i64(&r, &out->items[i].ts) ||
            !get_str_u8_fixed(&r, out->items[i].profile, sizeof(out->items[i].profile)) ||
            !get_str_u32_heap(&r, &out->items[i].text, false)) {
            vwp_hist_data_clear(out);
            return false;
        }
    }
    return true;
}

bool vwp_decode_ping(const uint8_t *payload, size_t len, int64_t *client_us_out) {
    if (!client_us_out || !payload) return false;
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_i64(&r, client_us_out);
}

bool vwp_decode_pong(const uint8_t *payload, size_t len, VwpPingPongMsg *out) {
    if (!out || !payload) return false;
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_i64(&r, &out->client_us) && get_i64(&r, &out->server_wall_ms);
}

bool vwp_decode_error(const uint8_t *payload, size_t len, VwpErrorMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u16(&r, &out->code) && get_str_u16_fixed(&r, out->message, sizeof(out->message));
}

static bool get_bytes_u32_heap(VwpReader *r, uint8_t **out_buf, uint32_t *out_len) {
    uint32_t n = 0;
    if (!get_u32(r, &n) || n > VWP_MAX_FRAME_BYTES || r->len - r->pos < n) return false;
    *out_len = n;
    if (n == 0u) {
        *out_buf = NULL;
        return true;
    }
    uint8_t *b = (uint8_t *)malloc(n);
    if (!b) return false;
    memcpy(b, r->p + r->pos, n);
    r->pos += n;
    *out_buf = b;
    return true;
}

bool vwp_decode_llm_req(const uint8_t *payload, size_t len, VwpLlmReqMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u32(&r, &out->req_id) ||
        !get_u16(&r, &out->max_tokens) ||
        !get_str_u32_heap(&r, &out->sys_prompt, false) ||
        !get_str_u32_heap(&r, &out->user_prompt, false) ||
        !get_bytes_u32_heap(&r, &out->image_bytes, &out->image_len)) {
        vwp_llm_req_clear(out);
        return false;
    }
    return true;
}

bool vwp_decode_llm_resp(const uint8_t *payload, size_t len, VwpLlmRespMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t ok_u8 = 0;
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &ok_u8) ||
        !get_str_u32_heap(&r, &out->text, false)) {
        vwp_llm_resp_clear(out);
        return false;
    }
    out->ok = (ok_u8 != 0u);
    return true;
}

bool vwp_decode_tts_req(const uint8_t *payload, size_t len, VwpTtsReqMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u32(&r, &out->req_id) ||
        !get_u16(&r, &out->speed_x100) ||
        !get_str_u8_fixed(&r, out->lang, sizeof(out->lang)) ||
        !get_str_u8_fixed(&r, out->voice, sizeof(out->voice)) ||
        !get_str_u32_heap(&r, &out->text, false)) {
        vwp_tts_req_clear(out);
        return false;
    }
    return true;
}

bool vwp_decode_tts_audio(const uint8_t *payload, size_t len, VwpTtsAudioMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t ok_u8 = 0;
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &ok_u8) ||
        !get_u8(&r, &out->codec) ||
        !get_u32(&r, &out->sample_rate) ||
        !get_bytes_u32_heap(&r, &out->audio_bytes, &out->audio_len)) {
        vwp_tts_audio_clear(out);
        return false;
    }
    out->ok = (ok_u8 != 0u);
    return true;
}

bool vwp_decode_agent_cmd(const uint8_t *payload, size_t len, VwpAgentCmdMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u32(&r, &out->req_id) ||
        !get_str_u8_fixed(&r, out->cmd, sizeof(out->cmd)) ||
        !get_str_u32_heap(&r, &out->arg, false)) {
        vwp_agent_cmd_clear(out);
        return false;
    }
    return true;
}

bool vwp_decode_agent_snap(const uint8_t *payload, size_t len, VwpAgentSnapMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u8(&r, &out->state) &&
           get_u8(&r, &out->phase) &&
           get_u16(&r, &out->step) &&
           get_u16(&r, &out->max_steps) &&
           get_str_u8_fixed(&r, out->channel, sizeof(out->channel)) &&
           get_str_u16_fixed(&r, out->status_line, sizeof(out->status_line)) &&
           get_str_u16_fixed(&r, out->prompt_text, sizeof(out->prompt_text)) &&
           get_str_u16_fixed(&r, out->last_notice, sizeof(out->last_notice));
}

bool vwp_decode_chat_req(const uint8_t *payload, size_t len, VwpChatReqMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &out->op) ||
        !get_str_u8_fixed(&r, out->lang, sizeof(out->lang)) ||
        !get_str_u32_heap(&r, &out->text, false)) {
        vwp_chat_req_clear(out);
        return false;
    }
    return true;
}

bool vwp_decode_chat_resp(const uint8_t *payload, size_t len, VwpChatRespMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t ok_u8 = 0, flags = 0;
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &ok_u8) ||
        !get_u8(&r, &flags) ||
        !get_str_u32_heap(&r, &out->say, false) ||
        !get_str_u16_fixed(&r, out->task, sizeof(out->task)) ||
        !get_str_u16_fixed(&r, out->steer, sizeof(out->steer))) {
        vwp_chat_resp_clear(out);
        return false;
    }
    out->ok          = (ok_u8 != 0u);
    out->end_chat    = (flags & VWP_CHAT_RESP_END_CHAT) != 0u;
    out->look_cursor = (flags & VWP_CHAT_RESP_LOOK_CURSOR) != 0u;
    return true;
}

bool vwp_decode_chat_snap(const uint8_t *payload, size_t len, VwpChatSnapMsg *out) {
    if (!out || (!payload && len > 0)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t act_u8 = 0, task_u8 = 0;
    if (!get_u8(&r, &act_u8) ||
        !get_u8(&r, &out->phase) ||
        !get_u8(&r, &task_u8) ||
        !get_u32(&r, &out->seq) ||
        !get_u16(&r, &out->turn_count) ||
        !get_str_u16_fixed(&r, out->last_user, sizeof(out->last_user)) ||
        !get_str_u16_fixed(&r, out->last_rosie, sizeof(out->last_rosie)) ||
        !get_str_u16_fixed(&r, out->active_task, sizeof(out->active_task))) {
        return false;
    }
    out->active       = (act_u8 != 0u);
    out->task_running = (task_u8 != 0u);
    return true;
}

/* ---------- Milestone 66 (VWP1.2): PQ-E2EE & Satellite/Mobile decoders ---------- */

bool vwp_decode_pq_init(const uint8_t *payload, size_t len, VwpPqInitMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t reserved = 0;
    uint16_t dlen = 0;
    if (!get_u8(&r, &out->kind) ||
        !get_u8(&r, &reserved) ||
        !get_u16(&r, &dlen)) {
        return false;
    }
    uint16_t expected_len = 0;
    if (out->kind == (uint8_t)VWP_PQ_INIT_SERVER) {
        expected_len = (uint16_t)VWP_PQ_PK_BYTES;
    } else if (out->kind == (uint8_t)VWP_PQ_INIT_CLIENT) {
        expected_len = (uint16_t)VWP_PQ_CT_BYTES;
    } else {
        return false;
    }
    if (dlen != expected_len) return false;
    if (!get_bytes_fixed(&r, out->nonce, VWP_PQ_NONCE_BYTES) ||
        !get_bytes_fixed(&r, out->data, expected_len) ||
        r.pos != r.len) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    out->data_len = expected_len;
    return true;
}

bool vwp_decode_pq_enc(const uint8_t *payload, size_t len, VwpPqEncMsg *out) {
    if (!out || !payload || len < 8u + VWP_PQ_TAG_BYTES) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u64(&r, &out->counter)) return false;
    size_t ct_len = (len - 8u) - VWP_PQ_TAG_BYTES;
    out->ciphertext     = (ct_len > 0u) ? (payload + r.pos) : NULL;
    out->ciphertext_len = ct_len;
    r.pos += ct_len;
    return get_bytes_fixed(&r, out->tag, VWP_PQ_TAG_BYTES);
}

bool vwp_decode_sat_hello(const uint8_t *payload, size_t len, VwpSatHelloMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_str_u8_fixed(&r, out->room, sizeof(out->room)) &&
           get_str_u8_fixed(&r, out->hw_class, sizeof(out->hw_class)) &&
           get_u32(&r, &out->sat_caps) &&
           get_u16(&r, &out->display_w) &&
           get_u16(&r, &out->display_h);
}

bool vwp_decode_speaker_ctx(const uint8_t *payload, size_t len, VwpSpeakerCtxMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t co_u8 = 0;
    if (!get_str_u8_fixed(&r, out->speaker_name, sizeof(out->speaker_name)) ||
        !get_u8(&r, &out->role) ||
        !get_u8(&r, &out->halo) ||
        !get_u8(&r, &co_u8) ||
        !get_str_u8_fixed(&r, out->lang, sizeof(out->lang))) {
        return false;
    }
    out->is_co_speaker = (co_u8 != 0u);
    return true;
}

bool vwp_decode_orb_state(const uint8_t *payload, size_t len, VwpOrbStateMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u8(&r, &out->phase) &&
           get_u8(&r, &out->halo) &&
           get_u8(&r, &out->rms_lo_u8) &&
           get_u8(&r, &out->rms_hi_u8) &&
           get_str_u8_fixed(&r, out->caption, sizeof(out->caption));
}

bool vwp_decode_approval_req(const uint8_t *payload, size_t len, VwpApprovalReqMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u32(&r, &out->req_id) &&
           get_str_u8_fixed(&r, out->action, sizeof(out->action)) &&
           get_str_u16_fixed(&r, out->target, sizeof(out->target)) &&
           get_str_u16_fixed(&r, out->detail, sizeof(out->detail)) &&
           get_str_u8_fixed(&r, out->tier2_code, sizeof(out->tier2_code));
}

bool vwp_decode_approval_resp(const uint8_t *payload, size_t len, VwpApprovalRespMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t approved_u8 = 0;
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &approved_u8) ||
        !get_str_u8_fixed_strict(&r, out->code, sizeof(out->code))) {
        return false;
    }
    out->approved = (approved_u8 != 0u);
    return true;
}

bool vwp_decode_vault_query(const uint8_t *payload, size_t len, VwpVaultQueryMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u32(&r, &out->req_id) &&
           get_str_u16_fixed(&r, out->query, sizeof(out->query));
}

bool vwp_decode_vault_resp(const uint8_t *payload, size_t len, VwpVaultRespMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t ok_u8 = 0;
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &ok_u8) ||
        !get_str_u32_heap(&r, &out->results, false)) {
        vwp_vault_resp_clear(out);
        return false;
    }
    out->ok = (ok_u8 != 0u);
    return true;
}

bool vwp_decode_vault_blob_req(const uint8_t *payload, size_t len, VwpVaultBlobReqMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint32_t dlen = 0u;
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &out->op) ||
        !get_u64(&r, &out->offset) ||
        !get_u64(&r, &out->total_size) ||
        !get_str_u16_fixed(&r, out->meta_json, sizeof(out->meta_json)) ||
        !get_u32(&r, &dlen) ||
        dlen > VWP_MAX_FRAME_BYTES ||
        r.pos + (size_t)dlen > r.len) {
        vwp_vault_blob_req_clear(out);
        return false;
    }
    if (dlen > 0u) {
        out->data = (uint8_t *)malloc(dlen);
        if (!out->data) {
            vwp_vault_blob_req_clear(out);
            return false;
        }
        memcpy(out->data, r.p + r.pos, dlen);
        out->data_len = dlen;
    }
    return true;
}

bool vwp_decode_vault_blob_resp(const uint8_t *payload, size_t len, VwpVaultBlobRespMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint8_t ok_u8 = 0u;
    uint32_t dlen = 0u;
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &out->op) ||
        !get_u8(&r, &ok_u8) ||
        !get_u64(&r, &out->offset) ||
        !get_u64(&r, &out->total_size) ||
        !get_str_u16_fixed(&r, out->meta_json, sizeof(out->meta_json)) ||
        !get_u32(&r, &dlen) ||
        dlen > VWP_MAX_FRAME_BYTES ||
        r.pos + (size_t)dlen > r.len) {
        vwp_vault_blob_resp_clear(out);
        return false;
    }
    out->ok = (ok_u8 != 0u);
    if (dlen > 0u) {
        out->data = (uint8_t *)malloc(dlen);
        if (!out->data) {
            vwp_vault_blob_resp_clear(out);
            return false;
        }
        memcpy(out->data, r.p + r.pos, dlen);
        out->data_len = dlen;
    }
    return true;
}

bool vwp_decode_screen_ctrl(const uint8_t *payload, size_t len, VwpScreenCtrlMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u8(&r, &out->op) ||
        !get_u8(&r, &out->target_fps) ||
        !get_u8(&r, &out->quality) ||
        !get_u8(&r, &out->flags) ||
        !get_u16(&r, &out->max_dim) ||
        !get_u64(&r, &out->win_id)) {
        return false;
    }
    if (r.len - r.pos >= 8u) {
        (void)get_u32(&r, &out->min_bitrate_kbps);
        (void)get_u32(&r, &out->max_bitrate_kbps);
    }
    if (r.len - r.pos >= 4u) {
        (void)get_u16(&r, &out->client_w);
        (void)get_u16(&r, &out->client_h);
    }
    if (r.len - r.pos >= 2u) {
        (void)get_u8(&r, &out->net_profile);
        (void)get_u8(&r, &out->display_mode);
    }
    return true;
}

bool vwp_decode_screen_frame(const uint8_t *payload, size_t len, VwpScreenFrameMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint32_t dlen = 0u;
    if (!get_u32(&r, &out->frame_seq) ||
        !get_u8(&r, &out->flags) ||
        !get_u8(&r, &out->codec) ||
        !get_u16(&r, &out->src_w) ||
        !get_u16(&r, &out->src_h) ||
        !get_u16(&r, &out->stream_w) ||
        !get_u16(&r, &out->stream_h) ||
        !get_u16(&r, &out->rect_x) ||
        !get_u16(&r, &out->rect_y) ||
        !get_u16(&r, &out->rect_w) ||
        !get_u16(&r, &out->rect_h) ||
        !get_u16(&r, &out->cursor_x) ||
        !get_u16(&r, &out->cursor_y) ||
        !get_u64(&r, &out->capture_ts_us) ||
        !get_u32(&r, &out->encode_us) ||
        !get_u32(&r, &dlen) ||
        dlen > VWP_MAX_FRAME_BYTES - 128u ||
        r.pos + (size_t)dlen > r.len) {
        vwp_screen_frame_clear(out);
        return false;
    }
    if (dlen > 0u) {
        out->data = (uint8_t *)malloc(dlen);
        if (!out->data) {
            vwp_screen_frame_clear(out);
            return false;
        }
        memcpy(out->data, r.p + r.pos, dlen);
        out->data_len = dlen;
    }
    return true;
}

bool vwp_decode_screen_ack(const uint8_t *payload, size_t len, VwpScreenAckMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    return get_u32(&r, &out->acked_seq) &&
           get_u32(&r, &out->decode_us) &&
           get_u8(&r, &out->suggested_fps) &&
           get_u8(&r, &out->flags);
}

bool vwp_decode_remote_input(const uint8_t *payload, size_t len, VwpRemoteInputMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint16_t dx_u = 0u, dy_u = 0u;
    if (!get_u32(&r, &out->req_id) ||
        !get_u8(&r, &out->kind) ||
        !get_u8(&r, &out->button) ||
        !get_u16(&r, &out->x_norm) ||
        !get_u16(&r, &out->y_norm) ||
        !get_u16(&r, &out->x2_norm) ||
        !get_u16(&r, &out->y2_norm) ||
        !get_u16(&r, &dx_u) ||
        !get_u16(&r, &dy_u) ||
        !get_u64(&r, &out->win_id) ||
        !get_str_u16_fixed(&r, out->text, sizeof(out->text))) {
        return false;
    }
    out->dx = (int16_t)dx_u;
    out->dy = (int16_t)dy_u;
    return true;
}

bool vwp_decode_screen_windows(const uint8_t *payload, size_t len, VwpScreenWindowsMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint16_t cnt = 0u;
    if (!get_u16(&r, &cnt) || cnt > VWP_SCREEN_MAX_WINDOWS) return false;
    out->count = cnt;
    for (uint16_t i = 0u; i < cnt; i++) {
        VwpScreenWindowItem *it = &out->items[i];
        uint8_t foc = 0u;
        uint16_t xu = 0u, yu = 0u;
        if (!get_u64(&r, &it->win_id) ||
            !get_u8(&r, &foc) ||
            !get_u16(&r, &xu) ||
            !get_u16(&r, &yu) ||
            !get_u16(&r, &it->w) ||
            !get_u16(&r, &it->h) ||
            !get_str_u8_fixed(&r, it->app_id, sizeof(it->app_id)) ||
            !get_str_u8_fixed(&r, it->title, sizeof(it->title))) {
            memset(out, 0, sizeof(*out));
            return false;
        }
        it->focused = (foc != 0u);
        it->x = (int16_t)xu;
        it->y = (int16_t)yu;
    }
    return true;
}

bool vwp_decode_media_setup(const uint8_t *payload, size_t len, VwpMediaSetupMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    if (!get_u8(&r, &out->codec_mask) ||
        !get_u8(&r, &out->codec_pref) ||
        !get_u8(&r, &out->flags) ||
        !get_u8(&r, &out->audio_codec) ||
        !get_u16(&r, &out->udp_port) ||
        !get_u32(&r, &out->udp_session_id) ||
        r.pos + 32u > r.len) {
        memset(out, 0, sizeof(*out));
        return false;
    }
    memcpy(out->udp_key, r.p + r.pos, 32u);
    r.pos += 32u;
    if (r.pos < r.len) {
        (void)get_str_u8_fixed(&r, out->lan_ip, sizeof(out->lan_ip));
    }
    if (r.pos < r.len) {
        (void)get_str_u8_fixed(&r, out->usb_ip, sizeof(out->usb_ip));
    }
    return true;
}

bool vwp_decode_screen_audio(const uint8_t *payload, size_t len, VwpScreenAudioMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint32_t dlen = 0u;
    if (!get_u32(&r, &out->audio_seq) ||
        !get_u16(&r, &out->sample_rate) ||
        !get_u8(&r, &out->channels) ||
        !get_u8(&r, &out->codec) ||
        !get_u32(&r, &dlen) ||
        dlen > 65536u ||
        r.pos + (size_t)dlen > r.len) {
        vwp_screen_audio_clear(out);
        return false;
    }
    if (dlen > 0u) {
        out->data = (uint8_t *)malloc(dlen);
        if (!out->data) {
            vwp_screen_audio_clear(out);
            return false;
        }
        memcpy(out->data, r.p + r.pos, dlen);
        out->data_len = dlen;
    }
    return true;
}

bool vwp_decode_clipboard(const uint8_t *payload, size_t len, VwpClipboardMsg *out) {
    if (!out || (!payload && len > 0u)) return false;
    memset(out, 0, sizeof(*out));
    VwpReader r = { .p = payload, .pos = 0, .len = len };
    uint32_t tlen = 0u;
    if (!get_u8(&r, &out->op) ||
        !get_u32(&r, &tlen) ||
        tlen > 65536u ||
        r.pos + (size_t)tlen > r.len) {
        vwp_clipboard_clear(out);
        return false;
    }
    out->text = (char *)malloc((size_t)tlen + 1u);
    if (!out->text) {
        vwp_clipboard_clear(out);
        return false;
    }
    if (tlen > 0u) memcpy(out->text, r.p + r.pos, tlen);
    out->text[tlen] = '\0';
    out->text_len = tlen;
    return true;
}

bool vwp_encode_cursor_shape(VwpBuf *out, uint32_t seq, const RosieCursorShape *m) {
    if (!out || !m) return false;
    uint8_t tmp[ROSIE_CURSOR_WIRE_HDR + ROSIE_CURSOR_MAX_BYTES];
    size_t plen = rosie_cursor_shape_pack(m, tmp, sizeof(tmp));
    if (plen == 0u) return false;
    return put_header(out, VWP_MSG_CURSOR_SHAPE, 0u, seq) &&
           put_bytes(out, tmp, plen);
}

bool vwp_decode_cursor_shape(const uint8_t *payload, size_t len, RosieCursorShape *out) {
    return rosie_cursor_shape_unpack(payload, len, out);
}
