cmake_minimum_required(VERSION 3.21)

include(cmake/Version.cmake)
project(MikuDanceStudio VERSION "${MDS_VERSION_MAJOR}.${MDS_VERSION_MINOR}" LANGUAGES CXX)
configure_file(cmake/version.hpp.in generated/mikudancestudio/version.hpp @ONLY)
configure_file(res/version.rc.in generated/version.rc @ONLY)

# ---------------------------------------------------------------------------
# MikuDanceStudio: behavioural restoration of MikuMikuDance v932.
# MikuMikuDanceE_v932x64 is the x64 reference.  The x86 binary remains a
# source-recovery aid only; see docs/X64_RECONSTRUCTION.md for the evidence
# and layout rules.  The porting ledger lives in docs/PORTING_STATUS.md.
# ---------------------------------------------------------------------------

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if (MSVC)
    add_compile_options(/W3 /permissive-)
    # Make source and literal encoding independent of the system code page.
    add_compile_options("$<$<COMPILE_LANGUAGE:CXX>:/utf-8>")
    add_compile_definitions(_CRT_SECURE_NO_WARNINGS)
    # The original binary tolerates implicit narrowing everywhere; keep the
    # port close to VC9 behaviour rather than modern strictness.
    add_compile_options(/wd4267 /wd4244 /wd4245)
    # Match the C++17 allocation convention of the unmodified Bullet package,
    # including over-aligned classes without a class-specific allocator.
    add_compile_options(/Zc:alignedNew)
else()
    add_compile_options(-Wall -Wextra -Wno-unused-parameter)
endif()

if (CMAKE_SIZEOF_VOID_P EQUAL 8)
    message(STATUS
        "Configuring the x64 build (reference: MikuMikuDanceE_v932x64, "
        "VC9 SSE2, d3dx9_43).  Fields are admitted only through the x64 "
        "evidence and parity contract in docs/X64_RECONSTRUCTION.md.")
endif()

if (NOT WIN32)
    message(FATAL_ERROR "MikuDanceStudio targets Windows only (Win32/DirectX9).")
endif()

# ---------------------------------------------------------------------------
# Dependencies (provisioned by Conan; see conanfile.py / recipes/)
# ---------------------------------------------------------------------------
find_package(BULLET275 REQUIRED)
if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
    add_subdirectory(src/math/mmd_compat)
endif()

# ---------------------------------------------------------------------------
# Core static library: application state, math, startup chain, effect API.
# ---------------------------------------------------------------------------
add_library(mikudancestudio_core STATIC
    src/app/mmd_app.cpp
    src/app/globals.cpp
    src/app/app_ctor.cpp
    src/app/runtime_state.cpp
    src/app/app_defaults.cpp
    src/main/charset_conv.cpp
    src/math/color_lerp.cpp
    src/math/math_runtime.cpp
    src/window/file_dialog.cpp
    src/window/file_input.cpp
    src/window/window_init.cpp
    src/window/ui_init.cpp
    src/window/ui_font.cpp
    src/window/wndproc.cpp
    src/window/localize_ui.cpp
    src/window/wndproc_aux_windows.cpp
    src/window/command_dispatch.cpp
    src/window/frame_line_edit.cpp
    src/media/wave_audio.cpp
    src/media/wave_data_chunk.cpp
    src/media/media_load.cpp
    src/window/command_files.cpp
    src/app/frame_driver.cpp
    src/app/playback_catchup.cpp
    src/app/playback_state.cpp
    src/app/timeline_advance.cpp
    src/app/bone_selection.cpp
    src/app/frame_modes.cpp
    src/app/frame_modes_bone.cpp
    src/app/key_ladder.cpp
    src/app/pump_edit_keys.cpp
    src/app/pump_navigation.cpp
    src/physics/model_physics.cpp
    src/physics/physics_create.cpp
    src/physics/physics_frame.cpp
    src/physics/scene_create.cpp
    src/physics/scene_dispose.cpp
    src/render/d3d_init.cpp
    src/render/render_states.cpp
    src/render/stereo_nvapi.cpp
    src/render/frame_scene.cpp
    src/render/sprite_overlay.cpp
    src/render/overlay_producers.cpp
    src/render/capture.cpp
    src/render/capture_downsample.cpp
    src/app/image_capture.cpp
    src/render/camera.cpp
    src/render/debug_geometry.cpp
    src/render/accessory.cpp
    src/render/model_renderers.cpp
    src/render/shadow_map.cpp
    src/render/bg_overlay.cpp
    src/render/device_reset.cpp
    src/app/avi_record_start.cpp
    src/app/record_readback.cpp
    src/app/dshow_record_graph.cpp
    src/model/model_init.cpp
    src/model/pose_trace.cpp
    src/model/path_resolve.cpp
    src/model/pmd_load.cpp
    src/model/bone_transform.cpp
    src/model/model_keyframe.cpp
    src/model/model_keyframe_advance.cpp
    src/model/model_keyframe_edit.cpp
    src/model/model_key_reduction.cpp
    src/model/bone_edit_undo.cpp
    src/model/model_frame_seek.cpp
    src/model/key_registrars.cpp
    src/model/morph_apply.cpp
    src/model/model_skinning.cpp
    src/model/pmx_load.cpp
    src/model/add_model.cpp
    src/model/model_query_helpers.cpp
    src/model/model_dispose.cpp
    src/model/model_physics.cpp
    src/model/model_geometry.cpp
    src/model/bone_sort.cpp
    src/model/post_load_init.cpp
    src/render/fill_panel.cpp
    src/window/wm_paint.cpp
    src/window/ui_timeline_gfx.cpp
    src/window/ui_edit_commit.cpp
    src/window/dialog_procs.cpp
    src/window/frame_range_apply.cpp
    src/io/pmm_save.cpp
    src/io/pmd_save.cpp
    src/io/vpd_file.cpp
    src/io/vmd_load.cpp
    src/io/vmd_save.cpp
    src/io/pmm_project.cpp
    src/io/pmm_scene.cpp
    src/io/pmm_load_v2.cpp
    src/io/pmm_playback_options.cpp
    src/io/pmm_load_v1.cpp
    src/window/ui_scroll_mouse.cpp
    src/window/ui_panel_paint.cpp
    src/window/ui_refresh.cpp
    src/window/ui_notify.cpp
    src/window/ui_hscroll.cpp
    src/window/ui_panel_sweep.cpp
      src/window/ui_view_refresh.cpp
      src/window/ui_model_reload.cpp
    src/window/interpolation_panel.cpp
    src/window/ui_editor_click.cpp
    src/window/timeline_drag.cpp
    src/window/timeline_selection.cpp
    src/window/ui_frame_step.cpp
    src/window/keyframe_navigation.cpp
    src/window/ui_frame_refresh.cpp
    src/window/ui_mousemove.cpp
    src/window/ui_windowsize.cpp
    src/window/mic_window.cpp
    src/app/subsystem_init.cpp
    src/app/reset_app_state.cpp
    src/app/scene_ownership.cpp
    src/app/app_utilities.cpp
    src/app/shutdown_cleanup.cpp
    src/app/oni_kinect.cpp
    src/app/oni_skeleton_pump.cpp
    src/io/vsq_load.cpp
    src/window/dialog_select_ops.cpp
    src/window/ui_viewport_refresh.cpp
    src/window/ui_viewport_layout.cpp
    src/window/viewport_cursor.cpp
    src/window/ui_mouse_misc.cpp
    src/window/ui_palette.cpp
    src/window/command_file_menu.cpp
    src/window/command_view_menu.cpp
    src/window/physics_model_dialog.cpp
    src/window/model_order_dialog.cpp
    src/window/gravity_setting_dialog.cpp
    src/window/english_name_dialog.cpp
    src/window/edge_thickness_dialog.cpp
    src/window/enhance_model_io.cpp
    src/window/misc_dialogs.cpp
    src/window/command_frame_edit.cpp
    src/window/frame_clipboard.cpp
    src/model/global_key_registration.cpp
    src/window/command_panel_toggles.cpp
    src/window/bone_pose_clipboard.cpp
    src/window/bone_pose_edit.cpp
    src/window/command_frame_register.cpp
    src/window/command_viewport.cpp
    src/features/dialog_helpers.cpp
    src/features/audio_pose_helpers.cpp
    src/render/draw_glyph.cpp
    src/render/texture_cache.cpp
    src/render/toon_textures.cpp
    src/render/scene_font.cpp
    src/exports/effect_api.cpp
)

target_include_directories(mikudancestudio_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(mikudancestudio_core PUBLIC
    BULLET275::BULLET275
    user32      # RegisterClass / CreateWindow / MessageBox
    gdi32       # CreateSolidBrush / GetStockObject
    msimg32     # GradientFill (0x40DF10 panel fill)
    comctl32    # InitCommonControls
    shell32     # DragAcceptFiles
    d3d9        # IDirect3DDevice9 (device slot at sub1d574+120032)
    vfw32       # DrawDibDraw (0x4168D0) + AVIFile*/AVIStream* (0x433250 background AVI)
    avifil32    # AVIFile/AVIStream background playback (0x4168D0)
    ole32       # CoInitialize/CoUninitialize (0x467313 / 0x4096C0)
    strmiids    # DirectShow IIDs/CLSIDs (recording graph 0x408F20..0x409A80)
    uuid        # IID_IPropertyBag / IID_IAMVfwCompressDialogs etc.
)
if (MSVC)
    # Align the PMX skinning stride workers with the original's VCOMP90
    # parallel regions (x64 _vcomp_fork, default static schedule).
    target_compile_options(mikudancestudio_core PRIVATE /openmp)
endif()
if(TARGET mikudancestudio_math)
    target_link_libraries(mikudancestudio_core PRIVATE mikudancestudio_math)
endif()

# ---------------------------------------------------------------------------
# Porting-era diagnostics.  The MIKUDANCESTUDIO_* environment probes
# (state dumps, A/B traces, canaries) are comparison tooling against the
# original binaries, not product features.  Default OFF: the shipped build
# contains none of that code.  Turn ON only while running A/B sessions:
#   cmake -B build-x64/diag -DMIKUDANCESTUDIO_DIAG=ON ..
# ---------------------------------------------------------------------------
option(MIKUDANCESTUDIO_DIAG
       "Compile the porting-era diagnostics probes (MIKUDANCESTUDIO_* env dumps/traces)" OFF)
if (MIKUDANCESTUDIO_DIAG)
    target_sources(mikudancestudio_core PRIVATE src/app/frame_capture_diagnostics.cpp)
    target_compile_definitions(mikudancestudio_core PUBLIC MIKUDANCESTUDIO_DIAG=1)
endif()

# ---------------------------------------------------------------------------
# Main executable.  WIN32 subsystem matches the original PE header
# (Subsystem 2, GUI).  Exports (Exp*) come from exports/MikuMikuDance.def
# exactly like the original export table at RVA 0x00141328.
# ---------------------------------------------------------------------------
if (CMAKE_SIZEOF_VOID_P EQUAL 8)
    # x64 build embeds the original x64 manifest (amd64 dependencies +
    # Data\MMDxShow.dll reg-free COM) - the x86 manifest's x86 assemblies
    # make the 64-bit loader fail with STATUS_INVALID_IMAGE_FORMAT.
    set(MIKUDANCESTUDIO_GEN_RES res/gen_resources_x64.res)
else()
    set(MIKUDANCESTUDIO_GEN_RES res/gen_resources.res)
endif()
target_include_directories(mikudancestudio_core PUBLIC "${CMAKE_CURRENT_BINARY_DIR}/generated")
add_executable(MikuDanceStudio WIN32
    "${CMAKE_CURRENT_BINARY_DIR}/generated/version.rc"
    src/main/winmain.cpp
    ${MIKUDANCESTUDIO_GEN_RES}
    ${CMAKE_CURRENT_SOURCE_DIR}/exports/MikuMikuDance.def
)

target_link_libraries(MikuDanceStudio PRIVATE
    mikudancestudio_core
    winmm      # timeGetTime - main loop timing
    dsound     # original timeline/audio subsystem initialization (0x4C2470)
    user32
)

# gen_resources.res re-embeds the original .rsrc byte-exact; link.exe accepts
# .res directly as an input file (CMake itself would classify it as <None>).
# /MANIFEST:NO keeps the linker from adding a default manifest on top of the
# original one embedded through the .res.
target_link_options(MikuDanceStudio PRIVATE
    "/MAP:${CMAKE_CURRENT_BINARY_DIR}/MikuDanceStudio.map"
    "/MANIFEST:NO"
    "${CMAKE_CURRENT_SOURCE_DIR}/${MIKUDANCESTUDIO_GEN_RES}"
)
set_target_properties(MikuDanceStudio PROPERTIES
    OUTPUT_NAME "MikuDanceStudio"
    # Export the 37 Exp* symbols from the .def file (ordinals 1..37).
    ENABLE_EXPORTS ON
)

# ---------------------------------------------------------------------------
# MMDxShow.dll - the companion DirectShow push-source filter.  Built for both
# architectures: the x86 build pins the VC8 original's layout
# (../MikuMikuDanceE_v932/Data/MMDxShow.dll), the x64 build pins the VC10
# rebuild (../MikuMikuDanceE_v932x64/Data/MMDxShow.dll) - the per-flavour
# static_asserts live in src/mmdxshow/mmdxshow.hpp.  Both originals export
# the same ordinals 1..5 via the .def (no per-arch def needed).
# ---------------------------------------------------------------------------
add_library(MMDxShow SHARED
    src/mmdxshow/dll_main.cpp
    src/mmdxshow/enumerators.cpp
    src/mmdxshow/source_base.cpp
    src/mmdxshow/push_source.cpp
    src/mmdxshow/push_pin.cpp
)
target_include_directories(MMDxShow PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src/mmdxshow)
target_link_libraries(MMDxShow PRIVATE
    kernel32 advapi32 gdi32 user32 ole32 uuid strmiids
)
target_link_options(MMDxShow PRIVATE
    "/DEF:${CMAKE_CURRENT_SOURCE_DIR}/src/mmdxshow/MMDxShow.def")
set_target_properties(MMDxShow PROPERTIES
    OUTPUT_NAME "MMDxShow"
)

# Effect engine linked directly into the host; no proxy or injection DLL.
include(cmake/D3dxRuntime.cmake)
target_link_libraries(mikudancestudio_core PUBLIC D3DXRuntime)
add_library(MMEffect STATIC
    src/render/mme/mme_bridge.cpp
    third_party/mmeffect/src/mme_host.cpp
    third_party/mmeffect/src/mmhack/mmhack_registry.cpp
    third_party/mmeffect/src/mmhack/mmhack_material.cpp
    third_party/mmeffect/src/mmhack/mmhack_material_table.cpp
    third_party/mmeffect/src/mmhack/mmhack_lightmatrix.cpp
    third_party/mmeffect/src/mmhack/mmhack_getters.cpp
    third_party/mmeffect/src/mmeffect/anime_texture.cpp
    third_party/mmeffect/src/mmeffect/texture_value.cpp
    third_party/mmeffect/src/mmeffect/callbacks.cpp
    third_party/mmeffect/src/mmeffect/effect_engine.cpp
    third_party/mmeffect/src/mmeffect/emm_manager.cpp
    third_party/mmeffect/src/mmeffect/ini_file.cpp
    third_party/mmeffect/src/mmeffect/material_bind.cpp
    third_party/mmeffect/src/mmeffect/effect_parameters.cpp
    third_party/mmeffect/src/mmeffect/control_object.cpp
    third_party/mmeffect/src/mmeffect/mme_context.cpp
    third_party/mmeffect/src/mmeffect/mme_dlg.cpp
    third_party/mmeffect/src/mmeffect/mme_globals.cpp
    third_party/mmeffect/src/mmeffect/mme_log.cpp
    third_party/mmeffect/src/mmeffect/mme_ui.cpp
    third_party/mmeffect/src/mmeffect/mme_util.cpp
    third_party/mmeffect/src/mmeffect/model_data.cpp
    third_party/mmeffect/src/mmeffect/pass_planner.cpp
    third_party/mmeffect/src/mmeffect/render_plan.cpp
    third_party/mmeffect/src/mmeffect/render_snapshot.cpp
    third_party/mmeffect/src/mmeffect/sas_script.cpp
    third_party/mmeffect/src/mmeffect/sas_exec.cpp
    third_party/mmeffect/src/mmeffect/sas_interpreter.cpp
    third_party/mmeffect/src/mmeffect/sas_parameters.cpp
    third_party/mmeffect/src/mmeffect/sas_resources.cpp
)
target_include_directories(MMEffect PUBLIC
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mmeffect/include
    PRIVATE
    ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mmeffect/src/mmhack   # mmhack_state.h
    ${CMAKE_CURRENT_SOURCE_DIR}/include          # d3dx_api.hpp (typed forwarding to PE imports)
)
target_compile_definitions(MMEffect PUBLIC MIKUDANCESTUDIO_MME_EMBEDDED=1)
target_link_libraries(MMEffect PUBLIC D3DXRuntime)
target_link_libraries(MMEffect PRIVATE
    user32       # Windows, menus and messages
    gdi32        # GDI+ backend
    gdiplus      # Animated textures (GIF/APNG decoding)
    comctl32     # Assignment dialog list view
    comdlg32     # Effect file selection dialog
    shell32
    ole32
    winmm        # timeGetTime
    shlwapi
    advapi32
)
option(MIKUDANCESTUDIO_EMBED_MME "Link the optional MMEffect runtime into the application" OFF)
if(MIKUDANCESTUDIO_EMBED_MME)
    target_link_libraries(MikuDanceStudio PRIVATE MMEffect)

    # Resource IDs are distinct from the host. Icon child IDs are explicit too.
    find_package(Python3 REQUIRED COMPONENTS Interpreter)
    set(MME_ICON_RES ${CMAKE_CURRENT_BINARY_DIR}/mme_icon.res)
    add_custom_command(
        OUTPUT ${MME_ICON_RES}
        COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/gen_mme_icon.py
                ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mmeffect/res/res_mme.ico
                ${CMAKE_CURRENT_SOURCE_DIR}/third_party/mmeffect/include/mme_resources.h
                ${MME_ICON_RES}
        DEPENDS scripts/gen_mme_icon.py scripts/gen_resources.py
                third_party/mmeffect/res/res_mme.ico
                third_party/mmeffect/include/mme_resources.h
        VERBATIM)
    target_sources(MikuDanceStudio PRIVATE
        third_party/mmeffect/res/MMEffect.rc ${MME_ICON_RES})
    target_link_options(MikuDanceStudio PRIVATE "${MME_ICON_RES}")
else()
    target_sources(MikuDanceStudio PRIVATE src/render/mme/native_d3d.cpp)
endif()

include(CTest)
if(BUILD_TESTING)
    option(MIKUDANCESTUDIO_STRICT_PHYSICS_PARITY
        "Register historical MMD bitwise physics checks for the upstream Bullet build" OFF)
    add_executable(vmd_record_decode_test tests/vmd_record_decode_test.cpp src/io/vmd_load.cpp)
    target_include_directories(vmd_record_decode_test PRIVATE include)
    target_link_libraries(vmd_record_decode_test PRIVATE user32)
    add_test(NAME vmd_record_decode COMMAND vmd_record_decode_test)
    add_executable(key_registrars_test tests/key_registrars_test.cpp src/model/key_registrars.cpp)
    target_include_directories(key_registrars_test PRIVATE include)
    target_link_libraries(key_registrars_test PRIVATE user32 D3DXRuntime)
    add_test(NAME key_registrars COMMAND key_registrars_test)
    add_executable(bullet_allocation_test tests/bullet_allocation_test.cpp)
    target_link_libraries(bullet_allocation_test PRIVATE BULLET275::BULLET275)
    add_test(NAME bullet_allocation COMMAND bullet_allocation_test)
    add_executable(background_quad_test tests/background_quad_test.cpp)
    target_include_directories(background_quad_test PRIVATE include)
    add_test(NAME background_quad COMMAND background_quad_test)
    add_executable(background_picture_test tests/background_picture_test.cpp)
    target_link_libraries(background_picture_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    target_compile_definitions(background_picture_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_link_options(background_picture_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
    endif()
    add_test(NAME background_picture COMMAND background_picture_test)
    set_tests_properties(background_picture PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(mmdxshow_protocol_test tests/mmdxshow_protocol_test.cpp)
    target_link_libraries(mmdxshow_protocol_test PRIVATE ole32 strmiids)
    add_dependencies(mmdxshow_protocol_test MMDxShow)
    add_test(NAME mmdxshow_protocol COMMAND mmdxshow_protocol_test $<TARGET_FILE:MMDxShow>)
    add_executable(model_frame_seek_test tests/model_frame_seek_test.cpp
        src/model/model_frame_seek.cpp src/model/model_keyframe.cpp)
    target_include_directories(model_frame_seek_test PRIVATE include)
    add_test(NAME model_frame_seek COMMAND model_frame_seek_test)
    add_executable(model_playback_physics_test tests/model_playback_physics_test.cpp)
    target_link_libraries(model_playback_physics_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_playback_physics COMMAND model_playback_physics_test)
    add_executable(global_key_registration_test tests/global_key_registration_test.cpp
        src/model/global_key_registration.cpp)
    target_include_directories(global_key_registration_test PRIVATE include)
    target_link_libraries(global_key_registration_test PRIVATE user32)
    add_test(NAME global_key_registration COMMAND global_key_registration_test)
    add_executable(pmm_display_group_save_test tests/pmm_display_group_save_test.cpp)
    target_include_directories(pmm_display_group_save_test PRIVATE src/io)
    target_link_libraries(pmm_display_group_save_test PRIVATE
        mikudancestudio_core MMEffect dsound)
    add_test(NAME pmm_display_group_save COMMAND pmm_display_group_save_test)
    add_executable(pmm_playback_options_test tests/pmm_playback_options_test.cpp
        src/io/pmm_playback_options.cpp)
    target_include_directories(pmm_playback_options_test PRIVATE include src/io)
    target_link_libraries(pmm_playback_options_test PRIVATE user32)
    add_test(NAME pmm_playback_options COMMAND pmm_playback_options_test)
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        add_executable(mmd_math_test tests/mmd_math_test.cpp
            tests/mmd_math_x87_reference.cpp)
        target_link_libraries(mmd_math_test PRIVATE mikudancestudio_math)
        add_test(NAME mmd_math COMMAND mmd_math_test)
    endif()
    add_executable(wave_data_chunk_test tests/wave_data_chunk_test.cpp
        src/media/wave_data_chunk.cpp)
    target_include_directories(wave_data_chunk_test PRIVATE include)
    add_test(NAME wave_data_chunk COMMAND wave_data_chunk_test)
    add_executable(pmx_buffer_failure_test tests/pmx_buffer_failure_test.cpp)
    target_link_libraries(pmx_buffer_failure_test PRIVATE
        mikudancestudio_core MMEffect dsound)
    add_test(NAME pmx_buffer_failure COMMAND pmx_buffer_failure_test)
    set_tests_properties(pmx_buffer_failure PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(charset_conv_test tests/charset_conv_test.cpp src/main/charset_conv.cpp)
    target_include_directories(charset_conv_test PRIVATE include)
    add_test(NAME charset_conv COMMAND charset_conv_test)
    add_executable(input_sequence_test tests/input_sequence_test.cpp)
    target_link_libraries(input_sequence_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME input_sequence COMMAND input_sequence_test)
    add_executable(model_ui_edit_test tests/model_ui_edit_test.cpp)
    target_link_libraries(model_ui_edit_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_ui_edit COMMAND model_ui_edit_test)
    add_executable(model_ui_navigation_test tests/model_ui_navigation_test.cpp)
    target_link_libraries(model_ui_navigation_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_ui_navigation COMMAND model_ui_navigation_test)
    add_executable(bone_pick_test tests/bone_pick_test.cpp)
    target_link_libraries(bone_pick_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME bone_pick COMMAND bone_pick_test)
    add_executable(model_viewport_test tests/model_viewport_test.cpp)
    target_link_libraries(model_viewport_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_viewport COMMAND model_viewport_test)
    add_executable(model_effect_query_test tests/model_effect_query_test.cpp)
    target_link_libraries(model_effect_query_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_effect_query COMMAND model_effect_query_test)
    add_executable(native_host_query_test tests/native_host_query_test.cpp)
    target_include_directories(native_host_query_test PRIVATE third_party/mmeffect/include)
    target_link_libraries(native_host_query_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    target_compile_definitions(native_host_query_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_link_options(native_host_query_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
    endif()
    add_executable(mmh_host_parity_test tests/mmh_host_parity_test.cpp tests/mmh_oracle_host.cpp
        tests/mmh_texture_registry.cpp)
    add_test(NAME mmh_texture_registry COMMAND mmh_host_parity_test --registry)
    target_include_directories(mmh_host_parity_test PRIVATE third_party/mmeffect/include third_party/mmeffect/src third_party/mmeffect/src/mmhack third_party/mmeffect/src/mmeffect)
    target_link_libraries(mmh_host_parity_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    target_compile_definitions(mmh_host_parity_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_link_options(mmh_host_parity_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
    endif()
    target_link_options(mmh_host_parity_test PRIVATE /MANIFEST:NO
        "${CMAKE_CURRENT_SOURCE_DIR}/${MIKUDANCESTUDIO_GEN_RES}")
    foreach(scenario late early file)
        add_test(NAME mmh_toon_${scenario} COMMAND mmh_host_parity_test --toon ${scenario})
        set_tests_properties(mmh_toon_${scenario} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    endforeach()
    add_test(NAME mmh_host_parity COMMAND mmh_host_parity_test)
    add_test(NAME mmh_host_pmx_parity COMMAND mmh_host_parity_test --pmx 1)
    set_tests_properties(mmh_host_parity mmh_host_pmx_parity PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(native_host_render_test tests/native_host_render_test.cpp tests/mme_native_oracle.cpp)
    target_include_directories(native_host_render_test PRIVATE third_party/mmeffect/include third_party/mmeffect/src third_party/mmeffect/src/mmhack third_party/mmeffect/src/mmeffect)
    target_link_libraries(native_host_render_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    target_compile_definitions(native_host_render_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_link_options(native_host_render_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
    endif()
    add_executable(native_scene_render_test tests/native_scene_render_test.cpp tests/mme_native_oracle.cpp
        tests/mme_dialog_fixture.cpp third_party/mmeffect/res/MMEffect.rc)
    target_include_directories(native_scene_render_test PRIVATE third_party/mmeffect/include third_party/mmeffect/src third_party/mmeffect/src/mmhack third_party/mmeffect/src/mmeffect)
    target_link_libraries(native_scene_render_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    target_compile_definitions(native_scene_render_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        target_link_options(native_scene_render_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
    endif()
    set(MDS_ORIGINAL_MMD_EXE "" CACHE FILEPATH "Optional original MMD executable for native comparisons")
    add_executable(draw_glyph_test tests/draw_glyph_test.cpp)
    target_link_libraries(draw_glyph_test PRIVATE mikudancestudio_core bcrypt)
    add_test(NAME draw_glyph COMMAND draw_glyph_test)
    add_executable(ui_font_test tests/ui_font_test.cpp)
    target_link_libraries(ui_font_test PRIVATE mikudancestudio_core)
    add_test(NAME ui_font COMMAND ui_font_test)
    add_executable(file_dialog_filter_test tests/file_dialog_filter_test.cpp)
    target_link_libraries(file_dialog_filter_test PRIVATE mikudancestudio_core MMEffect dsound delayimp)
    target_link_options(file_dialog_filter_test PRIVATE /DELAYLOAD:comdlg32.dll)
    add_dependencies(file_dialog_filter_test MikuDanceStudio)
    add_test(NAME file_dialog_filter COMMAND file_dialog_filter_test $<TARGET_FILE:MikuDanceStudio>)
    set_tests_properties(file_dialog_filter PROPERTIES TIMEOUT 60)
    if(MDS_ORIGINAL_MMD_EXE)
        set(original_mmd_launcher)
        target_compile_definitions(file_dialog_filter_test PRIVATE MDS_COMPARE_FILE_INPUT)
        target_link_libraries(file_dialog_filter_test PRIVATE bcrypt)
        add_executable(global_key_reference_test tests/global_key_reference_test.cpp)
        target_link_libraries(global_key_reference_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        add_executable(bone_transform_reference_test tests/bone_transform_reference_test.cpp)
        add_executable(viewport_reference_test tests/viewport_reference_test.cpp)
        target_link_libraries(viewport_reference_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        add_executable(model_playback_reference_test tests/model_playback_reference_test.cpp)
        add_executable(enhanced_model_reference_test tests/enhanced_model_reference_test.cpp)
        target_link_libraries(enhanced_model_reference_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        add_dependencies(enhanced_model_reference_test MikuDanceStudio)
        add_executable(motion_file_reference_test tests/motion_file_reference_test.cpp)
        add_executable(editor_reference_test tests/editor_reference_test.cpp)
        target_link_libraries(editor_reference_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        target_link_libraries(motion_file_reference_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        target_link_libraries(model_playback_reference_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        target_link_libraries(bone_transform_reference_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(bone_transform_reference_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            target_link_options(viewport_reference_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            target_link_options(model_playback_reference_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            target_link_options(enhanced_model_reference_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            target_link_options(motion_file_reference_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            target_link_options(editor_reference_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            target_link_options(file_dialog_filter_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            target_link_options(draw_glyph_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            target_link_options(global_key_reference_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
            list(APPEND original_mmd_launcher ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_native_render.py)
        endif()
        add_test(NAME host_query_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:native_host_query_test> --original ${MDS_ORIGINAL_MMD_EXE})
        add_test(NAME file_input_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:file_dialog_filter_test> $<TARGET_FILE:MikuDanceStudio> --original ${MDS_ORIGINAL_MMD_EXE})
        set_tests_properties(file_input_native PROPERTIES TIMEOUT 90)
        add_test(NAME draw_glyph_native COMMAND ${original_mmd_launcher} $<TARGET_FILE:draw_glyph_test> --original ${MDS_ORIGINAL_MMD_EXE})
        add_test(NAME global_key_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:global_key_reference_test> --original ${MDS_ORIGINAL_MMD_EXE} --tracks)
        add_test(NAME keyboard_poll_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:global_key_reference_test> --original ${MDS_ORIGINAL_MMD_EXE} --keyboard)
        set_tests_properties(global_key_native keyboard_poll_native PROPERTIES TIMEOUT 60)
        add_test(NAME model_playback_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:model_playback_reference_test> --original ${MDS_ORIGINAL_MMD_EXE})
        set_tests_properties(model_playback_native PROPERTIES TIMEOUT 60)
        add_test(NAME enhanced_model_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:enhanced_model_reference_test> $<TARGET_FILE:MikuDanceStudio> --original ${MDS_ORIGINAL_MMD_EXE})
        set_tests_properties(enhanced_model_native PROPERTIES TIMEOUT 180)
        add_test(NAME motion_file_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:motion_file_reference_test> --original ${MDS_ORIGINAL_MMD_EXE})
        set_tests_properties(motion_file_native PROPERTIES TIMEOUT 60)
        add_test(NAME editor_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:editor_reference_test> --original ${MDS_ORIGINAL_MMD_EXE})
        add_test(NAME global_edit_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:editor_reference_test> --original ${MDS_ORIGINAL_MMD_EXE} --global)
        add_test(NAME timeline_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:editor_reference_test> --original ${MDS_ORIGINAL_MMD_EXE} --timeline)
        add_test(NAME viewport_history_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:editor_reference_test> --original ${MDS_ORIGINAL_MMD_EXE} --viewport)
        add_test(NAME curve_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:editor_reference_test> --original ${MDS_ORIGINAL_MMD_EXE} --curves)
        add_test(NAME transition_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:editor_reference_test> --original ${MDS_ORIGINAL_MMD_EXE} --transitions)
        add_test(NAME messages_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:editor_reference_test> --original ${MDS_ORIGINAL_MMD_EXE} --messages)
        set_tests_properties(editor_native global_edit_native timeline_native viewport_history_native curve_native transition_native messages_native PROPERTIES TIMEOUT 90)
        add_test(NAME bone_transform_native COMMAND ${original_mmd_launcher} $<TARGET_FILE:bone_transform_reference_test> --original ${MDS_ORIGINAL_MMD_EXE})
        add_test(NAME viewport_native COMMAND ${original_mmd_launcher} $<TARGET_FILE:viewport_reference_test> --original ${MDS_ORIGINAL_MMD_EXE})
        add_test(NAME background_picture_native COMMAND ${original_mmd_launcher} $<TARGET_FILE:background_picture_test> --original ${MDS_ORIGINAL_MMD_EXE})
        set_tests_properties(background_picture_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    endif()
    set(MDS_ORIGINAL_MME_DIR "" CACHE PATH "Optional directory containing original MMHack.dll and MMEffect.dll")
    set(MDS_NATIVE_PMX_FILE "" CACHE FILEPATH "Optional local PMX for the full native rendering chain")
    set(MDS_NATIVE_RAY_DIR "" CACHE PATH "Optional local ray-mmd repository for native effect comparisons")
    if(MDS_ORIGINAL_MMD_EXE AND MDS_ORIGINAL_MME_DIR)
        set(native_scene_launcher)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            list(APPEND native_scene_launcher ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/run_native_render.py)
        endif()
        function(add_native_mmh_case name)
            add_test(NAME native_mmh_${name}
                COMMAND ${native_scene_launcher} $<TARGET_FILE:mmh_host_parity_test>
                    --original ${MDS_ORIGINAL_MMD_EXE}
                    --mmhack ${MDS_ORIGINAL_MME_DIR}/MMHack.dll ${ARGN})
            set_tests_properties(native_mmh_${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
        endfunction()
        add_native_mmh_case(host_pmd)
        add_native_mmh_case(host_pmx --pmx 1)
        foreach(scenario late early file)
            add_native_mmh_case(toon_${scenario} --toon ${scenario})
        endforeach()
        add_test(NAME native_scene_render
            COMMAND ${native_scene_launcher} $<TARGET_FILE:native_scene_render_test>
                --original ${MDS_ORIGINAL_MMD_EXE}
                --mmhack ${MDS_ORIGINAL_MME_DIR}/MMHack.dll
                --mme ${MDS_ORIGINAL_MME_DIR}/MMEffect.dll
                --output ${CMAKE_CURRENT_BINARY_DIR}/native-scene)
        set_tests_properties(native_scene_render PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
        set_tests_properties(native_scene_render PROPERTIES FIXTURES_SETUP native_scene_emm)
        function(add_native_scene_case name)
            add_test(NAME native_scene_${name}
                COMMAND ${native_scene_launcher} $<TARGET_FILE:native_scene_render_test>
                    --original ${MDS_ORIGINAL_MMD_EXE}
                    --mmhack ${MDS_ORIGINAL_MME_DIR}/MMHack.dll
                    --mme ${MDS_ORIGINAL_MME_DIR}/MMEffect.dll
                    --output ${CMAKE_CURRENT_BINARY_DIR}/native-scene-${name} ${ARGN})
            set_tests_properties(native_scene_${name} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 1800 RUN_SERIAL TRUE)
        endfunction()
        add_native_scene_case(features --features 1)
        add_test(NAME native_scene_numeric
            COMMAND ${native_scene_launcher} $<TARGET_FILE:scene_render_gpu_test>
                --original ${MDS_ORIGINAL_MMD_EXE} --numeric-only 1 --features 1
                --output ${CMAKE_CURRENT_BINARY_DIR}/native-scene-numeric)
        set_tests_properties(native_scene_numeric PROPERTIES TIMEOUT 120)
        add_native_scene_case(cross --cross-load ${CMAKE_CURRENT_BINARY_DIR}/native-scene/port_assigned.emm)
        set_tests_properties(native_scene_cross PROPERTIES FIXTURES_REQUIRED native_scene_emm)
        if(MDS_NATIVE_PMX_FILE)
            add_native_scene_case(pmx --model ${MDS_NATIVE_PMX_FILE})
            if(MDS_NATIVE_RAY_DIR)
                add_native_scene_case(material --model ${MDS_NATIVE_PMX_FILE}
                    --model-effect ${MDS_NATIVE_RAY_DIR}/Main/main.fx)
                add_native_scene_case(outline --model ${MDS_NATIVE_PMX_FILE}
                    --model-effect "${MDS_NATIVE_RAY_DIR}/Outline/Fixed Color/outline.fx")
                add_native_scene_case(post --model ${MDS_NATIVE_PMX_FILE}
                    --model-effect ${MDS_NATIVE_RAY_DIR}/Main/main.fx
                    --scene-effect ${MDS_NATIVE_RAY_DIR}/ray.fx)
            endif()
        endif()
    endif()
    add_executable(model_render_test tests/model_render_test.cpp)
    target_link_libraries(model_render_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_render COMMAND model_render_test)
    add_executable(model_render_gpu_test tests/model_render_gpu_test.cpp)
    target_link_libraries(model_render_gpu_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_render_gpu COMMAND model_render_gpu_test)
    set_tests_properties(model_render_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)

    add_executable(d3d_device_creation_test tests/d3d_device_creation_test.cpp)
    target_link_libraries(d3d_device_creation_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME d3d_device_creation COMMAND d3d_device_creation_test)
    set_tests_properties(d3d_device_creation PROPERTIES TIMEOUT 30)

    add_executable(wave_playback_test tests/wave_playback_test.cpp)
    target_link_libraries(wave_playback_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME wave_pcm COMMAND wave_playback_test --pcm)
    add_test(NAME wave_playback COMMAND wave_playback_test)
    set_tests_properties(wave_playback PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 30)

    add_executable(image_capture_test tests/image_capture_test.cpp)
    target_link_libraries(image_capture_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME image_capture COMMAND image_capture_test)
    set_tests_properties(image_capture PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)

    if(MIKUDANCESTUDIO_EMBED_MME)
        function(add_recording_audit target)
            add_executable(${target} EXCLUDE_FROM_ALL
                tests/recording_resource_audit.cpp
                third_party/mmeffect/res/MMEffect.rc ${MME_ICON_RES}
                ${CMAKE_CURRENT_SOURCE_DIR}/exports/MikuMikuDance.def)
            target_include_directories(${target} PRIVATE third_party/mmeffect/src/mmeffect)
            target_link_libraries(${target} PRIVATE mikudancestudio_core MMEffect dsound winmm)
            target_link_options(${target} PRIVATE /MANIFEST:NO
                "${CMAKE_CURRENT_SOURCE_DIR}/${MIKUDANCESTUDIO_GEN_RES}" "${MME_ICON_RES}")
            add_dependencies(${target} MMDxShow)
        endfunction()
        add_recording_audit(recording_resource_audit)
        add_recording_audit(recording_target_audit)
        target_sources(recording_target_audit PRIVATE tests/mme_oracle_host.cpp tests/mme_native_oracle.cpp)
        target_compile_definitions(recording_target_audit PRIVATE MDS_RECORDING_TARGETS)
        target_include_directories(recording_target_audit PRIVATE third_party/mmeffect/src third_party/mmeffect/src/mmhack)
        target_link_libraries(recording_target_audit PRIVATE bcrypt)
        add_executable(mme_filter_replay EXCLUDE_FROM_ALL tests/mme_filter_replay.cpp)
        target_link_libraries(mme_filter_replay PRIVATE windowsapp d3d9 user32)
        set(MDS_AUDIT_DETOURS "" CACHE PATH "Optional Microsoft Detours build for x64 resource profiling")
        if(MDS_AUDIT_DETOURS AND CMAKE_SIZEOF_VOID_P EQUAL 8)
            add_recording_audit(recording_stack_audit)
            target_sources(recording_stack_audit PRIVATE tests/recording_stacks.cpp)
            target_compile_definitions(recording_stack_audit PRIVATE MDS_RECORDING_STACKS)
            target_include_directories(recording_stack_audit PRIVATE "${MDS_AUDIT_DETOURS}/include")
            target_link_libraries(recording_stack_audit PRIVATE
                "${MDS_AUDIT_DETOURS}/lib.X64/detours.lib" ntdll)
            target_link_options(recording_stack_audit PRIVATE /MAP)
        endif()
    endif()
    add_executable(avi_recording_test tests/avi_recording_test.cpp)
    target_link_libraries(avi_recording_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_dependencies(avi_recording_test MikuDanceStudio MMDxShow)
    add_test(NAME avi_graph COMMAND avi_recording_test $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:MMDxShow> --graph)
    add_test(NAME avi_graph_repeat COMMAND avi_recording_test $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:MMDxShow> --repeat)
    set_tests_properties(avi_graph_repeat PROPERTIES TIMEOUT 90)
    add_test(NAME avi_graph_stop COMMAND avi_recording_test $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:MMDxShow> --stop)
    set_tests_properties(avi_graph avi_graph_stop PROPERTIES TIMEOUT 30)
    add_test(NAME avi_recording COMMAND avi_recording_test $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:MMDxShow>)
    set_tests_properties(avi_recording PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    if(MDS_ORIGINAL_MMD_EXE)
        get_filename_component(original_mmd_dir "${MDS_ORIGINAL_MMD_EXE}" DIRECTORY)
        set(original_filter "${original_mmd_dir}/Data/MMDxShow.dll")
        if(EXISTS "${original_filter}")
            add_test(NAME mmdxshow_protocol_native COMMAND mmdxshow_protocol_test "${original_filter}")
            add_test(NAME avi_graph_native COMMAND avi_recording_test
                     $<TARGET_FILE:MikuDanceStudio> "${original_filter}" --graph)
            set_tests_properties(avi_graph_native PROPERTIES TIMEOUT 30)
            add_test(NAME avi_original_filter COMMAND avi_recording_test
                     $<TARGET_FILE:MikuDanceStudio> "${original_filter}")
            set_tests_properties(avi_original_filter PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
        endif()
    endif()

    add_library(nvapi_fixture SHARED tests/nvapi_fixture.cpp)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        set_target_properties(nvapi_fixture PROPERTIES OUTPUT_NAME nvapi64)
    else()
        set_target_properties(nvapi_fixture PROPERTIES OUTPUT_NAME nvapi)
    endif()
    set_target_properties(nvapi_fixture PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-fixtures/nvapi"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-fixtures/nvapi")
    add_executable(stereo_startup_test tests/stereo_startup_test.cpp)
    target_link_libraries(stereo_startup_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_dependencies(stereo_startup_test nvapi_fixture)
    add_test(NAME stereo_startup COMMAND stereo_startup_test $<TARGET_FILE:nvapi_fixture>)

    add_executable(fullscreen_window_test tests/fullscreen_window_test.cpp)
    target_link_libraries(fullscreen_window_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME fullscreen_window COMMAND fullscreen_window_test)

    add_executable(scene_render_gpu_test tests/scene_render_gpu_test.cpp)
    target_link_libraries(scene_render_gpu_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    target_compile_definitions(scene_render_gpu_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME scene_render_gpu COMMAND scene_render_gpu_test)
    set_tests_properties(scene_render_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(scene_effect_gpu_test tests/scene_effect_gpu_test.cpp)
    target_include_directories(scene_effect_gpu_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(scene_effect_gpu_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    target_compile_definitions(scene_effect_gpu_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME scene_effect_gpu COMMAND scene_effect_gpu_test)
    set_tests_properties(scene_effect_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)

    foreach(scene_test IN ITEMS scene_sampling scene_blending scene_shadows)
        add_executable(${scene_test}_test tests/${scene_test}_test.cpp)
        target_include_directories(${scene_test}_test PRIVATE third_party/mmeffect/src/mmeffect)
        target_link_libraries(${scene_test}_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        target_compile_definitions(${scene_test}_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        add_test(NAME ${scene_test} COMMAND ${scene_test}_test)
        set_tests_properties(${scene_test} PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
        if(MDS_ORIGINAL_MMD_EXE)
            add_test(NAME ${scene_test}_native COMMAND ${original_mmd_launcher}
                $<TARGET_FILE:${scene_test}_test> --original ${MDS_ORIGINAL_MMD_EXE})
            if(scene_test STREQUAL "scene_sampling")
                set_tests_properties(scene_sampling_native PROPERTIES TIMEOUT 30)
            else()
                set_tests_properties(${scene_test}_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
            endif()
        endif()
    endforeach()
    if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
        # Leave the non-relocatable original x86 EXE's 0x400000..0x5A3000 free.
        foreach(scene_test IN ITEMS scene_render_gpu scene_effect_gpu scene_sampling scene_blending scene_shadows)
            target_link_options(${scene_test}_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
        endforeach()
    endif()
    add_executable(scene_mme_gpu_test tests/scene_mme_gpu_test.cpp tests/mme_oracle_host.cpp tests/mme_native_oracle.cpp)
    target_include_directories(scene_mme_gpu_test PRIVATE third_party/mmeffect/src third_party/mmeffect/src/mmhack third_party/mmeffect/src/mmeffect)
    target_link_libraries(scene_mme_gpu_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    target_compile_definitions(scene_mme_gpu_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    add_test(NAME scene_mme_gpu COMMAND scene_mme_gpu_test)
    add_test(NAME scene_mme_targets COMMAND scene_mme_gpu_test --targets-only)
    set_tests_properties(scene_mme_targets PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    set_tests_properties(scene_mme_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    add_executable(model_file_io_test tests/model_file_io_test.cpp)
    target_include_directories(model_file_io_test PRIVATE src/io)
    target_link_libraries(model_file_io_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_file_io COMMAND model_file_io_test)
    add_executable(scene_edit_dialog_test tests/scene_edit_dialog_test.cpp)
    target_link_libraries(scene_edit_dialog_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_dependencies(scene_edit_dialog_test MikuDanceStudio)
    add_test(NAME scene_edit_dialog COMMAND scene_edit_dialog_test $<TARGET_FILE:MikuDanceStudio>)
    set_tests_properties(scene_edit_dialog PROPERTIES TIMEOUT 60)

    add_executable(scene_roundtrip_test tests/scene_roundtrip_test.cpp)
    target_link_libraries(scene_roundtrip_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME scene_roundtrip COMMAND scene_roundtrip_test)
    set_tests_properties(scene_roundtrip PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    if(MDS_ORIGINAL_MMD_EXE)
        target_compile_definitions(scene_roundtrip_test PRIVATE MDS_COMPARE_PROJECTS)
        target_link_libraries(scene_roundtrip_test PRIVATE bcrypt)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(scene_roundtrip_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
        endif()
        add_test(NAME project_roundtrip_native COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/scripts/compare_project_saves.py
                 ${original_mmd_launcher} $<TARGET_FILE:scene_roundtrip_test> --original ${MDS_ORIGINAL_MMD_EXE})
        set_tests_properties(project_roundtrip_native PROPERTIES TIMEOUT 120)

        add_executable(project_playback_test tests/project_playback_test.cpp)
        add_dependencies(project_playback_test MikuDanceStudio MMDxShow)
        target_link_libraries(project_playback_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
        target_compile_definitions(project_playback_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(project_playback_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
        endif()
        add_test(NAME project_playback_numeric COMMAND ${original_mmd_launcher}
                 $<TARGET_FILE:project_playback_test> --original ${MDS_ORIGINAL_MMD_EXE} --numeric)
        add_test(NAME project_playback_native COMMAND ${original_mmd_launcher}
                 $<TARGET_FILE:project_playback_test> --original ${MDS_ORIGINAL_MMD_EXE})
        set_tests_properties(project_playback_numeric project_playback_native PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
        add_test(NAME project_recording_native COMMAND ${original_mmd_launcher}
                 $<TARGET_FILE:project_playback_test> --original ${MDS_ORIGINAL_MMD_EXE}
                 --avi $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:MMDxShow>)
        add_test(NAME project_recording_numeric COMMAND ${original_mmd_launcher}
                 $<TARGET_FILE:project_playback_test> --original ${MDS_ORIGINAL_MMD_EXE}
                 --avi $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:MMDxShow> --numeric)
        set_tests_properties(project_recording_native project_recording_numeric PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
        foreach(rate IN ITEMS 24 60)
            add_test(NAME project_recording_${rate}fps COMMAND ${original_mmd_launcher}
                     $<TARGET_FILE:project_playback_test> --original ${MDS_ORIGINAL_MMD_EXE}
                     --avi $<TARGET_FILE:MikuDanceStudio> $<TARGET_FILE:MMDxShow> --fps ${rate})
            set_tests_properties(project_recording_${rate}fps PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
        endforeach()
        if(EXISTS "${original_filter}")
            add_test(NAME project_recording_original_filter COMMAND ${original_mmd_launcher}
                     $<TARGET_FILE:project_playback_test> --original ${MDS_ORIGINAL_MMD_EXE}
                     --avi $<TARGET_FILE:MikuDanceStudio> "${original_filter}")
            set_tests_properties(project_recording_original_filter PROPERTIES TIMEOUT 120 SKIP_RETURN_CODE 77)
        endif()
    endif()
    add_executable(scene_reset_test tests/scene_reset_test.cpp)
    target_link_libraries(scene_reset_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME scene_reset COMMAND scene_reset_test)
    set_tests_properties(scene_reset PROPERTIES TIMEOUT 90)
    add_executable(physics_trajectory_test tests/physics_trajectory_test.cpp)
    target_compile_definitions(physics_trajectory_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    target_link_libraries(physics_trajectory_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    if(MDS_ORIGINAL_MMD_EXE)
        if(CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(physics_trajectory_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
        endif()
        add_test(NAME physics_sync_native COMMAND ${original_mmd_launcher}
            $<TARGET_FILE:physics_trajectory_test> --original ${MDS_ORIGINAL_MMD_EXE} --sync 1)
        set_tests_properties(physics_sync_native PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 180 LABELS physics_reference)
    endif()
    add_executable(physics_tolerance_test tests/physics_tolerance_test.cpp)
    add_test(NAME physics_tolerance COMMAND physics_tolerance_test)
    add_test(NAME physics_trajectory COMMAND physics_trajectory_test --reference-prefix 0)
    set_tests_properties(physics_trajectory PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_test(NAME physics_trajectory_d3dx_amd COMMAND physics_trajectory_test --d3dx-dispatch amd --reference-prefix 0)
        set_tests_properties(physics_trajectory_d3dx_amd PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
        if(MIKUDANCESTUDIO_STRICT_PHYSICS_PARITY)
            add_test(NAME bullet_kernel_parity COMMAND physics_trajectory_test --kernels 1)
            set_tests_properties(bullet_kernel_parity PROPERTIES TIMEOUT 30 LABELS strict_physics_parity)
            add_test(NAME physics_trajectory_reference_digest COMMAND physics_trajectory_test --reference-prefix 1)
            set_tests_properties(physics_trajectory_reference_digest PROPERTIES
                SKIP_RETURN_CODE 77 TIMEOUT 120 LABELS strict_physics_parity)
        endif()
        if(MDS_ORIGINAL_MMD_EXE)
            foreach(dispatch native amd)
                add_test(NAME physics_reference_${dispatch} COMMAND physics_trajectory_test
                    --original ${MDS_ORIGINAL_MMD_EXE} --d3dx-dispatch ${dispatch}
                    --report ${CMAKE_CURRENT_BINARY_DIR}/Testing/physics-reference-${dispatch}.json)
                set_tests_properties(physics_reference_${dispatch} PROPERTIES
                    SKIP_RETURN_CODE 77 TIMEOUT 180 LABELS physics_reference)
                if(MDS_NATIVE_PMX_FILE)
                    add_test(NAME physics_reference_pmx_${dispatch} COMMAND physics_trajectory_test
                        --original ${MDS_ORIGINAL_MMD_EXE} --model ${MDS_NATIVE_PMX_FILE}
                        --d3dx-dispatch ${dispatch}
                        --report ${CMAKE_CURRENT_BINARY_DIR}/Testing/physics-reference-pmx-${dispatch}.json)
                    set_tests_properties(physics_reference_pmx_${dispatch} PROPERTIES
                        SKIP_RETURN_CODE 77 TIMEOUT 180 LABELS physics_reference)
                endif()
            endforeach()
        endif()
    endif()
    add_executable(pmd_save_test tests/pmd_save_test.cpp)
    target_link_libraries(pmd_save_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME pmd_save COMMAND pmd_save_test)
    add_executable(kinect_tracking_test tests/kinect_tracking_test.cpp)
    target_link_libraries(kinect_tracking_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME kinect_tracking COMMAND kinect_tracking_test)
    add_executable(openni_loader_test tests/openni_loader_test.cpp)
    target_link_libraries(openni_loader_test PRIVATE mikudancestudio_core MMEffect dsound)
    set(ONI_PREFIX "")
    set(ONI_INIT_SUFFIX "")
    set(ONI_VOID_SUFFIX "")
    set(ONI_ARG_SUFFIX "")
    set(ONI_TWO_SUFFIX "")
    if(CMAKE_SIZEOF_VOID_P EQUAL 4)
        set(ONI_PREFIX "_")
        set(ONI_INIT_SUFFIX "@20")
        set(ONI_VOID_SUFFIX "@0")
        set(ONI_ARG_SUFFIX "@4")
        set(ONI_TWO_SUFFIX "@8")
    endif()
    set(ONI_VERSION_EXPORT "?OpenNIGetVersion@@YGXPAM@Z=${ONI_PREFIX}FixtureVersion${ONI_ARG_SUFFIX}")
    # Replace only our placeholders: configure_file would interpret portions of
    # MSVC's decorated export names as @VARIABLE@ expressions.
    file(READ tests/openni_fixture.def.in ONI_DEF_TEMPLATE)
    set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS
        "${CMAKE_CURRENT_SOURCE_DIR}/tests/openni_fixture.def.in")
    set(ONI_DEF "${ONI_DEF_TEMPLATE}")
    foreach(ONI_VAR ONI_PREFIX ONI_INIT_SUFFIX ONI_VOID_SUFFIX ONI_ARG_SUFFIX ONI_TWO_SUFFIX ONI_VERSION_EXPORT)
        string(REPLACE "@${ONI_VAR}@" "${${ONI_VAR}}" ONI_DEF "${ONI_DEF}")
    endforeach()
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/openni_fixture.def "${ONI_DEF}")
    add_library(openni_fixture SHARED tests/openni_fixture.cpp ${CMAKE_CURRENT_BINARY_DIR}/openni_fixture.def)
    target_include_directories(openni_fixture PRIVATE include)
    string(REPLACE "${ONI_VERSION_EXPORT}" "" ONI_DEF "${ONI_DEF}")
    file(WRITE ${CMAKE_CURRENT_BINARY_DIR}/openni_incomplete_fixture.def "${ONI_DEF}")
    add_library(openni_incomplete_fixture SHARED tests/openni_fixture.cpp ${CMAKE_CURRENT_BINARY_DIR}/openni_incomplete_fixture.def)
    target_include_directories(openni_incomplete_fixture PRIVATE include)
    add_dependencies(openni_loader_test openni_fixture openni_incomplete_fixture)
    add_test(NAME openni_loader COMMAND openni_loader_test $<TARGET_FILE:openni_fixture> $<TARGET_FILE:openni_incomplete_fixture>)
    set_tests_properties(kinect_tracking openni_loader PROPERTIES TIMEOUT 30)
    add_executable(timeline_selection_test tests/timeline_selection_test.cpp
        src/window/timeline_selection.cpp)
    target_include_directories(timeline_selection_test PRIVATE include)
    add_test(NAME timeline_selection COMMAND timeline_selection_test)
    add_executable(model_key_reduction_test tests/model_key_reduction_test.cpp
        src/model/model_key_reduction.cpp)
    target_include_directories(model_key_reduction_test PRIVATE include)
    add_test(NAME model_key_reduction COMMAND model_key_reduction_test)
    add_executable(model_key_selection_test tests/model_key_selection_test.cpp)
    target_link_libraries(model_key_selection_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME model_key_selection COMMAND model_key_selection_test)
    add_executable(morph_navigation_test tests/morph_navigation_test.cpp
        src/window/keyframe_navigation.cpp)
    target_include_directories(morph_navigation_test PRIVATE include)
    target_compile_options(morph_navigation_test PRIVATE /Gy)
    target_link_options(morph_navigation_test PRIVATE /OPT:REF)
    target_link_libraries(morph_navigation_test PRIVATE user32)
    add_test(NAME morph_navigation COMMAND morph_navigation_test)
    add_executable(accessory_drag_test tests/accessory_drag_test.cpp)
    target_link_libraries(accessory_drag_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME accessory_drag COMMAND accessory_drag_test)
    add_executable(camera_position_test tests/camera_position_test.cpp)
    target_link_libraries(camera_position_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME camera_position COMMAND camera_position_test)
    add_executable(camera_world_transform_test tests/camera_world_transform_test.cpp)
    target_link_libraries(camera_world_transform_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME camera_world_transform COMMAND camera_world_transform_test)
    if(MSVC)
        add_executable(pmx_outline_test tests/pmx_outline_test.cpp)
        target_compile_options(pmx_outline_test PRIVATE /openmp /Gy)
        target_link_options(pmx_outline_test PRIVATE /OPT:REF)
        target_link_libraries(pmx_outline_test PRIVATE mikudancestudio_core MMEffect dsound)
        add_test(NAME pmx_outline COMMAND pmx_outline_test)
    endif()
    if(CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_executable(drag_precision_test tests/drag_precision_test.cpp)
        target_link_libraries(drag_precision_test PRIVATE mikudancestudio_core MMEffect dsound)
        add_test(NAME drag_precision COMMAND drag_precision_test)
        if(MSVC)
            add_executable(pmd_skinning_test tests/pmd_skinning_test.cpp)
            target_include_directories(pmd_skinning_test PRIVATE include third_party/mmeffect/include)
            target_compile_options(pmd_skinning_test PRIVATE /openmp /Gy)
            target_link_options(pmd_skinning_test PRIVATE /OPT:REF)
            target_link_libraries(pmd_skinning_test PRIVATE D3DXRuntime)
            add_test(NAME pmd_skinning COMMAND pmd_skinning_test)
        endif()
    endif()
    add_executable(accessory_selection_test tests/accessory_selection_test.cpp
        src/window/keyframe_navigation.cpp src/window/ui_refresh.cpp)
    target_include_directories(accessory_selection_test PRIVATE include)
    target_compile_options(accessory_selection_test PRIVATE /Gy)
    target_link_options(accessory_selection_test PRIVATE /OPT:REF)
    target_link_libraries(accessory_selection_test PRIVATE user32)
    add_test(NAME accessory_selection COMMAND accessory_selection_test)
    add_executable(edit_target_layout_test tests/edit_target_layout_test.cpp
        src/model/model_query_helpers.cpp)
    target_include_directories(edit_target_layout_test PRIVATE include)
    target_link_libraries(edit_target_layout_test PRIVATE user32)
    add_test(NAME edit_target_layout COMMAND edit_target_layout_test)
    add_executable(physics_floor_test tests/physics_floor_test.cpp)
    target_link_libraries(physics_floor_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME physics_floor COMMAND physics_floor_test)
    add_executable(frame_state_dump_test tests/frame_state_dump_test.cpp)
    target_include_directories(frame_state_dump_test PRIVATE include)
    target_compile_definitions(frame_state_dump_test PRIVATE MIKUDANCESTUDIO_DIAG=1)
    target_link_libraries(frame_state_dump_test PRIVATE user32)
    add_test(NAME frame_state_dump COMMAND frame_state_dump_test)
    add_executable(bone_mirror_paste_test tests/bone_mirror_paste_test.cpp
        src/window/bone_pose_clipboard.cpp
        src/window/bone_pose_edit.cpp src/model/bone_edit_undo.cpp
        src/model/model_keyframe_edit.cpp)
    target_include_directories(bone_mirror_paste_test PRIVATE include)
    target_compile_options(bone_mirror_paste_test PRIVATE /Gy)
    target_link_options(bone_mirror_paste_test PRIVATE /OPT:REF)
    target_link_libraries(bone_mirror_paste_test PRIVATE user32 D3DXRuntime)
    add_test(NAME bone_mirror_paste COMMAND bone_mirror_paste_test)
    add_executable(option_dialog_test tests/option_dialog_test.cpp
        src/window/model_order_dialog.cpp src/window/gravity_setting_dialog.cpp
        src/model/global_key_registration.cpp)
    target_include_directories(option_dialog_test PRIVATE include)
    target_compile_options(option_dialog_test PRIVATE /Gy)
    target_link_options(option_dialog_test PRIVATE /OPT:REF)
    target_link_libraries(option_dialog_test PRIVATE user32 comctl32 BULLET275::BULLET275 D3DXRuntime)
    add_test(NAME option_dialog COMMAND option_dialog_test)
    add_executable(edge_thickness_dialog_test tests/edge_thickness_dialog_test.cpp)
    target_link_libraries(edge_thickness_dialog_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_dependencies(edge_thickness_dialog_test MikuDanceStudio)
    add_test(NAME edge_thickness_dialog
        COMMAND edge_thickness_dialog_test $<TARGET_FILE:MikuDanceStudio>)
    add_executable(app_runtime_state_test tests/app_runtime_state_test.cpp)
    target_link_libraries(app_runtime_state_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME app_runtime_state COMMAND app_runtime_state_test)
    add_executable(accessory_playback_test tests/accessory_playback_test.cpp)
    target_link_libraries(accessory_playback_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME accessory_playback COMMAND accessory_playback_test)
    if(MDS_ORIGINAL_MMD_EXE OR CMAKE_SIZEOF_VOID_P EQUAL 8)
        add_executable(accessory_playback_reference_test tests/accessory_playback_reference_test.cpp)
        target_link_libraries(accessory_playback_reference_test PRIVATE
            mikudancestudio_core MMEffect dsound bcrypt)
        if(MSVC AND CMAKE_SIZEOF_VOID_P EQUAL 4)
            target_link_options(accessory_playback_reference_test PRIVATE /BASE:0x20000000 /DYNAMICBASE:NO)
        endif()
        if(MDS_ORIGINAL_MMD_EXE)
            add_test(NAME accessory_playback_native COMMAND ${original_mmd_launcher}
                $<TARGET_FILE:accessory_playback_reference_test> --original ${MDS_ORIGINAL_MMD_EXE})
        endif()
    endif()
    foreach(name IN ITEMS mme_anime_timeline mme_anime_recovery mme_animated_texture_gpu)
        add_executable(${name}_test tests/${name}_test.cpp)
        target_include_directories(${name}_test PRIVATE
            third_party/mmeffect/include third_party/mmeffect/src/mmeffect third_party/mmeffect/src/mmhack)
        target_link_libraries(${name}_test PRIVATE mikudancestudio_core MMEffect dsound)
        add_test(NAME ${name} COMMAND ${name}_test)
    endforeach()
    target_compile_definitions(mme_animated_texture_gpu_test PRIVATE MDS_TEST_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
    set_tests_properties(mme_animated_texture_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(mme_posteffect_message_test tests/mme_posteffect_message_test.cpp)
    target_include_directories(mme_posteffect_message_test PRIVATE
        third_party/mmeffect/include third_party/mmeffect/src/mmhack)
    target_link_libraries(mme_posteffect_message_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_posteffect_message COMMAND mme_posteffect_message_test)
    add_executable(mme_shader_message_test tests/mme_shader_message_test.cpp)
    target_include_directories(mme_shader_message_test PRIVATE
        third_party/mmeffect/include third_party/mmeffect/src/mmhack)
    target_link_libraries(mme_shader_message_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_shader_message_gpu COMMAND mme_shader_message_test)
    set_tests_properties(mme_shader_message_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(mme_log_test tests/mme_log_test.cpp)
    target_include_directories(mme_log_test PRIVATE third_party/mmeffect/include)
    target_link_libraries(mme_log_test PRIVATE user32)
    add_test(NAME mme_log_absent COMMAND mme_log_test)
    add_test(NAME mme_log_sentinel COMMAND mme_log_test sentinel)
    configure_file(tests/axis_mesh.rc.in ${CMAKE_CURRENT_BINARY_DIR}/axis_mesh_test.rc @ONLY)
    add_executable(axis_mesh_test tests/axis_mesh_test.cpp ${CMAKE_CURRENT_BINARY_DIR}/axis_mesh_test.rc)
    target_link_libraries(axis_mesh_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME axis_mesh_gpu COMMAND axis_mesh_test)
    set_tests_properties(axis_mesh_gpu PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(model_initialization_test tests/model_initialization_test.cpp
        src/model/model_init.cpp)
    add_executable(model_lifetime_test tests/model_lifetime_test.cpp
        src/model/model_init.cpp src/model/model_dispose.cpp)
    target_link_libraries(model_lifetime_test PRIVATE BULLET275::BULLET275)
    add_executable(skeleton_tracking_test tests/skeleton_tracking_test.cpp)
    add_executable(ui_protocol_test tests/ui_protocol_test.cpp)
    add_executable(bone_binding_test tests/bone_binding_test.cpp src/model/bone_sort.cpp)
    add_executable(dialog_order_arrays_test tests/dialog_order_arrays_test.cpp)
    add_executable(undo_frame_test tests/undo_frame_test.cpp
        src/model/model_keyframe_edit.cpp src/window/frame_line_edit.cpp
        src/window/ui_frame_step.cpp)
    target_compile_options(undo_frame_test PRIVATE /Gy)
    target_link_options(undo_frame_test PRIVATE /OPT:REF)
    target_link_libraries(undo_frame_test PRIVATE user32)
    add_executable(physics_scene_dispose_test tests/physics_scene_dispose_test.cpp
        src/physics/scene_dispose.cpp)
    target_compile_definitions(physics_scene_dispose_test PRIVATE MIKUDANCESTUDIO_DIAG=1)
    target_link_libraries(physics_scene_dispose_test PRIVATE BULLET275::BULLET275)
    add_test(NAME bullet_upstream_sources COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/recipes/bullet275/verify_sources.py)
    add_executable(bullet_simulation_test tests/bullet_simulation_test.cpp)
    target_link_libraries(bullet_simulation_test PRIVATE BULLET275::BULLET275)
    add_test(NAME bullet_simulation COMMAND bullet_simulation_test)
    add_executable(physics_gizmo_reset_test tests/physics_gizmo_reset_test.cpp)
    target_include_directories(physics_gizmo_reset_test PRIVATE include)
    target_link_libraries(physics_gizmo_reset_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME physics_gizmo_reset_gpu COMMAND physics_gizmo_reset_test)
    set_tests_properties(physics_gizmo_reset_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(mme_regression tests/mme_regression.cpp)
    add_executable(mme_ui_lifetime_test tests/mme_ui_lifetime_test.cpp tests/mme_native_oracle.cpp
        third_party/mmeffect/res/MMEffect.rc)
    target_include_directories(mme_ui_lifetime_test PRIVATE third_party/mmeffect/src/mmeffect
        third_party/mmeffect/src/mmhack third_party/mmeffect/include)
    target_link_libraries(mme_ui_lifetime_test PRIVATE mikudancestudio_core MMEffect dsound bcrypt)
    if(MDS_ORIGINAL_MME_DIR)
        add_test(NAME mme_settings_native COMMAND ${Python3_EXECUTABLE}
            ${CMAKE_CURRENT_SOURCE_DIR}/scripts/compare_mme_settings.py
            $<TARGET_FILE:mme_ui_lifetime_test> ${MDS_ORIGINAL_MME_DIR}/MMEffect.dll)
        set_tests_properties(mme_settings_native PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 120)
    endif()
    add_test(NAME mme_ui_lifetime COMMAND mme_ui_lifetime_test)
    add_test(NAME mme_device_lifetime_gpu COMMAND mme_ui_lifetime_test --device)
    set_tests_properties(mme_device_lifetime_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(mme_initialization_test tests/mme_initialization_test.cpp)
    target_include_directories(mme_initialization_test PRIVATE third_party/mmeffect/include)
    add_executable(mme_host_object_cache_test tests/mme_host_object_cache_test.cpp)
    target_include_directories(mme_host_object_cache_test PRIVATE third_party/mmeffect/include)
    add_test(NAME mme_host_object_cache COMMAND mme_host_object_cache_test)
    add_executable(mme_model_lifetime_test tests/mme_model_lifetime_test.cpp)
    target_include_directories(mme_model_lifetime_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_model_lifetime_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_model_lifetime COMMAND mme_model_lifetime_test)
    add_executable(mme_effect_mapping_test tests/mme_effect_mapping_test.cpp)
    target_include_directories(mme_effect_mapping_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_effect_mapping_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_effect_mapping COMMAND mme_effect_mapping_test)
    add_executable(mme_effect_path_test tests/mme_effect_path_test.cpp)
    target_include_directories(mme_effect_path_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_effect_path_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_effect_path COMMAND mme_effect_path_test)
    set_tests_properties(mme_effect_path PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_test(NAME mme_effect_path_compiler COMMAND mme_effect_path_test --compiler)
    set_tests_properties(mme_effect_path_compiler PROPERTIES LABELS cpu_no_windows TIMEOUT 90)
    add_executable(mme_sas_resources_test tests/mme_sas_resources_test.cpp)
    target_include_directories(mme_sas_resources_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_sas_resources_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_sas_resources_gpu COMMAND mme_sas_resources_test)
    set_tests_properties(mme_sas_resources_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(mme_technique_validation_test tests/mme_technique_validation_test.cpp)
    target_include_directories(mme_technique_validation_test PRIVATE
        third_party/mmeffect/include third_party/mmeffect/src/mmhack
        third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_technique_validation_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_technique_validation COMMAND mme_technique_validation_test)
    add_test(NAME scene_comparison_inputs COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_freeze_scene_compare.py)
    add_test(NAME gui_export_comparison COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/test_compare_gui_exports.py)
    add_executable(mme_ini_test tests/mme_ini_test.cpp)
    target_include_directories(mme_ini_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_ini_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_ini COMMAND mme_ini_test)
    add_executable(mme_emm_save_test tests/mme_emm_save_test.cpp)
    target_include_directories(mme_emm_save_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_emm_save_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_emm_save COMMAND mme_emm_save_test)
    add_executable(mme_project_test tests/mme_project_test.cpp)
    target_include_directories(mme_project_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_project_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_project COMMAND mme_project_test)
    set_tests_properties(mme_project PROPERTIES TIMEOUT 90)
    add_executable(background_hotkeys_test tests/background_hotkeys_test.cpp)
    target_link_libraries(background_hotkeys_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME background_hotkeys COMMAND background_hotkeys_test)
    add_executable(mme_buffer_pass_test tests/mme_buffer_pass_test.cpp)
    target_include_directories(mme_buffer_pass_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_buffer_pass_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_buffer_pass_gpu COMMAND mme_buffer_pass_test)
    set_tests_properties(mme_buffer_pass_gpu PROPERTIES SKIP_RETURN_CODE 77)
    add_executable(mme_pass_readback_test tests/mme_pass_readback_test.cpp)
    target_link_libraries(mme_pass_readback_test PRIVATE d3d9 user32)
    add_test(NAME mme_pass_readback_gpu COMMAND mme_pass_readback_test)
    set_tests_properties(mme_pass_readback_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(mme_ray_smoke_test tests/mme_ray_smoke_test.cpp)
    target_include_directories(mme_ray_smoke_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_ray_smoke_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_executable(mme_offscreen_turn_test tests/mme_offscreen_turn_test.cpp)
    add_executable(mme_assignment_graph_test tests/mme_assignment_graph_test.cpp
        third_party/mmeffect/res/MMEffect.rc)
    target_include_directories(mme_assignment_graph_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_assignment_graph_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_assignment_graph_gpu COMMAND mme_assignment_graph_test)
    set_tests_properties(mme_assignment_graph_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    add_executable(mme_snapshot_cache_test tests/mme_snapshot_cache_test.cpp)
    target_include_directories(mme_snapshot_cache_test PRIVATE
        third_party/mmeffect/include third_party/mmeffect/src/mmhack)
    target_link_libraries(mme_snapshot_cache_test PRIVATE mikudancestudio_core MMEffect dsound)
    add_test(NAME mme_snapshot_cache_gpu COMMAND mme_snapshot_cache_test)
    set_tests_properties(mme_snapshot_cache_gpu PROPERTIES SKIP_RETURN_CODE 77 TIMEOUT 90)
    target_include_directories(mme_offscreen_turn_test PRIVATE third_party/mmeffect/src/mmeffect)
    target_link_libraries(mme_offscreen_turn_test PRIVATE mikudancestudio_core MMEffect dsound)
    set(MIKUDANCESTUDIO_RAY_TEST_EFFECT "" CACHE FILEPATH
        "Optional local ray.fx for real-asset GPU regression tests")
    if(MIKUDANCESTUDIO_RAY_TEST_EFFECT)
        add_test(NAME mme_ray_script_gpu COMMAND mme_ray_smoke_test "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}")
        add_test(NAME mme_ray_offscreen_gpu COMMAND mme_offscreen_turn_test "${MIKUDANCESTUDIO_RAY_TEST_EFFECT}")
        set_tests_properties(mme_ray_script_gpu mme_ray_offscreen_gpu PROPERTIES
            SKIP_RETURN_CODE 77 TIMEOUT 90)
    endif()
    add_executable(mesh_fallback_test tests/mesh_fallback_test.cpp)
    target_include_directories(mesh_fallback_test PRIVATE third_party/mmeffect/include)
    target_include_directories(mme_regression PRIVATE third_party/mmeffect/include)
    target_link_libraries(mme_regression PRIVATE D3DXRuntime d3d9 user32)
    foreach(test IN ITEMS model_initialization_test model_lifetime_test
            skeleton_tracking_test ui_protocol_test bone_binding_test dialog_order_arrays_test
            undo_frame_test physics_scene_dispose_test
            mme_regression mme_initialization_test mesh_fallback_test)
        target_include_directories(${test} PRIVATE include)
        add_test(NAME ${test} COMMAND ${test})
    endforeach()
    # Requires the Microsoft D3DX9 runtime installed for the target architecture.
    add_test(NAME mme_d3dx_runtime COMMAND mme_regression --runtime)
    add_executable(d3dx_import_probe tests/d3dx_import_probe.cpp)
    target_include_directories(d3dx_import_probe PRIVATE include)
    target_link_libraries(d3dx_import_probe PRIVATE D3DXRuntime)
    add_library(incomplete_d3dx_runtime SHARED tests/incomplete_d3dx_runtime.cpp)
    set_target_properties(incomplete_d3dx_runtime PROPERTIES
        RUNTIME_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-fixtures/d3dx"
        ARCHIVE_OUTPUT_DIRECTORY "${CMAKE_CURRENT_BINARY_DIR}/test-fixtures/d3dx")
    add_test(NAME d3dx_direct_imports COMMAND d3dx_import_probe)
    if(MIKUDANCESTUDIO_EMBED_MME)
        set(MDS_D3DX_IMPORT_TEST_ARGS --embedded-mme)
    endif()
    add_test(NAME d3dx_pe_imports COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_d3dx_imports.py
        $<TARGET_FILE:MikuDanceStudio> ${MDS_D3DX_IMPORT_TEST_ARGS})
    add_test(NAME d3dx_loader_failure COMMAND ${Python3_EXECUTABLE}
        ${CMAKE_CURRENT_SOURCE_DIR}/tests/check_d3dx_loader_failure.py
        $<TARGET_FILE:d3dx_import_probe> $<TARGET_FILE:incomplete_d3dx_runtime>
        ${D3DX_RUNTIME_NAME})
    if(MIKUDANCESTUDIO_EMBED_MME)
        add_executable(embedded_mme_resources_test tests/embedded_mme_resources_test.cpp)
        target_include_directories(embedded_mme_resources_test PRIVATE third_party/mmeffect/include)
        add_dependencies(embedded_mme_resources_test MikuDanceStudio)
        add_test(NAME embedded_mme_resources
            COMMAND embedded_mme_resources_test $<TARGET_FILE:MikuDanceStudio>)
        set_tests_properties(embedded_mme_resources PROPERTIES LABELS cpu_no_windows)
    endif()
    # These tests do not create windows, devices or modal dialogs. Safe while
    # the interactive desktop is in use: ctest -L cpu_no_windows.
    set_tests_properties(bullet_allocation bullet_upstream_sources bullet_simulation physics_tolerance
        mme_technique_validation scene_comparison_inputs
        gui_export_comparison mme_effect_mapping mme_ini mme_emm_save mme_initialization_test
        mme_host_object_cache mme_model_lifetime PROPERTIES LABELS cpu_no_windows)
    if (TEST mmd_math)
        set_tests_properties(mmd_math PROPERTIES LABELS cpu_no_windows)
    endif()
endif()
