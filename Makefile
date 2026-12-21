# voxglow — Native C17 Makefile
# Reads compile-time feature toggles from build.conf (overridable on CLI).

-include build.conf

CC      ?= gcc
TARGET  := build/voxglow
OBJDIR  := build/obj

# Validate backend choices early with clear error messages
ifeq ($(filter $(ASR_BACKEND),voxtype stdin),)
  $(error Unsupported ASR_BACKEND='$(ASR_BACKEND)'. Expected: voxtype or stdin)
endif
ifeq ($(filter $(LLM_BACKEND),openai none),)
  $(error Unsupported LLM_BACKEND='$(LLM_BACKEND)'. Expected: openai or none)
endif
ifeq ($(filter $(AUDIO_BACKEND),pipewire pulse none),)
  $(error Unsupported AUDIO_BACKEND='$(AUDIO_BACKEND)'. Expected: pipewire, pulse, or none)
endif
ifeq ($(filter $(PREVIEW_BACKEND),whispercpp none),)
  $(error Unsupported PREVIEW_BACKEND='$(PREVIEW_BACKEND)'. Expected: whispercpp or none)
endif

# Package dependencies via pkg-config (only linked when the matching backend is enabled)
PKGS := gtk4 gtk4-layer-shell-0 cairo glib-2.0 gio-2.0 json-glib-1.0
ifeq ($(LLM_BACKEND),openai)
  PKGS += libcurl
endif
ifeq ($(AUDIO_BACKEND),pipewire)
  PKGS += libpipewire-0.3
endif
ifeq ($(AUDIO_BACKEND),pulse)
  PKGS += libpulse-simple
endif
ifeq ($(PREVIEW_BACKEND),whispercpp)
  PKGS += whisper
endif

# Mark pkg-config include dirs as system headers so -Wpedantic flags only our own C17 code
PKG_CFLAGS := $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(PKGS)))
PKG_LIBS   := $(shell pkg-config --libs $(PKGS))

# Strict C17 warnings + compile-time feature defines
BASE_CFLAGS := -std=c17 -D_POSIX_C_SOURCE=200809L \
               -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
               -Isrc $(PKG_CFLAGS) \
               -DVOXGLOW_ASR_NAME=\"$(ASR_BACKEND)\" \
               -DVOXGLOW_LLM_NAME=\"$(LLM_BACKEND)\" \
               -DVOXGLOW_AUDIO_NAME=\"$(AUDIO_BACKEND)\" \
               -DVOXGLOW_PREVIEW_NAME=\"$(PREVIEW_BACKEND)\" \
               -DVOXGLOW_ENABLE_HYPRLAND=$(ENABLE_HYPRLAND) \
               -DVOXGLOW_ENABLE_SWAY=$(ENABLE_SWAY) \
               -DVOXGLOW_ENABLE_NIRI=$(ENABLE_NIRI) \
               -DVOXGLOW_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
               -DVOXGLOW_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
               -DVOXGLOW_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
               -DVOXGLOW_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
               -DVOXGLOW_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"

ifeq ($(BUILD_PROFILE),debug)
  CFLAGS  := $(BASE_CFLAGS) -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer
  LDFLAGS := -fsanitize=address,undefined $(PKG_LIBS) -lm -lpthread
else
  CFLAGS  := $(BASE_CFLAGS) -O2 -flto=auto -DNDEBUG
  LDFLAGS := -O2 -flto=auto $(PKG_LIBS) -lm -lpthread
endif

# Core sources + compile-time selected backend implementations (zero #ifdef soup)
SRCS := src/main.c \
        src/config.c \
        src/state.c \
        src/theme.c \
        src/physics.c \
        src/caption.c \
        src/render.c \
        src/picker.c \
        src/hud.c \
        src/compositor/compositor.c \
        src/cli/commands.c \
        src/asr/asr_$(ASR_BACKEND).c \
        src/llm/llm_$(LLM_BACKEND).c \
        src/audio/audio_$(AUDIO_BACKEND).c \
        src/preview/preview_$(PREVIEW_BACKEND).c

OBJS := $(patsubst src/%.c,$(OBJDIR)/%.o,$(SRCS))
DEPS := $(OBJS:.o=.d)

.PHONY: all clean install uninstall info test

all: $(TARGET)

$(TARGET): $(OBJS)
	@mkdir -p $(dir $@)
	$(CC) $(OBJS) -o $@ $(LDFLAGS)
	@echo "Built $@ (ASR=$(ASR_BACKEND), LLM=$(LLM_BACKEND), AUDIO=$(AUDIO_BACKEND), PREVIEW=$(PREVIEW_BACKEND), profile=$(BUILD_PROFILE))"

$(OBJDIR)/%.o: src/%.c
	@mkdir -p $(dir $@)
	$(CC) $(CFLAGS) -MMD -MP -c $< -o $@

install: $(TARGET)
	install -Dm755 $(TARGET) $(PREFIX)/bin/voxglow
	install -Dm644 systemd/voxglow.service $(HOME)/.config/systemd/user/voxglow.service
	@echo "Installed voxglow to $(PREFIX)/bin/voxglow"

uninstall:
	rm -f $(PREFIX)/bin/voxglow

clean:
	rm -rf build

TEST_BIN  := build/voxglow-tests
TEST_SRCS := tests/test_main.c \
             src/config.c \
             src/state.c \
             src/theme.c \
             src/physics.c \
             src/caption.c \
             src/render.c
TEST_PKGS := cairo pangocairo glib-2.0 gio-2.0 json-glib-1.0
TEST_CFLAGS := -std=c17 -D_POSIX_C_SOURCE=200809L \
               -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration \
               -Isrc $(patsubst -I%,-isystem %,$(shell pkg-config --cflags $(TEST_PKGS))) \
               -O1 -g -fsanitize=address,undefined -fno-omit-frame-pointer \
               -DVOXGLOW_DEFAULT_POSITION=\"$(DEFAULT_POSITION)\" \
               -DVOXGLOW_DEFAULT_PALETTE=\"$(DEFAULT_PALETTE)\" \
               -DVOXGLOW_DEFAULT_LLM_URL=\"$(DEFAULT_LLM_URL)\" \
               -DVOXGLOW_DEFAULT_LLM_MODEL=\"$(DEFAULT_LLM_MODEL)\" \
               -DVOXGLOW_DEFAULT_PREVIEW_MODEL=\"$(DEFAULT_PREVIEW_MODEL)\"
TEST_LIBS := -fsanitize=address,undefined $(shell pkg-config --libs $(TEST_PKGS)) -lm

test:
	@mkdir -p build
	$(CC) $(TEST_CFLAGS) $(TEST_SRCS) -o $(TEST_BIN) $(TEST_LIBS)
	ASAN_OPTIONS=detect_leaks=0 ./$(TEST_BIN)

info:
	@echo "ASR_BACKEND     = $(ASR_BACKEND)"
	@echo "LLM_BACKEND     = $(LLM_BACKEND)"
	@echo "AUDIO_BACKEND   = $(AUDIO_BACKEND)"
	@echo "PREVIEW_BACKEND = $(PREVIEW_BACKEND)"
	@echo "ENABLE_HYPRLAND = $(ENABLE_HYPRLAND)"
	@echo "ENABLE_SWAY     = $(ENABLE_SWAY)"
	@echo "ENABLE_NIRI     = $(ENABLE_NIRI)"
	@echo "BUILD_PROFILE   = $(BUILD_PROFILE)"
	@echo "PKGS            = $(PKGS)"

-include $(DEPS)
