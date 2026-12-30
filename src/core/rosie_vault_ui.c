/* Pure C17 Shared Drop-Vault Desktop ViewModel & VWP Blob RPC Dispatcher implementation. */
#include "core/rosie_vault_ui.h"

#include "core/rosie_chat_store.h"
#include "core/rosie_embedder.h"

#include <stdio.h>
#include <stdlib.h>
#include <string.h>

void rosie_dv_ui_init(RosieVaultUiModel *m) {
    if (!m) return;
    memset(m, 0, sizeof(*m));
    m->active_tab   = ROSIE_VUI_TAB_ALL;
    m->selected_idx = -1;
}

const char *rosie_dv_ui_index_label(int index_state) {
    switch (index_state) {
    case ROSIE_VINDEX_READY_LEXICAL:    return "Indexed";
    case ROSIE_VINDEX_READY_SEMANTIC:   return "Indexed · Semantic";
    case ROSIE_VINDEX_READY_CONTEXTUAL: return "Indexed · Contextual";
    case ROSIE_VINDEX_METADATA_ONLY:    return "Stored";
    case ROSIE_VINDEX_FAILED:           return "Needs retry";
    default:                            return "Indexing…";
    }
}

void rosie_dv_ui_format_size(uint64_t bytes, char out[32]) {
    if (!out) return;
    if (bytes < 1024u) {
        snprintf(out, 32u, "%llu B", (unsigned long long)bytes);
    } else if (bytes < 1024u * 1024u) {
        snprintf(out, 32u, "%.1f KB", (double)bytes / 1024.0);
    } else {
        snprintf(out, 32u, "%.1f MB", (double)bytes / (1024.0 * 1024.0));
    }
}

void rosie_dv_ui_refresh_hybrid(RosieVaultUiModel *m,
                                RosieVaultStore *vs,
                                const RosieAuthzCtx *authz,
                                const RosieEmbedder *embedder_opt) {
    if (!m || !vs || !authz) return;
    bool trashed = (m->active_tab == ROSIE_VUI_TAB_TRASH);
    const char *scope = (m->active_tab == ROSIE_VUI_TAB_PRIVATE) ? "private"
                      : (m->active_tab == ROSIE_VUI_TAB_SHARED ? "shared" : "all");

    m->file_count = rosie_vault_list_files(vs, authz, scope, trashed, m->files, ROSIE_ARRAY_LEN(m->files));
    if (m->search_query[0] && !trashed) {
        /* Keep only files matching filename/rel_path or Hybrid FTS5+Semantic search hits. */
        RosieVaultSearchHit hits[32];
        size_t nh = rosie_vault_search(vs, authz, embedder_opt, m->search_query, scope, NULL, hits, 32u);
        size_t w = 0u;
        for (size_t i = 0u; i < m->file_count; i++) {
            bool match = rosie_str_contains_ci(m->files[i].title, m->search_query) ||
                         rosie_str_contains_ci(m->files[i].rel_path, m->search_query);
            for (size_t h = 0u; !match && h < nh; h++) {
                if (strcmp(hits[h].file_id, m->files[i].file_id) == 0) match = true;
            }
            if (match) {
                if (w != i) m->files[w] = m->files[i];
                w++;
            }
        }
        m->file_count = w;
    }

    if (m->file_count == 0u) {
        m->selected_idx = -1;
        snprintf(m->status_line, sizeof(m->status_line), "%s",
                 trashed ? "Trash is empty" : "No files in Drop-Vault yet");
    } else {
        if (m->selected_idx < 0 || (size_t)m->selected_idx >= m->file_count) m->selected_idx = 0;
        snprintf(m->status_line, sizeof(m->status_line), "%zu %s",
                 m->file_count, m->file_count == 1u ? "file" : "files");
    }
}

void rosie_dv_ui_refresh(RosieVaultUiModel *m,
                         RosieVaultStore *vs,
                         const RosieAuthzCtx *authz) {
    rosie_dv_ui_refresh_hybrid(m, vs, authz, NULL);
}

void rosie_dv_ui_format_db_status(const RosieDbStats *st, char *out, size_t cap) {
    if (!out || cap == 0u) return;
    if (!st || !st->healthy) {
        rosie_strlcpy(out, "SQLite offline", cap);
        return;
    }
    snprintf(out, cap, "v%u \xC2\xB7 %u files \xC2\xB7 %u facts \xC2\xB7 %u links",
             st->schema_version, st->vault_files, st->memory_facts, st->kg_edges);
}

bool rosie_dv_ui_load_knowledge(RosieDb *db,
                                const RosieAuthzCtx *authz,
                                RosieKnowledgeSnap *out) {
    if (!out) return false;
    memset(out, 0, sizeof(*out));
    if (!db || !db->handle || !authz) return false;
    if (!rosie_db_get_stats(db, &out->stats)) return false;
    out->fact_count = rosie_memdb_list_facts(db, authz, out->facts, ROSIE_ARRAY_LEN(out->facts));
    out->edge_count = rosie_memdb_kg_query(db, authz, NULL, out->edges, ROSIE_ARRAY_LEN(out->edges));
    return true;
}

bool rosie_vault_ingest_local_file(RosieVaultStore *vs,
                                   const RosieAuthzCtx *authz,
                                   const char *src_path,
                                   const char *scope,
                                   const char *link_kind_opt,
                                   const char *link_id_opt,
                                   char file_id_out[40],
                                   char err_out[192]) {
    if (file_id_out) file_id_out[0] = '\0';
    if (err_out) err_out[0] = '\0';
    if (!vs || !authz || !src_path || !*src_path) {
        if (err_out) rosie_strlcpy(err_out, "Invalid source path", 192u);
        return false;
    }
    FILE *fp = fopen(src_path, "rb");
    if (!fp) {
        if (err_out) rosie_strlcpy(err_out, "Unable to open source file", 192u);
        return false;
    }
    if (fseek(fp, 0, SEEK_END) != 0) {
        fclose(fp);
        if (err_out) rosie_strlcpy(err_out, "Unable to seek source file", 192u);
        return false;
    }
    long fsz = ftell(fp);
    const uint64_t k_max_local_bytes = 128ull * 1024ull * 1024ull;
    if (fsz < 0 || (uint64_t)fsz > k_max_local_bytes) {
        fclose(fp);
        if (err_out) rosie_strlcpy(err_out, "File exceeds Drop-Vault size limit", 192u);
        return false;
    }
    rewind(fp);

    size_t len = (size_t)fsz;
    uint8_t *buf = (uint8_t *)malloc(len > 0u ? len : 1u);
    if (!buf) {
        fclose(fp);
        if (err_out) rosie_strlcpy(err_out, "Out of memory", 192u);
        return false;
    }
    if (len > 0u && fread(buf, 1u, len, fp) != len) {
        free(buf);
        fclose(fp);
        if (err_out) rosie_strlcpy(err_out, "Short read on source file", 192u);
        return false;
    }
    fclose(fp);

    const char *base = src_path;
    for (const char *p = src_path; *p; p++) {
        if (*p == '/' || *p == '\\') base = p + 1;
    }
    if (!*base) base = "document.bin";

    bool ok = rosie_vault_ingest_bytes(vs, authz,
                                       (scope && *scope) ? scope : "private",
                                       base, NULL, buf, len, -1,
                                       link_kind_opt, link_id_opt,
                                       file_id_out, err_out);
    free(buf);
    if (ok) (void)rosie_vault_drain_jobs(vs, authz, 8u);
    return ok;
}

bool rosie_vault_sync_and_index(RosieDb *shared_db_opt,
                                const char *data_dir,
                                bool encrypt_default,
                                const RosieAuthzCtx *authz,
                                RosieVaultReconcileStats *rec_out,
                                uint32_t *jobs_done_out) {
    if (rec_out) memset(rec_out, 0, sizeof(*rec_out));
    if (jobs_done_out) *jobs_done_out = 0u;
    if (!data_dir || !*data_dir || !authz) return false;

    RosieDb local_db;
    memset(&local_db, 0, sizeof(local_db));
    RosieDb *use_db = shared_db_opt;
    bool own_db = false;
    if (!use_db || !use_db->handle) {
        char *dbp = rosie_db_default_path(data_dir);
        if (!dbp || !rosie_db_open(&local_db, dbp)) {
            free(dbp);
            return false;
        }
        free(dbp);
        use_db = &local_db;
        own_db = true;
    }

    RosieVaultStore vs;
    memset(&vs, 0, sizeof(vs));
    bool ok = rosie_vault_store_open_shared(&vs, data_dir, use_db);
    if (ok) {
        uint8_t vkey[ROSIE_AES256_KEY_BYTES];
        memset(vkey, 0, sizeof(vkey));
        if (rosie_chat_store_load_or_create_key(data_dir, vkey) == 0) {
            rosie_vault_store_set_enc_key(&vs, vkey);
        }
        rosie_secure_zero(vkey, sizeof(vkey));
        rosie_vault_store_set_encrypt_default(&vs, encrypt_default);

        RosieEmbedder emb;
        rosie_embedder_spectral_init(&emb);
        rosie_vault_store_set_embedder(&vs, &emb);
        rosie_vault_store_set_context_summarizer(&vs, rosie_vault_default_context_prefix, NULL);

        ok = rosie_vault_reconcile(&vs, authz, rec_out);
        uint32_t done = rosie_vault_drain_jobs(&vs, authz, 32u);
        if (jobs_done_out) *jobs_done_out = done;
        rosie_vault_store_close(&vs);
    }

    if (own_db) rosie_db_close(&local_db);
    return ok;
}

bool rosie_vault_handle_vwp_blob(RosieVaultStore *vs,
                                 const RosieAuthzCtx *authz,
                                 const VwpVaultBlobReqMsg *req,
                                 VwpVaultBlobRespMsg *resp_out) {
    if (!vs || !authz || !req || !resp_out) return false;
    resp_out->req_id = req->req_id;
    resp_out->op     = req->op;
    resp_out->ok     = false;

    const char *meta = req->meta_json;
    switch ((VwpVaultBlobOp)req->op) {
    case VWP_VBLOB_PUT_INIT: {
        char upload_id[64] = {0}, scope[16] = {0}, rel_path[256] = {0}, mime[96] = {0};
        char sha256[65] = {0}, link_kind[24] = {0}, link_id[96] = {0}, enc_s[16] = {0};
        (void)rosie_json_get_str(meta, "upload_id", upload_id, sizeof(upload_id));
        (void)rosie_json_get_str(meta, "scope", scope, sizeof(scope));
        (void)rosie_json_get_str(meta, "rel_path", rel_path, sizeof(rel_path));
        (void)rosie_json_get_str(meta, "mime", mime, sizeof(mime));
        (void)rosie_json_get_str(meta, "sha256", sha256, sizeof(sha256));
        (void)rosie_json_get_str(meta, "link_kind", link_kind, sizeof(link_kind));
        (void)rosie_json_get_str(meta, "link_id", link_id, sizeof(link_id));
        (void)rosie_json_get_str(meta, "encrypt", enc_s, sizeof(enc_s));
        int enc_ovr = -1;
        if (rosie_str_ieq(enc_s, "true") || strcmp(enc_s, "1") == 0) enc_ovr = 1;
        else if (rosie_str_ieq(enc_s, "false") || strcmp(enc_s, "0") == 0) enc_ovr = 0;

        uint64_t br = 0u;
        bool ok = rosie_vault_put_init(vs, authz, upload_id, scope[0] ? scope : "private",
                                       rel_path, mime, req->total_size, sha256,
                                       enc_ovr, link_kind, link_id, &br);
        resp_out->ok     = ok;
        resp_out->offset = br;
        snprintf(resp_out->meta_json, sizeof(resp_out->meta_json),
                 ok ? "{\"state\":\"OPEN\"}" : "{\"error\":\"Upload init rejected\"}");
        return ok;
    }

    case VWP_VBLOB_PUT_CHUNK: {
        char upload_id[64] = {0};
        (void)rosie_json_get_str(meta, "upload_id", upload_id, sizeof(upload_id));
        uint64_t br = 0u;
        bool ok = rosie_vault_put_chunk(vs, upload_id, req->offset, req->data, req->data_len, &br);
        resp_out->ok     = ok;
        resp_out->offset = br;
        snprintf(resp_out->meta_json, sizeof(resp_out->meta_json),
                 ok ? "{\"state\":\"OPEN\"}" : "{\"error\":\"Chunk rejected (offset/size mismatch)\"}");
        return ok;
    }

    case VWP_VBLOB_PUT_STATUS: {
        char upload_id[64] = {0}, st[16] = {0};
        (void)rosie_json_get_str(meta, "upload_id", upload_id, sizeof(upload_id));
        uint64_t br = 0u;
        bool found = rosie_vault_put_status(vs, upload_id, &br, st);
        resp_out->ok     = found;
        resp_out->offset = br;
        snprintf(resp_out->meta_json, sizeof(resp_out->meta_json),
                 found ? "{\"state\":\"%s\"}" : "{\"error\":\"Unknown upload_id\"}", st);
        return found;
    }

    case VWP_VBLOB_PUT_COMMIT: {
        char upload_id[64] = {0}, file_id[40] = {0}, err[192] = {0};
        (void)rosie_json_get_str(meta, "upload_id", upload_id, sizeof(upload_id));
        bool ok = rosie_vault_put_commit(vs, authz, upload_id, file_id, err);
        if (ok) {
            /* Drain Stage 1 lexical extraction right away so small/medium files are immediately searchable! */
            (void)rosie_vault_drain_jobs(vs, authz, 4u);
        }
        resp_out->ok = ok;
        if (ok) {
            RosieStr jb;
            rosie_str_init(&jb, 128u);
            rosie_str_append(&jb, "{\"file_id\":\"");
            rosie_json_append_escaped(&jb, file_id);
            rosie_str_append(&jb, "\"}");
            rosie_strlcpy(resp_out->meta_json, jb.data ? jb.data : "{}", sizeof(resp_out->meta_json));
            rosie_str_clear(&jb);
        } else {
            RosieStr jb;
            rosie_str_init(&jb, 256u);
            rosie_str_append(&jb, "{\"error\":\"");
            rosie_json_append_escaped(&jb, err[0] ? err : "Commit failed");
            rosie_str_append(&jb, "\"}");
            rosie_strlcpy(resp_out->meta_json, jb.data ? jb.data : "{}", sizeof(resp_out->meta_json));
            rosie_str_clear(&jb);
        }
        return ok;
    }

    case VWP_VBLOB_PUT_ABORT: {
        char upload_id[64] = {0};
        (void)rosie_json_get_str(meta, "upload_id", upload_id, sizeof(upload_id));
        bool ok = rosie_vault_put_abort(vs, upload_id);
        resp_out->ok = ok;
        snprintf(resp_out->meta_json, sizeof(resp_out->meta_json), "{\"state\":\"ABORTED\"}");
        return ok;
    }

    case VWP_VBLOB_GET_CHUNK: {
        char file_id[40] = {0};
        (void)rosie_json_get_str(meta, "file_id", file_id, sizeof(file_id));
        size_t cap = (req->total_size > 0u && req->total_size <= 262144u)
                   ? (size_t)req->total_size : 65536u;
        uint8_t *buf = (uint8_t *)malloc(cap);
        if (!buf) return false;
        size_t n_read = 0u;
        uint64_t total_sz = 0u;
        bool ok = rosie_vault_get_chunk(vs, authz, file_id, req->offset, buf, cap, &n_read, &total_sz);
        if (!ok) {
            free(buf);
            snprintf(resp_out->meta_json, sizeof(resp_out->meta_json), "{\"error\":\"Read failed\"}");
            return false;
        }
        resp_out->ok         = true;
        resp_out->offset     = req->offset + (uint64_t)n_read;
        resp_out->total_size = total_sz;
        resp_out->data       = (n_read > 0u) ? buf : NULL;
        resp_out->data_len   = (uint32_t)n_read;
        if (n_read == 0u) free(buf);
        snprintf(resp_out->meta_json, sizeof(resp_out->meta_json),
                 "{\"eof\":%s}", (req->offset + (uint64_t)n_read >= total_sz) ? "true" : "false");
        return true;
    }

    default:
        snprintf(resp_out->meta_json, sizeof(resp_out->meta_json), "{\"error\":\"Unknown blob op\"}");
        return false;
    }
}

size_t rosie_vault_format_files_json(RosieVaultStore *vs,
                                     const RosieAuthzCtx *authz,
                                     const char *scope_opt,
                                     bool include_trashed,
                                     char *out,
                                     size_t out_cap) {
    if (!out || out_cap < 4u) return 0u;
    rosie_strlcpy(out, "[]", out_cap);
    if (!vs || !authz) return 2u;

    RosieVaultFileRecord recs[64];
    size_t n = rosie_vault_list_files(vs, authz, scope_opt, include_trashed, recs, 64u);

    RosieStr sb;
    rosie_str_init(&sb, 1024u);
    rosie_str_append_char(&sb, '[');
    for (size_t i = 0u; i < n; i++) {
        if (i > 0u) rosie_str_append_char(&sb, ',');
        const RosieVaultFileRecord *r = &recs[i];
        rosie_str_append(&sb, "{\"file_id\":\"");
        rosie_json_append_escaped(&sb, r->file_id);
        rosie_str_append(&sb, "\",\"scope\":\"");
        rosie_json_append_escaped(&sb, r->scope);
        rosie_str_append(&sb, "\",\"rel_path\":\"");
        rosie_json_append_escaped(&sb, r->rel_path);
        rosie_str_append(&sb, "\",\"title\":\"");
        rosie_json_append_escaped(&sb, r->title);
        rosie_str_append(&sb, "\",\"mime\":\"");
        rosie_json_append_escaped(&sb, r->mime);
        rosie_str_append(&sb, "\",\"sha256\":\"");
        rosie_json_append_escaped(&sb, r->sha256);
        rosie_str_append(&sb, "\",\"index_error\":\"");
        rosie_json_append_escaped(&sb, r->index_error);
        rosie_str_append_fmt(&sb,
            "\",\"size_bytes\":%llu,\"encrypted\":%s,\"index_state\":%d,"
            "\"updated_s\":%lld,\"deleted_at\":%lld,\"section_count\":%u,\"link_count\":%u}",
            (unsigned long long)r->size_bytes,
            r->is_encrypted ? "true" : "false",
            r->index_state,
            (long long)r->updated_s,
            (long long)r->deleted_at,
            r->section_count,
            r->link_count);
    }
    rosie_str_append_char(&sb, ']');
    rosie_strlcpy(out, sb.data ? sb.data : "[]", out_cap);
    rosie_str_clear(&sb);
    return strlen(out);
}

bool rosie_vault_format_reader_json(RosieVaultStore *vs,
                                    const RosieAuthzCtx *authz,
                                    const char *file_id,
                                    char *out,
                                    size_t out_cap) {
    if (!vs || !authz || !file_id || !out || out_cap < 16u) return false;
    RosieVaultFileRecord rec;
    if (!rosie_vault_get_file(vs, authz, file_id, &rec)) return false;

    char *md = NULL;
    RosieVaultSectionMeta *secs = NULL;
    size_t n_secs = 0u;
    if (!rosie_vault_read_text(vs, authz, file_id, &md, &secs, &n_secs)) return false;

    RosieEntityLink links[16];
    size_t n_links = rosie_vault_list_file_links(vs, file_id, links, 16u);

    RosieStr sb;
    rosie_str_init(&sb, 2048u);
    rosie_str_append(&sb, "{\"file_id\":\"");
    rosie_json_append_escaped(&sb, rec.file_id);
    rosie_str_append(&sb, "\",\"title\":\"");
    rosie_json_append_escaped(&sb, rec.title);
    rosie_str_append(&sb, "\",\"rel_path\":\"");
    rosie_json_append_escaped(&sb, rec.rel_path);
    rosie_str_append(&sb, "\",\"mime\":\"");
    rosie_json_append_escaped(&sb, rec.mime);
    rosie_str_append(&sb, "\",\"scope\":\"");
    rosie_json_append_escaped(&sb, rec.scope);
    rosie_str_append_fmt(&sb, "\",\"size_bytes\":%llu,\"encrypted\":%s,\"index_state\":%d,\"markdown\":\"",
                         (unsigned long long)rec.size_bytes,
                         rec.is_encrypted ? "true" : "false",
                         rec.index_state);
    /* Cap inline reader markdown safely within VWP response budget */
    if (md) {
        size_t max_md = (out_cap > 4096u) ? (out_cap - 3072u) / 2u : 1024u;
        if (strlen(md) > max_md) rosie_utf8_truncate_inplace(md, max_md);
        rosie_json_append_escaped(&sb, md);
    }
    rosie_str_append(&sb, "\",\"sections\":[");
    for (size_t i = 0u; i < n_secs; i++) {
        if (i > 0u) rosie_str_append_char(&sb, ',');
        rosie_str_append_fmt(&sb, "{\"id\":%lld,\"parent_ord\":%d,\"ord\":%d,\"level\":%d,\"page\":%d,\"chars\":%u,\"title\":\"",
                             (long long)secs[i].section_id, secs[i].parent_ord, secs[i].ord,
                             secs[i].level, secs[i].page_start, secs[i].char_count);
        rosie_json_append_escaped(&sb, secs[i].title);
        rosie_str_append(&sb, "\"}");
    }
    rosie_str_append(&sb, "],\"links\":[");
    for (size_t i = 0u; i < n_links; i++) {
        if (i > 0u) rosie_str_append_char(&sb, ',');
        rosie_str_append(&sb, "{\"kind\":\"");
        rosie_json_append_escaped(&sb, links[i].src_kind);
        rosie_str_append(&sb, "\",\"id\":\"");
        rosie_json_append_escaped(&sb, links[i].src_id);
        rosie_str_append(&sb, "\",\"relation\":\"");
        rosie_json_append_escaped(&sb, links[i].relation);
        rosie_str_append(&sb, "\"}");
    }
    rosie_str_append(&sb, "]}");

    rosie_strlcpy(out, sb.data ? sb.data : "{}", out_cap);
    rosie_str_clear(&sb);
    free(md);
    free(secs);
    return true;
}
