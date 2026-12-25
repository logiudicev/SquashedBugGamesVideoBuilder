cmake_minimum_required(VERSION 3.25)

# ---------------------------------------------------------------------------
# vcpkg. Finds the toolchain file unless one was passed explicitly.
#
# Order: TBR_VCPKG_ROOT, then VCPKG_ROOT (environment variables). The first
# exists because Visual Studio's developer environment, which CLion loads on
# Windows, replaces VCPKG_ROOT with the copy of vcpkg bundled inside Visual
# Studio. That copy has no version history and cannot build this project.
# ---------------------------------------------------------------------------
if(NOT DEFINED CMAKE_TOOLCHAIN_FILE)
  set(_tbr_vcpkg_root "")
  foreach(_tbr_var TBR_VCPKG_ROOT VCPKG_ROOT)
    if(NOT _tbr_vcpkg_root AND DEFINED ENV{${_tbr_var}} AND NOT "$ENV{${_tbr_var}}" STREQUAL "")
      file(TO_CMAKE_PATH "$ENV{${_tbr_var}}" _tbr_candidate)
      if(EXISTS "${_tbr_candidate}/scripts/buildsystems/vcpkg.cmake")
        set(_tbr_vcpkg_root "${_tbr_candidate}")
        set(_tbr_vcpkg_from "${_tbr_var}")
      else()
        message(WARNING "${_tbr_var} is set to \"${_tbr_candidate}\", which is not a vcpkg folder; ignoring it.")
      endif()
    endif()
  endforeach()
  if(NOT _tbr_vcpkg_root)
    message(FATAL_ERROR
      "vcpkg was not found.\n"
      "Set the VCPKG_ROOT environment variable to your vcpkg folder and restart the IDE, or pass\n"
      "  -DCMAKE_TOOLCHAIN_FILE=<vcpkg>/scripts/buildsystems/vcpkg.cmake\n"
      "See README.md, section \"Install vcpkg\".")
  endif()
  if(NOT EXISTS "${_tbr_vcpkg_root}/.git")
    message(FATAL_ERROR
      "${_tbr_vcpkg_from} points at\n  ${_tbr_vcpkg_root}\n"
      "which is not a git checkout of vcpkg. This is usually the copy bundled with Visual Studio,\n"
      "which Visual Studio's developer environment puts in VCPKG_ROOT. It cannot resolve the pinned\n"
      "library versions.\n"
      "Set the TBR_VCPKG_ROOT environment variable to your own vcpkg checkout and restart the IDE.\n"
      "See README.md, section \"Install vcpkg\".")
  endif()
  message(STATUS "Using vcpkg from ${_tbr_vcpkg_from}: ${_tbr_vcpkg_root}")
  set(CMAKE_TOOLCHAIN_FILE "${_tbr_vcpkg_root}/scripts/buildsystems/vcpkg.cmake" CACHE FILEPATH "vcpkg toolchain file")
elseif(NOT EXISTS "${CMAKE_TOOLCHAIN_FILE}")
  message(FATAL_ERROR "The toolchain file does not exist:\n  ${CMAKE_TOOLCHAIN_FILE}")
endif()

# All presets share one copy of the third-party libraries.
if(NOT DEFINED VCPKG_INSTALLED_DIR)
  set(VCPKG_INSTALLED_DIR "${CMAKE_CURRENT_SOURCE_DIR}/build/vcpkg_installed" CACHE PATH "")
endif()

project(TBRTrailerStudio
  VERSION 0.10.0
  DESCRIPTION "Automated promo and trailer studio for Titans: Blood Rage"
  LANGUAGES C CXX)

if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR "Build in a separate folder, for example with: cmake --preset debug")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set_property(GLOBAL PROPERTY USE_FOLDERS ON)

option(TBR_BUILD_TESTS "Build the unit tests" ON)
option(TBR_WARNINGS_AS_ERRORS "Treat compiler warnings in the studio's own code as errors" OFF)

# The program and its tests land in one folder per configuration.
set(CMAKE_RUNTIME_OUTPUT_DIRECTORY "${CMAKE_BINARY_DIR}/bin")

# ---------------------------------------------------------------------------
# Third-party libraries (all from vcpkg; see vcpkg.json)
# ---------------------------------------------------------------------------
find_package(FFMPEG REQUIRED)
find_package(ZLIB REQUIRED)
find_package(bgfx CONFIG REQUIRED)
find_package(SDL3 CONFIG REQUIRED)
find_package(imgui CONFIG REQUIRED)
find_package(implot CONFIG REQUIRED)
find_package(Freetype REQUIRED)
find_package(harfbuzz CONFIG REQUIRED)
find_package(kissfft CONFIG REQUIRED COMPONENTS float)
find_package(nlohmann_json CONFIG REQUIRED)
find_package(CLI11 CONFIG REQUIRED)
find_package(whisper CONFIG REQUIRED)
find_path(MINIAUDIO_INCLUDE_DIR "miniaudio.h" REQUIRED)

# libebur128 ships no CMake package. vcpkg's toolchain makes find_library pick
# the copy that matches the build type.
find_path(EBUR128_INCLUDE_DIR "ebur128.h" REQUIRED)
find_library(EBUR128_LIBRARY NAMES ebur128 REQUIRED)
add_library(tbr_ebur128 INTERFACE)
target_include_directories(tbr_ebur128 SYSTEM INTERFACE "${EBUR128_INCLUDE_DIR}")
target_link_libraries(tbr_ebur128 INTERFACE "${EBUR128_LIBRARY}")

add_library(tbr_ffmpeg INTERFACE)
target_include_directories(tbr_ffmpeg SYSTEM INTERFACE ${FFMPEG_INCLUDE_DIRS})
target_link_directories(tbr_ffmpeg INTERFACE ${FFMPEG_LIBRARY_DIRS})
target_link_libraries(tbr_ffmpeg INTERFACE ${FFMPEG_LIBRARIES})

# Warning flags for the studio's own code only; third-party headers are SYSTEM.
add_library(tbr_warnings INTERFACE)
if(MSVC)
  target_compile_options(tbr_warnings INTERFACE /W4 /permissive- /utf-8
    $<$<BOOL:${TBR_WARNINGS_AS_ERRORS}>:/WX>)
  target_compile_definitions(tbr_warnings INTERFACE NOMINMAX WIN32_LEAN_AND_MEAN _CRT_SECURE_NO_WARNINGS)
else()
  target_compile_options(tbr_warnings INTERFACE -Wall -Wextra -Wpedantic -Wshadow -Wconversion
    -Wno-sign-conversion $<$<BOOL:${TBR_WARNINGS_AS_ERRORS}>:-Werror>)
endif()

configure_file(src/version.hpp.in "${CMAKE_BINARY_DIR}/generated/version.hpp" @ONLY)

include(cmake/TbrShaders.cmake)

# ---------------------------------------------------------------------------
# tbr_core: timeline maths and project data. No GPU, window or codec code,
# so it is fast to build and easy to test.
# ---------------------------------------------------------------------------
add_library(tbr_core STATIC
  src/core/BrandConfig.cpp
  src/core/Captions.cpp
  src/core/Captions.hpp
  src/core/BrandConfig.hpp
  src/core/CubeLut.cpp
  src/core/FolderListing.cpp
  src/core/ProcessPriority.cpp
  src/core/ProcessPriority.hpp
  src/core/FolderListing.hpp
  src/core/CubeLut.hpp
  src/core/EditSession.cpp
  src/core/EditSession.hpp
  src/core/FrameConform.hpp
  src/core/FramingMath.cpp
  src/core/FramingMath.hpp
  src/core/JsonRead.hpp
  src/core/Log.cpp
  src/core/Log.hpp
  src/core/OutputPreset.cpp
  src/core/OutputPreset.hpp
  src/core/PathText.hpp
  src/core/Random.hpp
  src/core/ExportReport.cpp
  src/core/ExportReport.hpp
  src/core/Preferences.cpp
  src/core/SafeFile.cpp
  src/core/CrashLog.cpp
  src/core/Relink.cpp
  src/core/CameraMoves.cpp
  src/core/TimelineView.cpp
  src/core/Relink.hpp
  src/core/SafeZones.cpp
  src/core/SafeZones.hpp
  src/core/SpeedRamp.cpp
  src/core/SpeedRamp.hpp
  src/core/Project.cpp
  src/core/SpotlightText.cpp
  src/core/VideoDescription.cpp
  src/core/VideoDescription.hpp
  src/core/SpotlightText.hpp
  src/core/TextMotion.hpp
  src/core/Project.hpp
  src/core/Time.hpp)
target_include_directories(tbr_core PUBLIC src "${CMAKE_BINARY_DIR}/generated")
target_link_libraries(tbr_core PUBLIC nlohmann_json::nlohmann_json PRIVATE tbr_warnings)
if(WIN32)
  target_link_libraries(tbr_core PRIVATE dbghelp)  # crash dumps (core/CrashLog.cpp)
endif()

# ---------------------------------------------------------------------------
# tbr_media: reading and writing video and audio through FFmpeg.
# ---------------------------------------------------------------------------
add_library(tbr_media STATIC
  src/media/AudioReader.cpp
  src/media/AudioReader.hpp
  src/media/FFmpeg.cpp
  src/media/FFmpeg.hpp
  src/media/CoverUp.cpp
  src/media/CoverUp.hpp
  src/media/Image.cpp
  src/media/Image.hpp
  src/media/AlphaMovie.cpp
  src/media/ImageFile.cpp
  src/media/ImageFile.hpp
  src/media/MediaInfo.cpp
  src/media/MediaInfo.hpp
  src/media/MovieWriter.cpp
  src/media/MovieWriter.hpp
  src/media/QrCode.cpp
  src/media/QrCode.hpp
  src/media/TestPattern.cpp
  src/media/TestPattern.hpp
  src/media/Transcode.cpp
  src/media/Transcode.hpp
  src/media/VideoReader.cpp
  src/media/VideoReader.hpp)
target_link_libraries(tbr_media PUBLIC tbr_core tbr_ffmpeg PRIVATE tbr_warnings tbr_qrcodegen)

# ---------------------------------------------------------------------------
# tbr_graphics: CPU-side drawing that feeds the compositor (text for now).
# ---------------------------------------------------------------------------
add_library(tbr_graphics STATIC
  src/graphics/BoxArt.cpp
  src/graphics/BoxArt.hpp
  src/graphics/TextRaster.cpp
  src/graphics/TextRaster.hpp
  src/graphics/Thumbnail.cpp
  src/graphics/Thumbnail.hpp)
target_link_libraries(tbr_graphics
  PUBLIC tbr_core tbr_media
  PRIVATE tbr_warnings Freetype::Freetype harfbuzz::harfbuzz)

# ---------------------------------------------------------------------------
# tbr_audio: sound output for the preview.
# ---------------------------------------------------------------------------
add_library(tbr_audio STATIC
  src/audio/AudioOutput.cpp
  src/audio/AudioOutput.hpp
  src/audio/Mastering.cpp
  src/audio/Mastering.hpp
  src/audio/SfxSynth.cpp
  src/audio/SfxSynth.hpp)
target_link_libraries(tbr_audio PUBLIC tbr_core PRIVATE tbr_warnings tbr_miniaudio tbr_ebur128)

# ---------------------------------------------------------------------------
# tbr_render: the GPU device and the offscreen compositor.
# ---------------------------------------------------------------------------
add_library(tbr_render STATIC
  src/render/Compositor.cpp
  src/render/Compositor.hpp
  src/render/GpuDevice.cpp
  src/render/GpuDevice.hpp
  src/render/PreviewSound.cpp
  src/render/PreviewSound.hpp
  src/render/ProjectRenderer.cpp
  src/render/ProjectRenderer.hpp
  src/render/ThumbnailMaker.cpp
  src/render/ThumbnailMaker.hpp)
target_link_libraries(tbr_render
  PUBLIC tbr_core tbr_media tbr_graphics tbr_audio bgfx::bgfx bgfx::bx SDL3::SDL3
  PRIVATE tbr_warnings)
tbr_embed_shaders(tbr_render
  NAME compositor_shaders
  VARYING shaders/compositor/varying.def.sc
  VERTEX shaders/compositor/vs_quad.sc
  FRAGMENT
    shaders/compositor/fs_blur.sc
    shaders/compositor/fs_copy.sc
    shaders/compositor/fs_image.sc
    shaders/compositor/fs_output.sc
    shaders/compositor/fs_overlay.sc
    shaders/compositor/fs_text.sc
  INCLUDES shaders/compositor/common.sh)

# ---------------------------------------------------------------------------
# Third-party sources compiled as part of this project
# ---------------------------------------------------------------------------
# Dear ImGui's SDL3 platform layer. vcpkg's "sdl3-binding" feature would pull
# in SDL3 with every Linux audio system enabled (about 35 extra packages), so
# the two files are kept here instead. They must match vcpkg's ImGui version;
# imgui_impl_sdl3.cpp fails to compile if they drift apart.
add_library(tbr_imgui_sdl3 STATIC
  third_party/imgui_backends/imgui_impl_sdl3.cpp
  third_party/imgui_backends/imgui_impl_sdl3.h)
target_include_directories(tbr_imgui_sdl3 SYSTEM PUBLIC third_party/imgui_backends)
target_link_libraries(tbr_imgui_sdl3 PUBLIC imgui::imgui SDL3::SDL3)
set_target_properties(tbr_imgui_sdl3 PROPERTIES FOLDER "third_party")

# Project Nayuki's QR code generator (MIT license), for the end card's links.
# Two files, v1.8.0, unchanged; kept here rather than in vcpkg so nothing has
# to be downloaded from GitHub's archive service.
add_library(tbr_qrcodegen STATIC
  third_party/qrcodegen/qrcodegen.cpp
  third_party/qrcodegen/qrcodegen.hpp)
target_include_directories(tbr_qrcodegen SYSTEM PUBLIC third_party/qrcodegen)
target_compile_features(tbr_qrcodegen PUBLIC cxx_std_20)
set_target_properties(tbr_qrcodegen PROPERTIES FOLDER "third_party")

add_library(tbr_miniaudio STATIC src/thirdparty/miniaudio_impl.cpp)
target_include_directories(tbr_miniaudio SYSTEM PUBLIC "${MINIAUDIO_INCLUDE_DIR}")
if(APPLE)
  target_link_libraries(tbr_miniaudio PUBLIC
    "-framework CoreFoundation" "-framework CoreAudio" "-framework AudioToolbox")
elseif(UNIX)
  find_package(Threads REQUIRED)
  target_link_libraries(tbr_miniaudio PUBLIC Threads::Threads ${CMAKE_DL_LIBS} m)
endif()
set_target_properties(tbr_miniaudio PROPERTIES FOLDER "third_party")

# ---------------------------------------------------------------------------
# tbr_analysis: understanding the music and the footage.
# ---------------------------------------------------------------------------
add_library(tbr_analysis STATIC
  src/analysis/BeatTracker.cpp
  src/analysis/BeatTracker.hpp
  src/analysis/FootageAnalysis.cpp
  src/analysis/FootageAnalysis.hpp
  src/analysis/HudDetect.cpp
  src/analysis/HudDetect.hpp)
target_link_libraries(tbr_analysis PUBLIC tbr_core tbr_media PRIVATE tbr_warnings kissfft::kissfft ZLIB::ZLIB)

# ---------------------------------------------------------------------------
# tbr_autoedit: the automatic editor.
# ---------------------------------------------------------------------------
add_library(tbr_autoedit STATIC
  src/editor/AutoEditJob.cpp
  src/editor/AutoEditJob.hpp
  src/editor/AutoEditor.cpp
  src/editor/MusicPlan.cpp
  src/editor/SoundPicture.cpp
  src/editor/MusicPlan.hpp
  src/editor/SpotlightEditor.cpp
  src/editor/DevLogEditor.cpp
  src/editor/Transcriber.cpp
  src/editor/Transcriber.hpp
  src/editor/SpotlightEditor.hpp
  src/editor/AutoEditor.hpp)
target_link_libraries(tbr_autoedit PUBLIC tbr_core tbr_analysis tbr_media PRIVATE tbr_warnings whisper)

# ---------------------------------------------------------------------------
# tbr_studio: the application (interface and command line in one program)
# ---------------------------------------------------------------------------
add_executable(tbr_studio
  src/app/Doctor.cpp
  src/app/Doctor.hpp
  src/app/Editor.cpp
  src/app/SoundPictures.cpp
  src/app/SpotlightPanel.cpp
  src/app/ThumbnailPanel.cpp
  src/app/DevLogPanel.cpp
  src/app/SpeechModel.cpp
  src/app/SpeechModel.hpp
  src/app/Editor.hpp
  src/app/ExportQueue.cpp
  src/app/FileBrowser.cpp
  src/app/FileBrowser.hpp
  src/app/MakeAll.cpp
  src/app/PrefilledText.cpp
  src/app/MakeAll.hpp
  src/app/ExportQueue.hpp
  src/app/StudioApp.cpp
  src/app/StudioApp.hpp
  src/app/main.cpp
  src/platform/Resources.cpp
  src/platform/Resources.hpp
  src/ui/ImGuiBgfx.cpp
  src/ui/ImGuiBgfx.hpp)
target_link_libraries(tbr_studio PRIVATE
  tbr_core
  tbr_media
  tbr_graphics
  tbr_render
  tbr_audio
  tbr_autoedit
  tbr_warnings
  tbr_imgui_sdl3
  tbr_miniaudio
  bgfx::bgfx
  bgfx::bx
  SDL3::SDL3
  imgui::imgui
  implot::implot
  Freetype::Freetype
  harfbuzz::harfbuzz
  kissfft::kissfft
  tbr_ebur128
  CLI11::CLI11)

tbr_embed_shaders(tbr_studio
  NAME imgui_shaders
  VARYING shaders/imgui/varying.def.sc
  VERTEX shaders/imgui/vs_imgui.sc
  FRAGMENT shaders/imgui/fs_imgui.sc)

set_property(DIRECTORY PROPERTY VS_STARTUP_PROJECT tbr_studio)

# ---------------------------------------------------------------------------
# Tests
# ---------------------------------------------------------------------------
if(TBR_BUILD_TESTS)
  enable_testing()
  find_package(Catch2 3 CONFIG REQUIRED)
  add_executable(tbr_tests
    tests/test_audio_output.cpp
    tests/test_auto_editor.cpp
    tests/test_camera_moves.cpp
    tests/test_safe_file.cpp
    tests/test_timeline_edits.cpp
    tests/test_beat_tracker.cpp
    tests/test_box_art.cpp
    tests/test_thumbnail.cpp
    tests/test_brand_config.cpp
    tests/test_cover_up.cpp
    tests/test_cube_lut.cpp
    tests/test_edit_session.cpp
    tests/test_export_report.cpp
    tests/test_footage_analysis.cpp
    tests/test_frame_conform.cpp
    tests/test_framing.cpp
    tests/test_hud_detect.cpp
    tests/test_media.cpp
    tests/test_wav_reading.cpp
    tests/test_qrcode.cpp
    tests/test_music_plan.cpp
    tests/test_sound_picture.cpp
    tests/test_alpha_movie.cpp
    tests/test_output_preset.cpp
    tests/test_project.cpp
    tests/test_spotlight_editor.cpp
    tests/test_devlog_editor.cpp
    tests/test_captions.cpp
    tests/test_spotlight_text.cpp
    tests/test_preferences.cpp
    tests/test_folder_listing.cpp
    tests/test_formats_and_sounds.cpp
    tests/test_relink.cpp
    tests/test_prefilled_text.cpp
    src/app/PrefilledText.cpp
    tests/test_timeline_view.cpp
    tests/test_safe_zones.cpp
    tests/test_sound_design.cpp
    tests/test_speed_ramp.cpp
    tests/test_text.cpp
    tests/test_text_motion.cpp
    tests/test_log.cpp
    tests/test_time.cpp)
  target_link_libraries(tbr_tests PRIVATE tbr_core tbr_media tbr_graphics tbr_audio tbr_analysis tbr_autoedit tbr_warnings imgui::imgui Catch2::Catch2WithMain)
  target_compile_definitions(tbr_tests PRIVATE TBR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
  include(Catch)
  catch_discover_tests(tbr_tests)

  # Compositor tests. They need a display and a GPU (or a software renderer),
  # so they are a separate program: run it directly, or through
  # "xvfb-run" on a machine without a screen. TBR_TEST_BACKEND chooses the
  # graphics backend (default: auto).
  add_executable(tbr_gpu_tests
    src/app/MakeAll.cpp
    src/app/ExportQueue.cpp
    tests/gpu/test_compositor.cpp
    tests/gpu/test_export_queue.cpp
    tests/gpu/test_make_all.cpp
    tests/gpu/test_preview_sound.cpp
    tests/gpu/test_project_renderer.cpp
    tests/gpu/test_thumbnail_maker.cpp)
  # The export test launches the application itself.
  add_dependencies(tbr_gpu_tests tbr_studio)
  target_link_libraries(tbr_gpu_tests PRIVATE tbr_render tbr_warnings Catch2::Catch2)
  target_compile_definitions(tbr_gpu_tests PRIVATE TBR_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")

  # Proves that every third-party library links and runs and that the bundled
  # assets load. Needs no display or GPU.
  add_test(NAME doctor COMMAND tbr_studio --doctor --root "${CMAKE_CURRENT_SOURCE_DIR}")
endif()
