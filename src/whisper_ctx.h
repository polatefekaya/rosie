/* Compatibility bridge to pure-C17 core/rosie_whisper_ctx.h. */
#ifndef ROSIE_WHISPER_CTX_H
#define ROSIE_WHISPER_CTX_H

#include "core/rosie_whisper_ctx.h"

#define vox_whisper_resolve_model    rosie_whisper_resolve_model
#define vox_whisper_gpu_device_name  rosie_whisper_gpu_device_name
#define vox_whisper_ctx_lock_and_get rosie_whisper_ctx_lock_and_get
#define vox_whisper_ctx_unlock       rosie_whisper_ctx_unlock
#define vox_whisper_ctx_unload       rosie_whisper_ctx_unload

#endif /* ROSIE_WHISPER_CTX_H */
