/* Compatibility bridge to pure-C17 core/volly_whisper_ctx.h. */
#ifndef VOLLY_WHISPER_CTX_H
#define VOLLY_WHISPER_CTX_H

#include "core/volly_whisper_ctx.h"

#define vox_whisper_resolve_model    volly_whisper_resolve_model
#define vox_whisper_gpu_device_name  volly_whisper_gpu_device_name
#define vox_whisper_ctx_lock_and_get volly_whisper_ctx_lock_and_get
#define vox_whisper_ctx_unlock       volly_whisper_ctx_unlock
#define vox_whisper_ctx_unload       volly_whisper_ctx_unload

#endif /* VOLLY_WHISPER_CTX_H */
