/* Non-GUI CLI subcommands compiled into the single voxglow binary. */
#ifndef VOXGLOW_COMMANDS_H
#define VOXGLOW_COMMANDS_H

/* Read raw transcript from stdin, handle pause buffer, Voice Edit, snippets, or faithful LLM cleanup. */
int vox_cmd_postprocess(const char *config_path);

/* Voice Edit (Transform Selection): capture highlighted text and record a spoken edit instruction. */
int vox_cmd_edit(const char *config_path, const char *action);

/* Pause / resume / double-tap / toggle / submit / cancel session control. */
int vox_cmd_pause(const char *config_path, const char *action);

/* Called by ASR post_output_command: resets compositor submap and sends Return if armed. */
int vox_cmd_post_output(void);

/* Receive a notification (via SWAYNC_* env or args) and route it to the bottom HUD. */
int vox_cmd_notice(const char *summary, const char *body, const char *urgency);

/* Switch active spoken language between primary and secondary (triggers HUD switch animation). */
int vox_cmd_lang(const char *config_path, const char *action);

/* Query, pick interactively (rofi/fuzzel/wofi), paste, export JSON, or clear history. */
int vox_cmd_history(const char *config_path, const char *action, const char *arg);

/* Run full system diagnostics (backends, GPU/Vulkan, ASR, LLM latency, Wayland tools). */
int vox_cmd_doctor(const char *config_path);

/* Create a starter ~/.config/voxglow/config.toml if missing and print compositor setup hints. */
int vox_cmd_init(const char *config_path);

#endif /* VOXGLOW_COMMANDS_H */
