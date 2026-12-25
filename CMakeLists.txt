cmake_minimum_required(VERSION 3.16)
project(rosie LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Portable pure-C17 core library (ZERO GLib, ZERO GTK — builds on Linux, Windows MSVC/MinGW, macOS Clang!)
add_library(rosie_core STATIC
    src/core/rosie_base.c
    src/core/rosie_physics.c
    src/core/rosie_config.c
    src/core/rosie_hallucination.c
    src/core/rosie_voice_cmd.c
    src/core/rosie_history.c
    src/core/rosie_prompt.c
    src/core/rosie_glow.c
    src/core/rosie_hw.c
    src/core/rosie_audio_dsp.c
    src/core/rosie_synth.c
    src/core/rosie_shortcuts.c
    src/core/rosie_dock.c
    src/core/rosie_meeting_dsp.c
    src/core/rosie_meeting.c
    src/core/rosie_meeting_ui.c
    src/core/rosie_pipeline.c
    src/core/rosie_mascot.c
    src/core/rosie_cu_tiles.c
    src/core/rosie_cu_reid.c
    src/core/rosie_cu_tracker.c
    src/core/rosie_cu_scene.c
    src/core/rosie_cu_memory.c
    src/core/rosie_cu_exec.c
    src/core/rosie_cu_aapt.c
    src/core/rosie_cu_uijit.c
    src/core/rosie_cu_cortex.c
    src/core/rosie_cu_ground.c
    src/core/rosie_cu_tools.c
    src/core/rosie_cu_bridge.c
    src/core/rosie_cu_term.c
    src/core/rosie_cu_contracts.c
    src/core/rosie_cu_ledger.c
    src/core/rosie_cu_queue.c
    src/core/rosie_skills.c
    src/core/rosie_chat.c
    src/core/rosie_agent.c
    src/core/rosie_tts.c
)
target_include_directories(rosie_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(MSVC)
    target_compile_options(rosie_core PRIVATE /W4 /utf-8 /experimental:c11atomics /D_CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(rosie_core PRIVATE -Wall -Wextra -Wpedantic -Wshadow -D_POSIX_C_SOURCE=200809L)
    target_link_libraries(rosie_core PUBLIC m pthread)
endif()

# Standalone pure-C17 core unit tests (works on every OS with zero UI dependencies)
enable_testing()
add_executable(rosie_core_tests tests/test_core.c)
target_link_libraries(rosie_core_tests PRIVATE rosie_core)
add_test(NAME rosie_core_tests COMMAND rosie_core_tests)

# Native Windows C17 target (WASAPI + DirectComposition GPU HUD + ONNX Wake Word + 3-layer Game Guard)
if(WIN32)
    option(ROSIE_WIN_ENABLE_LLAMA "Link llama.cpp + libmtmd into rosie.exe (requires LLAMA_DIR)" ON)
    set(LLAMA_DIR "" CACHE PATH "Path to llama.cpp install prefix (containing include/ and lib/)")
    set(ONNXRUNTIME_DIR "" CACHE PATH "Optional path to ONNX Runtime SDK (containing include/onnxruntime_c_api.h)")

    set(ROSIE_WIN_SRCS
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
        src/audio/loopback_none.c
        src/screen/screen_none.c
    )

    add_executable(rosie WIN32 ${ROSIE_WIN_SRCS})
    target_link_libraries(rosie PRIVATE rosie_core user32 gdi32 shell32 ole32 d3d11 dxgi d2d1 dwrite winmm)

    if(ONNXRUNTIME_DIR)
        target_include_directories(rosie PRIVATE "${ONNXRUNTIME_DIR}/include")
    endif()

    if(ROSIE_WIN_ENABLE_LLAMA AND LLAMA_DIR)
        target_sources(rosie PRIVATE src/core/rosie_gemma_ctx.c)
        target_include_directories(rosie PRIVATE "${LLAMA_DIR}/include")
        target_link_directories(rosie PRIVATE "${LLAMA_DIR}/lib" "${LLAMA_DIR}/bin")
        target_link_libraries(rosie PRIVATE llama mtmd ggml ggml-base)
        target_compile_definitions(rosie PRIVATE ROSIE_HAS_LLAMA=1 ROSIE_HAS_MTMD=1)
    endif()

    if(MSVC)
        target_compile_options(rosie PRIVATE
            $<$<COMPILE_LANGUAGE:C>:/W4 /utf-8 /experimental:c11atomics /D_CRT_SECURE_NO_WARNINGS>
            $<$<COMPILE_LANGUAGE:CXX>:/W4 /utf-8 /EHs-c- /GR- /D_CRT_SECURE_NO_WARNINGS>
        )
    else()
        target_compile_options(rosie PRIVATE
            $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra -Wpedantic -Wshadow>
            $<$<COMPILE_LANGUAGE:CXX>:-Wall -Wextra -Wshadow -fno-exceptions -fno-rtti>
        )
    endif()
endif()

# Linux Wayland / GTK4 shell target (delegates to pkg-config just like Makefile)
if(UNIX AND NOT APPLE)
    option(ROSIE_BUILD_LINUX_HUD "Build the native Wayland GTK4 Layer-Shell HUD & daemon" ON)
    set(ROSIE_ASR_BACKEND     "gemma4"     CACHE STRING "gemma4|builtin|voxtype|stdin")
    set(ROSIE_LLM_BACKEND     "llamacpp"   CACHE STRING "llamacpp|openai|none")
    set(ROSIE_AUDIO_BACKEND   "pipewire"   CACHE STRING "pipewire|pulse|none")
    set(ROSIE_PREVIEW_BACKEND "gemma4"     CACHE STRING "gemma4|whispercpp|none")
    set(ROSIE_WAKE_BACKEND    "none"       CACHE STRING "openwakeword|none")

    if(ROSIE_BUILD_LINUX_HUD)
        find_package(PkgConfig REQUIRED)
        pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4 gtk4-layer-shell-0 cairo glib-2.0 gio-2.0 json-glib-1.0)

        set(ROSIE_LINUX_SRCS
            src/main.c
            src/state.c
            src/theme.c
            src/deliver.c
            src/caption.c
            src/render.c
            src/ui_pill.c
            src/picker.c
            src/settings.c
            src/meeting.c
            src/meeting_hud.c
            src/meeting_vault.c
            src/agent_hud.c
            src/chat_hud.c
            src/hud.c
            src/media/media_mpris.c
            src/compositor/compositor.c
            src/compositor/shortcut_portal.c
            src/cli/commands.c
            src/asr/asr_${ROSIE_ASR_BACKEND}.c
            src/llm/llm_${ROSIE_LLM_BACKEND}.c
            src/audio/audio_${ROSIE_AUDIO_BACKEND}.c
            src/preview/preview_${ROSIE_PREVIEW_BACKEND}.c
            src/wake/wake_${ROSIE_WAKE_BACKEND}.c
            src/screen/screen_wayland.c
            src/cu/retina_none.c
            src/cu/retina_vk.c
            src/cu/cu_onnx_reid.c
            src/cu/a11y_atspi.c
            src/cu/ocr_onnx.c
            src/cu/input_wayland.c
            src/cu/cortex_llm.c
            src/cu/cu_radar.c
            src/os/os_linux.c
        )
        if(ROSIE_AUDIO_BACKEND STREQUAL "pipewire")
            list(APPEND ROSIE_LINUX_SRCS src/audio/sound_pipewire.c src/audio/loopback_pipewire.c)
        else()
            list(APPEND ROSIE_LINUX_SRCS src/audio/sound_none.c src/audio/loopback_none.c)
        endif()

        set(ROSIE_LINK_LIBS rosie_core PkgConfig::GTK4)

        if(ROSIE_ASR_BACKEND STREQUAL "builtin" OR ROSIE_PREVIEW_BACKEND STREQUAL "whispercpp")
            pkg_check_modules(WHISPER REQUIRED IMPORTED_TARGET whisper)
            list(APPEND ROSIE_LINUX_SRCS src/core/rosie_whisper_ctx.c)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::WHISPER)
        endif()
        if(ROSIE_LLM_BACKEND STREQUAL "openai")
            pkg_check_modules(CURL REQUIRED IMPORTED_TARGET libcurl)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::CURL)
        endif()
        if(ROSIE_LLM_BACKEND STREQUAL "llamacpp" OR ROSIE_ASR_BACKEND STREQUAL "gemma4" OR ROSIE_PREVIEW_BACKEND STREQUAL "gemma4")
            pkg_check_modules(LLAMA REQUIRED IMPORTED_TARGET llama)
            list(APPEND ROSIE_LINUX_SRCS src/core/rosie_gemma_ctx.c)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::LLAMA)
        endif()
        if(ROSIE_ASR_BACKEND STREQUAL "gemma4" OR ROSIE_PREVIEW_BACKEND STREQUAL "gemma4")
            find_library(MTMD_LIB mtmd REQUIRED)
            list(APPEND ROSIE_LINK_LIBS ${MTMD_LIB})
        endif()
        if(ROSIE_AUDIO_BACKEND STREQUAL "pipewire")
            pkg_check_modules(PW REQUIRED IMPORTED_TARGET libpipewire-0.3)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::PW)
        elseif(ROSIE_AUDIO_BACKEND STREQUAL "pulse")
            pkg_check_modules(PA REQUIRED IMPORTED_TARGET libpulse-simple)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::PA)
        endif()
        if(ROSIE_WAKE_BACKEND STREQUAL "openwakeword")
            pkg_check_modules(ORT REQUIRED IMPORTED_TARGET libonnxruntime)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::ORT)
        endif()

        add_executable(rosie ${ROSIE_LINUX_SRCS})
        target_link_libraries(rosie PRIVATE ${ROSIE_LINK_LIBS})
        target_compile_definitions(rosie PRIVATE
            ROSIE_ASR_NAME="${ROSIE_ASR_BACKEND}"
            ROSIE_LLM_NAME="${ROSIE_LLM_BACKEND}"
            ROSIE_AUDIO_NAME="${ROSIE_AUDIO_BACKEND}"
            ROSIE_PREVIEW_NAME="${ROSIE_PREVIEW_BACKEND}"
            ROSIE_WAKE_NAME="${ROSIE_WAKE_BACKEND}"
            ROSIE_ENABLE_HYPRLAND=1
            ROSIE_ENABLE_SWAY=1
            ROSIE_ENABLE_NIRI=1
        )
        if(ROSIE_ASR_BACKEND STREQUAL "gemma4" OR ROSIE_PREVIEW_BACKEND STREQUAL "gemma4")
            target_compile_definitions(rosie PRIVATE ROSIE_HAS_MTMD=1)
        endif()
        target_compile_options(rosie PRIVATE -Wall -Wextra -Wpedantic -Wshadow -D_POSIX_C_SOURCE=200809L)
    endif()
endif()
