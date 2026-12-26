/* Pure C17 Universal Semantic Scene Graph (Block 3 — 70% Vision/OCR + 30% OS A11y).
 *
 * Fuses OS Accessibility nodes (AT-SPI2 / UIAutomation), Dirty-Tile Micro-OCR text boxes,
 * GPU Visual Event Blobs, and Highlight-Bar Selected Row detection into ONE canonical
 * spatial-semantic graph with IoU deduplication and Set-of-Mark IDs (`[1]..[N]`).
 *
 * ZERO GLib / GTK / Wayland / Win32 dependencies.
 */
#ifndef ROSIE_CORE_CU_SCENE_H
#define ROSIE_CORE_CU_SCENE_H

#include "core/rosie_cu_retina.h"
#include "core/rosie_cu_tiles.h"
#include "core/rosie_cu_tracker.h"

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_SCENE_MAX_NODES   256
#define ROSIE_SCENE_MAX_EDGES   512
#define ROSIE_SCENE_MAX_TABS    16

typedef enum {
    ROSIE_ROLE_UNKNOWN = 0,
    ROSIE_ROLE_WINDOW,
    ROSIE_ROLE_BUTTON,
    ROSIE_ROLE_TEXT_INPUT,
    ROSIE_ROLE_TEXT_BLOCK,
    ROSIE_ROLE_LIST_ITEM,
    ROSIE_ROLE_MENU_ITEM,
    ROSIE_ROLE_TAB,
    ROSIE_ROLE_CHECKBOX,
    ROSIE_ROLE_LINK,
    ROSIE_ROLE_IMAGE,
    ROSIE_ROLE_VISUAL_BLOB
} RosieUiRole;

enum {
    ROSIE_UI_STATE_VISIBLE  = (1u << 0),
    ROSIE_UI_STATE_ENABLED  = (1u << 1),
    ROSIE_UI_STATE_FOCUSED  = (1u << 2),
    ROSIE_UI_STATE_SELECTED = (1u << 3),
    ROSIE_UI_STATE_CHECKED  = (1u << 4),
    ROSIE_UI_STATE_EDITABLE = (1u << 5),
    ROSIE_UI_STATE_OCCLUDED = (1u << 6)
};

enum {
    ROSIE_SRC_A11Y   = (1u << 0),
    ROSIE_SRC_OCR    = (1u << 1),
    ROSIE_SRC_VISUAL = (1u << 2),
    ROSIE_SRC_STREAM = (1u << 3), /* optional zero-copy text stream plugin */
    ROSIE_SRC_BRIDGE = (1u << 4)  /* Universal Local Semantic UI Bridge (DOM/Electron/Editor) */
};

typedef enum {
    ROSIE_EDGE_CONTAINS = 0,
    ROSIE_EDGE_ABOVE,
    ROSIE_EDGE_LEFT_OF,
    ROSIE_EDGE_OCCLUDED_BY
} RosieSceneEdgeKind;

typedef struct {
    uint32_t    som_id;        /* 1-based Set-of-Mark ID for unambiguous LLM referencing */
    uint32_t    track_id;      /* linked live OC-SORT/Tier-3 track_id (0 if static) */
    uint32_t    bridge_elem_id;/* optional remote Semantic Bridge element ID (0 if non-bridge) */
    RosieUiRole role;
    uint32_t    state_flags;
    uint32_t    source_mask;
    RosieCuRect rect;
    uint64_t    dhash64;       /* perceptual appearance anchor at node center */
    float       confidence;
    uint64_t    last_seen_us;
    char        label[128];
    char        value[128];
} RosieSceneNode;

typedef struct {
    uint16_t           from_idx;
    uint16_t           to_idx;
    RosieSceneEdgeKind kind;
} RosieSceneEdge;

typedef struct {
    uint32_t id;
    bool     active;
    char     title[96];
    char     url[160];
} RosieSceneTab;

typedef struct {
    uint64_t       win_id;
    uint64_t       timestamp_us;
    uint64_t       structural_hash; /* deterministic hash of roles+labels+states (ignores animations!) */
    int32_t        width;
    int32_t        height;
    char           app_id[96];
    char           title[192];
    char           url[256];       /* live document URL when exposed by Universal Bridge */
    bool           active_editable;/* true when bridge/OS confirms an editable field has focus */
    bool           page_restricted;/* true on browser SSL-error / internal pages lacking DOM script access */
    RosieSceneTab  tabs[ROSIE_SCENE_MAX_TABS];
    uint32_t       n_tabs;
    RosieSceneNode nodes[ROSIE_SCENE_MAX_NODES];
    uint32_t       n_nodes;
    RosieSceneEdge edges[ROSIE_SCENE_MAX_EDGES];
    uint32_t       n_edges;
    int32_t        selected_list_som_id; /* Set-of-Mark ID of highlight-bar selected item, or 0 */
} RosieSceneGraph;

/* Platform-agnostic OS Accessibility Backend Vtable (AT-SPI2 on Linux, UIA on Windows). */
typedef struct {
    const char *name;
    bool (*snapshot_focused)(RosieSceneGraph *graph_io, uint32_t max_nodes);
    /* Optional background-safe actionable hooks (AT-SPI2 Action/EditableText, Win32 UIA Invoke/Value) */
    bool (*invoke_action)(const char *label_hint, RosieCuRect rect_hint);
    bool (*set_text)(const char *label_hint, RosieCuRect rect_hint, const char *text);
} RosieCuA11yBackend;

/* Platform-agnostic Dirty-Tile Micro-OCR Backend Vtable (`PP-OCRv4 INT8` ONNX). */
typedef struct RosieCuOcr RosieCuOcr;
typedef struct {
    const char *name;
    RosieCuOcr *(*create)(const char *model_dir);
    void (*destroy)(RosieCuOcr *ocr);
    /* Run OCR strictly on `roi` inside RGBA8 buffer and append OCR nodes to `graph_io`. */
    uint32_t (*extract_roi)(RosieCuOcr *ocr, const uint8_t *rgba, int32_t fw, int32_t fh,
                            int32_t stride, RosieCuRect roi, RosieSceneGraph *graph_io);
} RosieCuOcrBackend;

void rosie_scene_init(RosieSceneGraph *g, uint64_t win_id, int32_t w, int32_t h,
                      const char *app_id, const char *title, uint64_t now_us);

/* Add or IoU-merge a candidate node (A11y wins role/metadata, OCR fills missing labels,
 * Visual links live `track_id`). Returns node index or -1 if full. */
int32_t rosie_scene_upsert_node(RosieSceneGraph *g, const RosieSceneNode *cand, float merge_iou);

/* Fuse live tracker objects + tile highlight-bar selection + spatial edges & structural hash. */
void rosie_scene_finalize(RosieSceneGraph *g, const RosieCuTileEngine *tiles,
                          const RosieCuTracker *trk);

/* Lookup by Set-of-Mark ID (`1..n_nodes`) or case-insensitive substring match on label. */
const RosieSceneNode *rosie_scene_find_som(const RosieSceneGraph *g, uint32_t som_id);
const RosieSceneNode *rosie_scene_find_label(const RosieSceneGraph *g, const char *needle,
                                             RosieUiRole role_filter);

/* Serialize a compact, token-efficient textual representation (<600 tokens) for Cortex. */
size_t rosie_scene_format_compact(const RosieSceneGraph *g, char *out, size_t out_cap);

const char *rosie_ui_role_name(RosieUiRole role);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_CU_SCENE_H */
