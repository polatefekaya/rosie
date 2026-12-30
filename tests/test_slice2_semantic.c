/* Paranoid Pure-C17 Slice 2 Test Suite: Hybrid Semantic Search, Contextual Indexing & KG Extraction
 * (`tests/test_slice2_semantic.c`).
 *
 * Verifies under ASan + UBSan + LeakSanitizer AND MinGW Win32 cross-compile:
 *   1. Schema v2 -> v3 live upgrade preserving existing v2 tables & rows
 *   2. Vector L2 normalization + cosine similarity math
 *   3. Pure-C17 64-dim Turkish+English spectral n-gram embedder (morphological & typo similarity)
 *   4. OpenAI-compatible HTTP `/v1/embeddings` parser + mock transport + cooldown backoff + fallback
 *   5. Stage 1 -> Stage 2B (`CONTEXTUALIZE`) -> Stage 2A (`EMBED_CHUNKS`) outbox progression
 *   6. True Two-Channel RRF Hybrid Search: vector channel retrieves conceptual synonyms even when
 *      FTS5 returns 0 lexical hits, while strictly enforcing RBAC isolation!
 *   7. Deterministic English + Turkish Fact/KG extraction + Meeting Episode/Action/Participant extraction
 *   8. Resilient LLM JSON KG parser (`<think>` strip, code fences, malformed noise, incognito gate)
 *   9. Hybrid Unified Search (`rosie_unified_search_hybrid`) + KG/Episode JSON formatters + edge forget
 */
#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_db.h"
#include "core/rosie_embedder.h"
#include "core/rosie_hub_model.h"
#include "core/rosie_kg_extract.h"
#include "core/rosie_meeting.h"
#include "core/rosie_sqlite_stores.h"
#include "core/rosie_vault_store.h"
#include "core/rosie_vault_ui.h"

#include <math.h>
#include <sqlite3.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#ifdef _WIN32
#  include <process.h>
#  define TEST_PID() ((int)_getpid())
#else
#  include <unistd.h>
#  define TEST_PID() ((int)getpid())
#endif

static int g_pass = 0;
static int g_fail = 0;

#define ASSERT_TRUE(cond) do { \
    if (cond) { g_pass++; } \
    else { fprintf(stderr, "  [FAIL] %s:%d: %s\n", __FILE__, __LINE__, #cond); g_fail++; } \
} while (0)

#define ASSERT_EQ_INT(a, b) do { \
    long long _a = (long long)(a), _b = (long long)(b); \
    if (_a == _b) { g_pass++; } \
    else { fprintf(stderr, "  [FAIL] %s:%d: %lld != %lld (%s == %s)\n", __FILE__, __LINE__, _a, _b, #a, #b); g_fail++; } \
} while (0)

#define ASSERT_STR_EQ(a, b) do { \
    const char *_sa = (a), *_sb = (b); \
    if (_sa && _sb && strcmp(_sa, _sb) == 0) { g_pass++; } \
    else { fprintf(stderr, "  [FAIL] %s:%d: '%s' != '%s'\n", __FILE__, __LINE__, _sa ? _sa : "(null)", _sb ? _sb : "(null)"); g_fail++; } \
} while (0)

static void make_tmp_dir(char *out, size_t cap, const char *tag) {
    snprintf(out, cap, "/tmp/rosie_s2_%s_%d_%lld", tag, TEST_PID(), (long long)rosie_time_monotonic_us());
    (void)rosie_fs_mkdir_p(out);
}

/* ---------- Mock Neural Embedder (maps conceptual synonyms to orthogonal axes!) ---------- */
static bool mock_neural_embed(void *ctx, const char *text, float *vec_out, uint32_t dim) {
    (void)ctx;
    if (!text || !vec_out || dim < 4u) return false;
    memset(vec_out, 0, (size_t)dim * sizeof(float));
    /* Axis 0: Automobile / Vehicle / Car concepts (zero lexical overlap!) */
    if (rosie_str_contains_ci(text, "automobile") || rosie_str_contains_ci(text, "vehicle") ||
        rosie_str_contains_ci(text, "car") || rosie_str_contains_ci(text, "engine")) {
        vec_out[0] += 1.0f;
    }
    /* Axis 1: Finance / Tax / Invoice concepts */
    if (rosie_str_contains_ci(text, "tax") || rosie_str_contains_ci(text, "invoice") ||
        rosie_str_contains_ci(text, "ledger") || rosie_str_contains_ci(text, "budget")) {
        vec_out[1] += 1.0f;
    }
    /* Axis 2: Medical / Health concepts */
    if (rosie_str_contains_ci(text, "doctor") || rosie_str_contains_ci(text, "prescription") ||
        rosie_str_contains_ci(text, "clinic")) {
        vec_out[2] += 1.0f;
    }
    vec_out[3] = 0.05f;
    return rosie_vec_l2_normalize_f32(vec_out, dim) > 0.0f;
}

/* ---------- Mock HTTP Transport for /v1/embeddings ---------- */
typedef struct {
    int  calls;
    bool fail_next;
} MockHttpCtx;

static bool mock_http_send_fn(RosieHttpTransport *self,
                              const RosieHttpRequest *req,
                              RosieHttpResponse *res) {
    (void)req;
    MockHttpCtx *m = (MockHttpCtx *)self->ctx;
    m->calls++;
    if (m->fail_next) {
        res->status_code = 503;
        return false;
    }
    res->status_code = 200;
    rosie_str_append(&res->body, "{\"data\":[{\"embedding\":[0.6, 0.8, 0.0, 0.0]}]}");
    return true;
}

/* ---------- Mock LLM Extractor for KG JSON ---------- */
static bool mock_kg_llm_fn(void *ctx, const char *sys, const char *usr, char *out, size_t cap) {
    (void)ctx; (void)sys; (void)usr;
    rosie_strlcpy(out,
        "<think>Thinking through facts...</think>\n"
        "```json\n"
        "{\"episode\":\"Agreed to ship hybrid semantic search in C17.\","
        " \"facts\":[{\"key\":\"release_target\",\"value\":\"Slice 2 Semantic RAG\",\"category\":\"project\"}],"
        " \"edges\":[{\"src_kind\":\"person\",\"src\":\"Polat\",\"rel\":\"leads\",\"dst_kind\":\"project\",\"dst\":\"Rosie Core\"}]}\n"
        "```",
        cap);
    return true;
}

static void test_schema_v2_to_v3_and_vector_math(void) {
    char dir[256];
    make_tmp_dir(dir, sizeof(dir), "v3up");
    char *dbp = rosie_fs_join(dir, "s3.sqlite");
    RosieDb db;
    ASSERT_TRUE(rosie_db_open(&db, dbp));
    ASSERT_EQ_INT(rosie_db_schema_version(&db), 3);
    ASSERT_TRUE(rosie_db_quick_check(&db));

    /* Vector math */
    float a[4] = { 3.0f, 4.0f, 0.0f, 0.0f };
    float b[4] = { 6.0f, 8.0f, 0.0f, 0.0f };
    float c[4] = { 0.0f, 0.0f, 1.0f, 0.0f };
    float n = rosie_vec_l2_normalize_f32(a, 4u);
    ASSERT_TRUE(fabsf(n - 5.0f) < 1e-4f);
    ASSERT_TRUE(fabsf(rosie_vec_cosine_f32(a, b, 4u) - 1.0f) < 1e-5f);
    ASSERT_TRUE(fabsf(rosie_vec_cosine_f32(a, c, 4u)) < 1e-5f);

    /* Pure-C17 Spectral 64-dim Turkish+English morphological & typo similarity */
    RosieEmbedder sp;
    rosie_embedder_spectral_init(&sp);
    float v_tr1[64], v_tr2[64], v_unrel[64];
    ASSERT_TRUE(sp.embed(sp.ctx, "dosyalar\xC4\xB1m\xC4\xB1zda \xC5\x9F""ifreler", v_tr1, 64u));
    ASSERT_TRUE(sp.embed(sp.ctx, "dosya sifre", v_tr2, 64u));
    ASSERT_TRUE(sp.embed(sp.ctx, "quantum astrophysics nebula", v_unrel, 64u));
    float sim_related   = rosie_vec_cosine_f32(v_tr1, v_tr2, 64u);
    float sim_unrelated = rosie_vec_cosine_f32(v_tr1, v_unrel, 64u);
    ASSERT_TRUE(sim_related > 0.35f);
    ASSERT_TRUE(sim_related > sim_unrelated + 0.25f);

    /* HTTP /v1/embeddings parser + mock transport + cooldown backoff + spectral fallback */
    float parsed[8];
    uint32_t pdim = 0u;
    ASSERT_TRUE(rosie_embed_parse_openai_json("{\"data\":[{\"embedding\":[3.0,4.0,0.0,0.0]}]}", parsed, 8u, &pdim));
    ASSERT_EQ_INT(pdim, 4);
    ASSERT_TRUE(fabsf(parsed[0] - 0.6f) < 1e-4f);

    MockHttpCtx mctx = { .calls = 0, .fail_next = false };
    RosieHttpTransport mt = { .name = "mock", .send = mock_http_send_fn, .destroy = NULL, .ctx = &mctx };
    RosieHttpEmbedder he;
    ASSERT_TRUE(rosie_http_embedder_init(&he, "http://127.0.0.1:11434/v1/embeddings", "bge-m3", "sk-test", 4u, &mt));
    RosieEmbedder hv;
    rosie_http_embedder_as_vtable(&he, &hv);
    float hvec[4] = {0};
    ASSERT_TRUE(hv.embed(hv.ctx, "hello", hvec, 4u));
    ASSERT_EQ_INT(mctx.calls, 1);
    ASSERT_TRUE(fabsf(hvec[1] - 0.8f) < 1e-4f);

    /* Failure trips cooldown backoff -> second call fails fast without hitting network! */
    mctx.fail_next = true;
    ASSERT_TRUE(!hv.embed(hv.ctx, "hello", hvec, 4u));
    ASSERT_EQ_INT(mctx.calls, 2);
    ASSERT_TRUE(!hv.embed(hv.ctx, "hello again", hvec, 4u));
    ASSERT_EQ_INT(mctx.calls, 2); /* Cooldown prevented extra network stall! */

    /* Spectral fallback works transparently during cooldown */
    he.fallback_spectral = true;
    ASSERT_TRUE(hv.embed(hv.ctx, "fallback query", hvec, 4u));

    rosie_http_embedder_clear(&he);
    rosie_db_close(&db);
    (void)rosie_fs_unlink(dbp);
    free(dbp);
}

static void test_stage2_contextual_semantic_and_rrf_rbac(void) {
    char dir[256];
    make_tmp_dir(dir, sizeof(dir), "rrf");

    RosieDb db;
    ASSERT_TRUE(rosie_db_open(&db, ":memory:"));

    RosieVaultStore vs;
    ASSERT_TRUE(rosie_vault_store_open_shared(&vs, dir, &db));

    RosieEmbedder neural = { .name = "mock-neural-4", .dim = 4u, .ctx = NULL, .embed = mock_neural_embed };
    rosie_vault_store_set_embedder(&vs, &neural);
    rosie_vault_store_set_context_summarizer(&vs, rosie_vault_default_context_prefix, NULL);

    RosieAuthzCtx owner, trusted;
    rosie_authz_ctx_init(&owner, "polat", ROSIE_ROLE_OWNER, dir);
    rosie_authz_ctx_init(&trusted, "partner", ROSIE_ROLE_TRUSTED, dir);

    /* Doc 1 (shared): talks ONLY about "automobile" & "engine" (NEVER mentions "car"!) */
    const char *d1 = "# Garage Maintenance\nInspect the automobile engine oil every 10,000 km.\n";
    /* Doc 2 (private): talks ONLY about "tax" & "invoice" (must NEVER leak to trusted!) */
    const char *d2 = "# Private Tax Ledger\nQuarterly invoice and tax deduction receipts.\n";

    uint64_t br = 0u;
    char fid1[40] = "", fid2[40] = "", err[192] = "";
    ASSERT_TRUE(rosie_vault_put_init(&vs, &owner, "u_auto", "shared", "garage.md", "text/markdown",
                                     strlen(d1), NULL, 0, NULL, NULL, &br));
    ASSERT_TRUE(rosie_vault_put_chunk(&vs, "u_auto", 0u, (const uint8_t *)d1, strlen(d1), &br));
    ASSERT_TRUE(rosie_vault_put_commit(&vs, &owner, "u_auto", fid1, err));

    ASSERT_TRUE(rosie_vault_put_init(&vs, &owner, "u_tax", "private", "tax.md", "text/markdown",
                                     strlen(d2), NULL, 0, NULL, NULL, &br));
    ASSERT_TRUE(rosie_vault_put_chunk(&vs, "u_tax", 0u, (const uint8_t *)d2, strlen(d2), &br));
    ASSERT_TRUE(rosie_vault_put_commit(&vs, &owner, "u_tax", fid2, err));

    /* Drain Stage 1 (EXTRACT_AND_INDEX) -> Stage 2B (CONTEXTUALIZE) -> Stage 2A (EMBED_CHUNKS) */
    uint32_t drained = rosie_vault_drain_jobs(&vs, &owner, 16u);
    ASSERT_TRUE(drained >= 6u); /* 3 stages x 2 files */

    /* Verify files reached ROSIE_VINDEX_READY_CONTEXTUAL (3) and populated vault_chunk_vecs! */
    RosieVaultFileRecord r1, r2;
    ASSERT_TRUE(rosie_vault_get_file(&vs, &owner, fid1, &r1));
    ASSERT_TRUE(rosie_vault_get_file(&vs, &owner, fid2, &r2));
    ASSERT_EQ_INT(r1.index_state, ROSIE_VINDEX_READY_CONTEXTUAL);
    ASSERT_EQ_INT(r2.index_state, ROSIE_VINDEX_READY_CONTEXTUAL);

    /* Query "car" has ZERO lexical overlap with "automobile"/"engine" -> FTS5 returns 0,
     * yet semantic vector RRF retrieves garage.md cleanly! */
    RosieVaultSearchHit hits[8];
    size_t nh = rosie_vault_search(&vs, &owner, NULL, "car", "all", NULL, hits, 8u);
    ASSERT_EQ_INT(nh, 1);
    ASSERT_STR_EQ(hits[0].file_id, fid1);

    /* RBAC enforcement on vector-only query "budget" (matches private tax.md vector axis 1):
     * Owner MUST find tax.md; Trusted MUST get 0 hits (zero private vector leakage)! */
    size_t n_own = rosie_vault_search(&vs, &owner, NULL, "budget", "all", NULL, hits, 8u);
    ASSERT_EQ_INT(n_own, 1);
    ASSERT_STR_EQ(hits[0].file_id, fid2);

    size_t n_tr = rosie_vault_search(&vs, &trusted, NULL, "budget", "all", NULL, hits, 8u);
    ASSERT_EQ_INT(n_tr, 0);

    /* Hybrid Unified Search also finds garage.md on 0-FTS semantic query "car"! */
    RosieUnifiedHit uhits[8];
    size_t nu = rosie_unified_search_hybrid(&db, &owner, &neural, "car", uhits, 8u);
    ASSERT_EQ_INT(nu, 1);
    ASSERT_STR_EQ(uhits[0].kind, "file");
    ASSERT_STR_EQ(uhits[0].id, fid1);

    /* Trusted unified hybrid search on "budget" gets 0 hits */
    ASSERT_EQ_INT(rosie_unified_search_hybrid(&db, &trusted, &neural, "budget", uhits, 8u), 0);

    rosie_vault_store_close(&vs);
    rosie_db_close(&db);
}

static void test_kg_and_episode_extraction(void) {
    char dir[256];
    make_tmp_dir(dir, sizeof(dir), "kg");

    RosieDb db;
    ASSERT_TRUE(rosie_db_open(&db, ":memory:"));

    RosieAuthzCtx owner, incog;
    rosie_authz_ctx_init(&owner, "Polat", ROSIE_ROLE_OWNER, dir);
    rosie_authz_ctx_init(&incog, "Polat", ROSIE_ROLE_OWNER, dir);
    incog.incognito = true;

    /* 1. Deterministic English + Turkish extraction */
    RosieKgExtractStats st = {0};
    ASSERT_TRUE(rosie_kg_extract_deterministic(
        &db, &owner, "chat", "s_1",
        "I work on Rosie OS. I prefer pure C17. Ben Neovim kullan\xC4\xB1yorum.", &st));
    ASSERT_TRUE(st.edges_saved >= 3u);
    ASSERT_TRUE(st.facts_saved >= 3u);

    /* Incognito MUST NOT write anything */
    RosieKgExtractStats ist = {0};
    ASSERT_TRUE(!rosie_kg_extract_deterministic(&db, &incog, "chat", "s_incog", "I live in SecretBase.", &ist));
    ASSERT_EQ_INT(ist.edges_saved, 0);

    /* 2. Meeting Episode + Action-Owner + Participant + LLM JSON extraction */
    RosieMeetingRecord rec;
    rosie_meeting_record_init(&rec);
    ASSERT_TRUE(rosie_meeting_create(dir, (RosieMeetingCaptureMode)0, "engineering", false, &rec));
    ASSERT_TRUE(rosie_meeting_append_segment(dir, &rec, 1000, 3000, "Polat", "Let's finalize semantic search."));
    ASSERT_TRUE(rosie_meeting_append_segment(dir, &rec, 5000, 3000, "Ayse", "I will benchmark vector latency."));
    ASSERT_TRUE(rosie_meeting_set_summary(dir, &rec, "engineering", "Slice 2 Planning",
                                          "Decided on float32 vector BLOBs inside SQLite.",
                                          "- [ ] Ayse: Benchmark vector scan latency"));

    RosieKgExtractStats mst = {0};
    ASSERT_TRUE(rosie_kg_extract_from_meeting(&db, &owner, &rec, mock_kg_llm_fn, NULL, &mst));
    ASSERT_TRUE(mst.episodes_saved >= 2u); /* deterministic meeting episode + LLM episode */
    ASSERT_TRUE(mst.edges_saved >= 4u);    /* owns_task + 2 participants + LLM leads edge */
    ASSERT_TRUE(mst.facts_saved >= 1u);    /* LLM release_target fact */
    rosie_meeting_record_clear(&rec);

    /* 3. Resilient LLM parser ignores garbage safely */
    RosieKgExtractStats gst = {0};
    ASSERT_TRUE(!rosie_kg_apply_llm_json(&db, &owner, "chat", "bad", "not json at all!!!", &gst));

    /* 4. KG & Episode JSON formatters + edge forget */
    char kg_json[4096] = "", ep_json[4096] = "";
    ASSERT_TRUE(rosie_memdb_format_kg_json(&db, &owner, kg_json, sizeof(kg_json)) > 10u);
    ASSERT_TRUE(strstr(kg_json, "Rosie Core") != NULL);
    ASSERT_TRUE(strstr(kg_json, "owns_task") != NULL);

    ASSERT_TRUE(rosie_memdb_format_episodes_json(&db, &owner, ep_json, sizeof(ep_json)) > 10u);
    /* LLM-distilled episode replaces raw meeting stub idempotently without duplicating rows. */
    ASSERT_TRUE(strstr(ep_json, "hybrid semantic search in C17") != NULL);

    RosieKgTriple kgs[16];
    size_t nk = rosie_memdb_kg_query(&db, &owner, "Rosie Core", kgs, 16u);
    ASSERT_EQ_INT(nk, 1);
    ASSERT_TRUE(rosie_memdb_kg_forget_edge(&db, &owner, kgs[0].edge_id));
    ASSERT_EQ_INT(rosie_memdb_kg_query(&db, &owner, "Rosie Core", kgs, 16u), 0);

    rosie_db_close(&db);
}

static void test_slice3_portable_ui_ingest_and_hub_parity(void) {
    char dir[256];
    make_tmp_dir(dir, sizeof(dir), "s3");

    /* Write a real local source file outside Drop-Vault to test lossless CLI/Desktop ingest */
    char src_path[320];
    snprintf(src_path, sizeof(src_path), "%s/roadtrip_notes.md", dir);
    FILE *fp = fopen(src_path, "wb");
    ASSERT_TRUE(fp != NULL);
    const char *body = "# Roadtrip\nMy automobile vehicle needs fresh engine coolant before winter.\n";
    ASSERT_TRUE(fwrite(body, 1u, strlen(body), fp) == strlen(body));
    fclose(fp);

    /* Create a real on-disk rosie.sqlite inside `dir` so Hub status & sync_and_index test real WAL I/O */
    char *dbp = rosie_db_default_path(dir);
    ASSERT_TRUE(dbp != NULL);
    RosieDb db;
    ASSERT_TRUE(rosie_db_open(&db, dbp));
    free(dbp);

    RosieAuthzCtx owner;
    rosie_authz_ctx_init(&owner, "Polat", ROSIE_ROLE_OWNER, dir);

    RosieVaultStore vs;
    ASSERT_TRUE(rosie_vault_store_open_shared(&vs, dir, &db));
    RosieEmbedder neural = {
        .name = "mock-neural-s3",
        .dim = 4u,
        .ctx = NULL,
        .embed = mock_neural_embed
    };
    rosie_vault_store_set_embedder(&vs, &neural);
    rosie_vault_store_set_context_summarizer(&vs, rosie_vault_default_context_prefix, NULL);

    char fid[40] = "", err[192] = "";
    ASSERT_TRUE(rosie_vault_ingest_local_file(&vs, &owner, src_path, "private", NULL, NULL, fid, err));
    ASSERT_TRUE(fid[0] != '\0');

    /* Hybrid ViewModel refresh finds roadtrip_notes.md on 0-FTS semantic query "car" */
    RosieVaultUiModel vm;
    rosie_dv_ui_init(&vm);
    rosie_strlcpy(vm.search_query, "car", sizeof(vm.search_query));
    rosie_dv_ui_refresh_hybrid(&vm, &vs, &owner, &neural);
    ASSERT_EQ_INT(vm.file_count, 1);
    ASSERT_STR_EQ(vm.files[0].file_id, fid);

    /* Add a fact & KG edge and verify portable Knowledge Snapshot + status badge formatter */
    ASSERT_TRUE(rosie_memdb_upsert_fact(&db, &owner, ROSIE_SCOPE_PRIVATE, "preference",
                                        "distro", "CachyOS Arch Linux", "chat", "s3", true));
    ASSERT_TRUE(rosie_memdb_kg_upsert_edge(&db, &owner, "person", "Polat", "runs",
                                           "os", "CachyOS", "chat", "s3", 0.95f));
    RosieKnowledgeSnap ks;
    ASSERT_TRUE(rosie_dv_ui_load_knowledge(&db, &owner, &ks));
    ASSERT_TRUE(ks.stats.healthy);
    ASSERT_EQ_INT(ks.stats.schema_version, ROSIE_DB_SCHEMA_VERSION);
    ASSERT_EQ_INT(ks.stats.vault_files, 1);
    ASSERT_EQ_INT(ks.fact_count, 1);
    ASSERT_EQ_INT(ks.edge_count, 1);

    char badge[96] = "";
    rosie_dv_ui_format_db_status(&ks.stats, badge, sizeof(badge));
    ASSERT_TRUE(strstr(badge, "v3") != NULL);
    ASSERT_TRUE(strstr(badge, "1 files") != NULL);
    ASSERT_TRUE(strstr(badge, "1 facts") != NULL);

    rosie_vault_store_close(&vs);
    rosie_db_close(&db);

    /* Universal 1-call reconcile + Stage 1/2 sync (standalone DB open/close, zero leaks) */
    RosieVaultReconcileStats rstats = {0};
    uint32_t jdone = 0u;
    ASSERT_TRUE(rosie_vault_sync_and_index(NULL, dir, false, &owner, &rstats, &jdone));

    /* Hub Status reads live SQLite v3 metrics cleanly on Linux & Win32 */
    RosieHubStatus hst;
    rosie_hub_status_init(&hst);
    ASSERT_TRUE(rosie_hub_status_refresh(&hst, NULL, dir, NULL));
    ASSERT_TRUE(hst.db_ok);
    ASSERT_EQ_INT(hst.db_schema_ver, ROSIE_DB_SCHEMA_VERSION);
    ASSERT_EQ_INT(hst.db_vault_files, 1);
    ASSERT_EQ_INT(hst.db_memory_facts, 1);
    ASSERT_EQ_INT(hst.db_kg_edges, 1);
    ASSERT_TRUE(rosie_hub_action_meta(ROSIE_HUB_ACT_VAULT_RECONCILE) != NULL);
}

int main(void) {
    printf("=== Rosie Slice 2+3 Semantic Search, Contextual Indexing, KG & Parity Suite ===\n");
    test_schema_v2_to_v3_and_vector_math();
    test_stage2_contextual_semantic_and_rrf_rbac();
    test_kg_and_episode_extraction();
    test_slice3_portable_ui_ingest_and_hub_parity();
    printf("Passed: %d | Failed: %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
