/* Pure C17 Role-Based Access Control, Path Jail & Hash-Chained Audit Log (`src/core/rosie_authz.{h,c}`).
 *
 * ZERO GLib / GTK / Wayland / OS-only headers in public API.
 * Enforces domain-agnostic RBAC, co-presence capability downgrading, Rule-of-Two taint elevation,
 * canonicalized vault path jails with `.access.toml` inheritance, sensitive-path hard deny-lists,
 * and SHA-256 hash-chained tamper-evident NDJSON audit logs.
 */
#ifndef ROSIE_CORE_AUTHZ_H
#define ROSIE_CORE_AUTHZ_H

#include "core/rosie_base.h"
#include "core/rosie_pqc.h"

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

/* ---------- 1. Domain-Agnostic RBAC Roles, Scopes & Capability Bits ---------- */

typedef enum {
    ROSIE_ROLE_SANDBOX = 0, /* Ephemeral sandboxed guest: chat only, zero vault/OS access */
    ROSIE_ROLE_CONTACT,     /* Meeting transcript-only speaker: caps_mask = 0             */
    ROSIE_ROLE_TRUSTED,     /* Trusted household/team member: own + everyone vault/chat   */
    ROSIE_ROLE_OWNER        /* Device owner: full capabilities (subject to hard denies)   */
} RosieRole;

typedef enum {
    ROSIE_SCOPE_PRIVATE = 0,
    ROSIE_SCOPE_EVERYONE
} RosieScope;

typedef enum {
    ROSIE_CAP_CHAT            = (1u << 0),
    ROSIE_CAP_MEMORY_PRIVATE  = (1u << 1),
    ROSIE_CAP_MEMORY_EVERYONE = (1u << 2),
    ROSIE_CAP_FILES_PRIVATE   = (1u << 3),
    ROSIE_CAP_FILES_EVERYONE  = (1u << 4),
    ROSIE_CAP_MEETINGS        = (1u << 5),
    ROSIE_CAP_OS_READ         = (1u << 6),
    ROSIE_CAP_OS_WRITE        = (1u << 7),
    ROSIE_CAP_TERMINAL        = (1u << 8),
    ROSIE_CAP_DESKTOP_ACT     = (1u << 9),
    ROSIE_CAP_WORKFLOW        = (1u << 10),
    ROSIE_CAP_IOT             = (1u << 11),
    ROSIE_CAP_ADMIN           = (1u << 12),
    ROSIE_CAP_OS_EXEC         = (1u << 13),
    ROSIE_CAP_IOT_CRITICAL    = (1u << 14)
} RosieCap;

/* Return default capability bitmask for `role` (ROSIE_ROLE_CONTACT -> 0). */
uint32_t    rosie_role_default_caps(RosieRole role);
/* Return static lowercase name for `role` (caller does not free). */
const char *rosie_role_name(RosieRole role);
/* Parse case-insensitive role name; unknown inputs fail closed to ROSIE_ROLE_SANDBOX. */
RosieRole   rosie_role_parse(const char *s);
/* Canonicalize an identity ID for vault scoping (maps owner alias "You" -> "owner"). */
const char *rosie_authz_canon_identity(const char *identity_id, RosieRole role);

/* ---------- 2. Authorization Decisions, Operations & Context ---------- */

typedef enum {
    ROSIE_AUTHZ_ALLOW = 0,
    ROSIE_AUTHZ_NEEDS_TIER2,
    ROSIE_AUTHZ_DENY
} RosieAuthzDecision;

typedef enum {
    ROSIE_OP_READ = 0,
    ROSIE_OP_WRITE,
    ROSIE_OP_DELETE,
    ROSIE_OP_EXEC
} RosieAuthzOp;

typedef struct {
    char      identity_id[64];
    RosieRole role;
    uint32_t  caps_mask;
    bool      taint_untrusted;              /* Rule-of-Two: untrusted external content in context */
    bool      tier2_confirmed;              /* User explicitly confirmed a Tier-2 elevation       */
    bool      incognito;                    /* Suppresses audit disk writes when true             */
    char      data_dir[512];                /* Vault root (e.g. ~/.local/share/rosie)             */
    char      extra_allowed_roots[4][512];  /* Optional additional owner-authorized roots         */
    size_t    extra_root_count;
} RosieAuthzCtx;

/* Zero-initialize `ctx` with `identity_id`, `role`, default caps, and `data_dir`. */
void rosie_authz_ctx_init(RosieAuthzCtx *ctx,
                          const char *identity_id,
                          RosieRole role,
                          const char *data_dir);

/* Downgrade effective role/caps when another speaker is co-present in the room:
 * intersects with `co_speaker_role` and strips PRIVATE + OWNER-only capabilities. */
void rosie_authz_apply_copresence_cap(RosieAuthzCtx *ctx, RosieRole co_speaker_role);

/* Check whether `ctx` holds `needed_cap`, enforcing Rule-of-Two taint and destructive gates. */
RosieAuthzDecision rosie_authz_check_cap(const RosieAuthzCtx *ctx,
                                         uint32_t needed_cap,
                                         bool is_destructive,
                                         char *reason_out,
                                         size_t reason_cap);

/* ---------- 3. Hard C17 Path Jail & Executable Detection ---------- */

/* Canonicalize `path`, reject sensitive paths & symlink/traversal escapes, enforce vault root
 * boundaries, walk `.access.toml` policies up to root, and apply Tier-2 delete/taint rules. */
RosieAuthzDecision rosie_authz_check_path(const RosieAuthzCtx *ctx,
                                          const char *path,
                                          RosieAuthzOp op,
                                          char *canon_out,
                                          size_t canon_cap,
                                          char *reason_out,
                                          size_t reason_cap);

/* Return true if `path` has an executable/launcher extension (case-insensitive). */
bool rosie_authz_is_executable_path(const char *path);

/* Return true if `path` matches the hard global sensitive-path deny-list. */
bool rosie_authz_is_sensitive_path(const char *path);

/* ---------- 4. SHA-256 Hash-Chained Tamper-Evident Audit Log ---------- */

/* Append one hash-chained NDJSON audit record atomically.
 * Skipped (returns true without writing) when `ctx && ctx->incognito`. */
bool rosie_audit_append(const char *audit_path,
                        const RosieAuthzCtx *ctx,
                        const char *action,
                        const char *target,
                        RosieAuthzDecision decision,
                        const char *detail);

/* Verify genesis anchor and every record's `prev_hash` + `hash` in `audit_path`.
 * Returns false and sets 1-based `*bad_line_out` on any edit, deletion, or insertion. */
bool rosie_audit_verify_file(const char *audit_path,
                             size_t *entries_out,
                             size_t *bad_line_out);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_AUTHZ_H */
