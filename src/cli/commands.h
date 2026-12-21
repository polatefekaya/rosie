/* Non-GUI CLI subcommands compiled into the single voxglow binary. */
#ifndef VOXGLOW_COMMANDS_H
#define VOXGLOW_COMMANDS_H

/* Read raw transcript from stdin, handle pause buffering or LLM cleanup, print to stdout. */
int vox_cmd_postprocess(const char *config_path);

/* Pause / resume / double-tap / toggle / cancel session control. */
int vox_cmd_pause(const char *config_path, const char *action);

/* Receive a notification (via SWAYNC_* env or args) and route it to the bottom HUD. */
int vox_cmd_notice(const char *summary, const char *body, const char *urgency);

/* Print RAM-only recent dictation history. */
int vox_cmd_history(void);

/* Run full system diagnostics (backends, GPU/Vulkan, ASR, LLM latency, Wayland tools). */
int vox_cmd_doctor(const char *config_path);

/* Create a starter ~/.config/voxglow/config.toml if missing and print compositor setup hints. */
int vox_cmd_init(const char *config_path);

#endif /* VOXGLOW_COMMANDS_H */
