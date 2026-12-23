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
PKGS         := gtk4 gtk4-layer-shell-0 cairo glib-2.0 gio-2.0 json-glib-1.0
EXTRA_CFLAGS :=
EXTRA_LIBS   :=

ifeq ($(LLM_BACKEND),openai)
  PKGS += libcurl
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
  PKGS += libpipewire-0.3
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
    PKGS += libonnxruntime
  else
    EXTRA_CFLAGS += -isystem /usr/include/onnxruntime
    EXTRA_LIBS   += -lonnxruntime
  endif
endif

# Network stack: mbedTLS 3.x (TLS 1.3) + libopus (WAN voice codec)
NET_CFLAGS :=
NET_LIBS   :=
ifeq ($(shell PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig:$$PKG_CONFIG_PATH pkg-config --exists mbedtls && echo yes),yes)
  NET_CFLAGS += -DROSIE_HAS_TLS=1 $(patsubst -I%,-isystem %,$(shell PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig:$$PKG_CONFIG_PATH pkg-config --cflags mbedtls mbedx509 mbedcrypto))
  NET_LIBS   += $(shell PKG_CONFIG_PATH=/usr/lib/mbedtls3/pkgconfig:$$PKG_CONFIG_PATH pkg-config --libs mbedtls mbedx509 mbedcrypto)
endif
ifeq ($(shell pkg-config --exists opus && echo yes),yes)
  NET_CFLAGS += -DROSIE_HAS_OPUS=1 $(patsubst -I%,-isystem %,$(shell pkg-config --cflags opus))
  NET_LIBS   += $(shell pkg-config --libs opus)
endif
EXTRA_CFLAGS += $(NET_CFLAGS)
EXTRA_LIBS   += $(NET_LIBS)

# Mark pkg-config include dirs as system headers so -Wpedantic flags only our own C17 code
PKG_CFLAGS := $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(PKGS))) $(EXTRA_CFLAGS)
PKG_LIBS   := $(shell pkg-config --libs $(PKGS)) $(EXTRA_LIBS)

# Strict C17 warnings + compile-time feature defines
BASE_CFLAGS := -std=c17 -D_POSIX_C_SOURCE=200809L \
               -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
               -Isrc $(PKG_CFLAGS) \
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
             src/core/rosie_meeting_dsp.c \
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
             src/core/rosie_remote.c

SOUND_SRC    := $(if $(filter pipewire,$(AUDIO_BACKEND)),src/audio/sound_pipewire.c,src/audio/sound_none.c)
LOOPBACK_SRC := $(if $(filter pipewire,$(AUDIO_BACKEND)),src/audio/loopback_pipewire.c,src/audio/loopback_none.c)

# Linux shell + compile-time selected backend implementations (zero #ifdef soup)
SRCS := $(CORE_SRCS) \
        src/main.c \
        src/state.c \
        src/theme.c \
        src/deliver.c \
        src/caption.c \
        src/render.c \
        src/ui_pill.c \
        src/mascot_render.c \
        src/mascot_lab.c \
        src/picker.c \
        src/settings.c \
        src/meeting.c \
        src/meeting_hud.c \
        src/meeting_vault.c \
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
        src/screen/screen_wayland.c \
        src/preview/preview_$(PREVIEW_BACKEND).c \
        src/wake/wake_$(WAKE_BACKEND).c
ifeq ($(NEED_WHISPER),1)
  SRCS += src/core/rosie_whisper_ctx.c
endif
ifeq ($(NEED_LLAMA),1)
  SRCS += src/core/rosie_gemma_ctx.c
endif

OBJS := $(patsubst src/%.c,$(OBJDIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

.PHONY: all clean install uninstall info test

all: $(TARGET)

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)
	@echo "Built $@ (ASR=$(ASR_BACKEND), LLM=$(LLM_BACKEND), AUDIO=$(AUDIO_BACKEND), PREVIEW=$(PREVIEW_BACKEND), WAKE=$(WAKE_BACKEND), profile=$(BUILD_PROFILE))"

$(OBJDIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

install: $(TARGET)
	install -Dm755 $(TARGET) $(PREFIX)/bin/rosie
	install -Dm644 systemd/rosie.service $(HOME)/.config/systemd/user/rosie.service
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
	rm -f $(PREFIX)/bin/rosie

clean:
	rm -rf build

CORE_TEST_BIN := build/rosie-core-tests
CORE_TEST_CFLAGS := -std=c17 -D_POSIX_C_SOURCE=200809L \
                    -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
                    -Isrc $(NET_CFLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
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
             src/state.c \
             src/theme.c \
             src/caption.c \
             src/render.c
TEST_PKGS := cairo pangocairo glib-2.0 gio-2.0
TEST_CFLAGS := -std=c17 -D_POSIX_C_SOURCE=200809L \
               -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
               -Isrc $(NET_CFLAGS) $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(TEST_PKGS))) \
               -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
               -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
               -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
               -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
               -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
               -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"
TEST_LIBS := -fsanitize=address,undefined $(shell pkg-config --libs $(TEST_PKGS)) $(NET_LIBS) -lm -lpthread

test:
	@mkdir -p build
	$(CC) $(CORE_TEST_CFLAGS) tests/test_core.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c -o $(CORE_TEST_BIN) -fsanitize=address,undefined $(NET_LIBS) -lm -lpthread
	ASAN_OPTIONS=detect_leaks=0 ./$(CORE_TEST_BIN)
	$(CC) $(TEST_CFLAGS) $(TEST_SRCS) -o $(TEST_BIN) $(TEST_LIBS)
	ASAN_OPTIONS=detect_leaks=0 ./$(TEST_BIN)

# Cross-compile verification of Windows C17 core tests + Win32 GPU platform shell from Linux (requires mingw-w64)
MINGW_CC  := x86_64-w64-mingw32-gcc
MINGW_CXX := x86_64-w64-mingw32-g++
WIN_ORT_INC := $(if $(wildcard build/win32-onnx/onnxruntime-win-x64-*/include),-isystem $(firstword $(wildcard build/win32-onnx/onnxruntime-win-x64-*/include)),$(if $(wildcard /usr/include/onnxruntime),-isystem /usr/include/onnxruntime,))
WIN_SRCS := $(CORE_SRCS) \
            src/audio/sound_none.c \
            src/audio/loopback_none.c \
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
            src/win32/win_settings.c \
            src/win32/win_main.c
WIN_NET_CFLAGS := $(if $(wildcard build/win32-deps/include/mbedtls/ssl.h),-DROSIE_HAS_TLS=1 -isystem build/win32-deps/include,) \
                  $(if $(wildcard build/win32-deps/include/opus/opus.h),-DROSIE_HAS_OPUS=1 -isystem build/win32-deps/include/opus,)
WIN_NET_LIBS   := $(if $(wildcard build/win32-deps/lib/libmbedtls.a),-Lbuild/win32-deps/lib -lmbedtls -lmbedx509 -lmbedcrypto,) \
                  $(if $(wildcard build/win32-deps/lib/libopus.a),-Lbuild/win32-deps/lib -lopus,) \
                  -lws2_32 -lbcrypt
WIN_CFLAGS := -std=c17 -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
              -Isrc $(WIN_ORT_INC) $(WIN_NET_CFLAGS) -O2 -DROSIE_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
              -DROSIE_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
              -DROSIE_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
              -DROSIE_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
              -DROSIE_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"
WIN_CXXFLAGS := -std=c++17 -fno-exceptions -fno-rtti -Wall -Wextra -Wshadow -Isrc -O2
WIN_LIBS := -mwindows -static-libgcc $(WIN_NET_LIBS) -luser32 -lgdi32 -lshell32 -lole32 -ld3d11 -ldxgi -ld2d1 -ldwrite -lwinmm -lm

.PHONY: win32-check
win32-check:
	@mkdir -p build/win32
	$(MINGW_CC) $(WIN_CFLAGS) tests/test_core.c $(CORE_SRCS) src/audio/sound_none.c src/audio/loopback_none.c src/screen/screen_none.c -o build/win32/rosie_core_tests.exe -static-libgcc $(WIN_NET_LIBS) -lm
	$(MINGW_CXX) $(WIN_CXXFLAGS) -c src/win32/win_gpu.cpp -o build/win32/win_gpu.o
	$(MINGW_CC) $(WIN_CFLAGS) $(WIN_SRCS) build/win32/win_gpu.o -o build/win32/rosie.exe $(WIN_LIBS)
	@echo "Cross-compiled Windows GPU binaries cleanly: build/win32/rosie.exe & build/win32/rosie_core_tests.exe"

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
