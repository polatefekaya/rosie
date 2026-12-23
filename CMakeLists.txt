cmake_minimum_required(VERSION 3.16)
project(volly LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Portable pure-C17 core library (ZERO GLib, ZERO GTK — builds on Linux, Windows MSVC/MinGW, macOS Clang!)
add_library(volly_core STATIC
    src/core/volly_base.c
    src/core/volly_physics.c
    src/core/volly_config.c
    src/core/volly_hallucination.c
    src/core/volly_voice_cmd.c
    src/core/volly_history.c
    src/core/volly_prompt.c
    src/core/volly_glow.c
    src/core/volly_hw.c
    src/core/volly_audio_dsp.c
    src/core/volly_synth.c
    src/core/volly_pipeline.c
    src/core/volly_mascot.c
)
target_include_directories(volly_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(volly_core PRIVATE /W4 /utf-8 /experimental:c11atomics /D_CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(volly_core PRIVATE -Wall -Wextra -Wpedantic -Wshadow -D_POSIX_C_SOURCE=200809L)
    target_link_libraries(volly_core PUBLIC m pthread)
endif()

# Standalone pure-C17 core unit tests (works on every OS with zero UI dependencies)
enable_testing()
add_executable(volly_core_tests tests/test_core.c)
target_link_libraries(volly_core_tests PRIVATE volly_core)
add_test(NAME volly_core_tests COMMAND volly_core_tests)

# Native Windows C17 target (WASAPI + DirectComposition GPU HUD + ONNX Wake Word + 3-layer Game Guard)
if(WIN32)
    option(VOLLY_WIN_ENABLE_LLAMA "Link llama.cpp + libmtmd into volly.exe (requires LLAMA_DIR)" ON)
    set(LLAMA_DIR "" CACHE PATH "Path to llama.cpp install prefix (containing include/ and lib/)")
    set(ONNXRUNTIME_DIR "" CACHE PATH "Optional path to ONNX Runtime SDK (containing include/onnxruntime_c_api.h)")

    set(VOLLY_WIN_SRCS
        src/win32/win_gpu.cpp
        src/win32/win_audio.c
        src/win32/win_media.c
        src/win32/win_hotkeys.c
        src/win32/win_deliver.c
        src/win32/win_game_guard.c
        src/win32/win_tray.c
        src/win32/win_wake.c
        src/win32/win_hud.c
        src/win32/win_picker.c
        src/win32/win_settings.c
        src/win32/win_main.c
        src/audio/sound_none.c
        src/screen/screen_none.c
    )

    add_executable(volly WIN32 ${VOLLY_WIN_SRCS})
    target_link_libraries(volly PRIVATE volly_core user32 gdi32 shell32 ole32 d3d11 dxgi d2d1 dwrite winmm)

    if(ONNXRUNTIME_DIR)
        target_include_directories(volly PRIVATE "${ONNXRUNTIME_DIR}/include")
    endif()

    if(VOLLY_WIN_ENABLE_LLAMA AND LLAMA_DIR)
        target_sources(volly PRIVATE src/core/volly_gemma_ctx.c)
        target_include_directories(volly PRIVATE "${LLAMA_DIR}/include")
        target_link_directories(volly PRIVATE "${LLAMA_DIR}/lib" "${LLAMA_DIR}/bin")
        target_link_libraries(volly PRIVATE llama mtmd ggml ggml-base)
        target_compile_definitions(volly PRIVATE VOLLY_HAS_LLAMA=1 VOLLY_HAS_MTMD=1)
    endif()

    if(MSVC)
        target_compile_options(volly PRIVATE
            $<$<COMPILE_LANGUAGE:C>:/W4 /utf-8 /experimental:c11atomics /D_CRT_SECURE_NO_WARNINGS>
            $<$<COMPILE_LANGUAGE:CXX>:/W4 /utf-8 /EHs-c- /GR- /D_CRT_SECURE_NO_WARNINGS>
        )
    else()
        target_compile_options(volly PRIVATE
            $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra -Wpedantic -Wshadow>
            $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wshadow -fno-exceptions -fno-rtti>
        )
    endif()
endif()

# Linux Wayland / GTK4 shell target (delegates to pkg-config just like Makefile)
if(UNIX AND NOT APPLE)
    option(VOLLY_BUILD_LINUX_HUD "Build the native Wayland GTK4 Layer-Shell HUD & daemon" ON)
    set(VOLLY_ASR_BACKEND     "gemma4"     CACHE STRING "gemma4|builtin|voxtype|stdin")
    set(VOLLY_LLM_BACKEND     "llamacpp"   CACHE STRING "llamacpp|openai|none")
    set(VOLLY_AUDIO_BACKEND   "pipewire"   CACHE STRING "pipewire|pulse|none")
    set(VOLLY_PREVIEW_BACKEND "gemma4"     CACHE STRING "gemma4|whispercpp|none")
    set(VOLLY_WAKE_BACKEND    "none"       CACHE STRING "openwakeword|none")

    if(VOLLY_BUILD_LINUX_HUD)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4 gtk4-layer-shell-0 cairo glib-2.0 gio-2.0 json-glib-1.0)

        set(VOLLY_LINUX_SRCS
            src/main.c
            src/state.c
            src/theme.c
            src/deliver.c
            src/caption.c
            src/render.c
            src/picker.c
            src/settings.c
            src/hud.c
            src/media/media_mpris.c
            src/compositor/compositor.c
            src/cli/commands.c
            src/asr/asr_${VOLLY_ASR_BACKEND}.c
            src/llm/llm_${VOLLY_LLM_BACKEND}.c
            src/audio/audio_${VOLLY_AUDIO_BACKEND}.c
            src/preview/preview_${VOLLY_PREVIEW_BACKEND}.c
            src/wake/wake_${VOLLY_WAKE_BACKEND}.c
            src/screen/screen_wayland.c
        )
        if(VOLLY_AUDIO_BACKEND STREQUAL "pipewire")
            list(APPEND VOLLY_LINUX_SRCS src/audio/sound_pipewire.c)
        else()
            list(APPEND VOLLY_LINUX_SRCS src/audio/sound_none.c)
        endif()

        set(VOLLY_LINK_LIBS volly_core PkgConfig::GTK4)

        if(VOLLY_ASR_BACKEND STREQUAL "builtin" OR VOLLY_PREVIEW_BACKEND STREQUAL "whispercpp")
            pkg_check_modules(WHISPER REQUIRED IMPORTED_TARGET whisper)
            list(APPEND VOLLY_LINUX_SRCS src/core/volly_whisper_ctx.c)
            list(APPEND VOLLY_LINK_LIBS PkgConfig::WHISPER)
        endif()
        if(VOLLY_LLM_BACKEND STREQUAL "openai")
            pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
            list(APPEND VOLLY_LINK_LIBS PkgConfig::CURL)
        endif()
        if(VOLLY_LLM_BACKEND STREQUAL "llamacpp" OR VOLLY_ASR_BACKEND STREQUAL "gemma4" OR VOLLY_PREVIEW_BACKEND STREQUAL "gemma4")
            pkg_check_modules(LLAMA REQUIRED IMPORTED_TARGET llama)
            list(APPEND VOLLY_LINUX_SRCS src/core/volly_gemma_ctx.c)
            list(APPEND VOLLY_LINK_LIBS PkgConfig::LLAMA)
        endif()
        if(VOLLY_ASR_BACKEND STREQUAL "gemma4" OR VOLLY_PREVIEW_BACKEND STREQUAL "gemma4")
            find_library(MTMD_LIB mtmd REQUIRED)
            list(APPEND VOLLY_LINK_LIBS ${MTMD_LIB})
        endif()
        if(VOLLY_AUDIO_BACKEND STREQUAL "pipewire")
            pkg_check_modules(PW REQUIRED IMPORTED_TARGET libpipewire-0.3)
            list(APPEND VOLLY_LINK_LIBS PkgConfig::PW)
        elseif(VOLLY_AUDIO_BACKEND STREQUAL "pulse")
            pkg_check_modules(PA REQUIRED IMPORTED_TARGET libpulse-simple)
            list(APPEND VOLLY_LINK_LIBS PkgConfig::PA)
        endif()
        if(VOLLY_WAKE_BACKEND STREQUAL "openwakeword")
            pkg_check_modules(ORT REQUIRED IMPORTED_TARGET libonnxruntime)
            list(APPEND VOLLY_LINK_LIBS PkgConfig::ORT)
        endif()

        add_executable(volly ${VOLLY_LINUX_SRCS})
        target_link_libraries(volly PRIVATE ${VOLLY_LINK_LIBS})
        target_compile_definitions(volly PRIVATE
            VOLLY_ASR_NAME="${VOLLY_ASR_BACKEND}"
            VOLLY_LLM_NAME="${VOLLY_LLM_BACKEND}"
            VOLLY_AUDIO_NAME="${VOLLY_AUDIO_BACKEND}"
            VOLLY_PREVIEW_NAME="${VOLLY_PREVIEW_BACKEND}"
            VOLLY_WAKE_NAME="${VOLLY_WAKE_BACKEND}"
            VOLLY_ENABLE_HYPRLAND=1
            VOLLY_ENABLE_SWAY=1
            VOLLY_ENABLE_NIRI=1
        )
        if(VOLLY_ASR_BACKEND STREQUAL "gemma4" OR VOLLY_PREVIEW_BACKEND STREQUAL "gemma4")
            target_compile_definitions(volly PRIVATE VOLLY_HAS_MTMD=1)
        endif()
        target_compile_options(volly PRIVATE -Wall -Wextra -Wpedantic -Wshadow -D_POSIX_C_SOURCE=200809L)
    endif()
endif()
