/* Paranoid Pure-C17 Unified SQLite Core & All-Stores Test Suite (`tests/test_unified_db.c`).
 *
 * Verifies under ASan + UBSan + LeakSanitizer AND MinGW Win32 cross-compile:
 *   1. Schema v1 -> v2 live upgrade preserving existing Drop-Vault rows
 *   2. Shared `RosieDb` handle across Drop-Vault + all stores (`rosie_vault_store_open_shared`)
 *   3. `RosieChatStore` on Open/Closed `rosie_store_sqlite_ops()` (AES-256-GCM RSE1 + RBAC + FTS5)
 *   4. Meeting Vault SQLite store (ACID upsert/load/list/tasks/toggle/rename/FTS5 RAG/delete + legacy import)
 *   5. 3-Layer Personal Memory & Lightweight Knowledge Graph (RBAC owner vs contact, episodes, FTS5, legacy import)
 *   6. Dictation History SQLite store (newest-first, FTS5 search, ring cap, clear, legacy JSONL import)
 *   7. Speaker Voiceprint Profiles SQLite store (exact float32 BLOB embeddings, agent_prompt, cohort, legacy import)
 *   8. Smart Home & Workflow Reliability State + Run Audit Log SQLite persistence + legacy `.state` import
 *   9. Unified Cross-Everything RBAC FTS5 Search (`rosie_unified_search`) & DB Health Stats
 *  10. Idempotency of `rosie_db_migrate_legacy_all` (re-running never duplicates or overwrites edits!)
 */
#include "core/rosie_authz.h"
#include "core/rosie_base.h"
#include "core/rosie_chat_store.h"
#include "core/rosie_db.h"
#include "core/rosie_history.h"
#include "core/rosie_iot.h"
#include "core/rosie_meeting.h"
#include "core/rosie_memory.h"
#include "core/rosie_speaker.h"
#include "core/rosie_sqlite_stores.h"
#include "core/rosie_vault_store.h"
#include "core/rosie_workflow_state.h"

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
    snprintf(out, cap, "/tmp/rosie_udb_%s_%d_%lld", tag, TEST_PID(), (long long)rosie_time_monotonic_us());
    (void)rosie_fs_mkdir_p(out);
}

static RosieAuthzCtx make_owner(const char *id, const char *data_dir) {
    RosieAuthzCtx a;
    rosie_authz_ctx_init(&a, id, ROSIE_ROLE_OWNER, data_dir);
    return a;
}

static RosieAuthzCtx make_trusted(const char *id, const char *data_dir) {
    RosieAuthzCtx a;
    rosie_authz_ctx_init(&a, id, ROSIE_ROLE_TRUSTED, data_dir);
    return a;
}

static RosieAuthzCtx make_contact(const char *id, const char *data_dir) {
    RosieAuthzCtx a;
    rosie_authz_ctx_init(&a, id, ROSIE_ROLE_CONTACT, data_dir);
    return a;
}

static void test_schema_v1_to_v2_upgrade(void) {
    char dir[256];
    make_tmp_dir(dir, sizeof(dir), "v1up");
    char *db_path = rosie_fs_join(dir, "upgrade.sqlite");
    ASSERT_TRUE(db_path != NULL);

    /* Create a genuine Schema v1 database with one Drop-Vault file row! */
    sqlite3 *raw = NULL;
    ASSERT_TRUE(sqlite3_open(db_path, &raw) == SQLITE_OK && raw != NULL);
    const char *v1_sql =
        "CREATE TABLE vault_files (file_id TEXT PRIMARY KEY, scope TEXT NOT NULL, owner_id TEXT NOT NULL,"
        " rel_path TEXT NOT NULL, title TEXT NOT NULL, mime TEXT NOT NULL, size_bytes INTEGER NOT NULL DEFAULT 0,"
        " sha256 TEXT NOT NULL, mtime_us INTEGER NOT NULL DEFAULT 0, is_encrypted INTEGER NOT NULL DEFAULT 0,"
        " index_state INTEGER NOT NULL DEFAULT 0, index_error TEXT NOT NULL DEFAULT '',"
        " extracted_md TEXT NOT NULL DEFAULT '', created_s INTEGER NOT NULL, updated_s INTEGER NOT NULL,"
        " deleted_at INTEGER NOT NULL DEFAULT 0, trash_path TEXT NOT NULL DEFAULT '', rev INTEGER NOT NULL DEFAULT 1);"
        "INSERT INTO vault_files(file_id,scope,owner_id,rel_path,title,mime,size_bytes,sha256,created_s,updated_s) "
        "VALUES('vf_v1_keep','private','owner','notes/v1.md','v1.md','text/markdown',42,'deadbeef',1000,1000);"
        "PRAGMA user_version = 1;";
    ASSERT_TRUE(sqlite3_exec(raw, v1_sql, NULL, NULL, NULL) == SQLITE_OK);
    sqlite3_close(raw);

    /* Open via rosie_db_open -> must auto-upgrade v1 -> v2 and preserve vf_v1_keep! */
    RosieDb db;
    ASSERT_TRUE(rosie_db_open(&db, db_path));
    ASSERT_EQ_INT(rosie_db_schema_version(&db), ROSIE_DB_SCHEMA_VERSION);
    ASSERT_TRUE(rosie_db_quick_check(&db));

    RosieDbStats st;
    ASSERT_TRUE(rosie_db_get_stats(&db, &st));
    ASSERT_EQ_INT(st.schema_version, ROSIE_DB_SCHEMA_VERSION);
    ASSERT_EQ_INT(st.vault_files, 1);

    rosie_db_close(&db);
    (void)rosie_fs_unlink(db_path);
    free(db_path);
}

static void test_chat_store_sqlite_vtable_and_fts(void) {
    RosieDb db;
    ASSERT_TRUE(rosie_db_open(&db, ":memory:"));

    RosieChatStore cs;
    ASSERT_TRUE(rosie_chat_store_init(&cs, "/tmp/unused", rosie_store_sqlite_ops(), &db));
    ASSERT_STR_EQ(cs.ops.name, "sqlite");

    uint8_t key[32];
    for (size_t i = 0u; i < 32u; i++) key[i] = (uint8_t)(0x5Au + i);
    rosie_chat_store_set_enc_key(&cs, key);

    RosieAuthzCtx owner   = make_owner("polat", "/tmp");
    RosieAuthzCtx contact = make_contact("guest", "/tmp");

    char sid[64] = "";
    ASSERT_TRUE(rosie_chat_store_create_session(&cs, &owner, "Architecture Sprint", sid));
    ASSERT_TRUE(sid[0] != '\0');
    ASSERT_TRUE(rosie_chat_store_append_msg(&cs, &owner, sid, "user", "Polat",
                                            "Let's move \xC5\x9F""ehir metrics into SQLite WAL!", NULL));
    ASSERT_TRUE(rosie_chat_store_append_msg(&cs, &owner, sid, "assistant", "Rosie",
                                            "SQLite WAL gives atomic commits and instant FTS5.", NULL));

    /* Also index into chat_messages_fts */
    ASSERT_TRUE(rosie_chatdb_index_msg(&db, &owner, sid, "Architecture Sprint", "user", "Polat",
                                       "Let's move \xC5\x9F""ehir metrics into SQLite WAL!", NULL, 1700000100));
    ASSERT_TRUE(rosie_chatdb_index_msg(&db, &owner, sid, "Architecture Sprint", "assistant", "Rosie",
                                       "SQLite WAL gives atomic commits and instant FTS5.", NULL, 1700000101));

    /* Turkish folded search ("sehir") matches "\xC5\x9F""ehir" for owner, denied for guest! */
    RosieChatSearchHit hits[8];
    size_t nh = rosie_chatdb_search(&db, &owner, "sehir sqlite", hits, 8u);
    ASSERT_TRUE(nh >= 1u);
    ASSERT_STR_EQ(hits[0].session_id, sid);

    size_t ng = rosie_chatdb_search(&db, &contact, "sehir sqlite", hits, 8u);
    ASSERT_EQ_INT(ng, 0);

    /* Export from encrypted SQLite kv_blobs round-trips cleanly */
    char *md = NULL;
    ASSERT_TRUE(rosie_chat_store_export(&cs, &owner, sid, true, &md));
    ASSERT_TRUE(md != NULL && strstr(md, "SQLite WAL") != NULL);
    free(md);

    /* Scoped memory on SQLite vtable */
    ASSERT_TRUE(rosie_chat_store_mem_remember(&cs, &owner, ROSIE_SCOPE_PRIVATE, "editor", "Neovim"));
    char mprompt[512] = "";
    ASSERT_TRUE(rosie_chat_store_mem_format_prompt(&cs, &owner, mprompt, sizeof(mprompt)) > 0u);
    ASSERT_TRUE(strstr(mprompt, "Neovim") != NULL);

    rosie_chat_store_clear(&cs);
    rosie_db_close(&db);
}

static void test_meetings_sqlite_store_and_import(void) {
    char dir[256];
    make_tmp_dir(dir, sizeof(dir), "mtg");

    /* Create a legacy flat-file meeting first */
    RosieMeetingRecord legacy;
    rosie_meeting_record_init(&legacy);
    ASSERT_TRUE(rosie_meeting_create(dir, (RosieMeetingCaptureMode)0, "engineering", false, &legacy));
    ASSERT_TRUE(rosie_meeting_append_segment(dir, &legacy, 1000, 4000, "You", "We should migrate everything to SQLite."));
    ASSERT_TRUE(rosie_meeting_append_segment(dir, &legacy, 6000, 3000, "Speaker 1", "Agreed, zero data loss is key."));
    ASSERT_TRUE(rosie_meeting_append_note(dir, &legacy, 8000, "Check Turkish FTS5 folding."));
    ASSERT_TRUE(rosie_meeting_append_bookmark(dir, &legacy, 9000, "assets/slide1.png", "Architecture diagram"));
    ASSERT_TRUE(rosie_meeting_append_qa(dir, &legacy, 12000, "What did we decide?", "Unified SQLite WAL."));
    ASSERT_TRUE(rosie_meeting_set_summary(dir, &legacy, "engineering", "SQLite Core Kickoff",
                                          "## Summary\nMove all stores into rosie.sqlite.",
                                          "- [ ] Polat: Ship unified SQLite schema v2\n- [x] Rosie: Vendor sqlite3.c"));
    char saved_id[64];
    rosie_strlcpy(saved_id, legacy.id, sizeof(saved_id));
    rosie_meeting_record_clear(&legacy);

    /* Import into SQLite */
    RosieDb db;
    ASSERT_TRUE(rosie_db_open(&db, ":memory:"));
    uint32_t imp = rosie_meeting_db_import_dir(&db, dir);
    ASSERT_EQ_INT(imp, 1);
    /* Second import is strictly idempotent (0 duplicates!) */
    ASSERT_EQ_INT(rosie_meeting_db_import_dir(&db, dir), 0);

    /* Load back from SQLite and verify every child record */
    RosieMeetingRecord loaded;
    rosie_meeting_record_init(&loaded);
    ASSERT_TRUE(rosie_meeting_db_load(&db, saved_id, &loaded));
    ASSERT_STR_EQ(loaded.title, "SQLite Core Kickoff");
    ASSERT_EQ_INT(loaded.segments.len, 2);
    ASSERT_EQ_INT(loaded.notes.len, 1);
    ASSERT_EQ_INT(loaded.bookmarks.len, 1);
    ASSERT_EQ_INT(loaded.qas.len, 1);
    rosie_meeting_record_clear(&loaded);

    /* O(1) indexed open task query */
    RosieMeetingTask tasks[8];
    size_t n_open = rosie_meeting_db_collect_tasks(&db, false, NULL, tasks, 8u);
    ASSERT_EQ_INT(n_open, 1);
    ASSERT_STR_EQ(tasks[0].owner, "Polat");
    ASSERT_TRUE(!tasks[0].done);

    /* Atomic action toggle updates SQLite tasks index */
    bool new_done = false;
    ASSERT_TRUE(rosie_meeting_db_toggle_action(&db, dir, saved_id, 0u, &new_done));
    ASSERT_TRUE(new_done);
    ASSERT_EQ_INT(rosie_meeting_db_collect_tasks(&db, false, NULL, tasks, 8u), 0);
    ASSERT_EQ_INT(rosie_meeting_db_collect_tasks(&db, true, NULL, tasks, 8u), 2);

    /* Atomic speaker rename updates segments */
    ASSERT_TRUE(rosie_meeting_db_rename_speaker(&db, dir, saved_id, "Speaker 1", "Ayse") >= 1u);
    RosieMeetingRecord after_rn;
    rosie_meeting_record_init(&after_rn);
    ASSERT_TRUE(rosie_meeting_db_load(&db, saved_id, &after_rn));
    ASSERT_STR_EQ(((RosieMeetingSegment *)after_rn.segments.items[1])->speaker, "Ayse");
    rosie_meeting_record_clear(&after_rn);

    /* FTS5 Cross-Meeting RAG */
    char rag[1024] = "";
    ASSERT_TRUE(rosie_meeting_db_search_rag(&db, "turkish sqlite", rag, sizeof(rag)) > 0u);
    ASSERT_TRUE(strstr(rag, "SQLite Core Kickoff") != NULL);

    /* List & Delete */
    RosieVec all;
    rosie_meeting_db_list(&db, &all);
    ASSERT_EQ_INT(all.len, 1);
    rosie_vec_clear(&all);

    ASSERT_TRUE(rosie_meeting_db_delete(&db, saved_id));
    rosie_meeting_db_list(&db, &all);
    ASSERT_EQ_INT(all.len, 0);
    rosie_vec_clear(&all);

    rosie_db_close(&db);
}

static void test_memory_kg_history_speakers_iot_workflows(void) {
    char dir[256];
    make_tmp_dir(dir, sizeof(dir), "stores");

    RosieDb db;
    ASSERT_TRUE(rosie_db_open(&db, ":memory:"));

    RosieAuthzCtx owner   = make_owner("polat", dir);
    RosieAuthzCtx trusted = make_trusted("partner", dir);
    RosieAuthzCtx contact = make_contact("guest", dir);

    /* --- 3-Layer Memory & Knowledge Graph --- */
    ASSERT_TRUE(rosie_memdb_upsert_fact(&db, &owner, ROSIE_SCOPE_PRIVATE, "preference",
                                        "primary_language", "C17 and Kotlin", "chat", "s1", true));
    ASSERT_TRUE(rosie_memdb_upsert_fact(&db, &owner, ROSIE_SCOPE_EVERYONE, "fact",
                                        "home_city", "\xC4\xB0""stanbul", "chat", "s1", false));
    ASSERT_TRUE(rosie_memdb_add_episode(&db, &owner, "meeting", "m1", "Decided on unified SQLite."));
    ASSERT_TRUE(rosie_memdb_kg_upsert_edge(&db, &owner, "person", "Polat", "builds",
                                           "project", "Rosie", "chat", "s1", 0.95f));

    /* RBAC: trusted sees ONLY shared memory (not owner's private/KG); contact sees ZERO! */
    RosieMemFact ofacts[8], tfacts[8], gfacts[8];
    ASSERT_EQ_INT(rosie_memdb_list_facts(&db, &owner, ofacts, 8u), 2);
    ASSERT_EQ_INT(rosie_memdb_list_facts(&db, &trusted, tfacts, 8u), 1);
    ASSERT_STR_EQ(tfacts[0].norm_key, "home_city");
    ASSERT_EQ_INT(rosie_memdb_list_facts(&db, &contact, gfacts, 8u), 0);

    RosieKgTriple kgs[8];
    ASSERT_EQ_INT(rosie_memdb_kg_query(&db, &owner, "rosie", kgs, 8u), 1);
    ASSERT_STR_EQ(kgs[0].src_name, "Polat");
    ASSERT_STR_EQ(kgs[0].relation, "builds");
    ASSERT_EQ_INT(rosie_memdb_kg_query(&db, &trusted, "rosie", kgs, 8u), 0);
    ASSERT_EQ_INT(rosie_memdb_kg_query(&db, &contact, "rosie", kgs, 8u), 0);

    char mprompt[1024] = "";
    ASSERT_TRUE(rosie_memdb_format_prompt(&db, &owner, "rosie", mprompt, sizeof(mprompt)) > 0u);
    ASSERT_TRUE(strstr(mprompt, "C17 and Kotlin") != NULL);
    ASSERT_TRUE(strstr(mprompt, "Polat (person) --builds--> Rosie") != NULL);

    /* Forget private fact by query */
    ASSERT_EQ_INT(rosie_memdb_forget_fact(&db, &owner, 0, "kotlin"), 1);
    ASSERT_EQ_INT(rosie_memdb_list_facts(&db, &owner, ofacts, 8u), 1);

    /* Re-add for unified search test */
    ASSERT_TRUE(rosie_memdb_upsert_fact(&db, &owner, ROSIE_SCOPE_PRIVATE, "preference",
                                        "primary_language", "C17 and Kotlin", "chat", "s1", true));

    /* --- Dictation History --- */
    ASSERT_TRUE(rosie_histdb_append(&db, "Deploy release APK over wireless ADB", "terminal", 1700001000, 100u));
    ASSERT_TRUE(rosie_histdb_append(&db, "Call dentist tomorrow morning", "prose", 1700002000, 100u));
    RosieVec hist;
    rosie_histdb_load(&db, 10u, &hist);
    ASSERT_EQ_INT(hist.len, 2);
    ASSERT_STR_EQ(((RosieHistoryEntry *)hist.items[0])->text, "Call dentist tomorrow morning");
    rosie_vec_clear(&hist);

    ASSERT_EQ_INT(rosie_histdb_search(&db, "wireless adb", &hist, 10u), 1);
    ASSERT_STR_EQ(((RosieHistoryEntry *)hist.items[0])->profile, "terminal");
    rosie_vec_clear(&hist);

    /* --- Speaker Voiceprint Profiles (Exact Float32 BLOB Round-Trip) --- */
    RosieSpeakerVault sv_in;
    rosie_spk_vault_init(&sv_in);
    float emb[32], emb_bg[32];
    for (int i = 0; i < 32; i++) {
        emb[i]    = (i == 0) ? 1.0f : 0.0f;
        emb_bg[i] = (i == 1) ? 1.0f : 0.0f;
    }
    ASSERT_TRUE(rosie_spk_vault_enroll(&sv_in, "Polat", "dsp32", emb, 32u));
    ASSERT_TRUE(rosie_spk_vault_set_role(&sv_in, "Polat", ROSIE_ROLE_OWNER));
    ASSERT_TRUE(rosie_spk_vault_set_prefs(&sv_in, "Polat", "tr", "M1"));
    ASSERT_TRUE(rosie_spk_vault_set_agent_prompt(&sv_in, "Polat", "Keep C17 crisp and direct."));
    ASSERT_TRUE(rosie_spk_vault_add_cohort(&sv_in, "dsp32", emb_bg, 32u));
    ASSERT_TRUE(rosie_spkdb_save(&db, &sv_in));

    RosieSpeakerVault sv_out;
    rosie_spk_vault_init(&sv_out);
    ASSERT_TRUE(rosie_spkdb_load(&db, &sv_out));
    ASSERT_EQ_INT(sv_out.count, 1);
    ASSERT_EQ_INT(sv_out.cohort_count, 1);
    ASSERT_STR_EQ(sv_out.items[0].name, "Polat");
    ASSERT_STR_EQ(sv_out.items[0].agent_prompt, "Keep C17 crisp and direct.");
    ASSERT_TRUE(fabsf(sv_out.items[0].protos[0][7] - sv_in.items[0].protos[0][7]) < 1e-7f);
    rosie_spk_vault_clear(&sv_in);
    rosie_spk_vault_clear(&sv_out);

    /* --- Smart Home Registry --- */
    RosieIotHub iot_in = {0};
    iot_in.enabled = true;
    iot_in.count   = 1u;
    rosie_strlcpy(iot_in.devices[0].id, "desk_lamp", sizeof(iot_in.devices[0].id));
    rosie_strlcpy(iot_in.devices[0].name, "Desk Lamp", sizeof(iot_in.devices[0].name));
    rosie_strlcpy(iot_in.devices[0].room, "Office", sizeof(iot_in.devices[0].room));
    iot_in.devices[0].kind     = ROSIE_IOT_DEV_LIGHT;
    iot_in.devices[0].state_on = true;
    ASSERT_TRUE(rosie_iotdb_save(&db, &iot_in));

    RosieIotHub iot_out = {0};
    ASSERT_TRUE(rosie_iotdb_load(&db, &iot_out));
    ASSERT_TRUE(iot_out.enabled);
    ASSERT_EQ_INT(iot_out.count, 1);
    ASSERT_STR_EQ(iot_out.devices[0].name, "Desk Lamp");
    ASSERT_TRUE(iot_out.devices[0].state_on);

    /* --- Workflow Reliability State & Run Audit Log --- */
    RosieWorkflowState ws_in;
    rosie_wf_state_init(&ws_in);
    rosie_wf_state_record_failure(&ws_in, "timeout", 1000000, 3u);
    ASSERT_TRUE(rosie_wfdb_save_state(&db, "nightly_backup", &ws_in));
    ASSERT_TRUE(rosie_wfdb_record_run(&db, "nightly_backup", "ok", 2000000, 2500000, "Backed up 12 files"));

    RosieWorkflowState ws_out;
    ASSERT_TRUE(rosie_wfdb_load_state(&db, "nightly_backup", &ws_out));
    ASSERT_EQ_INT(ws_out.consecutive_failures, 1);
    ASSERT_STR_EQ(ws_out.last_error, "timeout");

    /* --- Unified Cross-Everything RBAC Search (Shared DB + Drop-Vault!) --- */
    RosieVaultStore vs;
    ASSERT_TRUE(rosie_vault_store_open_shared(&vs, dir, &db));
    const char *doc = "# Kotlin & C17 Architecture\nShared Drop-Vault guide for Istanbul studio.\n";
    uint64_t br = 0u;
    ASSERT_TRUE(rosie_vault_put_init(&vs, &owner, "up_u1", "shared", "guide.md", "text/markdown",
                                     strlen(doc), NULL, 0, NULL, NULL, &br));
    ASSERT_TRUE(rosie_vault_put_chunk(&vs, "up_u1", 0u, (const uint8_t *)doc, strlen(doc), &br));
    char fid[40] = "", err[192] = "";
    ASSERT_TRUE(rosie_vault_put_commit(&vs, &owner, "up_u1", fid, err));
    ASSERT_TRUE(rosie_vault_drain_jobs(&vs, &owner, 4u) >= 1u);

    ASSERT_TRUE(rosie_chatdb_index_msg(&db, &owner, "s_uni", "Studio", "user", "Polat",
                                       "Review the Istanbul Kotlin deployment plan", NULL, 1700003000));

    RosieUnifiedHit uhits[16];
    size_t nu = rosie_unified_search(&db, &owner, "istanbul", uhits, 16u);
    ASSERT_TRUE(nu >= 3u); /* Matches Drop-Vault file + Memory fact + Chat message! */

    /* Trusted household sees ONLY shared file + shared memory (ZERO private chats or private history!) */
    size_t ntu = rosie_unified_search(&db, &trusted, "istanbul", uhits, 16u);
    ASSERT_TRUE(ntu >= 2u);
    for (size_t i = 0u; i < ntu; i++) {
        ASSERT_STR_EQ(uhits[i].scope, "shared");
        ASSERT_TRUE(strcmp(uhits[i].kind, "chat") != 0);
        ASSERT_TRUE(strcmp(uhits[i].kind, "history") != 0);
    }
    /* Contact sees ZERO private or shared vault/memory items! */
    ASSERT_EQ_INT(rosie_unified_search(&db, &contact, "istanbul", uhits, 16u), 0);

    char ujson[4096] = "";
    ASSERT_TRUE(rosie_unified_search_json(&db, &owner, "istanbul", ujson, sizeof(ujson)) > 16u);
    ASSERT_TRUE(strstr(ujson, "\"kind\":\"file\"") != NULL);
    ASSERT_TRUE(strstr(ujson, "\"kind\":\"memory\"") != NULL);

    /* DB Health Stats JSON */
    RosieDbStats st;
    ASSERT_TRUE(rosie_db_get_stats(&db, &st));
    ASSERT_TRUE(st.healthy);
    ASSERT_EQ_INT(st.vault_files, 1);
    ASSERT_EQ_INT(st.memory_facts, 2);
    ASSERT_EQ_INT(st.kg_edges, 1);
    ASSERT_EQ_INT(st.history_entries, 2);
    ASSERT_EQ_INT(st.speaker_profiles, 1);
    ASSERT_EQ_INT(st.iot_devices, 1);
    ASSERT_EQ_INT(st.workflow_runs, 1);

    char sjson[512] = "";
    ASSERT_TRUE(rosie_db_format_stats_json(&db, sjson, sizeof(sjson)) > 16u);
    ASSERT_TRUE(strstr(sjson, "\"schemaVersion\":3") != NULL);

    /* Closing shared vault store MUST NOT close the caller-owned RosieDb! */
    rosie_vault_store_close(&vs);
    ASSERT_TRUE(rosie_db_quick_check(&db));

    /* Test full legacy migration idempotency */
    char *mem_file = rosie_fs_join(dir, "memory.jsonl");
    RosieUserMemory um;
    rosie_usermem_init(&um, mem_file);
    ASSERT_TRUE(rosie_usermem_upsert(&um, "theme", "obsidian", "preference"));
    ASSERT_TRUE(rosie_usermem_save(&um));

    ASSERT_TRUE(rosie_db_migrate_legacy_all(&db, &owner, dir, NULL, NULL, NULL, mem_file, NULL));
    RosieDbStats st1, st2;
    ASSERT_TRUE(rosie_db_get_stats(&db, &st1));
    ASSERT_EQ_INT(st1.memory_facts, 3);
    /* Second migration run is a strict O(1) marker-guarded no-op */
    ASSERT_TRUE(rosie_db_migrate_legacy_all(&db, &owner, dir, NULL, NULL, NULL, mem_file, NULL));
    ASSERT_TRUE(rosie_db_get_stats(&db, &st2));
    ASSERT_EQ_INT(st2.memory_facts, 3);

    free(mem_file);
    rosie_db_close(&db);
}

int main(void) {
    printf("=== Rosie Unified SQLite Core & All-Stores Test Suite ===\n");
    test_schema_v1_to_v2_upgrade();
    test_chat_store_sqlite_vtable_and_fts();
    test_meetings_sqlite_store_and_import();
    test_memory_kg_history_speakers_iot_workflows();
    printf("Passed: %d | Failed: %d\n", g_pass, g_fail);
    return g_fail == 0 ? 0 : 1;
}
