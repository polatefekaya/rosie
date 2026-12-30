cmake_minimum_required(VERSION 3.16)
project(rosie LANGUAGES C CXX)

set(CMAKE_C_STANDARD 17)
set(CMAKE_C_STANDARD_REQUIRED ON)
set(CMAKE_C_EXTENSIONS OFF)
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# Keep in 100% sync with Makefile's CORE_SRCS (76 portable pure-C17 core units;
# ZERO GLib / ZERO GTK — builds on Linux, Windows MSVC/MinGW, and macOS Clang).
set(ROSIE_CORE_SRCS
    src/core/rosie_base.c
    src/core/rosie_physics.c
    src/core/rosie_config.c
    src/core/rosie_hallucination.c
    src/core/rosie_voice_cmd.c
    src/core/rosie_history.c
    src/core/rosie_prompt.c
    src/core/rosie_glow.c
    src/core/rosie_mascot.c
    src/core/rosie_synth.c
    src/core/rosie_shortcuts.c
    src/core/rosie_dock.c
    src/core/rosie_caption.c
    src/core/rosie_meeting_dsp.c
    src/core/rosie_meeting_auto.c
    src/core/rosie_speaker.c
    src/core/rosie_meeting.c
    src/core/rosie_meeting_ui.c
    src/core/rosie_hw.c
    src/core/rosie_audio_dsp.c
    src/core/rosie_pipeline.c
    src/core/rosie_vwp.c
    src/core/rosie_codec.c
    src/core/rosie_qr.c
    src/core/rosie_tls.c
    src/core/rosie_ws.c
    src/core/rosie_server.c
    src/core/rosie_remote.c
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
    src/core/rosie_cu_bridges.c
    src/core/rosie_cu_pty.c
    src/core/rosie_cu_cdp.c
    src/core/rosie_cu_bidi.c
    src/core/rosie_mcp.c
    src/core/rosie_cu_term.c
    src/core/rosie_cu_contracts.c
    src/core/rosie_cu_ledger.c
    src/core/rosie_cu_presence.c
    src/core/rosie_cu_queue.c
    src/core/rosie_cu_desktop_ctx.c
    src/core/rosie_memory.c
    src/core/rosie_skills.c
    src/core/rosie_intent.c
    src/core/rosie_workflow_anchor.c
    src/core/rosie_workflow_recover.c
    src/core/rosie_workflow_state.c
    src/core/rosie_workflow.c
    src/core/rosie_workflow_builder.c
    src/core/rosie_platform_parse.c
    src/core/rosie_keymap.c
    src/core/rosie_pqc.c
    src/core/rosie_pq_session.c
    src/core/rosie_authz.c
    src/core/rosie_privacy.c
    src/core/rosie_identity.c
    src/core/rosie_os_actions.c
    src/core/rosie_os_control.c
    src/core/rosie_chat_store.c
    src/core/rosie_vault_rag.c
    src/core/rosie_db.c
    src/core/rosie_doc_extract.c
    src/core/rosie_vault_store.c
    src/core/rosie_vault_ui.c
    src/core/rosie_sqlite_stores.c
    src/core/rosie_embedder.c
    src/core/rosie_kg_extract.c
    src/core/rosie_jpeg.c
    src/core/rosie_video_enc.c
    src/core/rosie_udp_media.c
    src/core/rosie_screen_stream.c
    src/core/rosie_iot.c
    src/core/rosie_action_bus.c
    src/core/rosie_hub_model.c
    src/core/rosie_runtime.c
    src/core/rosie_chat.c
    src/core/rosie_agent_parse.c
    src/core/rosie_agent.c
    src/core/rosie_tts.c
)

# Vendored MIT/Public-Domain single-file libraries (SQLite3 + FTS5, md4c, miniz, yxml)
add_library(rosie_third_party STATIC
    third_party/sqlite3.c
    third_party/md4c.c
    third_party/miniz.c
    third_party/yxml.c
)
target_compile_definitions(rosie_third_party PUBLIC
    SQLITE_ENABLE_FTS5=1
    SQLITE_THREADSAFE=1
    SQLITE_DEFAULT_WAL_SYNCHRONOUS=2
    SQLITE_DQS=0
    SQLITE_OMIT_LOAD_EXTENSION=1
    SQLITE_USE_URI=1
)
target_include_directories(rosie_third_party SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/third_party)
if(NOT MSVC)
    target_compile_options(rosie_third_party PRIVATE -w)
endif()

add_library(rosie_core STATIC ${ROSIE_CORE_SRCS})
target_include_directories(rosie_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)
target_link_libraries(rosie_core PUBLIC rosie_third_party)

# Optional network stack: mbedTLS 3.x (TLS 1.3) + libopus (WAN voice codec)
set(ROSIE_HAS_TLS 0)
if(UNIX)
    find_package(PkgConfig QUIET)
    if(PkgConfig_FOUND)
        set(_ROSIE_SAVED_PKG_PATH "$ENV{PKG_CONFIG_PATH}")
        if(EXISTS "/usr/lib/mbedtls3/pkgconfig")
            if(_ROSIE_SAVED_PKG_PATH)
                set(ENV{PKG_CONFIG_PATH} "/usr/lib/mbedtls3/pkgconfig:${_ROSIE_SAVED_PKG_PATH}")
            else()
                set(ENV{PKG_CONFIG_PATH} "/usr/lib/mbedtls3/pkgconfig")
            endif()
        endif()
        pkg_check_modules(MBEDTLS QUIET IMPORTED_TARGET mbedtls mbedx509 mbedcrypto)
        set(ENV{PKG_CONFIG_PATH} "${_ROSIE_SAVED_PKG_PATH}")
        if(MBEDTLS_FOUND)
            set(ROSIE_HAS_TLS 1)
            target_compile_definitions(rosie_core PUBLIC ROSIE_HAS_TLS=1)
            target_link_libraries(rosie_core PUBLIC PkgConfig::MBEDTLS)
        endif()

        pkg_check_modules(OPUS QUIET IMPORTED_TARGET opus)
        if(OPUS_FOUND)
            target_compile_definitions(rosie_core PUBLIC ROSIE_HAS_OPUS=1)
            target_link_libraries(rosie_core PUBLIC PkgConfig::OPUS)
        endif()
    endif()
elseif(WIN32)
    set(ROSIE_WIN_DEPS_DIR "" CACHE PATH "Optional prefix with Win32 mbedTLS / Opus include/ and lib/")
    if(ROSIE_WIN_DEPS_DIR AND EXISTS "${ROSIE_WIN_DEPS_DIR}/include/mbedtls/ssl.h")
        set(ROSIE_HAS_TLS 1)
        target_compile_definitions(rosie_core PUBLIC ROSIE_HAS_TLS=1)
        target_include_directories(rosie_core PUBLIC "${ROSIE_WIN_DEPS_DIR}/include")
        target_link_directories(rosie_core PUBLIC "${ROSIE_WIN_DEPS_DIR}/lib")
        target_link_libraries(rosie_core PUBLIC mbedtls mbedx509 mbedcrypto)
    endif()
    if(ROSIE_WIN_DEPS_DIR AND EXISTS "${ROSIE_WIN_DEPS_DIR}/include/opus/opus.h")
        target_compile_definitions(rosie_core PUBLIC ROSIE_HAS_OPUS=1)
        target_include_directories(rosie_core PUBLIC "${ROSIE_WIN_DEPS_DIR}/include/opus")
        target_link_directories(rosie_core PUBLIC "${ROSIE_WIN_DEPS_DIR}/lib")
        target_link_libraries(rosie_core PUBLIC opus)
    endif()
endif()

if(MSVC)
    target_compile_options(rosie_core PRIVATE /W4 /utf-8 /experimental:c11atomics /D_CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(rosie_core PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration)
    if(NOT WIN32)
        target_compile_options(rosie_core PRIVATE -D_POSIX_C_SOURCE=200809L)
        target_link_libraries(rosie_core PUBLIC m pthread)
    else()
        target_link_libraries(rosie_core PUBLIC m)
    endif()
endif()

if(WIN32)
    # Winsock2, BCrypt CSPRNG, Advapi32 ACLs, Crypt32 DPAPI
    target_link_libraries(rosie_core PUBLIC ws2_32 bcrypt advapi32 crypt32)
endif()

# Standalone pure-C17 core unit tests (works on every OS with zero UI dependencies)
enable_testing()
add_executable(rosie_core_tests
    tests/test_core.c
    src/audio/sound_none.c
    src/audio/loopback_none.c
    src/screen/screen_none.c
    src/video/video_none.c
)
target_link_libraries(rosie_core_tests PRIVATE rosie_core)
add_test(NAME rosie_core_tests COMMAND rosie_core_tests)

# Standalone Zero-GTK, Zero-Wayland, Zero-GPU Pure-C17 Reference Satellite
set(ROSIE_SAT_SRCS
    src/satellite/rosie_satellite.c
    src/core/rosie_base.c
    src/core/rosie_pqc.c
    src/core/rosie_vwp.c
    src/core/rosie_pq_session.c
    src/core/rosie_glow.c
)
if(ROSIE_HAS_TLS)
    list(APPEND ROSIE_SAT_SRCS src/core/rosie_tls.c src/core/rosie_ws.c)
endif()
add_executable(rosie-satellite ${ROSIE_SAT_SRCS})
target_include_directories(rosie-satellite PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src)
if(ROSIE_HAS_TLS)
    target_compile_definitions(rosie-satellite PRIVATE ROSIE_HAS_TLS=1)
    if(UNIX AND TARGET PkgConfig::MBEDTLS)
        target_link_libraries(rosie-satellite PRIVATE PkgConfig::MBEDTLS)
    elseif(WIN32)
        target_include_directories(rosie-satellite PRIVATE "${ROSIE_WIN_DEPS_DIR}/include")
        target_link_directories(rosie-satellite PRIVATE "${ROSIE_WIN_DEPS_DIR}/lib")
        target_link_libraries(rosie-satellite PRIVATE mbedtls mbedx509 mbedcrypto)
    endif()
endif()
if(MSVC)
    target_compile_options(rosie-satellite PRIVATE /W4 /utf-8 /experimental:c11atomics /D_CRT_SECURE_NO_WARNINGS)
else()
    target_compile_options(rosie-satellite PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration)
    if(NOT WIN32)
        target_compile_options(rosie-satellite PRIVATE -D_POSIX_C_SOURCE=200809L)
        target_link_libraries(rosie-satellite PRIVATE m pthread)
    else()
        target_link_libraries(rosie-satellite PRIVATE m)
    endif()
endif()
if(WIN32)
    target_link_libraries(rosie-satellite PRIVATE ws2_32 bcrypt advapi32 crypt32)
endif()

# Native Windows C17/C++17 target (WASAPI + DirectComposition GPU HUD + UIA + ONNX Wake Word + Game Guard)
if(WIN32)
    option(ROSIE_WIN_ENABLE_LLAMA "Link llama.cpp + libmtmd into rosie.exe (requires LLAMA_DIR)" ON)
    set(LLAMA_DIR "" CACHE PATH "Path to llama.cpp install prefix (containing include/ and lib/)")
    set(ONNXRUNTIME_DIR "" CACHE PATH "Optional path to ONNX Runtime SDK (containing include/onnxruntime_c_api.h)")

    # Keep in 100% sync with Makefile's WIN_SRCS + win_gpu.cpp + win_uia.cpp
    set(ROSIE_WIN_SRCS
        src/win32/win_gpu.cpp
        src/win32/win_uia.cpp
        src/win32/win_video_mf.cpp
        src/win32/win_capture_dxgi.cpp
        src/win32/win_loopback.cpp
        src/win32/win_audio.c
        src/win32/win_media.c
        src/win32/win_hotkeys.c
        src/win32/win_deliver.c
        src/win32/win_game_guard.c
        src/win32/win_tray.c
        src/win32/win_wake.c
        src/win32/win_hud.c
        src/win32/win_picker.c
        src/win32/win_crop.c
        src/win32/win_input.c
        src/win32/win_agent.c
        src/win32/win_settings.c
        src/win32/win_main.c
        src/audio/sound_none.c
        src/screen/screen_none.c
    )

    add_executable(rosie WIN32 ${ROSIE_WIN_SRCS})
    target_link_libraries(rosie PRIVATE
        rosie_core
        user32 gdi32 shell32 ole32 oleaut32 uuid
        d3d11 dxgi d2d1 dwrite winmm
        ws2_32 bcrypt advapi32 crypt32
    )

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
            $<$<COMPILE_LANGUAGE:C>:-Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration>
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
        pkg_check_modules(GTK4 REQUIRED IMPORTED_TARGET gtk4 gtk4-layer-shell-0 cairo glib-2.0 gio-2.0 json-glib-1.0 wayland-client)

        set(ROSIE_LINUX_SRCS
            src/main.c
            src/state.c
            src/theme.c
            src/deliver.c
            src/caption.c
            src/render.c
            src/ui_overlay.c
            src/ui_pill.c
            src/ui_list.c
            src/mascot_render.c
            src/mascot_lab.c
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
            src/cu/retina_vk.c
            src/cu/capture_portal_pw.c
            src/cu/capture_x11.c
            src/cu/capture_linux.c
            src/cu/cu_onnx_reid.c
            src/cu/a11y_atspi.c
            src/cu/ocr_onnx.c
            src/cu/input_wayland.c
            src/cu/input_portal.c
            src/cu/input_x11.c
            src/cu/cortex_llm.c
            src/cu/cu_tools_linux.c
            src/cu/vision_specialist.c
            src/cu/agent_linux.c
            src/cu/cu_radar.c
            src/os/os_linux.c
        )
        if(ROSIE_AUDIO_BACKEND STREQUAL "pipewire")
            list(APPEND ROSIE_LINUX_SRCS src/audio/sound_pipewire.c src/audio/loopback_pipewire.c)
        else()
            list(APPEND ROSIE_LINUX_SRCS src/audio/sound_none.c src/audio/loopback_none.c)
        endif()

        set(ROSIE_LINK_LIBS rosie_core PkgConfig::GTK4)
        set(ROSIE_EXTRA_DEFS "")
        set(ROSIE_GEN_DIR "${CMAKE_CURRENT_BINARY_DIR}/gen")
        file(MAKE_DIRECTORY "${ROSIE_GEN_DIR}")

        # Wayland staging protocols + wlr virtual-pointer (matching Makefile)
        find_program(WAYLAND_SCANNER wayland-scanner)
        set(WL_PROTO_DIR "/usr/share/wayland-protocols/staging")
        set(_WL_PROTO_XMLS
            "ext-foreign-toplevel-list-v1:${WL_PROTO_DIR}/ext-foreign-toplevel-list/ext-foreign-toplevel-list-v1.xml"
            "ext-image-capture-source-v1:${WL_PROTO_DIR}/ext-image-capture-source/ext-image-capture-source-v1.xml"
            "ext-image-copy-capture-v1:${WL_PROTO_DIR}/ext-image-copy-capture/ext-image-copy-capture-v1.xml"
            "wlr-virtual-pointer-unstable-v1:${CMAKE_CURRENT_SOURCE_DIR}/protocols/wlr-virtual-pointer-unstable-v1.xml"
        )
        set(_WL_ALL_EXIST TRUE)
        foreach(_entry ${_WL_PROTO_XMLS})
            string(REPLACE ":" ";" _parts "${_entry}")
            list(GET _parts 1 _xml)
            if(NOT EXISTS "${_xml}")
                set(_WL_ALL_EXIST FALSE)
            endif()
        endforeach()

        if(WAYLAND_SCANNER AND _WL_ALL_EXIST)
            list(APPEND ROSIE_LINUX_SRCS src/cu/retina_wayland.c)
            foreach(_entry ${_WL_PROTO_XMLS})
                string(REPLACE ":" ";" _parts "${_entry}")
                list(GET _parts 0 _name)
                list(GET _parts 1 _xml)
                set(_hdr "${ROSIE_GEN_DIR}/${_name}-client-protocol.h")
                set(_src "${ROSIE_GEN_DIR}/${_name}-protocol.c")
                add_custom_command(
                    OUTPUT "${_hdr}"
                    COMMAND ${WAYLAND_SCANNER} client-header "${_xml}" "${_hdr}"
                    DEPENDS "${_xml}"
                )
                add_custom_command(
                    OUTPUT "${_src}"
                    COMMAND ${WAYLAND_SCANNER} private-code "${_xml}" "${_src}"
                    DEPENDS "${_xml}"
                )
                list(APPEND ROSIE_LINUX_SRCS "${_hdr}" "${_src}")
            endforeach()
        else()
            list(APPEND ROSIE_LINUX_SRCS src/cu/retina_none.c)
        endif()

        pkg_check_modules(VULKAN QUIET IMPORTED_TARGET vulkan)
        find_program(GLSLC glslc)
        find_package(Python3 QUIET COMPONENTS Interpreter)
        if(VULKAN_FOUND AND GLSLC AND Python3_Interpreter_FOUND)
            set(_SPV "${ROSIE_GEN_DIR}/cu_tile_hash.spv")
            set(_SPV_H "${ROSIE_GEN_DIR}/cu_tile_hash_spv.h")
            add_custom_command(
                OUTPUT "${_SPV_H}"
                COMMAND ${GLSLC} -O "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cu_tile_hash.comp" -o "${_SPV}"
                COMMAND ${Python3_EXECUTABLE} -c
                    "import struct; d=open('${_SPV}','rb').read(); w=struct.unpack('<%dI'%(len(d)//4),d); open('${_SPV_H}','w').write('static const uint32_t rosie_cu_tile_hash_spv[] = {\\n' + ',\\n'.join('  ' + ', '.join('0x%08xu'%x for x in w[i:i+8]) for i in range(0,len(w),8)) + '\\n};\\n')"
                DEPENDS "${CMAKE_CURRENT_SOURCE_DIR}/shaders/cu_tile_hash.comp"
            )
            list(APPEND ROSIE_LINUX_SRCS "${_SPV_H}")
            list(APPEND ROSIE_LINK_LIBS PkgConfig::VULKAN)
            list(APPEND ROSIE_EXTRA_DEFS ROSIE_HAS_VULKAN=1)
        endif()

        pkg_check_modules(ATSPI QUIET IMPORTED_TARGET atspi-2)
        if(ATSPI_FOUND)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::ATSPI)
            list(APPEND ROSIE_EXTRA_DEFS ROSIE_HAS_ATSPI=1)
        endif()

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
            pkg_check_modules(LLAMA QUIET IMPORTED_TARGET llama ggml)
            list(APPEND ROSIE_LINUX_SRCS src/core/rosie_gemma_ctx.c)
            if(LLAMA_FOUND)
                list(APPEND ROSIE_LINK_LIBS PkgConfig::LLAMA)
            else()
                list(APPEND ROSIE_LINK_LIBS llama ggml ggml-base)
            endif()
        endif()
        if(ROSIE_ASR_BACKEND STREQUAL "gemma4" OR ROSIE_PREVIEW_BACKEND STREQUAL "gemma4")
            find_library(MTMD_LIB mtmd REQUIRED)
            list(APPEND ROSIE_LINK_LIBS ${MTMD_LIB})
            list(APPEND ROSIE_EXTRA_DEFS ROSIE_HAS_MTMD=1)
        endif()
        if(ROSIE_AUDIO_BACKEND STREQUAL "pipewire")
            pkg_check_modules(PW REQUIRED IMPORTED_TARGET libpipewire-0.3)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::PW)
            list(APPEND ROSIE_EXTRA_DEFS ROSIE_HAS_PIPEWIRE=1)
        elseif(ROSIE_AUDIO_BACKEND STREQUAL "pulse")
            pkg_check_modules(PA REQUIRED IMPORTED_TARGET libpulse-simple)
            list(APPEND ROSIE_LINK_LIBS PkgConfig::PA)
        endif()
        if(ROSIE_WAKE_BACKEND STREQUAL "openwakeword")
            pkg_check_modules(ORT QUIET IMPORTED_TARGET libonnxruntime)
            list(APPEND ROSIE_EXTRA_DEFS ROSIE_HAS_ONNX=1)
            if(ORT_FOUND)
                list(APPEND ROSIE_LINK_LIBS PkgConfig::ORT)
            else()
                list(APPEND ROSIE_LINK_LIBS onnxruntime)
            endif()
        endif()

        add_executable(rosie ${ROSIE_LINUX_SRCS})
        target_include_directories(rosie PRIVATE "${ROSIE_GEN_DIR}")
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
            ${ROSIE_EXTRA_DEFS}
        )
        target_compile_options(rosie PRIVATE -Wall -Wextra -Wpedantic -Wshadow -Werror=implicit-function-declaration -D_POSIX_C_SOURCE=200809L)
    endif()
endif()
