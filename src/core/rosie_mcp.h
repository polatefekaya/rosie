/* Pure C17 Native Model Context Protocol (MCP) Client (`RosieMcpClient` / `RosieMcpHub`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland / ZERO external JSON-RPC dependencies.
 * Portable across Linux, Windows, and macOS:
 *   - Spawns any standard MCP stdio server (`command` + `args[]`) over real pipes
 *   - Performs full MCP JSON-RPC 2.0 lifecycle: `initialize` -> `notifications/initialized`
 *     -> `tools/list` -> `tools/call`
 *   - Parses standard `~/.config/rosie/mcp.json` (`{"mcpServers": {...}}`)
 *   - Registers directly into `RosieBridgeRegistry` as `ROSIE_BR_KIND_MCP` so RosieAgent
 *     and RosieChat automatically discover and invoke ANY external MCP tool!
 */
#ifndef ROSIE_CORE_MCP_H
#define ROSIE_CORE_MCP_H

#include "core/rosie_cu_bridges.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_MCP_MAX_SERVERS 8
#define ROSIE_MCP_MAX_TOOLS   32

typedef struct {
    char name[64];
    char description[160];
    char args_hint[160]; /* compact list of property names parsed from inputSchema */
} RosieMcpTool;

typedef struct RosieMcpClient RosieMcpClient;

/* Spawn an MCP stdio server and run `initialize` + `tools/list` handshake within `timeout_ms`. */
RosieMcpClient *rosie_mcp_connect_stdio(const char *server_name,
                                        const char *const *argv,
                                        int timeout_ms);
void            rosie_mcp_close(RosieMcpClient *c);

bool            rosie_mcp_is_connected(const RosieMcpClient *c);
const char     *rosie_mcp_server_name(const RosieMcpClient *c);
uint32_t        rosie_mcp_tool_count(const RosieMcpClient *c);
const RosieMcpTool *rosie_mcp_tool_at(const RosieMcpClient *c, uint32_t idx);

/* Invoke an MCP tool by name with JSON object string `args_json` (e.g. `{"id":"123"}`).
 * Extracts clean text from `result.content[].text` into `out`. */
bool rosie_mcp_call_tool(RosieMcpClient *c, const char *tool_name, const char *args_json,
                         char *out, size_t out_cap, int timeout_ms);

/* Pure unit-testable JSON-RPC parsers (no subprocesses required). */
uint32_t rosie_mcp_parse_tools_list_json(const char *json, RosieMcpTool *out, uint32_t max_tools);
bool     rosie_mcp_parse_tool_result_json(const char *json, char *out, size_t out_cap);

/* Multi-server MCP Hub (loads `~/.config/rosie/mcp.json` and attaches to `RosieBridgeRegistry`). */
typedef struct {
    RosieMcpClient *clients[ROSIE_MCP_MAX_SERVERS];
    uint32_t        count;
} RosieMcpHub;

void     rosie_mcp_hub_init(RosieMcpHub *hub);
void     rosie_mcp_hub_shutdown(RosieMcpHub *hub);
bool     rosie_mcp_hub_add_stdio(RosieMcpHub *hub, const char *name,
                                 const char *const *argv, int timeout_ms);
uint32_t rosie_mcp_hub_load_config(RosieMcpHub *hub, const char *json_path, int timeout_ms);
bool     rosie_mcp_hub_attach(RosieBridgeRegistry *reg, RosieMcpHub *hub, int priority);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_MCP_H */
