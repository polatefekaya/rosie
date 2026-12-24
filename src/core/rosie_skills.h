/* Pure C17 Semantic Markdown Skills Engine for Rosie (`src/core/rosie_skills.{h,c}`).
 *
 * ZERO GLib / ZERO GTK / ZERO Wayland dependencies — 100% portable across Linux, Windows, macOS.
 *
 * Unlike brittle coordinate macros, Rosie Skills are human-readable Semantic Adaptive Playbooks
 * stored as plain Markdown files with YAML frontmatter in `~/.config/rosie/skills/<slug>.md`:
 *
 *   ---
 *   name: Ask Coding Terminal
 *   triggers:
 *     - ask {app} {message}
 *     - tell {app} {message}
 *   description: Send a prompt to a running coding terminal and read back its reply.
 *   enabled: true
 *   ---
 *   ## Intent
 *   ...
 *   ## Adaptive Steps
 *   1. ...
 *
 * Zero hardcoded coordinates, zero hardcoded workspace numbers, zero app lock-in.
 */
#ifndef ROSIE_CORE_SKILLS_H
#define ROSIE_CORE_SKILLS_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

#ifdef __cplusplus
extern "C" {
#endif

#define ROSIE_SKILLS_MAX          64
#define ROSIE_SKILL_MAX_TRIGGERS   8
#define ROSIE_SKILL_MAX_SLOTS      4

typedef struct {
    char     slug[64];
    char     path[512];
    char     name[80];
    char     description[200];
    char     triggers[ROSIE_SKILL_MAX_TRIGGERS][96];
    uint32_t n_triggers;
    bool     enabled;
    char     body[2048]; /* Markdown body below closing `---` */
} RosieSkill;

typedef struct {
    RosieSkill items[ROSIE_SKILLS_MAX];
    uint32_t   count;
} RosieSkillStore;

typedef struct {
    char key[32];    /* e.g. "app", "message", "query" */
    char value[256]; /* extracted spoken argument */
} RosieSkillSlot;

typedef struct {
    bool           matched;
    uint32_t       skill_idx;
    RosieSkillSlot slots[ROSIE_SKILL_MAX_SLOTS];
    uint32_t       n_slots;
    char           matched_trigger[96];
} RosieSkillMatch;

/* Resolve default skills directory (~/.config/rosie/skills or %APPDATA%\Rosie\skills).
 * Caller owns returned string and frees with free().
 */
char *rosie_skills_default_dir(void);

/* Load all `*.md` skills from `dir` into `store` (sorted by slug). Returns count loaded. */
uint32_t rosie_skills_load_dir(RosieSkillStore *store, const char *dir);

/* Parse a Markdown skill file with YAML frontmatter into `out`. Returns true on valid skill. */
bool rosie_skills_parse_md(const char *md_text, const char *slug_hint,
                           const char *path_hint, RosieSkill *out);

/* Serialize a `RosieSkill` cleanly into portable Markdown with YAML frontmatter. */
size_t rosie_skills_format_md(const RosieSkill *skill, char *out, size_t out_cap);

/* Atomically write `skill` to `skill->path` (creating parent dirs via `<path>.tmp` + rename). */
bool rosie_skills_save_file(const RosieSkill *skill);

/* Atomically toggle `enabled: true|false` in an existing Markdown skill file, preserving body. */
bool rosie_skills_set_enabled(const char *path, bool enabled);

/* Remove a Markdown skill file from disk. */
bool rosie_skills_delete(const char *path);

/* Convert a human skill name into a clean lowercase kebab-case filename slug. */
void rosie_skills_slugify(const char *name, char *slug_out, size_t cap);

/* Match a spoken user goal against enabled skills' trigger patterns & extract `{slot}` values.
 * Runs in < 1 ms (zero LLM calls). Returns true if a skill matched.
 */
bool rosie_skills_match_trigger(const RosieSkillStore *store,
                                const char            *spoken_goal,
                                RosieSkillMatch       *match_out);

/* Render the matched skill's adaptive playbook with every `{slot}` substituted cleanly. */
size_t rosie_skills_render_playbook(const RosieSkill      *skill,
                                    const RosieSkillMatch *match_opt,
                                    char                  *out,
                                    size_t                 out_cap);

/* Format a compact 1-line-per-skill catalog of enabled skills for Step-0 semantic routing. */
size_t rosie_skills_format_catalog(const RosieSkillStore *store, char *out, size_t out_cap);

/* Fuzzy lookup by slug, exact name, or case-insensitive substring (for refine/CLI). */
const RosieSkill *rosie_skills_find(const RosieSkillStore *store, const char *query);

/* Build pure-C17 LLM prompts for distilling a completed run into a generalized semantic skill
 * or refining an existing Markdown skill from natural voice feedback.
 */
void rosie_skills_build_distill_prompt(const char *last_goal,
                                       const char *last_trail_summary,
                                       const char *user_name_and_triggers,
                                       char       *user_prompt_out,
                                       size_t      out_cap);

void rosie_skills_build_refine_prompt(const RosieSkill *existing,
                                      const char       *user_refinement,
                                      char             *user_prompt_out,
                                      size_t            out_cap);

/* System prompt shared by distill & refine (strictly forbids coordinates & workspace numbers!). */
const char *rosie_skills_author_system_prompt(void);

#ifdef __cplusplus
}
#endif

#endif /* ROSIE_CORE_SKILLS_H */
