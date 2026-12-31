# rosie — Native C17 Makefile
# Reads compile-time feature toggles from build.conf (overridable on CLI).

-include build.conf

CC      ?= gcc
TARGET  := build/rosie
OBJDIR  := build/obj

# Validate backend choices early with clear error messages
ifeq ($(filter $(ASR_BACKEND),gemma4 builtin voxtype stdin),)
  $(error Unsupported ASR_BACKEND='$(ASR_BACKEND)'. Expected: gemma4, builtin, voxtype, or stdin)
endif
ifeq ($(filter $(LLM_BACKEND),llamacpp openai none),)
  $(error Unsupported LLM_BACKEND='$(LLM_BACKEND)'. Expected: llamacpp, openai, or none)
endif
ifeq ($(filter $(AUDIO_BACKEND),pipewire pulse none),)
  $(error Unsupported AUDIO_BACKEND='$(AUDIO_BACKEND)'. Expected: pipewire, pulse, or none)
endif
ifeq ($(filter $(PREVIEW_BACKEND),gemma4 whispercpp none),)
  $(error Unsupported PREVIEW_BACKEND='$(PREVIEW_BACKEND)'. Expected: gemma4, whispercpp, or none)
endif
ifeq ($(filter $(WAKE_BACKEND),openwakeword none),)
  $(error Unsupported WAKE_BACKEND='$(WAKE_BACKEND)'. Expected: openwakeword or none)
endif

# Package dependencies via pkg-config (only linked when the matching backend is enabled)
PKGS         := gtk4 gtk4-layer-shell-0 cairo glib-2.0 gio-2.0 json-glib-1.0 wayland-client
EXTRA_CFLAGS :=
EXTRA_LIBS   :=

ifeq ($(shell pkg-config --exists vulkan && which glslc >/dev/null 2>&1 && echo yes),yes)
  PKGS         += vulkan
  EXTRA_CFLAGS += -DROSIE_HAS_VULKAN=1
  CU_VK_SPV_H  := build/gen/cu_tile_hash_spv.h
endif
ifeq ($(shell pkg-config --exists atspi-2 && echo yes),yes)
  PKGS         += atspi-2
  EXTRA_CFLAGS += -DROSIE_HAS_ATSPI=1
  CU_ATSPI_PKG := atspi-2 gobject-2.0
endif

WL_PROTO_DIR        := /usr/share/wayland-protocols/staging
WL_STABLE_PROTO_DIR := /usr/share/wayland-protocols/stable
CU_WL_GEN_H  := build/gen/ext-foreign-toplevel-list-v1-client-protocol.h \
                build/gen/ext-image-capture-source-v1-client-protocol.h \
                build/gen/ext-image-copy-capture-v1-client-protocol.h \
                build/gen/wlr-virtual-pointer-unstable-v1-client-protocol.h
CU_WL_GEN_C  := build/gen/ext-foreign-toplevel-list-v1-protocol.c \
                build/gen/ext-image-capture-source-v1-protocol.c \
                build/gen/ext-image-copy-capture-v1-protocol.c \
                build/gen/wlr-virtual-pointer-unstable-v1-protocol.c
ifeq ($(shell test -f $(WL_STABLE_PROTO_DIR)/linux-dmabuf/linux-dmabuf-v1.xml && pkg-config --exists gbm libdrm && echo yes),yes)
  CU_WL_GEN_H  += build/gen/linux-dmabuf-v1-client-protocol.h
  CU_WL_GEN_C  += build/gen/linux-dmabuf-v1-protocol.c
  EXTRA_CFLAGS += -DROSIE_HAS_WL_DMABUF=1 $(patsubst -I%,-isystem %,$(shell pkg-config --cflags gbm libdrm))
  EXTRA_LIBS   += $(shell pkg-config --libs gbm libdrm)
endif
CU_GEN_DEPS  := $(CU_WL_GEN_H) $(CU_WL_GEN_C) $(CU_VK_SPV_H)
EXTRA_CFLAGS += -Ibuild/gen

ifeq ($(shell pkg-config --exists libcurl && echo yes),yes)
  PKGS         += libcurl
  EXTRA_CFLAGS += -DROSIE_HAS_CURL=1
endif

NEED_LLAMA := 0
NEED_MTMD  := 0
ifeq ($(LLM_BACKEND),llamacpp)
  NEED_LLAMA := 1
endif
ifeq ($(ASR_BACKEND),gemma4)
  NEED_LLAMA := 1
  NEED_MTMD  := 1
endif
ifeq ($(PREVIEW_BACKEND),gemma4)
  NEED_LLAMA := 1
  NEED_MTMD  := 1
endif
ifeq ($(NEED_LLAMA),1)
  ifeq ($(shell pkg-config --exists llama && echo yes),yes)
    PKGS += llama ggml
  else
    EXTRA_LIBS += -lllama -lggml -lggml-base
  endif
endif
ifeq ($(NEED_MTMD),1)
  EXTRA_CFLAGS += -DROSIE_HAS_MTMD=1
  EXTRA_LIBS   += -lmtmd
endif

ifeq ($(AUDIO_BACKEND),pipewire)
  PKGS         += libpipewire-0.3
  EXTRA_CFLAGS += -DROSIE_HAS_PIPEWIRE=1
endif
ifeq ($(AUDIO_BACKEND),pulse)
  PKGS += libpulse-simple
endif

NEED_WHISPER := 0
ifeq ($(ASR_BACKEND),builtin)
  NEED_WHISPER := 1
endif
ifeq ($(PREVIEW_BACKEND),whispercpp)
  NEED_WHISPER := 1
endif
ifeq ($(NEED_WHISPER),1)
  PKGS += whisper
endif

ifeq ($(WAKE_BACKEND),openwakeword)
  ifeq ($(shell pkg-config --exists libonnxruntime && echo yes),yes)
    PKGS         += libonnxruntime
    EXTRA_CFLAGS += -DROSIE_HAS_ONNX=1
  else
    EXTRA_CFLAGS += -DROSIE_HAS_ONNX=1 -isystem /usr/include/onnxruntime
    EXTRA_LIBS   += -lonnxruntime
  endif
endif

# Network stack: mbedTLS 3.x (TLS 1.3) + libopus (WAN voice codec)
HAS_TLS    := 0
TLS_CFLAGS :=
TLS_LIBS   :=
NET_CFLAGS :=
NET_LIBS   :=
ifeq ($(shell PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig:$$PKG_CONFIG_PATH pkg-config --exists mbedtls && echo yes),yes)
  HAS_TLS    := 1
  TLS_CFLAGS := -DROSIE_HAS_TLS=1 $(patsubst -I%,-isystem %,$(shell PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig:$$PKG_CONFIG_PATH pkg-config --cflags mbedtls mbedx509 mbedcrypto))
  TLS_LIBS   := $(shell PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig:$$PKG_CONFIG_PATH pkg-config --libs mbedtls mbedx509 mbedcrypto)
  NET_CFLAGS += $(TLS_CFLAGS)
  NET_LIBS   += $(TLS_LIBS)
endif
ifeq ($(shell pkg-config --exists opus && echo yes),yes)
  NET_CFLAGS += -DROSIE_HAS_OPUS=1 $(patsubst -I%,-isystem %,$(shell pkg-config --cflags opus))
  NET_LIBS   += $(shell pkg-config --libs opus)
endif
ifeq ($(shell pkg-config --exists libturbojpeg && echo yes),yes)
  NET_CFLAGS += -DROSIE_HAS_TURBOJPEG=1 $(patsubst -I%,-isystem %,$(shell pkg-config --cflags libturbojpeg))
  NET_LIBS   += $(shell pkg-config --libs libturbojpeg)
endif
SCREEN_CODEC ?= auto
VIDEO_ENC_SRC := src/video/video_none.c
ifneq ($(SCREEN_CODEC),builtin)
  ifeq ($(shell pkg-config --exists libavcodec libavutil libswscale && echo yes),yes)
    NET_CFLAGS    += -DROSIE_HAS_FFMPEG=1 $(patsubst -I%,-isystem %,$(shell pkg-config --cflags libavcodec libavutil libswscale))
    NET_LIBS      += $(shell pkg-config --libs libavcodec libavutil libswscale)
    VIDEO_ENC_SRC := src/video/video_ffmpeg.c
    ifeq ($(shell pkg-config --exists libavfilter libdrm && echo yes),yes)
      NET_CFLAGS  += -DROSIE_HAS_DMABUF_VAAPI=1 $(patsubst -I%,-isystem %,$(shell pkg-config --cflags libavfilter libdrm))
      NET_LIBS    += $(shell pkg-config --libs libavfilter libdrm)
    endif
  endif
endif
EXTRA_CFLAGS += $(NET_CFLAGS)
EXTRA_LIBS   += $(NET_LIBS)

# Mark pkg-config include dirs as system headers so -Wpedantic flags only our own C17 code
PKG_CFLAGS := $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(PKGS))) $(EXTRA_CFLAGS)
PKG_LIBS   := $(shell pkg-config --libs $(PKGS)) $(EXTRA_LIBS)

# Vendored MIT/Public-Domain single-file C libraries (guaranteed FTS5, md4c, miniz, yxml across all OS/distros)
TP_SRCS    := third_party/sqlite3.c third_party/md4c.c third_party/miniz.c third_party/yxml.c
TP_DEFINES := -DSQLITE_ENABLE_FTS5=1 -DSQLITE_THREADSAFE=1 -DSQLITE_DEFAULT_WAL_SYNCHRONOUS=2 \
              -DSQLITE_DQS=0 -DSQLITE_OMIT_LOAD_EXTENSION=1 -DSQLITE_USE_URI=1
TP_OBJS    := $(patsubst third_party/%.c,$(OBJDIR)/third_party/%.o,$(TP_SRCS))
TP_LIB     := $(OBJDIR)/third_party/librosie_tp.a
TP_WIN_OBJS := $(patsubst third_party/%.c,build/win32/third_party/%.o,$(TP_SRCS))
TP_WIN_LIB := build/win32/third_party/librosie_tp.a

# Strict C17 warnings + compile-time feature defines
BASE_CFLAGS := -std=c17 -D_POSIX_C_SOURCE=200809L \
               -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
               -Isrc -isystem third_party $(PKG_CFLAGS) \
               -DROSIE_ASR_NAME=\"$(ASR_BACKEND)\" \
               -DROSIE_LLM_NAME=\"$(LLM_BACKEND)\" \
               -DROSIE_AUDIO_NAME=\"$(AUDIO_BACKEND)\" \
               -DROSIE_PREVIEW_NAME=\"$(PREVIEW_BACKEND)\" \
               -DROSIE_WAKE_NAME=\"$(WAKE_BACKEND)\" \
               -DROSIE_ENABLE_HYPRLAND=$(ENABLE_HYPRLAND) \
               -DROSIE_ENABLE_SWAY=$(ENABLE_SWAY) \
               -DROSIE_ENABLE_NIRI=$(ENABLE_NIRI) \
               -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
               -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
               -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
               -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
               -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"

ifeq ($(BUILD_PROFILE),debug)
  CFLAGS  := $(BASE_CFLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS := -fsanitize=address,undefined $(PKG_LIBS) -lm -lpthread
else
  CFLAGS  := $(BASE_CFLAGS) -O2 -flto=auto -DNDEBUG
  LDFLAGS := -O2 -flto=auto $(PKG_LIBS) -lm -lpthread
endif

# Pure portable C17 core sources (ZERO GLib / ZERO GTK — shared across Linux, Windows, macOS)
CORE_SRCS := src/core/rosie_base.c \
             src/core/rosie_physics.c \
             src/core/rosie_config.c \
             src/core/rosie_hallucination.c \
             src/core/rosie_voice_cmd.c \
             src/core/rosie_history.c \
             src/core/rosie_prompt.c \
             src/core/rosie_glow.c \
             src/core/rosie_mascot.c \
             src/core/rosie_synth.c \
             src/core/rosie_shortcuts.c \
             src/core/rosie_dock.c \
             src/core/rosie_caption.c \
             src/core/rosie_meeting_dsp.c \
             src/core/rosie_meeting_auto.c \
             src/core/rosie_speaker.c \
             src/core/rosie_meeting.c \
             src/core/rosie_meeting_ui.c \
             src/core/rosie_hw.c \
             src/core/rosie_audio_dsp.c \
             src/core/rosie_pipeline.c \
             src/core/rosie_vwp.c \
             src/core/rosie_codec.c \
             src/core/rosie_qr.c \
             src/core/rosie_tls.c \
             src/core/rosie_ws.c \
             src/core/rosie_server.c \
             src/core/rosie_remote.c \
             src/core/rosie_cu_tiles.c \
             src/core/rosie_cu_reid.c \
             src/core/rosie_cu_tracker.c \
             src/core/rosie_cu_scene.c \
             src/core/rosie_cu_memory.c \
             src/core/rosie_cu_exec.c \
             src/core/rosie_cu_aapt.c \
             src/core/rosie_cu_uijit.c \
             src/core/rosie_cu_cortex.c \
             src/core/rosie_cu_ground.c \
             src/core/rosie_cu_tools.c \
             src/core/rosie_cu_bridge.c \
             src/core/rosie_cu_bridges.c \
             src/core/rosie_cu_pty.c \
             src/core/rosie_cu_cdp.c \
             src/core/rosie_cu_bidi.c \
             src/core/rosie_mcp.c \
             src/core/rosie_cu_term.c \
             src/core/rosie_cu_contracts.c \
             src/core/rosie_cu_ledger.c \
             src/core/rosie_cu_presence.c \
             src/core/rosie_cu_queue.c \
             src/core/rosie_cu_desktop_ctx.c \
             src/core/rosie_memory.c \
             src/core/rosie_skills.c \
             src/core/rosie_intent.c \
             src/core/rosie_workflow_anchor.c \
             src/core/rosie_workflow_recover.c \
             src/core/rosie_workflow_state.c \
             src/core/rosie_workflow.c \
             src/core/rosie_workflow_builder.c \
             src/core/rosie_platform_parse.c \
             src/core/rosie_keymap.c \
             src/core/rosie_pqc.c \
             src/core/rosie_pq_session.c \
             src/core/rosie_authz.c \
             src/core/rosie_privacy.c \
             src/core/rosie_identity.c \
             src/core/rosie_os_actions.c \
             src/core/rosie_os_control.c \
             src/core/rosie_chat_store.c \
             src/core/rosie_vault_rag.c \
             src/core/rosie_db.c \
             src/core/rosie_doc_extract.c \
             src/core/rosie_vault_store.c \
             src/core/rosie_vault_ui.c \
             src/core/rosie_sqlite_stores.c \
             src/core/rosie_embedder.c \
             src/core/rosie_kg_extract.c \
             src/core/rosie_jpeg.c \
             src/core/rosie_video_enc.c \
             src/core/rosie_fec.c \
             src/core/rosie_udp_media.c \
             src/core/rosie_vdisplay.c \
             src/core/rosie_net_profile.c \
             src/core/rosie_installer_plan.c \
             src/core/rosie_cursor_plane.c \
             src/core/rosie_net_usb.c \
             src/core/rosie_pmtud.c \
             src/core/rosie_mic_bridge.c \
             src/core/rosie_game_input.c \
             src/core/rosie_screen_stream.c \
             src/core/rosie_iot.c \
             src/core/rosie_action_bus.c \
             src/core/rosie_http.c \
             src/core/rosie_model_registry.c \
             src/core/rosie_infer.c \
             src/core/rosie_hub_model.c \
             src/core/rosie_runtime.c \
             src/core/rosie_chat.c \
             src/core/rosie_agent_parse.c \
             src/core/rosie_agent.c \
             src/core/rosie_tts.c

SOUND_SRC    := $(if $(filter pipewire,$(AUDIO_BACKEND)),src/audio/sound_pipewire.c,src/audio/sound_none.c)
LOOPBACK_SRC := $(if $(filter pipewire,$(AUDIO_BACKEND)),src/audio/loopback_pipewire.c,src/audio/loopback_none.c)
VMIC_SRC     := $(if $(filter pipewire,$(AUDIO_BACKEND)),src/audio/vmic_pipewire.c,src/audio/vmic_none.c)

# Linux shell + compile-time selected backend implementations (zero #ifdef soup)
SRCS := $(CORE_SRCS) \
        src/main.c \
        src/state.c \
        src/theme.c \
        src/deliver.c \
        src/caption.c \
        src/render.c \
        src/ui_overlay.c \
        src/ui_pill.c \
        src/ui_list.c \
        src/mascot_render.c \
        src/mascot_lab.c \
        src/picker.c \
        src/settings.c \
        src/model_studio.c \
        src/meeting.c \
        src/meeting_hud.c \
        src/meeting_vault.c \
        src/agent_hud.c \
        src/chat_hud.c \
        src/hud.c \
        src/media/media_mpris.c \
        src/compositor/compositor.c \
        src/compositor/shortcut_portal.c \
        src/cli/commands.c \
        src/asr/asr_$(ASR_BACKEND).c \
        src/llm/llm_$(LLM_BACKEND).c \
        src/audio/audio_$(AUDIO_BACKEND).c \
        $(SOUND_SRC) \
        $(LOOPBACK_SRC) \
        $(VMIC_SRC) \
        $(VIDEO_ENC_SRC) \
        src/screen/screen_wayland.c \
        src/cu/retina_vk.c \
        src/cu/retina_wayland.c \
        src/cu/capture_portal_pw.c \
        src/cu/capture_x11.c \
        src/cu/capture_linux.c \
        src/cu/vdisplay_linux.c \
        src/cu/game_input_linux.c \
        src/cu/cu_onnx_reid.c \
        src/cu/a11y_atspi.c \
        src/cu/ocr_onnx.c \
        src/cu/input_wayland.c \
        src/cu/input_portal.c \
        src/cu/input_x11.c \
        src/cu/cortex_llm.c \
        src/cu/cu_tools_linux.c \
        src/cu/vision_specialist.c \
        src/cu/agent_linux.c \
        src/cu/cu_radar.c \
        src/os/os_linux.c \
        src/preview/preview_$(PREVIEW_BACKEND).c \
        src/wake/wake_$(WAKE_BACKEND).c
ifeq ($(NEED_WHISPER),1)
  SRCS += src/core/rosie_whisper_ctx.c
endif
ifeq ($(NEED_LLAMA),1)
  SRCS += src/core/rosie_gemma_ctx.c
endif

OBJS := $(patsubst src/%.c,$(OBJDIR)/%.o,$(SRCS)) $(patsubst build/gen/%.c,$(OBJDIR)/gen/%.o,$(CU_WL_GEN_C)) $(TP_OBJS)
DEPS := $(patsubst src/%.c,$(OBJDIR)/%.d,$(SRCS)) $(patsubst build/gen/%.c,$(OBJDIR)/gen/%.d,$(CU_WL_GEN_C))

$(OBJDIR)/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -O2 -w -isystem third_party $(TP_DEFINES) -c $< -o $@

$(TP_LIB): $(TP_OBJS)
	@mkdir -p $(dir $@)
	ar rcs $@ $^

build/win32/third_party/%.o: third_party/%.c
	@mkdir -p $(dir $@)
	$(MINGW_CC) -std=c17 -O2 -w -isystem third_party $(TP_DEFINES) -c $< -o $@

$(TP_WIN_LIB): $(TP_WIN_OBJS)
	@mkdir -p $(dir $@)
	x86_64-w64-mingw32-ar rcs $@ $^

.PHONY: all clean install install-native-hosts uninstall info test satellite chaos-test cu-gym cu-bench cu-live-bench cu-e2e cu-real-agent-e2e cu-long-horizon cu-marathon cu-bridges-e2e cu-presence-e2e cu-vision-multi cu-regression cu-screenspot cu-vision-cli cu-lab-official cu-lab-adversarial

all: $(TARGET)

SAT_SRCS := src/satellite/rosie_satellite.c \
            src/core/rosie_base.c src/core/rosie_pqc.c src/core/rosie_vwp.c \
            src/core/rosie_cursor_plane.c src/core/rosie_pq_session.c src/core/rosie_glow.c
SAT_CFLAGS :=
SAT_LIBS   :=
ifeq ($(HAS_TLS),1)
  SAT_SRCS   += src/core/rosie_tls.c src/core/rosie_ws.c
  SAT_CFLAGS += $(TLS_CFLAGS)
  SAT_LIBS   += $(TLS_LIBS)
endif

# Standalone Zero-GTK, Zero-Wayland, Zero-GPU Pure-C17 Reference Satellite
satellite:
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
	      -Isrc $(SAT_CFLAGS) -O2 -DNDEBUG $(SAT_SRCS) \
	      -o build/rosie-satellite $(SAT_LIBS) -lm -lpthread
	@echo "Built standalone zero-GTK satellite: build/rosie-satellite (HAS_TLS=$(HAS_TLS))"

build/gen/ext-foreign-toplevel-list-v1-client-protocol.h: $(WL_PROTO_DIR)/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml
	@mkdir -p build/gen
	wayland-scanner client-header $< $@
build/gen/ext-foreign-toplevel-list-v1-protocol.c: $(WL_PROTO_DIR)/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml
	@mkdir -p build/gen
	wayland-scanner private-code $< $@

build/gen/ext-image-capture-source-v1-client-protocol.h: $(WL_PROTO_DIR)/ext-image-capture-source/ext-image-capture-source-v1.xml
	@mkdir -p build/gen
	wayland-scanner client-header $< $@
build/gen/ext-image-capture-source-v1-protocol.c: $(WL_PROTO_DIR)/ext-image-capture-source/ext-image-capture-source-v1.xml
	@mkdir -p build/gen
	wayland-scanner private-code $< $@

build/gen/ext-image-copy-capture-v1-client-protocol.h: $(WL_PROTO_DIR)/ext-image-copy-capture/ext-image-copy-capture-v1.xml
	@mkdir -p build/gen
	wayland-scanner client-header $< $@
build/gen/ext-image-copy-capture-v1-protocol.c: $(WL_PROTO_DIR)/ext-image-copy-capture/ext-image-copy-capture-v1.xml
	@mkdir -p build/gen
	wayland-scanner private-code $< $@

build/gen/wlr-virtual-pointer-unstable-v1-client-protocol.h: protocols/wlr-virtual-pointer-unstable-v1.xml
	@mkdir -p build/gen
	wayland-scanner client-header $< $@
build/gen/wlr-virtual-pointer-unstable-v1-protocol.c: protocols/wlr-virtual-pointer-unstable-v1.xml
	@mkdir -p build/gen
	wayland-scanner private-code $< $@

build/gen/linux-dmabuf-v1-client-protocol.h: $(WL_STABLE_PROTO_DIR)/linux-dmabuf/linux-dmabuf-v1.xml
	@mkdir -p build/gen
	wayland-scanner client-header $< $@
build/gen/linux-dmabuf-v1-protocol.c: $(WL_STABLE_PROTO_DIR)/linux-dmabuf/linux-dmabuf-v1.xml
	@mkdir -p build/gen
	wayland-scanner private-code $< $@

build/gen/cu_tile_hash_spv.h: shaders/cu_tile_hash.comp
	@mkdir -p build/gen
	glslc -O $< -o build/gen/cu_tile_hash.spv
	python3 -c 'import struct,sys; d=open("build/gen/cu_tile_hash.spv","rb").read(); w=struct.unpack("<%dI"%(len(d)//4),d); print("static const uint32_t rosie_cu_tile_hash_spv[] = {\n" + ",\n".join("  " + ", ".join("0x%08xu"%x for x in w[i:i+8]) for i in range(0,len(w),8)) + "\n};")' > $@

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)
	@echo "Built $@ (ASR=$(ASR_BACKEND), LLM=$(LLM_BACKEND), AUDIO=$(AUDIO_BACKEND), PREVIEW=$(PREVIEW_BACKEND), WAKE=$(WAKE_BACKEND), profile=$(BUILD_PROFILE))"

$(OBJDIR)/gen/%.o: build/gen/%.c | $(CU_GEN_DEPS)
	@mkdir -p $(dir $@)
	$(CC) -std=c17 -O2 -Ibuild/gen $(patsubst -I%,-isystem %,$(shell pkg-config --cflags wayland-client)) -c $< -o $@

$(OBJDIR)/%.o: src/%.c $(wildcard build.conf) Makefile | $(CU_GEN_DEPS)
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

cu-gym: $(CU_GEN_DEPS)
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc -Ibuild/gen $(if $(CU_VK_SPV_H),-DROSIE_HAS_VULKAN=1,) $(if $(CU_ATSPI_PKG),-DROSIE_HAS_ATSPI=1,) \
	      $(patsubst -I%,-isystem %,$(shell pkg-config --cflags wayland-client $(if $(CU_VK_SPV_H),vulkan,) $(CU_ATSPI_PKG))) \
	      tests/cu_tracking_gym.c src/core/rosie_cu_tiles.c src/core/rosie_cu_reid.c \
	      src/core/rosie_cu_tracker.c src/core/rosie_cu_scene.c src/core/rosie_cu_memory.c \
	      src/core/rosie_cu_exec.c src/cu/retina_vk.c src/cu/retina_wayland.c src/cu/a11y_atspi.c \
	      $(CU_WL_GEN_C) -o build/rosie-cu-gym \
	      $(shell pkg-config --libs wayland-client $(if $(CU_VK_SPV_H),vulkan,) $(CU_ATSPI_PKG)) -lm -lpthread
	./build/rosie-cu-gym

cu-bench: $(CU_GEN_DEPS)
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc -Ibuild/gen $(if $(CU_VK_SPV_H),-DROSIE_HAS_VULKAN=1,) \
	      $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(if $(CU_VK_SPV_H),vulkan,))) \
	      tests/cu_lab_bench.c src/core/rosie_cu_tiles.c src/core/rosie_cu_reid.c \
	      src/core/rosie_cu_tracker.c src/core/rosie_cu_scene.c src/core/rosie_cu_memory.c \
	      src/core/rosie_cu_exec.c src/core/rosie_cu_aapt.c src/core/rosie_cu_uijit.c \
	      src/core/rosie_cu_cortex.c src/cu/retina_vk.c -o build/rosie-cu-bench \
	      $(shell pkg-config --libs $(if $(CU_VK_SPV_H),vulkan,)) -lm -lpthread
	./build/rosie-cu-bench

cu-live-bench:
	@mkdir -p build
	$(CC) $(CORE_TEST_CFLAGS) tests/cu_live_bench.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c -o build/rosie-cu-live-bench -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=0 ./build/rosie-cu-live-bench

cu-e2e: $(CU_GEN_DEPS)
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc -Ibuild/gen $(if $(CU_VK_SPV_H),-DROSIE_HAS_VULKAN=1,) -DROSIE_HAS_MTMD=1 \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      $(patsubst -I%,-isystem %,$(shell pkg-config --cflags wayland-client gio-2.0 glib-2.0 $(if $(CU_VK_SPV_H),vulkan,))) \
	      tests/cu_e2e_real.c src/core/rosie_base.c src/core/rosie_config.c src/core/rosie_shortcuts.c \
	      src/core/rosie_audio_dsp.c src/core/rosie_hw.c src/core/rosie_prompt.c src/core/rosie_gemma_ctx.c \
	      src/core/rosie_cu_tiles.c src/core/rosie_cu_reid.c src/core/rosie_cu_tracker.c src/core/rosie_cu_scene.c \
	      src/core/rosie_cu_memory.c src/core/rosie_cu_exec.c src/core/rosie_cu_aapt.c \
	      src/core/rosie_cu_uijit.c src/core/rosie_cu_cortex.c src/cu/retina_vk.c \
	      src/cu/retina_wayland.c src/os/os_linux.c $(CU_WL_GEN_C) -o build/rosie-cu-e2e \
	      $(shell pkg-config --libs wayland-client gio-2.0 glib-2.0 $(if $(CU_VK_SPV_H),vulkan,)) \
	      -lllama -lggml -lggml-base -lmtmd -lm -lpthread
	./build/rosie-cu-e2e

cu-real-agent-e2e:
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc $(NET_CFLAGS) -DROSIE_HAS_MTMD=1 \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      tests/cu_real_agent_e2e.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c \
	      src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c \
	      -o build/rosie-cu-real-agent-e2e $(NET_LIBS) -lllama -lggml -lggml-base -lmtmd -lm -lpthread
	./build/rosie-cu-real-agent-e2e

cu-long-horizon:
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc $(NET_CFLAGS) -DROSIE_HAS_MTMD=1 \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      tests/cu_long_horizon_e2e.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c \
	      src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c \
	      -o build/rosie-cu-long-horizon $(NET_LIBS) -lllama -lggml -lggml-base -lmtmd -lm -lpthread
	./build/rosie-cu-long-horizon

cu-marathon:
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc $(NET_CFLAGS) -DROSIE_HAS_MTMD=1 \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      tests/cu_marathon_e2e.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c \
	      src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c \
	      -o build/rosie-cu-marathon $(NET_LIBS) -lllama -lggml -lggml-base -lmtmd -lm -lpthread
	./build/rosie-cu-marathon

cu-bridges-e2e:
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc $(NET_CFLAGS) -DROSIE_HAS_MTMD=1 \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      tests/cu_bridges_e2e.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c \
	      src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c \
	      -o build/rosie-cu-bridges-e2e $(NET_LIBS) -lllama -lggml -lggml-base -lmtmd -lm -lpthread
	./build/rosie-cu-bridges-e2e

cu-presence-e2e:
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc $(NET_CFLAGS) -DROSIE_HAS_MTMD=1 \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      tests/cu_presence_e2e.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c \
	      src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c \
	      -o build/rosie-cu-presence-e2e $(NET_LIBS) -lllama -lggml -lggml-base -lmtmd -lm -lpthread
	./build/rosie-cu-presence-e2e

cu-vision-multi: cu-vision-cli
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc $(patsubst -I%,-isystem %,$(shell pkg-config --cflags cairo pangocairo glib-2.0 json-glib-1.0)) \
	      tests/cu_vision_multi_e2e.c src/core/rosie_base.c src/core/rosie_cu_scene.c \
	      src/core/rosie_cu_tiles.c src/core/rosie_cu_reid.c src/core/rosie_cu_tracker.c \
	      src/core/rosie_cu_ground.c src/cu/vision_specialist.c \
	      -o build/rosie-cu-vision-multi \
	      $(shell pkg-config --libs cairo pangocairo glib-2.0 json-glib-1.0) -lm -lpthread
	./build/rosie-cu-vision-multi

cu-regression: test cu-live-bench cu-gym cu-bench cu-e2e cu-real-agent-e2e cu-long-horizon cu-marathon cu-bridges-e2e cu-presence-e2e cu-vision-multi
	@echo "ALL REAL REGRESSION SUITES COMPLETE."

cu-screenspot: $(CU_GEN_DEPS)
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc -Ibuild/gen $(if $(CU_VK_SPV_H),-DROSIE_HAS_VULKAN=1,) \
	      $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(if $(CU_VK_SPV_H),vulkan,))) \
	      tests/cu_screenspot_eval.c src/core/rosie_cu_tiles.c src/core/rosie_cu_reid.c \
	      src/cu/retina_vk.c -o build/rosie-cu-eval-cli \
	      $(shell pkg-config --libs $(if $(CU_VK_SPV_H),vulkan,)) -lm -lpthread
	python3 scripts/bench_screenspot_pro.py --limit 18

build/rosie-cu-vision-cli: tests/cu_vision_cli.c src/core/rosie_gemma_ctx.c src/core/rosie_hw.c src/core/rosie_base.c src/core/rosie_config.c src/core/rosie_shortcuts.c src/core/rosie_audio_dsp.c src/core/rosie_prompt.c
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc -DROSIE_HAS_MTMD=1 \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      tests/cu_vision_cli.c src/core/rosie_base.c src/core/rosie_config.c src/core/rosie_shortcuts.c \
	      src/core/rosie_audio_dsp.c src/core/rosie_hw.c src/core/rosie_prompt.c src/core/rosie_gemma_ctx.c \
	      -o build/rosie-cu-vision-cli -lllama -lggml -lggml-base -lmtmd -lm -lpthread

cu-vision-cli: build/rosie-cu-vision-cli

cu-lab-official: cu-vision-cli
	./build/bench-venv/bin/python scripts/bench_official_labs.py --suite all --limit 50 --json-out build/official_v4_140.json

cu-lab-adversarial: cu-vision-cli
	./build/bench-venv/bin/python scripts/bench_adversarial_cu.py

# Native Messaging host manifests (Firefox + Chromium/Chrome/Brave/Edge; override ROSIE_CHROME_EXT_ID to pin)
ROSIE_CHROME_EXT_ID ?=
NATIVE_MANIFEST_DIR := extensions/rosie-browser-bridge/native-manifests
CHROMIUM_NM_DIRS    := $(HOME)/.config/google-chrome/NativeMessagingHosts \
                       $(HOME)/.config/chromium/NativeMessagingHosts \
                       $(HOME)/.config/BraveSoftware/Brave-Browser/NativeMessagingHosts \
                       $(HOME)/.config/microsoft-edge/NativeMessagingHosts

install-native-hosts:
	@set -e; \
	BRIDGE_BIN="$(PREFIX)/bin/rosie-native-bridge"; \
	TMP_FF="$$(mktemp)"; \
	TMP_CR="$$(mktemp)"; \
	trap 'rm -f "$$TMP_FF" "$$TMP_CR"' EXIT; \
	sed "s|/usr/local/bin/rosie-native-bridge|$$BRIDGE_BIN|g" \
	  "$(NATIVE_MANIFEST_DIR)/rosie_bridge.firefox.json" > "$$TMP_FF"; \
	install -d -m 755 "$(HOME)/.mozilla/native-messaging-hosts"; \
	install -m 644 "$$TMP_FF" "$(HOME)/.mozilla/native-messaging-hosts/rosie_bridge.json"; \
	if [ -n "$(ROSIE_CHROME_EXT_ID)" ]; then \
	  sed -e "s|/usr/local/bin/rosie-native-bridge|$$BRIDGE_BIN|g" \
	      -e "s|<PINNED_EXTENSION_ID>|$(ROSIE_CHROME_EXT_ID)|g" \
	    "$(NATIVE_MANIFEST_DIR)/rosie_bridge.chromium.json" > "$$TMP_CR"; \
	else \
	  sed "s|/usr/local/bin/rosie-native-bridge|$$BRIDGE_BIN|g" \
	    "$(NATIVE_MANIFEST_DIR)/rosie_bridge.chromium.json" > "$$TMP_CR"; \
	fi; \
	for d in $(CHROMIUM_NM_DIRS); do \
	  install -d -m 755 "$$d"; \
	  install -m 644 "$$TMP_CR" "$$d/rosie_bridge.json"; \
	done; \
	echo "Installed Firefox + Chromium/Chrome/Brave/Edge native messaging host manifests"

install: $(TARGET) satellite $(if $(filter 1,$(NEED_MTMD)),build/rosie-cu-vision-cli,) install-native-hosts
	install -Dm755 $(TARGET) $(PREFIX)/bin/rosie
	install -Dm755 build/rosie-satellite $(PREFIX)/bin/rosie-satellite
	ln -sf rosie $(PREFIX)/bin/rosie-native-bridge
	@if [ -f build/rosie-cu-vision-cli ]; then \
		install -Dm755 build/rosie-cu-vision-cli $(PREFIX)/bin/rosie-cu-vision-cli; \
		echo "Installed rosie-cu-vision-cli to $(PREFIX)/bin/rosie-cu-vision-cli"; \
	fi
	@set -e; \
	TMP_SVC="$$(mktemp)"; \
	trap 'rm -f "$$TMP_SVC"' EXIT; \
	sed "s|%h/.local/bin/rosie|$(PREFIX)/bin/rosie|g" systemd/rosie.service > "$$TMP_SVC"; \
	install -Dm644 "$$TMP_SVC" "$(HOME)/.config/systemd/user/rosie.service"
	@if [ -f assets/icons/rosie.svg ]; then \
		install -Dm644 assets/icons/rosie.svg $(HOME)/.local/share/icons/hicolor/scalable/apps/rosie.svg; \
		install -Dm644 assets/icons/rosie-symbolic.svg $(HOME)/.local/share/icons/hicolor/symbolic/apps/rosie-symbolic.svg; \
		install -Dm644 assets/icons/rosie-256.png $(HOME)/.local/share/icons/hicolor/256x256/apps/rosie.png; \
	fi
	@if [ -f models/wake/hey_rosie.onnx ]; then \
		install -Dm644 models/wake/hey_rosie.onnx $(HOME)/.local/share/rosie/wake/hey_rosie.onnx; \
		echo "Installed bundled wake model: hey_rosie.onnx"; \
	fi
	@echo "Installed rosie to $(PREFIX)/bin/rosie"

uninstall:
	rm -f $(PREFIX)/bin/rosie $(PREFIX)/bin/rosie-satellite $(PREFIX)/bin/rosie-cu-vision-cli $(PREFIX)/bin/rosie-native-bridge
	rm -f $(HOME)/.mozilla/native-messaging-hosts/rosie_bridge.json $(HOME)/.config/systemd/user/rosie.service
	@for d in $(CHROMIUM_NM_DIRS); do rm -f "$$d/rosie_bridge.json"; done

clean:
	rm -rf build

CORE_TEST_BIN := build/rosie-core-tests
CORE_TEST_CFLAGS := -std=c17 -D_POSIX_C_SOURCE=200809L \
                    -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
                    -Isrc -isystem third_party $(NET_CFLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
                    -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
                    -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
                    -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
                    -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
                    -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"

TEST_BIN  := build/rosie-tests
TEST_SRCS := tests/test_main.c \
             $(CORE_SRCS) \
             src/audio/sound_none.c \
             src/audio/loopback_none.c \
             src/screen/screen_none.c \
             src/video/video_none.c \
             src/state.c \
             src/theme.c \
             src/caption.c \
             src/render.c
TEST_PKGS := cairo pangocairo glib-2.0 gio-2.0
TEST_CFLAGS := -std=c17 -D_POSIX_C_SOURCE=200809L \
               -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
               -Isrc -isystem third_party $(NET_CFLAGS) $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(TEST_PKGS))) \
               -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
               -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
               -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
               -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
               -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
               -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"
TEST_LIBS := -fsanitize=address,undefined $(shell pkg-config --libs $(TEST_PKGS)) $(NET_LIBS) -lm -lpthread

test: $(TP_LIB)
	@mkdir -p build
	$(CC) $(CORE_TEST_CFLAGS) tests/test_core.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_LIB) -o $(CORE_TEST_BIN) -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=0 ./$(CORE_TEST_BIN)
	$(CC) $(CORE_TEST_CFLAGS) tests/test_vault_store.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_LIB) -o build/rosie-vault-tests -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=0 ./build/rosie-vault-tests
	$(CC) $(CORE_TEST_CFLAGS) tests/test_unified_db.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_LIB) -o build/rosie-unified-db-tests -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=1 ./build/rosie-unified-db-tests
	$(CC) $(CORE_TEST_CFLAGS) tests/test_slice2_semantic.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_LIB) -o build/rosie-slice2-tests -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=1 ./build/rosie-slice2-tests
	$(CC) $(CORE_TEST_CFLAGS) tests/test_screen_stream.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c $(VIDEO_ENC_SRC) $(TP_LIB) -o build/rosie-screen-tests -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=1 ./build/rosie-screen-tests
	$(CC) $(TEST_CFLAGS) $(TEST_SRCS) $(TP_LIB) -o $(TEST_BIN) $(TEST_LIBS)
	ASAN_OPTIONS=detect_leaks=0 ./$(TEST_BIN)

# Open-Source-Grade Chaos, Concurrency & Zero-FD-Leak Stress Suite (ASan + UBSan)
.PHONY: test-stress test-screen test-speaker-live fuzz test-eval-audit bench-realworld check-ci
check-ci: test test-stress test-eval-audit win32-check
	$(MAKE) fuzz FUZZ_SECONDS=3
test-speaker-live: $(TP_LIB)
	@mkdir -p build
	$(CC) $(CORE_TEST_CFLAGS) -DROSIE_HAS_ONNX=1 -isystem /usr/include/onnxruntime tests/test_speaker_live.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_LIB) -o build/rosie-speaker-live -fsanitize=address,undefined -lonnxruntime $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=0 ./build/rosie-speaker-live
test-screen: $(TP_LIB)
	@mkdir -p build
	$(CC) $(CORE_TEST_CFLAGS) tests/test_screen_stream.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c $(VIDEO_ENC_SRC) $(TP_LIB) -o build/rosie-screen-tests -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=1 ./build/rosie-screen-tests
test-stress: $(TP_LIB)
	@mkdir -p build
	$(CC) $(CORE_TEST_CFLAGS) tests/test_stress.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_LIB) -o build/rosie-stress-tests -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=0 ./build/rosie-stress-tests

chaos-test: $(TP_LIB)
	@mkdir -p build
	$(CC) $(CORE_TEST_CFLAGS) tests/test_chaos_torture.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_LIB) -o build/rosie-chaos-tests -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=0 ./build/rosie-chaos-tests

# Continuous Coverage-Guided Clang libFuzzer + ASan + UBSan + LSan Suite (6 core attack surfaces)
FUZZ_SECONDS ?= 5
FUZZ_TARGETS := fuzz_vwp fuzz_ws fuzz_osc133_term fuzz_bridge_json fuzz_cortex_agent fuzz_config_skills
FUZZ_CFLAGS  := -std=c17 -D_POSIX_C_SOURCE=200809L -O1 -g -fsanitize=fuzzer,address,undefined -fno-omit-frame-pointer \
                -Isrc $(NET_CFLAGS) \
                -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
                -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
                -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
                -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
                -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"
fuzz:
	@mkdir -p build/fuzz
	@set -e; for t in $(FUZZ_TARGETS); do \
		echo "=== libFuzzer + ASan/UBSan/LSan: $$t ($(FUZZ_SECONDS)s) ==="; \
		clang $(FUZZ_CFLAGS) tests/fuzz/$$t.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c -o build/fuzz/$$t $(NET_LIBS) -lm -lpthread; \
		ASAN_OPTIONS=detect_leaks=1 ./build/fuzz/$$t -max_total_time=$(FUZZ_SECONDS) -max_len=4096 -print_final_stats=1 2>&1 | grep -E "Done |stat::|SUMMARY:|ERROR:|AddressSanitizer|UndefinedBehaviorSanitizer"; \
	done

# Independent Audit of Official Grounding Benchmark Evaluator (OSWorld-G / ScreenSpot-v2 / ScreenSpot-Pro)
test-eval-audit:
	python3 tests/test_eval_audit.py

# Real-World Open-Source E2E Benchmark (Real Headless Firefox 162 BiDi + Chromium 159 CDP + SQLite + PTY + MCP + Gemma 4 E4B)
.PHONY: bench-realworld-firefox bench-realworld-chromium
build/rosie-bench-realworld: tests/cu_realworld_e2e.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc $(NET_CFLAGS) -DROSIE_HAS_MTMD=1 \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      tests/cu_realworld_e2e.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c \
	      src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c \
	      -o build/rosie-bench-realworld $(NET_LIBS) -lllama -lggml -lggml-base -lmtmd -lm -lpthread

bench-realworld-firefox: build/rosie-bench-realworld
	./build/rosie-bench-realworld --browser firefox

bench-realworld-chromium: build/rosie-bench-realworld
	./build/rosie-bench-realworld --browser chromium

bench-realworld: build/rosie-bench-realworld
	./build/rosie-bench-realworld --browser firefox
	./build/rosie-bench-realworld --browser chromium

# Production C17 Visual Grounding CLI (ZERO Python grounding fork — invokes exact production
# `src/cu/vision_specialist.c` + `src/core/rosie_cu_ground.c` + `src/cu/ocr_onnx.c` directly!)
.PHONY: bench-ai-labs-full
build/rosie-cu-ground-prod: tests/cu_ground_prod_cli.c src/cu/vision_specialist.c src/cu/ocr_onnx.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c
	@mkdir -p build
	$(CC) -std=c17 -D_POSIX_C_SOURCE=200809L -Wall -Wextra -Wpedantic -Wshadow -O2 \
	      -Isrc $(NET_CFLAGS) -DROSIE_HAS_MTMD=1 -DROSIE_HAS_ONNX=1 -isystem /usr/include/onnxruntime \
	      $(patsubst -I%,-isystem %,$(shell pkg-config --cflags glib-2.0 gio-2.0 json-glib-1.0)) \
	      -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
	      -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
	      -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\" \
	      tests/cu_ground_prod_cli.c src/cu/vision_specialist.c src/cu/ocr_onnx.c $(CORE_SRCS) src/core/rosie_gemma_ctx.c \
	      src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c \
	      -o build/rosie-cu-ground-prod $(NET_LIBS) $(shell pkg-config --libs glib-2.0 gio-2.0 json-glib-1.0) \
	      -lonnxruntime -lllama -lggml -lggml-base -lmtmd -lm -lpthread

bench-ai-labs-full: build/rosie-cu-vision-cli build/rosie-cu-ground-prod
	python3 scripts/bench_prod_harness.py --suite all --mode specialist --limit 0

# Cross-compile verification of Windows C17 core tests + Win32 GPU platform shell from Linux (requires mingw-w64)
MINGW_CC  := x86_64-w64-mingw32-gcc
MINGW_CXX := x86_64-w64-mingw32-g++
WIN_ORT_INC := $(if $(wildcard build/win32-onnx/onnxruntime-win-x64-*/include),-isystem $(firstword $(wildcard build/win32-onnx/onnxruntime-win-x64-*/include)),$(if $(wildcard /usr/include/onnxruntime),-isystem /usr/include/onnxruntime,))
WIN_SRCS := $(CORE_SRCS) \
            src/audio/sound_none.c \
            src/screen/screen_none.c \
            src/win32/win_audio.c \
            src/win32/win_media.c \
            src/win32/win_hotkeys.c \
            src/win32/win_deliver.c \
            src/win32/win_game_guard.c \
            src/win32/win_tray.c \
            src/win32/win_wake.c \
            src/win32/win_hud.c \
            src/win32/win_picker.c \
            src/win32/win_crop.c \
            src/win32/win_input.c \
            src/win32/win_agent.c \
            src/win32/win_vdisplay.c \
            src/win32/win_game_input.c \
            src/win32/win_settings.c \
            src/win32/win_main.c
WIN_DEPS_DIR := $(if $(wildcard .deps/win32/include/mbedtls/ssl.h),.deps/win32,build/win32-deps)
WIN_NET_CFLAGS := $(if $(wildcard $(WIN_DEPS_DIR)/include/mbedtls/ssl.h),-DROSIE_HAS_TLS=1 -isystem $(WIN_DEPS_DIR)/include,) \
                  $(if $(wildcard $(WIN_DEPS_DIR)/include/opus/opus.h),-DROSIE_HAS_OPUS=1 -isystem $(WIN_DEPS_DIR)/include -isystem $(WIN_DEPS_DIR)/include/opus,)
WIN_NET_LIBS   := $(if $(wildcard $(WIN_DEPS_DIR)/lib/libmbedtls.a),-L$(WIN_DEPS_DIR)/lib -lmbedtls -lmbedx509 -lmbedcrypto,) \
                  $(if $(wildcard $(WIN_DEPS_DIR)/lib/libopus.a),-L$(WIN_DEPS_DIR)/lib -lopus,) \
                  -lwinhttp -lws2_32 -lbcrypt -ladvapi32 -lcrypt32
WIN_CFLAGS := -std=c17 -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
              -Isrc -isystem third_party $(WIN_ORT_INC) $(WIN_NET_CFLAGS) -O2 -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
              -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
              -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
              -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
              -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"
WIN_CXXFLAGS := -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -Wshadow -Isrc -O2
WIN_LIBS := -mwindows -static-libgcc $(WIN_NET_LIBS) -luser32 -lgdi32 -lshell32 -lole32 -loleaut32 -luuid -ld3d11 -ldxgi -ld2d1 -ldwrite -lwinmm -lm

.PHONY: win32-deps win32-check win32-release
win32-deps:
	@bash scripts/build-win32-deps.sh

win32-release: win32-deps
	@$(MAKE) win32-check
	@test -f .deps/win32/lib/libmbedtls.a || { echo "FATAL: Win32 release missing static mbedTLS!"; exit 1; }
	@test -f .deps/win32/lib/libopus.a    || { echo "FATAL: Win32 release missing static Opus!"; exit 1; }
	@x86_64-w64-mingw32-nm build/win32/rosie.exe | grep -q mbedtls_ssl_init || { echo "FATAL: build/win32/rosie.exe missing TLS 1.3 symbols!"; exit 1; }
	@x86_64-w64-mingw32-nm build/win32/rosie.exe | grep -q opus_encoder_create || { echo "FATAL: build/win32/rosie.exe missing Opus symbols!"; exit 1; }
	@x86_64-w64-mingw32-nm build/win32/RosieSetup.exe | grep -q mbedtls_ssl_init || { echo "FATAL: build/win32/RosieSetup.exe missing TLS 1.3 symbols!"; exit 1; }
	@echo "Verified Win32 release binaries (TLS 1.3 + Opus statically linked): build/win32/rosie.exe + build/win32/RosieSetup.exe"

win32-check: $(TP_WIN_LIB)
	@mkdir -p build/win32
	$(MINGW_CC) $(WIN_CFLAGS) tests/test_core.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_WIN_LIB) -o build/win32/rosie_core_tests.exe -static-libgcc $(WIN_NET_LIBS) -lm
	$(MINGW_CC) $(WIN_CFLAGS) tests/test_vault_store.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_WIN_LIB) -o build/win32/rosie_vault_tests.exe -static-libgcc $(WIN_NET_LIBS) -lm
	$(MINGW_CC) $(WIN_CFLAGS) tests/test_unified_db.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_WIN_LIB) -o build/win32/rosie_unified_db_tests.exe -static-libgcc $(WIN_NET_LIBS) -lm
	$(MINGW_CC) $(WIN_CFLAGS) tests/test_slice2_semantic.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_WIN_LIB) -o build/win32/rosie_slice2_tests.exe -static-libgcc $(WIN_NET_LIBS) -lm
	$(MINGW_CC) $(WIN_CFLAGS) tests/test_screen_stream.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c src/video/video_none.c $(TP_WIN_LIB) -o build/win32/rosie_screen_tests.exe -static-libgcc $(WIN_NET_LIBS) -lm
	$(MINGW_CXX) $(WIN_CXXFLAGS) -c src/win32/win_gpu.cpp -o build/win32/win_gpu.o
	$(MINGW_CXX) $(WIN_CXXFLAGS) -c src/win32/win_uia.cpp -o build/win32/win_uia.o
	$(MINGW_CXX) $(WIN_CXXFLAGS) -c src/win32/win_video_mf.cpp -o build/win32/win_video_mf.o
	$(MINGW_CXX) $(WIN_CXXFLAGS) -c src/win32/win_capture_dxgi.cpp -o build/win32/win_capture_dxgi.o
	$(MINGW_CXX) $(WIN_CXXFLAGS) -c src/win32/win_loopback.cpp -o build/win32/win_loopback.o
	$(MINGW_CXX) $(WIN_CXXFLAGS) -c src/win32/win_vmic.cpp -o build/win32/win_vmic.o
	$(MINGW_CC) $(WIN_CFLAGS) $(WIN_SRCS) build/win32/win_gpu.o build/win32/win_uia.o build/win32/win_video_mf.o build/win32/win_capture_dxgi.o build/win32/win_loopback.o build/win32/win_vmic.o $(TP_WIN_LIB) -o build/win32/rosie.exe $(WIN_LIBS)
	$(MINGW_CXX) $(WIN_CXXFLAGS) -isystem third_party $(WIN_NET_CFLAGS) -c src/win32/installer/win_setup.cpp -o build/win32/win_setup.o
	$(MINGW_CC) $(WIN_CFLAGS) build/win32/win_setup.o src/core/rosie_installer_plan.c src/core/rosie_cursor_plane.c src/core/rosie_base.c src/core/rosie_shortcuts.c src/core/rosie_config.c src/core/rosie_physics.c src/core/rosie_mascot.c src/core/rosie_qr.c src/core/rosie_pqc.c src/core/rosie_pq_session.c src/core/rosie_tls.c src/core/rosie_ws.c src/core/rosie_codec.c src/core/rosie_remote.c src/core/rosie_vwp.c src/core/rosie_vdisplay.c $(TP_WIN_LIB) -o build/win32/RosieSetup.exe -mwindows -static-libgcc $(WIN_NET_LIBS) -luser32 -lgdi32 -lshell32 -lcomdlg32 -lole32 -luuid -ldxgi -ld2d1 -ldwrite -ldwmapi -lwinmm -lm
	@echo "Cross-compiled Windows GPU+UIA+MF+WASAPI binaries + RosieSetup.exe cleanly!"

.PHONY: live-e2e-test
live-e2e-test:
	bash tests/test_live_human_e2e.sh

info:
	@echo "ASR_BACKEND     = $(ASR_BACKEND)"
	@echo "LLM_BACKEND     = $(LLM_BACKEND)"
	@echo "AUDIO_BACKEND   = $(AUDIO_BACKEND)"
	@echo "PREVIEW_BACKEND = $(PREVIEW_BACKEND)"
	@echo "WAKE_BACKEND    = $(WAKE_BACKEND)"
	@echo "ENABLE_HYPRLAND = $(ENABLE_HYPRLAND)"
	@echo "ENABLE_SWAY     = $(ENABLE_SWAY)"
	@echo "ENABLE_NIRI     = $(ENABLE_NIRI)"
	@echo "BUILD_PROFILE   = $(BUILD_PROFILE)"
	@echo "PKGS            = $(PKGS)"

-include $(DEPS)
