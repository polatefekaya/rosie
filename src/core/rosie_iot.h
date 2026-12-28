/* Pure C17 Zero-Bloat Local IoT Core: MQTT 3.1.1 Codec, Device Registry & HA Helpers
 * (`src/core/rosie_iot.{h,c}`).
 *
 * ZERO GLib / GTK / Wayland / OS-only headers in public API.
 * Dormant invariant: never spawns threads or opens sockets unless explicitly configured
 * and connected (`enabled == true`). Uses an OCP transport vtable (`RosieIotTransport`)
 * so real MQTT/Home Assistant transports and deterministic test mocks plug in cleanly.
 */
#ifndef ROSIE_CORE_IOT_H
#define ROSIE_CORE_IOT_H

#include "core/rosie_authz.h"
#include "core/rosie_base.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Pure-C17 MQTT 3.1.1 Packet Codec (Deterministic, Zero Heap) ---------- */

typedef enum {
    ROSIE_MQTT_CONNECT     = 1,
    ROSIE_MQTT_CONNACK     = 2,
    ROSIE_MQTT_PUBLISH     = 3,
    ROSIE_MQTT_PUBACK      = 4,
    ROSIE_MQTT_PUBREC      = 5,
    ROSIE_MQTT_PUBREL      = 6,
    ROSIE_MQTT_PUBCOMP     = 7,
    ROSIE_MQTT_SUBSCRIBE   = 8,
    ROSIE_MQTT_SUBACK      = 9,
    ROSIE_MQTT_UNSUBSCRIBE = 10,
    ROSIE_MQTT_UNSUBACK    = 11,
    ROSIE_MQTT_PINGREQ     = 12,
    ROSIE_MQTT_PINGRESP    = 13,
    ROSIE_MQTT_DISCONNECT  = 14
} RosieMqttPacketType;

typedef struct {
    uint8_t  packet_type;
    uint8_t  flags;
    uint16_t packet_id;
    uint8_t  connack_rc;
    char     topic[192];
    uint8_t  payload[512];
    size_t   payload_len;
    size_t   bytes_consumed;
} RosieMqttPacket;

/* Encode MQTT 3.1.1 packets into `out[0..cap)`. Return bytes written, or 0 on error/overflow. */
size_t rosie_mqtt_encode_connect(const char *client_id,
                                 const char *user_opt,
                                 const char *pass_opt,
                                 uint16_t keepalive_s,
                                 uint8_t *out,
                                 size_t cap);

size_t rosie_mqtt_encode_publish(const char *topic,
                                 const uint8_t *payload,
                                 size_t payload_len,
                                 bool retain,
                                 uint8_t *out,
                                 size_t cap);

size_t rosie_mqtt_encode_subscribe(uint16_t packet_id,
                                   const char *topic_filter,
                                   uint8_t *out,
                                   size_t cap);

size_t rosie_mqtt_encode_pingreq(uint8_t *out, size_t cap);
size_t rosie_mqtt_encode_disconnect(uint8_t *out, size_t cap);

/* Decode one MQTT 3.1.1 packet from `buf[0..len)`.
 * Returns:
 *   1  = decoded full packet (`out->bytes_consumed` bytes consumed)
 *   0  = valid prefix, need more bytes
 *  -1  = malformed, truncated, or oversized packet */
int rosie_mqtt_decode(const uint8_t *buf, size_t len, RosieMqttPacket *out);

/* ---------- 2. Device Registry, Transport Vtable & Room-Aware Resolution ---------- */

typedef enum {
    ROSIE_IOT_DEV_LIGHT = 0,
    ROSIE_IOT_DEV_SWITCH,
    ROSIE_IOT_DEV_CLIMATE,
    ROSIE_IOT_DEV_MEDIA,
    ROSIE_IOT_DEV_LOCK,
    ROSIE_IOT_DEV_ALARM,
    ROSIE_IOT_DEV_SENSOR
} RosieIotDevKind;

typedef struct {
    char            id[64];
    char            name[64];
    char            room[48];
    char            mqtt_cmd_topic[160];
    char            ha_entity_id[96];
    RosieIotDevKind kind;
    bool            state_on;
    char            state_str[64];
} RosieIotDevice;

/* OCP transport vtable: plug real TCP/MQTT/HA WebSocket or deterministic test mocks. */
typedef struct {
    const char *name;
    void       *ctx;
    bool (*mqtt_publish)(void *ctx, const char *topic, const char *payload, bool retain);
    bool (*ha_call_service)(void *ctx,
                            const char *domain,
                            const char *service,
                            const char *entity_id,
                            const char *data_json);
} RosieIotTransport;

typedef struct {
    bool                     enabled;
    RosieIotDevice           devices[64];
    size_t                   count;
    const RosieIotTransport *transport;
    void                    *transport_ctx;
} RosieIotHub;

typedef struct {
    bool               ok;
    RosieAuthzDecision authz;
    char               target_id[64];
    char               detail[192];
} RosieIotResult;

/* Zero-initialize `hub` without starting threads or opening sockets.
 * Sets `hub->enabled = (transport_opt != NULL)` so an unconfigured hub stays dormant. */
void rosie_iot_init(RosieIotHub *hub,
                    const RosieIotTransport *transport_opt,
                    void *transport_ctx);

/* Register (or update by matching `id`) a device in `hub` (up to 64 devices). */
bool rosie_iot_register_device(RosieIotHub *hub, const RosieIotDevice *dev);

/* Resolve a natural target query (exact id/entity/name first, then room-aware token/kind match).
 * Returns a borrowed pointer into `hub->devices`, or NULL if no device matches. */
const RosieIotDevice *rosie_iot_resolve(const RosieIotHub *hub,
                                        const char *query,
                                        const char *current_room_opt);

/* Authorize (M63 RBAC + Rule-of-Two taint + Owner/Tier-2 lock & alarm gate) and dispatch an
 * IoT action via Home Assistant and/or MQTT. */
bool rosie_iot_execute(RosieIotHub *hub,
                       const RosieAuthzCtx *authz,
                       const char *target_query,
                       const char *current_room_opt,
                       const char *action,
                       const char *value_opt,
                       RosieIotResult *res);

/* ---------- 3. Home Assistant WebSocket JSON Helpers ---------- */

/* Format a Home Assistant WebSocket `call_service` JSON message into `out[0..out_cap)`.
 * Returns written length (excluding NUL), or 0 on invalid arguments / insufficient capacity. */
size_t rosie_iot_format_ha_ws_call(uint32_t msg_id,
                                   const char *domain,
                                   const char *service,
                                   const char *entity_id,
                                   const char *data_json_opt,
                                   char *out,
                                   size_t out_cap);

/* Ingest a Home Assistant `state_changed` event (or flat state) JSON object and update the
 * matching device's `state_str` and `state_on`. Returns true if a registered device was updated. */
bool rosie_iot_ingest_ha_state_json(RosieIotHub *hub, const char *json);

/* ---------- 4. Portable IoT Config Persistence (`~/.config/rosie/iot.json`) ---------- */

#define ROSIE_IOT_MAX_DEVICES 64u

typedef enum {
    ROSIE_IOT_BACKEND_OFF = 0,
    ROSIE_IOT_BACKEND_MQTT,
    ROSIE_IOT_BACKEND_HA,
    ROSIE_IOT_BACKEND_BOTH
} RosieIotBackend;

typedef struct {
    bool            enabled;
    bool            mqtt_enabled;    /* Independent toggle: MQTT can run alongside Home Assistant! */
    bool            ha_enabled;      /* Independent toggle: Home Assistant can run alongside MQTT! */
    RosieIotBackend backend;         /* Derived summary (OFF / MQTT / HA / BOTH) for legacy callers */
    char            mqtt_host[128];
    int             mqtt_port;       /* Default: 1883 */
    char            mqtt_user[64];
    char            mqtt_pass[128];
    char            ha_url[256];
    char            ha_token[256];
    char            default_room[48];
    RosieIotDevice  devices[ROSIE_IOT_MAX_DEVICES];
    size_t          device_count;
} RosieIotConfig;

/* Parse / stringify IoT backend and device kind names. */
const char     *rosie_iot_backend_name(RosieIotBackend backend);
bool            rosie_iot_backend_parse(const char *name, RosieIotBackend *out);
const char     *rosie_iot_dev_kind_name(RosieIotDevKind kind);
RosieIotDevKind rosie_iot_dev_kind_parse(const char *name);

/* Synchronize `cfg->backend` and `cfg->enabled` from `cfg->mqtt_enabled` / `cfg->ha_enabled`. */
void  rosie_iot_config_sync_flags(RosieIotConfig *cfg);

/* Upsert a device into `cfg->devices[]` by matching `id` (or `ha_entity_id` / `mqtt_cmd_topic`). */
bool  rosie_iot_config_upsert_device(RosieIotConfig *cfg, const RosieIotDevice *dev);

/* Parse a Home Assistant `/api/states` JSON array and upsert controllable entities into `cfg`.
 * Returns number of devices added or updated. */
size_t rosie_iot_discover_ha_states_json(RosieIotConfig *cfg, const char *states_json);

/* Parse a Home Assistant MQTT Discovery (`homeassistant/<comp>/.../config`) or Zigbee2MQTT
 * (`zigbee2mqtt/bridge/devices`) payload and upsert discovered device(s) into `cfg`.
 * Returns number of devices added or updated. */
size_t rosie_iot_discover_mqtt_payload(RosieIotConfig *cfg,
                                       const char *topic,
                                       const char *payload);

/* Perform live on-demand device auto-discovery against all enabled transports in `cfg`
 * (Home Assistant `GET /api/states` and/or MQTT retained discovery topics). Zero background
 * threads; bounded ~2–3 s network timeout. Returns total discovered/updated devices (>= 0),
 * or -1 if no enabled transport could be reached. */
int   rosie_iot_discover_live(RosieIotConfig *cfg, char *summary_out, size_t summary_cap);

/* Zero-initialize `cfg` with safe defaults (`enabled = false`, `backend = OFF`, `mqtt_port = 1883`). */
void  rosie_iot_config_init(RosieIotConfig *cfg);

/* Securely wipe credentials (`mqtt_pass`, `ha_token`) and reset `cfg`. */
void  rosie_iot_config_clear(RosieIotConfig *cfg);

/* Resolve default IoT config path (`~/.config/rosie/iot.json` or `ROSIE_IOT_CONFIG`).
 * Caller frees with free(). */
char *rosie_iot_config_default_path(void);

/* Load IoT configuration JSON from `path` (or default path when `path == NULL`).
 * Always initializes `*out` with defaults first. Returns true if the file existed and parsed. */
bool  rosie_iot_config_load(const char *path, RosieIotConfig *out);

/* Atomically save `cfg` to `path` (or default path when `path == NULL`) with 0600 permissions
 * and full JSON string escaping via `rosie_json_append_escaped`. */
bool  rosie_iot_config_save(const char *path, const RosieIotConfig *cfg);

/* Apply `cfg`'s enabled state and device registry onto `hub` without altering its transport.
 * Preserves the dormant invariant (`hub->enabled` is true only if configured AND transport != NULL). */
bool  rosie_iot_hub_apply_config(RosieIotHub *hub, const RosieIotConfig *cfg);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_IOT_H */
