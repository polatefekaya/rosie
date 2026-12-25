/* Clang libFuzzer + ASan/UBSan harness for VWP1 binary protocol decoders (`src/core/rosie_vwp.c`). */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_vwp.h"

#include <stddef.h>
#include <stdint.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size == 0u) return 0;

    VwpHeader hdr;
    memset(&hdr, 0, sizeof(hdr));
    (void)vwp_decode_header(data, size, &hdr);

    /* Treat first byte as selector (or header type if >= VWP_HDR_SIZE) and payload after header */
    const uint8_t *pay = (size > VWP_HDR_SIZE) ? (data + VWP_HDR_SIZE) : data;
    size_t plen = (size > VWP_HDR_SIZE) ? (size - VWP_HDR_SIZE) : size;
    uint8_t sel = (size >= VWP_HDR_SIZE) ? hdr.type : (uint8_t)(data[0] % 26u);

    switch (sel) {
        case VWP_MSG_AUTH: {
            VwpAuthMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_auth(pay, plen, &m);
            break;
        }
        case VWP_MSG_HELLO: {
            VwpHelloMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_hello(pay, plen, &m);
            break;
        }
        case VWP_MSG_START: {
            VwpStartMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_start(pay, plen, &m);
            vwp_start_clear(&m);
            break;
        }
        case VWP_MSG_PREVIEW: {
            VwpPreviewMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_preview(pay, plen, &m);
            vwp_preview_clear(&m);
            break;
        }
        case VWP_MSG_STAGE: {
            VwpStageMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_stage(pay, plen, &m);
            break;
        }
        case VWP_MSG_FINAL: {
            VwpFinalMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_final(hdr.flags, pay, plen, &m);
            vwp_final_clear(&m);
            break;
        }
        case VWP_MSG_LANG: {
            VwpLangMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_lang(pay, plen, &m);
            break;
        }
        case VWP_MSG_HIST_REQ: {
            VwpHistReqMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_hist_req(pay, plen, &m);
            break;
        }
        case VWP_MSG_HIST_DATA: {
            VwpHistDataMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_hist_data(pay, plen, &m);
            vwp_hist_data_clear(&m);
            break;
        }
        case VWP_MSG_PING: {
            int64_t ts = 0;
            (void)vwp_decode_ping(pay, plen, &ts);
            break;
        }
        case VWP_MSG_PONG: {
            VwpPingPongMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_pong(pay, plen, &m);
            break;
        }
        case VWP_MSG_ERROR: {
            VwpErrorMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_error(pay, plen, &m);
            break;
        }
        case VWP_MSG_LLM_REQ: {
            VwpLlmReqMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_llm_req(pay, plen, &m);
            vwp_llm_req_clear(&m);
            break;
        }
        case VWP_MSG_LLM_RESP: {
            VwpLlmRespMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_llm_resp(pay, plen, &m);
            vwp_llm_resp_clear(&m);
            break;
        }
        case VWP_MSG_TTS_REQ: {
            VwpTtsReqMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_tts_req(pay, plen, &m);
            vwp_tts_req_clear(&m);
            break;
        }
        case VWP_MSG_TTS_AUDIO: {
            VwpTtsAudioMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_tts_audio(pay, plen, &m);
            vwp_tts_audio_clear(&m);
            break;
        }
        case VWP_MSG_AGENT_CMD: {
            VwpAgentCmdMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_agent_cmd(pay, plen, &m);
            vwp_agent_cmd_clear(&m);
            break;
        }
        case VWP_MSG_AGENT_SNAP: {
            VwpAgentSnapMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_agent_snap(pay, plen, &m);
            break;
        }
        case VWP_MSG_CHAT_REQ: {
            VwpChatReqMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_chat_req(pay, plen, &m);
            vwp_chat_req_clear(&m);
            break;
        }
        case VWP_MSG_CHAT_RESP: {
            VwpChatRespMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_chat_resp(pay, plen, &m);
            vwp_chat_resp_clear(&m);
            break;
        }
        case VWP_MSG_CHAT_SNAP: {
            VwpChatSnapMsg m; memset(&m, 0, sizeof(m));
            (void)vwp_decode_chat_snap(pay, plen, &m);
            break;
        }
        default:
            break;
    }
    return 0;
}
