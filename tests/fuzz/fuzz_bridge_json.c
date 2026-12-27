/* Clang libFuzzer + ASan/UBSan harness for untrusted Bridge / CDP / MCP JSON parsers. */
#define _POSIX_C_SOURCE 200809L
#include "core/rosie_base.h"
#include "core/rosie_cu_bidi.h"
#include "core/rosie_cu_bridge.h"
#include "core/rosie_cu_cdp.h"
#include "core/rosie_mcp.h"

#include <stddef.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>

int LLVMFuzzerTestOneInput(const uint8_t *data, size_t size) {
    if (!data || size == 0u || size > 65536u) return 0;

    char *s = (char *)malloc(size + 1u);
    if (!s) return 0;
    memcpy(s, data, size);
    s[size] = '\0';

    /* 1. Semantic UI Bridge observe JSON -> RosieSceneGraph */
    RosieSceneGraph *scene = (RosieSceneGraph *)calloc(1u, sizeof(RosieSceneGraph));
    if (scene) {
        rosie_scene_init(scene, 1u, 1920, 1080, "fuzz", "fuzz", 1u);
        (void)rosie_cu_bridge_parse_observe_json(s, scene);
        free(scene);
    }

    /* 2. Chromium /json/list ws path parser & Firefox W3C BiDi parsers */
    char ws_path[256] = "";
    (void)rosie_cu_cdp_parse_ws_path(s, ws_path, sizeof(ws_path));
    char ctx_id[128] = "";
    (void)rosie_cu_bidi_parse_context_id(s, ctx_id, sizeof(ctx_id));
    char bidi_val[1024] = "";
    (void)rosie_cu_bidi_extract_eval_value(s, bidi_val, sizeof(bidi_val));

    /* 3. MCP tools/list & tools/call JSON-RPC parsers */
    RosieMcpTool tools[ROSIE_MCP_MAX_TOOLS];
    (void)rosie_mcp_parse_tools_list_json(s, tools, ROSIE_MCP_MAX_TOOLS);
    char res_out[1024] = "";
    (void)rosie_mcp_parse_tool_result_json(s, res_out, sizeof(res_out));

    /* 4. Unified pure-C17 rosie_base JSON field extractors */
    char jstr[256] = "";
    int64_t jint = 0;
    bool jbool = false;
    (void)rosie_json_get_str(s, "key", jstr, sizeof(jstr));
    (void)rosie_json_get_str(s, "title", jstr, sizeof(jstr));
    (void)rosie_json_get_int(s, "id", &jint);
    (void)rosie_json_get_bool(s, "ok", &jbool);

    free(s);
    return 0;
}
