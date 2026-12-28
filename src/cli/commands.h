/* Non-GUI CLI subcommands compiled into the single rosie binary. */
#ifndef ROSIE_COMMANDS_H
#define ROSIE_COMMANDS_H

#include <stdbool.h>
#include <stddef.h>

/* Read raw transcript from stdin, handle pause buffer, Voice Edit, snippets, or faithful LLM cleanup. */
int vox_cmd_postprocess(const char *config_path);

/* Voice Edit (Transform Selection): capture highlighted text and record a spoken edit instruction. */
int vox_cmd_edit(const char *config_path, const char *action);

/* One-Pass Speech-to-Translated-Text: speak in any language, paste directly in target language. */
int vox_cmd_translate(const char *config_path, const char *action);

/* Instant personal vocabulary & snippet management (`list` | `add` | `rm`). */
int vox_cmd_vocab(const char *config_path, const char *action, const char *word);
int vox_cmd_snippet(const char *config_path, const char *action, const char *trigger, const char *expansion);

/* Pause / resume / double-tap / toggle / submit / cancel session control. */
int vox_cmd_pause(const char *config_path, const char *action);

/* Called by ASR post_output_command: resets compositor submap and sends Return if armed. */
int vox_cmd_post_output(void);

/* Re-paste the most recent delivered dictation into the focused Wayland window. */
int vox_cmd_paste_last(const char *config_path);

/* Receive a notification (via SWAYNC_* env or args) and route it to the bottom HUD. */
int vox_cmd_notice(const char *summary, const char *body, const char *urgency);

/* Switch active spoken language between primary and secondary (triggers HUD switch animation). */
int vox_cmd_lang(const char *config_path, const char *action);

/* Query, pick interactively (native Rosie glass wheel), paste, export JSON, or clear history. */
int vox_cmd_history(const char *config_path, const char *action, const char *arg);

/* Launch the native 144 Hz Game-Style Rosie Menu Hub & Quick-Settings HUD. */
int vox_cmd_settings(const char *config_path);
int vox_cmd_settings_ex(const char *config_path, bool start_in_settings);

/* Manage opt-in local wake-word engine (setup [model], toggle, on, off, status). */
int vox_cmd_wake(const char *config_path, const char *action, const char *arg);

/* Run full system diagnostics (backends, GPU/Vulkan, ASR, LLM latency, Wayland tools). */
int vox_cmd_doctor(const char *config_path);

/* Create a starter ~/.config/rosie/config.toml if missing and print compositor setup hints. */
int vox_cmd_init(const char *config_path);

/* Pair a remote Rosie client/phone (show URI + QR, `connect <uri>`, or `rotate` token). */
int vox_cmd_pair(const char *config_path, const char *action, const char *arg);

/* Inspect or remove local cached GGUF models (`status` | `remove`). */
int vox_cmd_models(const char *config_path, const char *action);

/* Local Meeting & System-Audio Mode (`hub|start|system|status|pause|bookmark|note|ask|miss|subtitles|stop|cancel|pick|list|show|search|delete|rename-speaker|speakers|transcribe`). */
int vox_cmd_meeting(const char *config_path, const char *action, const char *arg1, const char *arg2, const char *arg3);

/* Live Hybrid Desktop Agent (`run <goal>|hub|status|reply <text>|steer <note>|look [q]|approve|deny|pause|resume|stop`). */
int vox_cmd_agent(const char *config_path, const char *action, const char *arg);

/* Continuous Voice Chat Mode (`start|end|<message>`). */
int vox_cmd_chat(const char *config_path, const char *action, const char *arg);

/* Semantic Markdown Skills (`list|show <name>|toggle <name>|rm <name>|dir|save [hint]|refine <name>`). */
int vox_cmd_skill(const char *config_path, const char *action, const char *arg);

/* Deterministic Hybrid Workflows (`list|show|new|run|dry-run|run-scheduled|pick-web|pick-native|toggle|rm|schedule|status|dir`). */
int vox_cmd_workflow(const char *config_path, const char *action, const char *arg1, const char *arg2);

/* Speak text aloud locally via pure-C17 Supertonic-3 ONNX TTS (`rosie speak "<text>"`). */
int vox_cmd_speak(const char *config_path, const char *text, const char *voice_override);

/* Manage speaker RBAC roles & preferences (`list|role <name> <owner|trusted|contact>|prefs <name> <lang> [voice]`). */
int vox_cmd_identity(const char *action, const char *arg1, const char *arg2, const char *arg3);

/* Search per-identity Drop-Vault with hard path-jail authz (`rosie vault search <query>`). */
int vox_cmd_vault(const char *action, const char *arg1);

/* Cross-platform OS actions helper (`known-dir <kind>|terminal-plan <term> <dir> [cmd...]|deeplink <id>`). */
int vox_cmd_os(const char *action, const char *arg1, const char *arg2, const char *const *extra_argv, size_t extra_argc);

/* Universal 10-domain OS control plane (`caps|<sys.verb> [arg1] [arg2] [--confirm]`). */
int vox_cmd_sys(const char *action, const char *arg1, const char *arg2, bool confirmed);

/* Verify SHA-256 hash-chained tamper-evident audit log (`rosie audit [verify]`). */
int vox_cmd_audit(const char *action);

/* Run live cryptographic self-test of NIST FIPS 203 ML-KEM-768, X25519, AES-256-GCM & Argon2id. */
int vox_cmd_pqc(const char *action);

#endif /* ROSIE_COMMANDS_H */
