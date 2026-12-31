cmake_minimum_required(VERSION 3.16...3.27.4)

# In-source builds can leave generated files in the source tree and contaminate
# later out-of-source builds.
if(CMAKE_SOURCE_DIR STREQUAL CMAKE_BINARY_DIR)
  message(FATAL_ERROR
    "In-source builds are not supported. Configure an out-of-source build, for example:\n"
    "  cmake -B build -G Ninja\n"
    "  cmake --build build")
endif()

set(IS_IOS FALSE)
if(CMAKE_SYSTEM_NAME STREQUAL "iOS")
  set(IS_IOS TRUE)
elseif(DEFINED CMAKE_OSX_SYSROOT AND CMAKE_OSX_SYSROOT MATCHES "iphoneos|iphonesimulator")
  set(IS_IOS TRUE)
endif()

if(NOT IS_IOS)
  set(DEFAULT_MACOS_DEPLOYMENT_TARGET "11.0")
  set(CMAKE_OSX_DEPLOYMENT_TARGET "${DEFAULT_MACOS_DEPLOYMENT_TARGET}" CACHE STRING "Minimum macOS deployment version")
  if(CMAKE_OSX_DEPLOYMENT_TARGET VERSION_LESS 11.0)
    message(WARNING "Building for macOS < 11.0 is not supported")
  endif()
endif()

file(STRINGS src/game/version.h VERSION_LINE
  LIMIT_COUNT 1
  REGEX "^#define GAME_RELEASE_VERSION_INTERNAL "
)

if(VERSION_LINE MATCHES "([0-9]+)\\.([0-9]+)\\.([0-9]+)")
  set(VERSION_MAJOR ${CMAKE_MATCH_1})
  set(VERSION_MINOR ${CMAKE_MATCH_2})
  set(VERSION_PATCH ${CMAKE_MATCH_3})
elseif(VERSION_LINE MATCHES "([0-9]+)\\.([0-9]+)")
  set(VERSION_MAJOR ${CMAKE_MATCH_1})
  set(VERSION_MINOR ${CMAKE_MATCH_2})
  set(VERSION_PATCH "0")
else()
  message(FATAL_ERROR "Couldn't parse version from src/game/version.h")
endif()

# <QmClient>

set(DATA_VERSION_FILE "${CMAKE_BINARY_DIR}/data/data_version.txt")
file(MAKE_DIRECTORY "${CMAKE_BINARY_DIR}/data")

file(WRITE "${DATA_VERSION_FILE}" "DDNet ${VERSION_MAJOR}.${VERSION_MINOR}.${VERSION_PATCH}\n")

file(STRINGS src/game/version.h QMCLIENT_VERSION_LINE
  LIMIT_COUNT 1
  REGEX "^#define QMCLIENT_BASE_VERSION "
)
string(REGEX REPLACE "^#define QMCLIENT_BASE_VERSION \"" "" QMCLIENT_VERSION_NUMBER "${QMCLIENT_VERSION_LINE}")
string(REGEX REPLACE "\"$" "" QMCLIENT_VERSION_NUMBER "${QMCLIENT_VERSION_NUMBER}")
if(NOT QMCLIENT_VERSION_NUMBER MATCHES "^[0-9]+\\.[0-9]+$")
  message(FATAL_ERROR "Couldn't parse QmClient version from src/game/version.h")
endif()
file(STRINGS src/game/version.h QMCLIENT_PREVIEW_LINE
  LIMIT_COUNT 1
  REGEX "^#define QMCLIENT_PREVIEW_NUMBER "
)
string(REGEX REPLACE "^#define QMCLIENT_PREVIEW_NUMBER " "" QMCLIENT_PREVIEW_NUMBER "${QMCLIENT_PREVIEW_LINE}")
if(NOT QMCLIENT_PREVIEW_NUMBER MATCHES "^[0-9]+$")
  message(FATAL_ERROR "Couldn't parse QmClient preview number from src/game/version.h")
endif()
project(QmClient VERSION ${QMCLIENT_VERSION_NUMBER})
set(QMCLIENT_PACKAGE_VERSION ${QMCLIENT_VERSION_NUMBER})
if(QMCLIENT_PREVIEW_NUMBER GREATER 0)
  string(APPEND QMCLIENT_PACKAGE_VERSION "-preview.${QMCLIENT_PREVIEW_NUMBER}")
endif()
file(APPEND "${DATA_VERSION_FILE}" "QmClient ${QMCLIENT_PACKAGE_VERSION}\n")

# Windows PE 版本资源统一使用 QmClient 自身版本，不能混入上游 DDNet 版本。
string(REPLACE "." ";" QMCLIENT_VERSION_PARTS "${QMCLIENT_VERSION_NUMBER}")
list(GET QMCLIENT_VERSION_PARTS 0 QMCLIENT_VERSION_MAJOR)
list(GET QMCLIENT_VERSION_PARTS 1 QMCLIENT_VERSION_MINOR)
set(QMCLIENT_VERSION_BUILD_NUMBER ${QMCLIENT_PREVIEW_NUMBER})
if(QMCLIENT_PREVIEW_NUMBER EQUAL 0)
  # 同版本预览必须低于正式版；正式版 build 取 Windows 版本字段上限。
  set(QMCLIENT_VERSION_BUILD_NUMBER 65535)
endif()
set(QMCLIENT_VERSION_NUMERIC "${QMCLIENT_VERSION_MAJOR},${QMCLIENT_VERSION_MINOR},${QMCLIENT_VERSION_BUILD_NUMBER},0")
set(QMCLIENT_VERSION_PRODUCT_NAME "QmClient")
set(QMCLIENT_BUNDLE_VERSION "${QMCLIENT_VERSION_MAJOR}.${QMCLIENT_VERSION_MINOR}.${QMCLIENT_VERSION_BUILD_NUMBER}")
if(QMCLIENT_PREVIEW_NUMBER GREATER 0)
  set(QMCLIENT_VERSION_PRODUCT_NAME "QmClient Nightly")
endif()
set(QMCLIENT_COMPANY_NAME "QmClient")
set(QMCLIENT_LEGAL_COPYRIGHT "Copyright (C) DDNet Team; QmClient fork modifications")

# </QmClient>

set(ORIGINAL_CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH})
set(ORIGINAL_CMAKE_REQUIRED_INCLUDES ${CMAKE_REQUIRED_INCLUDES})
set(ORIGINAL_CMAKE_REQUIRED_LIBRARIES ${CMAKE_REQUIRED_LIBRARIES})
set(OWN_CMAKE_MODULE_PATH ${CMAKE_MODULE_PATH} ${PROJECT_SOURCE_DIR}/cmake)
set(CMAKE_MODULE_PATH ${OWN_CMAKE_MODULE_PATH})

if(CMAKE_SIZEOF_VOID_P EQUAL 4)
  set(TARGET_BITS "32")
else()
  set(TARGET_BITS "64")
endif()

if("${CMAKE_SYSTEM_PROCESSOR}" MATCHES "arm"
  OR "${CMAKE_SYSTEM_PROCESSOR}" MATCHES "aarch64"
  OR "${CMAKE_SYSTEM_PROCESSOR}" MATCHES "ARM64"
  OR CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64"
  OR CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
  if(TARGET_BITS STREQUAL "32")
    set(TARGET_CPU_ARCHITECTURE "arm")
  else()
    set(TARGET_CPU_ARCHITECTURE "arm64")
  endif()
else()
  if(TARGET_BITS STREQUAL "32")
    set(TARGET_CPU_ARCHITECTURE "x86")
  else()
    set(TARGET_CPU_ARCHITECTURE "x86_64")
  endif()
endif()

if(IS_IOS)
  set(TARGET_OS "ios")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Windows")
  set(TARGET_OS "windows")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Linux")
  set(TARGET_OS "linux")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Darwin")
  set(TARGET_OS "mac")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Haiku")
  set(TARGET_OS "haiku")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Android")
  set(TARGET_OS "android")
elseif(CMAKE_SYSTEM_NAME STREQUAL "OHOS")
  set(TARGET_OS "harmonyos")
elseif(CMAKE_SYSTEM_NAME STREQUAL "Emscripten")
  set(TARGET_OS "emscripten")
endif()

# 为 Windows 可执行文件/动态库附加 QmClient 版本资源。
function(qm_attach_windows_versioninfo TARGET)
  if(NOT TARGET_OS STREQUAL "windows")
    return()
  endif()
  cmake_parse_arguments(QMVI "" "DESCRIPTION;INTERNAL_NAME;ORIGINAL_FILENAME" "" ${ARGN})
  get_target_property(QMVI_TYPE ${TARGET} TYPE)
  if(NOT QMVI_DESCRIPTION)
    set(QMVI_DESCRIPTION "${QMCLIENT_VERSION_PRODUCT_NAME}")
  endif()
  if(NOT QMVI_INTERNAL_NAME)
    get_target_property(QMVI_INTERNAL_NAME ${TARGET} OUTPUT_NAME)
    if(NOT QMVI_INTERNAL_NAME)
      set(QMVI_INTERNAL_NAME "${TARGET}")
    endif()
  endif()
  if(NOT QMVI_ORIGINAL_FILENAME)
    if(QMVI_TYPE STREQUAL "SHARED_LIBRARY" OR QMVI_TYPE STREQUAL "MODULE_LIBRARY")
      set(QMVI_ORIGINAL_FILENAME "${QMVI_INTERNAL_NAME}${CMAKE_SHARED_LIBRARY_SUFFIX}")
    else()
      set(QMVI_ORIGINAL_FILENAME "${QMVI_INTERNAL_NAME}${CMAKE_EXECUTABLE_SUFFIX}")
    endif()
  endif()
  set(QMCLIENT_FILE_DESCRIPTION "${QMVI_DESCRIPTION}")
  set(QMCLIENT_INTERNAL_NAME "${QMVI_INTERNAL_NAME}")
  set(QMCLIENT_ORIGINAL_FILENAME "${QMVI_ORIGINAL_FILENAME}")
  set(QMCLIENT_VERSIONINFO "${CMAKE_CURRENT_BINARY_DIR}/${TARGET}.versioninfo.rc")
  configure_file("${PROJECT_SOURCE_DIR}/other/versioninfo/versioninfo.rc.in" "${QMCLIENT_VERSIONINFO}" @ONLY)
  target_sources(${TARGET} PRIVATE "${QMCLIENT_VERSIONINFO}")
endfunction()

include(CheckCCompilerFlag)
include(CheckCXXCompilerFlag)
if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.18)
  include(CheckLinkerFlag)
endif()
include(CheckSymbolExists)
include(CheckAtomic)

check_symbol_exists(__i386 "" TARGET_ARCH_X86_i386)
if(TARGET_ARCH_X86_i386)
  set(TARGET_ARCH x86)
else()
  set(TARGET_ARCH)
endif()

set(AUTO_DEPENDENCIES_DEFAULT OFF)

set(AUTO_VULKAN_BACKEND ON)
if(TARGET_OS STREQUAL "windows")
  set(AUTO_DEPENDENCIES_DEFAULT ON)
  set(AUTO_VULKAN_BACKEND OFF)
elseif(TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios")
  # Apple 平台使用原生 Metal，不再构建 MoltenVK 后端。
  set(AUTO_VULKAN_BACKEND OFF)
endif()

set(AUTO_METAL_BACKEND OFF)
if(TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios")
  set(AUTO_METAL_BACKEND ON)
endif()

option(WEBSOCKETS "Enable websockets support" OFF)
option(MYSQL "Enable mysql support" OFF)
option(TEST_MYSQL "Test mysql support in unit tests (also sets -DMYSQL=ON)" OFF)
if(WIN32)
  option(AUTOUPDATE "Enable the autoupdater" ON)
else()
  option(AUTOUPDATE "Enable the autoupdater" OFF)
endif()
option(INFORM_UPDATE "Inform about available updates" ON)
option(VIDEORECORDER "Enable video recording support via FFmpeg" ON)
option(UPNP "Enable UPnP support" OFF)
option(ANTIBOT "Enable support for a dynamic anticheat library (not provided, see src/antibot for interface if you want to implement your own)" OFF)
option(HEADLESS_CLIENT "Build the client without graphics" OFF)
option(CLIENT "Compile client" ON)
option(SERVER "Compile server" ON)
option(TOOLS "Compile tools" ON)
option(DOWNLOAD_GTEST "Download and compile GTest" ${AUTO_DEPENDENCIES_DEFAULT})
option(DOWNLOAD_BENCHMARK "Download and compile Google Benchmark (enables the qm-benchmarks target)" OFF)
option(QMCLIENT_ENABLE_TRACY "Link Tracy profiler client for runtime diagnostics (runtime markers gated by qm_tracy)" OFF)
option(STEAM "Build the Steam release version" ON)
option(QM_BUNDLE_MSVC_RUNTIME "Bundle the MSVC runtime DLLs next to the Windows client" ON)
option(DISCORD "Enable Discord rich presence support" OFF)
option(DISCORD_DYNAMIC "Enable discovering Discord rich presence libraries at runtime (Linux only)" OFF)
option(PREFER_BUNDLED_LIBS "Prefer bundled libraries over system libraries" ${AUTO_DEPENDENCIES_DEFAULT})
option(DEV "Don't generate stuff necessary for packaging" OFF)
option(QMCLIENT_DEV_UI "Build internal developer UI pages (dogfood)" ${DEV})
option(VULKAN "Enable the vulkan backend" ${AUTO_VULKAN_BACKEND})
option(METAL "Enable the native Metal backend" ${AUTO_METAL_BACKEND})
option(MPRIS "Enable MPRIS media session integration via D-Bus (Linux)" ON)
include(cmake/QmAppleGraphics.cmake)
option(EXCEPTION_HANDLING "Enable crashdumps (only works with Windows)" ON)
option(IPO "Enable interprocedural optimizations" ON)
option(PRECOMPILE_HEADERS "Precompile commonly used headers to speed up compilation (requires CMake 3.16)" ON)
list(LENGTH CMAKE_OSX_ARCHITECTURES NUM_OSX_ARCHITECTURES)
if(PRECOMPILE_HEADERS AND NUM_OSX_ARCHITECTURES GREATER 1)
  # 多架构 Apple 构建不能共用同一份预编译头。
  set(PRECOMPILE_HEADERS OFF)
endif()
option(FUSE_LD "Linker to use" OFF)
option(SECURITY_COMPILER_FLAGS "Whether to set security-relevant compiler flags like -D_FORTIFY_SOURCE=3 and -fstack-protector-strong" ON)
option(QM_DISABLE_PARALLEL_COMPILE "Disable /MP for compiler warnings-sensitive gates" OFF)
option(QM_MSVC_USE_EMBEDDED_DEBUG_INFO "Use embedded MSVC debug information instead of per-target PDB files" OFF)
option(QM_MSVC_OPTIMIZE_GLOBAL_DATA "Enable MSVC global data optimization in optimized builds" ON)
option(QM_MSVC_ANALYZE "Enable MSVC /analyze static analysis (Windows only)" OFF)
option(QM_STRICT_WARNINGS "Treat compiler warnings as errors" OFF)
option(QMCLIENT_PORTABLE "Build a dedicated Windows portable client defaulting to executable-relative profile" OFF)
option(QMCLIENT_TEST_STORAGE "Enable isolated storage in a non-release test client" OFF)
option(QMCLIENT_CANDIDATE_BUILD "Mark this build as a manual preview candidate using a formal X.Y version" OFF)
option(QMCLIENT_ENABLE_COVERAGE "Instrument C/C++ with source coverage (Clang: -fprofile-instr-generate/-fcoverage-mapping, GNU: --coverage); only for dedicated coverage builds, never for shipped binaries" OFF)
if(QMCLIENT_ENABLE_COVERAGE)
  if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
    add_compile_options(-fprofile-instr-generate -fcoverage-mapping)
    add_link_options(-fprofile-instr-generate)
  elseif(CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
    add_compile_options(--coverage)
    add_link_options(--coverage)
  else()
    message(FATAL_ERROR "QMCLIENT_ENABLE_COVERAGE 仅支持 Clang 或 GNU 编译器，当前为 ${CMAKE_CXX_COMPILER_ID}；请用独立构建目录并参见 .github/workflows/coverage.yml")
  endif()
endif()
if((QMCLIENT_PORTABLE OR QMCLIENT_TEST_STORAGE) AND NOT TARGET_OS STREQUAL "windows")
  message(FATAL_ERROR "QmClient dedicated storage builds currently require Windows")
endif()
if(QMCLIENT_PORTABLE AND QMCLIENT_TEST_STORAGE)
  message(FATAL_ERROR "Portable and isolated test builds must use separate build directories")
endif()
if(QMCLIENT_TEST_STORAGE AND NOT DEV)
  message(FATAL_ERROR "QMCLIENT_TEST_STORAGE is only allowed with DEV=ON; test builds cannot be packaged")
endif()
if(QMCLIENT_CANDIDATE_BUILD AND QMCLIENT_PREVIEW_NUMBER GREATER 0)
  message(FATAL_ERROR "Candidate builds use a formal X.Y version and cannot also be nightly previews")
endif()
if(QMCLIENT_DEV_UI)
  # 仅开发构建启用内部 UI 验证页；CI 与发布打包保持关闭。
  set_source_files_properties(
    src/game/client/QmUi/UiDogfood.cpp
    src/game/client/components/menus.cpp
    src/game/client/components/menus_settings.cpp
    src/game/client/components/qmclient/menus_qmclient.cpp
    src/game/client/components/settings_runtime_cache.cpp
    src/test/integration/qmclient/ui/qm_ui_dogfood_interaction_test.cpp
    PROPERTIES COMPILE_DEFINITIONS "QMCLIENT_DEV_BUILD=1"
  )
endif()

# 网易云/汽水音乐 Hook 依赖 MinHook（仅支持 x86/x64）且注入目标是 x64 进程，
# 仅在客户端本体为 x64 时构建；ARM64 客户端跳过这些组件。
if(TARGET_OS STREQUAL "windows" AND TARGET_BITS STREQUAL "64" AND CMAKE_C_COMPILER_ARCHITECTURE_ID STREQUAL "x64")
  add_subdirectory(vendor/minhook EXCLUDE_FROM_ALL)
  add_library(qm-nmt-hook64 MODULE
    src/qm/hooks/netease/qm_netease_hook_dll.cpp
    src/game/client/components/qmclient/netease_hook/qm_netease_hook_protocol.cpp
    src/game/client/components/qmclient/netease_hook/qm_netease_hook_v5_writer.cpp
    src/game/client/components/qmclient/netease_hook/qm_netease_hook_protocol.h
    src/game/client/components/qmclient/netease_hook/qm_netease_hook_v5_writer.h
  )
  set_target_properties(qm-nmt-hook64 PROPERTIES OUTPUT_NAME "qm-nmt-hook64")
  set_property(TARGET qm-nmt-hook64 PROPERTY CXX_STANDARD 20)
    set_property(TARGET qm-nmt-hook64 PROPERTY CXX_STANDARD_REQUIRED ON)
    set_property(TARGET qm-nmt-hook64 PROPERTY CXX_EXTENSIONS OFF)
    target_compile_options(qm-nmt-hook64 PRIVATE /utf-8)
  target_include_directories(qm-nmt-hook64 PRIVATE src vendor/minhook/include)
  target_compile_definitions(qm-nmt-hook64 PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(qm-nmt-hook64 PRIVATE minhook windowsapp bcrypt)
  qm_attach_windows_versioninfo(qm-nmt-hook64 DESCRIPTION "QmClient NetEase Music Hook")

  # 网易云启动期 Bootstrap 在 QmClient 目录中使用独立文件名；部署器只在
  # 网易云安装目录内将它安装为 version.dll，并拒绝覆盖未知同名 DLL。
  add_library(qm-nmt-bootstrap SHARED
    src/qm/hooks/netease/qm_netease_version_proxy.cpp
    src/qm/hooks/netease/qm_netease_bootstrap.cpp
    src/qm/hooks/netease/qm_netease_bootstrap.h
    src/qm/hooks/netease/qm_netease_version_proxy.def
  )
  set_target_properties(qm-nmt-bootstrap PROPERTIES OUTPUT_NAME "qm-nmt-bootstrap")
  set_property(TARGET qm-nmt-bootstrap PROPERTY CXX_STANDARD 20)
    set_property(TARGET qm-nmt-bootstrap PROPERTY CXX_STANDARD_REQUIRED ON)
    set_property(TARGET qm-nmt-bootstrap PROPERTY CXX_EXTENSIONS OFF)
    target_compile_options(qm-nmt-bootstrap PRIVATE /utf-8)
  target_include_directories(qm-nmt-bootstrap PRIVATE src)
  target_compile_definitions(qm-nmt-bootstrap PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(qm-nmt-bootstrap PRIVATE ws2_32)
  qm_attach_windows_versioninfo(qm-nmt-bootstrap DESCRIPTION "QmClient NetEase Music Bootstrap")

  add_executable(qm-nmt-helper src/qm/hooks/netease/qm_netease_hook_helper.cpp)
  target_sources(qm-nmt-helper PRIVATE
    src/qm/hooks/netease/qm_netease_bootstrap.cpp
    src/qm/hooks/netease/qm_netease_cdp.cpp
    src/qm/hooks/netease/qm_netease_cdp_client.cpp
    src/qm/hooks/netease/qm_netease_cdp_io.h
    src/qm/music/qm_music_source.h
    src/qm/music/qm_kugou_protocol.h
    src/qm/music/qm_qqmusic_protocol.h
    src/qm/hooks/netease/qm_netease_frontend_bridge.cpp
    src/qm/hooks/netease/qm_netease_remote_injection.h
    src/qm/hooks/netease/qm_netease_helper_input.h
    src/game/client/components/qmclient/netease_hook/qm_netease_lyrics_channel.cpp
    src/game/client/components/qmclient/netease/netease_lyric_parser.cpp
    src/game/client/components/qmclient/netease/netease_lyric_state.cpp
    src/game/client/components/qmclient/netease/netease_lyric_timeline.cpp
    src/game/client/components/qmclient/netease_hook/qm_netease_hook_protocol.cpp
    src/game/client/components/qmclient/netease_hook/qm_netease_hook_v5_writer.cpp
    src/engine/external/json-parser/json.c
  )
  set_target_properties(qm-nmt-helper PROPERTIES OUTPUT_NAME "qm-nmt-helper")
  set_property(TARGET qm-nmt-helper PROPERTY CXX_STANDARD 20)
    set_property(TARGET qm-nmt-helper PROPERTY CXX_STANDARD_REQUIRED ON)
    set_property(TARGET qm-nmt-helper PROPERTY CXX_EXTENSIONS OFF)
    target_compile_options(qm-nmt-helper PRIVATE /utf-8)
  target_include_directories(qm-nmt-helper PRIVATE src)
  target_compile_definitions(qm-nmt-helper PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(qm-nmt-helper PRIVATE bcrypt winhttp ws2_32)
  qm_attach_windows_versioninfo(qm-nmt-helper DESCRIPTION "QmClient NetEase Music Helper")

  # 汽水音乐 Hook Helper:发现 SodaMusic.exe 主进程,激活 Node inspector(9229),
  # 提取 sharedState 播放态(整首 KRC 歌词 + 逐字 + 翻译)。复用网易云 CDP 会话。
  add_executable(qm-soda-helper
    src/qm/hooks/soda/qm_soda_helper.cpp
    src/qm/hooks/soda/qm_soda_probe.cpp
    src/qm/hooks/soda/qm_soda_probe.h
    src/qm/hooks/soda/qm_soda_protocol.cpp
    src/qm/hooks/soda/qm_soda_protocol.h
    src/qm/hooks/soda/qm_soda_watchdog.cpp
    src/qm/hooks/soda/qm_soda_watchdog.h
    src/qm/hooks/soda/qm_soda_writer.cpp
    src/qm/hooks/soda/qm_soda_writer.h
    src/qm/hooks/netease/qm_netease_cdp_client.cpp
    src/qm/hooks/netease/qm_netease_cdp_io.h
    src/qm/hooks/netease/qm_netease_cdp.cpp
    src/game/client/components/qmclient/music_lyrics/music_lyrics_krc.cpp
    src/game/client/components/qmclient/music_lyrics/music_lyrics_qrc.cpp
    src/qm/music/qm_music_source.h
    src/qm/music/qm_kugou_protocol.h
    src/qm/music/qm_qqmusic_protocol.h
    src/game/client/components/qmclient/netease/netease_lyric_parser.cpp
    src/engine/external/json-parser/json.c
  )
  set_target_properties(qm-soda-helper PROPERTIES OUTPUT_NAME "qm-soda-helper")
  set_property(TARGET qm-soda-helper PROPERTY CXX_STANDARD 20)
    set_property(TARGET qm-soda-helper PROPERTY CXX_STANDARD_REQUIRED ON)
    set_property(TARGET qm-soda-helper PROPERTY CXX_EXTENSIONS OFF)
    target_compile_options(qm-soda-helper PRIVATE /utf-8)
  set_property(TARGET qm-soda-helper PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>")
  target_include_directories(qm-soda-helper PRIVATE src)
  target_compile_definitions(qm-soda-helper PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(qm-soda-helper PRIVATE bcrypt winhttp ws2_32)
  qm_attach_windows_versioninfo(qm-soda-helper DESCRIPTION "QmClient Soda Music Helper")

  # 酷狗与 QQ 音乐共用独立采集进程，网络与进程读取不进入游戏主线程。
  add_executable(qm-music-helper
    src/qm/music/qm_music_helper.cpp
    src/qm/music/qm_music_source.h
    src/qm/music/qm_music_publication.cpp
    src/qm/music/qm_music_publication.h
    src/qm/music/qm_kugou_source.cpp
    src/qm/music/qm_kugou_source.h
    src/qm/music/qm_kugou_lyric_request.h
    src/qm/music/qm_kugou_protocol.cpp
    src/qm/music/qm_kugou_protocol.h
    src/qm/music/qm_qqmusic_source.cpp
    src/qm/music/qm_qqmusic_source.h
    src/qm/music/qm_qqmusic_lyric_request.h
    src/qm/music/qm_qqmusic_protocol.cpp
    src/qm/music/qm_qqmusic_protocol.h
    src/qm/hooks/soda/qm_soda_protocol.cpp
    src/qm/hooks/soda/qm_soda_writer.cpp
    src/qm/hooks/netease/qm_netease_cdp_client.cpp
    src/qm/hooks/netease/qm_netease_cdp_io.h
    src/qm/hooks/netease/qm_netease_cdp.cpp
    src/game/client/components/qmclient/music_lyrics/music_lyrics_krc.cpp
    src/game/client/components/qmclient/music_lyrics/music_lyrics_qrc.cpp
    src/game/client/components/qmclient/netease/netease_lyric_parser.cpp
    src/engine/external/json-parser/json.c
  )
  set_target_properties(qm-music-helper PROPERTIES
    CXX_STANDARD 20
    CXX_STANDARD_REQUIRED ON
    CXX_EXTENSIONS OFF
    MSVC_RUNTIME_LIBRARY "MultiThreaded$<$<CONFIG:Debug>:Debug>"
  )
  target_compile_options(qm-music-helper PRIVATE /utf-8)
  target_include_directories(qm-music-helper PRIVATE src)
  target_compile_definitions(qm-music-helper PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
  target_link_libraries(qm-music-helper PRIVATE bcrypt winhttp ws2_32 iphlpapi version advapi32 user32)
  qm_attach_windows_versioninfo(qm-music-helper DESCRIPTION "QmClient Music Helper")
endif()

if(TARGET_OS STREQUAL "android")
  set(DISCORD OFF)
  set(STEAM OFF)
elseif(TARGET_OS STREQUAL "ios")
  set(DISCORD OFF)
  set(STEAM OFF)
  set(VULKAN OFF)
endif()

if(TARGET_OS STREQUAL "emscripten")
  include(${PROJECT_SOURCE_DIR}/cmake/toolchains/Emscripten.toolchain)
endif()

if(TEST_MYSQL)
  set(MYSQL ON)
endif()

# Set version if not explicitly set
if(NOT VERSION)
  set(VERSION ${QMCLIENT_PACKAGE_VERSION})
endif()

set(OpenGL_GL_PREFERENCE LEGACY)

# Set the default build type to Release
if(NOT(CMAKE_BUILD_TYPE))
  if(NOT(DEV))
    set(CMAKE_BUILD_TYPE Release)
  else()
    set(CMAKE_BUILD_TYPE Debug)
  endif()
endif()

if(NOT(CMAKE_BUILD_TYPE MATCHES "^(Release|Debug|RelWithDebInfo|MinSizeRel)$"))
  message(WARNING "Unknown CMAKE_BUILD_TYPE, should be one of Release, Debug, RelWithDebInfo or MinSizeRel")
endif()

if(TARGET_OS STREQUAL "windows" AND CLIENT AND NOT HEADLESS_CLIENT AND CMAKE_BUILD_TYPE STREQUAL "Release" AND NOT VULKAN)
  message(STATUS "Windows Release graphics client requires the Vulkan backend; overriding VULKAN=OFF")
  set(VULKAN ON CACHE BOOL "Enable the vulkan backend" FORCE)
endif()

set(DBG $<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>>)

if(IPO)
  include(CheckIPOSupported)
  check_ipo_supported(RESULT ipo_supported OUTPUT ipo_output)
  if(ipo_supported)
    message(STATUS "IPO is enabled")
    set(ENABLE_IPO TRUE)
  else()
    message(WARNING "IPO is not supported: ${ipo_output}")
  endif()
endif()

if(NOT "${CMAKE_CURRENT_BINARY_DIR}" STREQUAL "${CMAKE_CURRENT_SOURCE_DIR}")
  # Remove version.h generated by previous build code
  file(REMOVE ${CMAKE_CURRENT_BINARY_DIR}/src/game/version.h)
endif()

set(SERVER_EXECUTABLE DDNet-Server CACHE STRING "Name of the built server executable")
set(CLIENT_EXECUTABLE DDNet CACHE STRING "Name of the build client executable")
set(IOS_BUNDLE_IDENTIFIER "com.qmclient.client" CACHE STRING "iOS bundle identifier")
option(IOS_USE_ASSET_CATALOG "Compile the iOS app icon asset catalog" ON)

########################################################################
# Compiler flags
########################################################################

check_cxx_compiler_flag(-Werror=unused-command-line-argument FLAG_SUPPORTED_Werror_unused_command_line_argument)
if(FLAG_SUPPORTED_Werror_unused_command_line_argument)
  set(FLAG_CHECK_FLAGS "-Werror=unused-command-line-argument")
else()
  set(FLAG_CHECK_FLAGS "")
endif()

function(add_c_compiler_flag_if_supported VARIABLE FLAG)
  if(ARGC GREATER 2)
    set(CHECKED_FLAG "${ARGV2}")
  else()
    set(CHECKED_FLAG "${FLAG}")
  endif()
  string(REGEX REPLACE "[^A-Za-z0-9]" "_" CONFIG_VARIABLE "FLAG_SUPPORTED${CHECKED_FLAG}")
  set(CMAKE_REQUIRED_FLAGS "${FLAG_CHECK_FLAGS}")
  check_c_compiler_flag("${CHECKED_FLAG}" ${CONFIG_VARIABLE})
  if(${CONFIG_VARIABLE})
    if(${VARIABLE})
      set("${VARIABLE}" "${${VARIABLE}};${FLAG}" PARENT_SCOPE)
    else()
      set("${VARIABLE}" "${FLAG}" PARENT_SCOPE)
    endif()
  endif()
endfunction()

function(add_cxx_compiler_flag_if_supported VARIABLE FLAG)
  if(ARGC GREATER 2)
    set(CHECKED_FLAG "${ARGV2}")
  else()
    set(CHECKED_FLAG "${FLAG}")
  endif()
  string(REGEX REPLACE "[^A-Za-z0-9]" "_" CONFIG_VARIABLE "FLAG_SUPPORTED${CHECKED_FLAG}")
  set(CMAKE_REQUIRED_FLAGS "${FLAG_CHECK_FLAGS}")
  check_cxx_compiler_flag("${CHECKED_FLAG}" ${CONFIG_VARIABLE})
  if(${CONFIG_VARIABLE})
    if(${VARIABLE})
      set("${VARIABLE}" "${${VARIABLE}};${FLAG}" PARENT_SCOPE)
    else()
      set("${VARIABLE}" "${FLAG}" PARENT_SCOPE)
    endif()
  endif()
endfunction()

function(add_linker_flag_if_supported VARIABLE FLAG)
  if(ARGC GREATER 2)
    set(CHECKED_FLAG "${ARGV2}")
  else()
    set(CHECKED_FLAG "${FLAG}")
  endif()
  string(REGEX REPLACE "[^A-Za-z0-9]" "_" CONFIG_VARIABLE "FLAG_SUPPORTED${CHECKED_FLAG}")
  if(CMAKE_VERSION VERSION_LESS 3.18)
    set(${CONFIG_VARIABLE} OFF)
  else()
    check_linker_flag(C "${CHECKED_FLAG}" ${CONFIG_VARIABLE})
  endif()
  if(${CONFIG_VARIABLE})
    if(${VARIABLE})
      set("${VARIABLE}" "${${VARIABLE}};${FLAG}" PARENT_SCOPE)
    else()
      set("${VARIABLE}" "${FLAG}" PARENT_SCOPE)
    endif()
  endif()
endfunction()

# Force compiler colors on when using ninja. Ninja filters the colors out when
# it's not printing to a terminal on its own.
if(CMAKE_GENERATOR STREQUAL "Ninja")
  add_cxx_compiler_flag_if_supported(OUR_FLAGS -fdiagnostics-color=always)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS -fcolor-diagnostics)
endif()

if(NOT MSVC AND NOT HAIKU)
  if(NOT TARGET_OS STREQUAL "mac")
    if(NOT FUSE_LD STREQUAL OFF)
      add_linker_flag_if_supported(OUR_FLAGS_LINK -fuse-ld=${FUSE_LD})
      if(FLAG_SUPPORTED_fuse_ld_${FUSE_LD})
        message(STATUS "Using ${FUSE_LD} linker")
      endif()
    else()
      if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang" OR NOT ENABLE_IPO)
        # GCC+LTO: pthread_create has failed: Resource temporarily unavailable
        add_linker_flag_if_supported(OUR_FLAGS_LINK -fuse-ld=mold)
        if(FLAG_SUPPORTED_fuse_ld_mold)
          message(STATUS "Using mold linker")
        else()
          # Does not support GCC+LTO
          add_linker_flag_if_supported(OUR_FLAGS_LINK -fuse-ld=lld)
          if(FLAG_SUPPORTED_fuse_ld_lld)
            message(STATUS "Using lld linker")
          else()
            add_linker_flag_if_supported(OUR_FLAGS_LINK -fuse-ld=gold)
            if(FLAG_SUPPORTED_fuse_ld_gold)
              message(STATUS "Using gold linker")
            endif()
          endif()
        endif()
      elseif(NOT TARGET_OS STREQUAL "windows")
        # GCC LTO cannot use the gold linker for PE binaries.
        add_linker_flag_if_supported(OUR_FLAGS_LINK -fuse-ld=gold)
        if(FLAG_SUPPORTED_fuse_ld_gold)
          message(STATUS "Using gold linker")
        endif()
      endif()
    endif()
  endif()

  if(TARGET_OS STREQUAL "mac")
    add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -std=gnu++20)
  endif()

  if(SECURITY_COMPILER_FLAGS)
    # Protect the stack pointer.
    add_cxx_compiler_flag_if_supported(OUR_FLAGS -fstack-protector-strong)
    # 探测大栈分配的每个页面，降低 stack clash 攻击风险。
    add_cxx_compiler_flag_if_supported(OUR_FLAGS -fstack-clash-protection)
    # 在目标编译器支持时启用前向控制流保护。
    add_cxx_compiler_flag_if_supported(OUR_FLAGS -fcf-protection=full)
    # PAC 返回地址签名在 Apple clang 21（Xcode 26.6 / macOS 26 arm64）上会让 C++
    # 异常无法传播：throw 之后 catch 永不匹配，直接 std::terminate 中止进程。
    # 最小复现只需 -O3 -mbranch-protection=standard 一条，-mbranch-protection=none
    # 或去掉该选项即恢复正常。客户端靠 catch 做恢复（JSON 解析、脚本引擎、分配
    # 失败回退），因此 macOS 不启用返回地址签名，其它平台保持原样。
    if(NOT TARGET_OS STREQUAL "mac")
      add_cxx_compiler_flag_if_supported(OUR_FLAGS -mbranch-protection=standard)
    endif()
    if(MINGW)
      add_linker_flag_if_supported(OUR_FLAGS_LINK -lssp)
    endif()
    if(NOT TARGET_OS STREQUAL "windows" AND NOT TARGET_OS STREQUAL "mac")
      # 启动时解析动态符号，随后将 GOT 设为只读。
      add_linker_flag_if_supported(OUR_FLAGS_LINK -Wl,-z,relro)
      add_linker_flag_if_supported(OUR_FLAGS_LINK -Wl,-z,now)
    endif()
  endif()

  # Disable exceptions as DDNet does not use them.
  # Haha, but we need them -Tater
  # add_cxx_compiler_flag_if_supported(OUR_FLAGS -fno-exceptions)

  # Inaccurate floating point numbers cause problems on mingw-w64-gcc when
  # compiling for x86, might cause problems elsewhere. So don't store floats
  # in registers but keep them at higher accuracy.
  if(TARGET_ARCH STREQUAL "x86")
    add_cxx_compiler_flag_if_supported(OUR_FLAGS -ffloat-store)
  endif()

  # We assume that char is signed in various places in the code. In particular,
  # the Str.StrToInts test will fail when char is not signed and names containing
  # special characters will be displayed incorrectly on servers.
  add_cxx_compiler_flag_if_supported(OUR_FLAGS -fsigned-char)

  # Don't insert timestamps into PEs to keep the build reproducible.
  if(TARGET_OS STREQUAL "windows")
    add_linker_flag_if_supported(OUR_FLAGS_LINK -Wl,--no-insert-timestamp)
  endif()

  if(NOT CMAKE_BUILD_TYPE STREQUAL Debug AND NOT DEV)
    add_cxx_compiler_flag_if_supported(OUR_FLAGS -ffile-prefix-map=${CMAKE_SOURCE_DIR}=/${CMAKE_PROJECT_NAME})
    add_cxx_compiler_flag_if_supported(OUR_FLAGS -ffile-prefix-map=${PROJECT_BINARY_DIR}=/${CMAKE_PROJECT_NAME})
    add_cxx_compiler_flag_if_supported(OUR_FLAGS -fno-ident)
  endif()

  if(TARGET_OS STREQUAL "mac")
    add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -stdlib=libc++)
  endif()

  if(EXCEPTION_HANDLING)
    # use the frame pointer (frame pointer usage is disabled by default in
    # some architectures like x86_64 and for some optimization levels; and it
    # may be impossible to walk the call stack without it)
    add_cxx_compiler_flag_if_supported(OUR_FLAGS -fno-omit-frame-pointer)
  endif()

  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wall)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wextra)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wno-psabi) # parameter passing for argument of type ‘__gnu_cxx::__normal_iterator<CCommandProcessorFragment_Vulkan::SMemoryBlock<1>*, std::vector<CCommandProcessorFragment_Vulkan::SMemoryBlock<1>, std::allocator<CCommandProcessorFragment_Vulkan::SMemoryBlock<1> > > >’ changed in GCC 7.1
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wno-unused-parameter)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wno-missing-field-initializers)
  if(CMAKE_BUILD_TYPE STREQUAL Debug)
    add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wformat=2) # Warn about format strings.
  else()
    add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wno-format) # Don't warn about format strings in release mode since our `str_format` optimization is incompatible with it.
  endif()
  add_c_compiler_flag_if_supported(OUR_FLAGS_DEP -Wno-implicit-function-declaration)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wno-nullability-completeness) # Mac OS build on github
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wduplicated-cond)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wduplicated-branches)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wlogical-op)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wrestrict)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wshadow-all) # clang
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wshadow=global) # gcc
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wthread-safety)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wthread-safety-negative)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wsuggest-override)
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wdynamic-class-memaccess) # clang
  add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wclass-memaccess) # gcc
  add_linker_flag_if_supported(OUR_FLAGS_LINK -Wno-alloc-size-larger-than) # save.cpp with LTO
  # add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wdouble-promotion) # Many occurrences
  # add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wnull-dereference) # Many occurrences
  # add_cxx_compiler_flag_if_supported(OUR_FLAGS_OWN -Wuseless-cast) # TODO: Enable for C++ code except gtest
endif()

if(NOT MSVC AND NOT HAIKU AND SECURITY_COMPILER_FLAGS)
  check_c_compiler_flag("-O2;-Wp,-Werror;-D_FORTIFY_SOURCE=3" DEFINE_FORTIFY_SOURCE_3)
  check_c_compiler_flag("-O2;-Wp,-Werror;-D_FORTIFY_SOURCE=2" DEFINE_FORTIFY_SOURCE) # Some distributions define _FORTIFY_SOURCE by themselves.
  if(NOT CMAKE_VERSION VERSION_LESS 3.14 AND NOT TARGET_OS STREQUAL "emscripten")
    include(CheckPIESupported)
    check_pie_supported(LANGUAGES C CXX)
    if(CMAKE_C_LINK_PIE_SUPPORTED AND CMAKE_CXX_LINK_PIE_SUPPORTED)
      set(ENABLE_PIE TRUE)
    endif()
  endif()
endif()

########################################################################
# COMMON FUNCTIONS
########################################################################

function(set_glob VAR GLOBBING EXTS DIRECTORY) # ...
  set(GLOBS)
  foreach(ext ${EXTS})
    list(APPEND GLOBS "${DIRECTORY}/*.${ext}")
  endforeach()
  file(${GLOBBING} GLOB_RESULT ${GLOBS})
  list(SORT GLOB_RESULT)
  set(FILES)
  foreach(file ${ARGN})
    list(APPEND FILES "${PROJECT_SOURCE_DIR}/${DIRECTORY}/${file}")
  endforeach()

  if(NOT FILES STREQUAL GLOB_RESULT)
    message(AUTHOR_WARNING "${VAR} does not contain every file from directory ${DIRECTORY}")
    set(LIST_BUT_NOT_GLOB)
    foreach(file ${FILES})
      if(NOT file IN_LIST GLOB_RESULT)
        list(APPEND LIST_BUT_NOT_GLOB ${file})
      endif()
    endforeach()
    if(LIST_BUT_NOT_GLOB)
      message(AUTHOR_WARNING "Entries only present in ${VAR}: ${LIST_BUT_NOT_GLOB}")
    endif()
    set(GLOB_BUT_NOT_LIST)
    foreach(file ${GLOB_RESULT})
      if(NOT file IN_LIST FILES)
        list(APPEND GLOB_BUT_NOT_LIST ${file})
      endif()
    endforeach()
    if(GLOB_BUT_NOT_LIST)
      message(AUTHOR_WARNING "Entries only present in ${DIRECTORY}: ${GLOB_BUT_NOT_LIST}")
    endif()
    if(NOT LIST_BUT_NOT_GLOB AND NOT GLOB_BUT_NOT_LIST)
      message(AUTHOR_WARNING "${VAR} is not alphabetically sorted")
    endif()
  endif()

  set(${VAR} ${FILES} PARENT_SCOPE)
endfunction()

function(set_src VAR GLOBBING DIRECTORY) # ...
  set_glob(${VAR} ${GLOBBING} "c;cpp;h" ${DIRECTORY} ${ARGN})
  set(${VAR} ${${VAR}} PARENT_SCOPE)
  set(CHECKSUM_SRC ${CHECKSUM_SRC} ${${VAR}} PARENT_SCOPE)
endfunction()
set(CHECKSUM_SRC)

function(set_own_rpath TARGET)
  if(NOT TARGET_OS STREQUAL "windows" AND NOT TARGET_OS STREQUAL "mac")
    set_property(TARGET ${TARGET} PROPERTY BUILD_RPATH "$ORIGIN")
    set_property(TARGET ${TARGET} PROPERTY INSTALL_RPATH "$ORIGIN/../lib/ddnet")
  endif()
endfunction()

########################################################################
# INITIALIZE TARGET LISTS
########################################################################

set(TARGETS_OWN)
set(TARGETS_DEP)

set(TARGETS_LINK) # Targets with a linking stage.

########################################################################
# DEPENDENCIES
########################################################################

if((CMAKE_OSX_ARCHITECTURES STREQUAL "arm64;x86_64" OR CMAKE_OSX_ARCHITECTURES STREQUAL "x86_64;arm64") AND TARGET_OS STREQUAL "mac")
  set(FAT ON)
else()
  set(FAT OFF)
endif()

if(FAT)
  set(LIB_DIR "${TARGET_OS}/libfat")
elseif(TARGET_OS STREQUAL "emscripten")
  set(LIB_DIR "webasm/libwasm")
elseif(TARGET_OS STREQUAL "ios")
  set(LIB_DIR "ios")
  if(CMAKE_OSX_SYSROOT MATCHES "iphonesimulator")
    set(IOS_XCFRAMEWORK_SLICE "ios-arm64_x86_64-simulator")
  else()
    set(IOS_XCFRAMEWORK_SLICE "ios-arm64")
  endif()
elseif(TARGET_CPU_ARCHITECTURE STREQUAL "arm" OR TARGET_CPU_ARCHITECTURE STREQUAL "arm64")
  set(LIB_DIR "${TARGET_OS}/lib${TARGET_CPU_ARCHITECTURE}")
else()
  set(LIB_DIR "${TARGET_OS}/lib${TARGET_BITS}")
endif()

function(set_extra_dirs_lib VARIABLE NAME)
  set("PATHS_${VARIABLE}_LIBDIR" PARENT_SCOPE)
  set("HINTS_${VARIABLE}_LIBDIR" PARENT_SCOPE)
  if(PREFER_BUNDLED_LIBS)
    set(TYPE HINTS)
  else()
    set(TYPE PATHS)
  endif()
  if(TARGET_OS STREQUAL "ios")
    file(GLOB DIR "${PROJECT_SOURCE_DIR}/ddnet-libs/${NAME}/${LIB_DIR}/*.xcframework/${IOS_XCFRAMEWORK_SLICE}")
    set("${TYPE}_${VARIABLE}_LIBDIR" "${DIR}" PARENT_SCOPE)
    set("EXTRA_${VARIABLE}_LIBDIR" "${DIR}" PARENT_SCOPE)
  elseif(TARGET_BITS AND TARGET_OS)
    set(DIR "ddnet-libs/${NAME}/${LIB_DIR}")
    set("${TYPE}_${VARIABLE}_LIBDIR" "${DIR}" PARENT_SCOPE)
    set("EXTRA_${VARIABLE}_LIBDIR" "${DIR}" PARENT_SCOPE)
  endif()
endfunction()

function(set_extra_dirs_include VARIABLE NAME LIBRARY)
  set("PATHS_${VARIABLE}_INCLUDEDIR" PARENT_SCOPE)
  set("HINTS_${VARIABLE}_INCLUDEDIR" PARENT_SCOPE)
  is_bundled(IS_BUNDLED "${LIBRARY}")
  if(IS_BUNDLED)
    set(TMP_TARGET_OS ${TARGET_OS})
    if(TARGET_OS STREQUAL "emscripten")
     set(TMP_TARGET_OS webasm)
    endif()
    set("HINTS_${VARIABLE}_INCLUDEDIR" "ddnet-libs/${NAME}/include" "ddnet-libs/${NAME}/include/${TMP_TARGET_OS}" PARENT_SCOPE)
  endif()
endfunction()

if(CMAKE_CROSSCOMPILING)
  if(TARGET_OS STREQUAL "android" OR TARGET_OS STREQUAL "emscripten" OR TARGET_OS STREQUAL "ios" OR TARGET_OS STREQUAL "harmonyos")
    # be more aggressive with android toolchain
    set(CROSSCOMPILING_NO_CMAKE_SYSTEM_PATH NO_CMAKE_SYSTEM_PATH NO_DEFAULT_PATH NO_CMAKE_FIND_ROOT_PATH)
  else()
    set(CROSSCOMPILING_NO_CMAKE_SYSTEM_PATH NO_CMAKE_SYSTEM_PATH)
  endif()
else()
  set(CROSSCOMPILING_NO_CMAKE_SYSTEM_PATH)
endif()

function(is_bundled VARIABLE PATH)
  if(PATH)
    string(FIND "${PATH}" "${PROJECT_SOURCE_DIR}" LOCAL_PATH_POS)
    if(LOCAL_PATH_POS EQUAL 0 AND TARGET_BITS AND TARGET_OS)
      set("${VARIABLE}" ON PARENT_SCOPE)
    else()
      set("${VARIABLE}" OFF PARENT_SCOPE)
    endif()
  else()
    set("${VARIABLE}" OFF PARENT_SCOPE)
  endif()
endfunction()

if(NOT CMAKE_CROSSCOMPILING)
  # Check for PkgConfig once so all the other `find_package` calls can do it
  # quietly.
  find_package(PkgConfig)
endif()
if(TARGET_OS STREQUAL "android")
  find_package(Android)
endif()
find_package(ZLIB)
# 汽水 Helper 与网易云 Helper 都在 find_package 之前定义,这里补链接 zlib。
if(TARGET qm-soda-helper)
  target_include_directories(qm-soda-helper PRIVATE ${ZLIB_INCLUDE_DIRS})
  target_link_libraries(qm-soda-helper PRIVATE ${ZLIB_LIBRARIES})
endif()
# 音乐 Helper 同样在 find_package 之前定义（酷狗/QQ 音乐采集），这里补链接 zlib。
if(TARGET qm-music-helper)
  target_include_directories(qm-music-helper PRIVATE ${ZLIB_INCLUDE_DIRS})
  target_link_libraries(qm-music-helper PRIVATE ${ZLIB_LIBRARIES})
endif()
find_package(Crypto)
if(NOT TARGET_OS STREQUAL "emscripten")
  find_package(Curl)
endif()
if(CLIENT AND VIDEORECORDER)
  find_package(FFMPEG)
endif()
find_package(Freetype)
if(DOWNLOAD_GTEST)
  find_package(Git)
endif()
if(NOT(TARGET_OS STREQUAL "android" OR TARGET_OS STREQUAL "ios" OR TARGET_OS STREQUAL "harmonyos"))
  find_package(GLEW)
endif()
find_package(EGL QUIET)
# 先读取包自身导出的 Google Mock 目标，兼容尚未支持它的旧 FindGTest 模块。
find_package(GTest CONFIG QUIET)
if(GTest_FOUND)
  set(GTEST_FOUND TRUE)
else()
  find_package(GTest)
endif()
if(UPNP)
  find_package(Miniupnpc)
endif()
if(MYSQL)
  find_package(MySQL)
else()
  set(MYSQL_LIBRARIES)
endif()
find_package(Ogg)
find_package(Opus)
find_package(Opusfile)
find_package(PNG)
find_package(Python3)
find_package(WebP)
if(CLIENT AND NOT WebP_FOUND)
  message(FATAL_ERROR "QmClient client requires WebP for bundled chat emojis and friend-link icons")
endif()
find_package(Rust)
if(CLIENT)
  if(APPLE)
    # SDL 的 Apple 实现需要在顶层启用语言，避免子目录作用域丢失生成规则。
    enable_language(OBJC OBJCXX)
  endif()
  find_package(SDL3 REQUIRED)
endif()
find_package(SQLite3)
if(DISCORD)
  find_package(DiscordSdk)
endif()
if(UNIX)
  # Use -pthread instead of -lpthread to draw dependencies other than libpthread
  set(THREADS_PREFER_PTHREAD_FLAG TRUE)
endif()
find_package(Threads)
find_package(Wavpack)
if(WEBSOCKETS)
  find_package(Websockets)
else()
  set(WEBSOCKETS_LIBRARIES)
  set(WEBSOCKETS_INCLUDE_DIRS)
endif()

if(EXCEPTION_HANDLING)
  find_package(Crashdump)
endif()

if(SECURITY_COMPILER_FLAGS)
  find_package(SSP)
endif()

if(TARGET_OS AND TARGET_OS STREQUAL "mac")
  find_program(CMAKE_OTOOL otool)
  find_program(DMGBUILD dmgbuild)
  set(DMGBUILD_FOUND ${DMGBUILD})
endif()

set(VULKAN_SHADER_FILE_LIST "" CACHE STRING "Vulkan shader file list")
if(CLIENT AND VULKAN)
  find_package(Vulkan)
  include(cmake/BuildVulkanShaders.cmake)
else()
  set(VULKAN_LIBRARIES)
  set(VULKAN_INCLUDE_DIRS)
endif()

set(METAL_SHADER_FILE_LIST "" CACHE STRING "Metal shader file list")
if(CLIENT AND METAL)
  if(NOT (TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios"))
    message(FATAL_ERROR "METAL=ON is only supported on macOS and iOS")
  endif()
  if(TARGET_OS STREQUAL "ios")
    if(CMAKE_OSX_SYSROOT MATCHES "iphonesimulator")
      set(METAL_SDK iphonesimulator)
    else()
      set(METAL_SDK iphoneos)
    endif()
  else()
    set(METAL_SDK macosx)
  endif()
  find_program(XCRUN_PROGRAM xcrun)
  if(NOT XCRUN_PROGRAM)
    message(FATAL_ERROR "METAL=ON requires xcrun from Xcode or the macOS Command Line Tools")
  endif()
  execute_process(COMMAND ${XCRUN_PROGRAM} --sdk ${METAL_SDK} --find metal
    OUTPUT_VARIABLE METAL_COMPILER
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE METAL_COMPILER_RESULT)
  execute_process(COMMAND ${XCRUN_PROGRAM} --sdk ${METAL_SDK} --find metallib
    OUTPUT_VARIABLE METALLIB_COMPILER
    OUTPUT_STRIP_TRAILING_WHITESPACE
    ERROR_QUIET
    RESULT_VARIABLE METALLIB_COMPILER_RESULT)
  if(METAL_COMPILER_RESULT OR NOT EXISTS "${METAL_COMPILER}" OR METALLIB_COMPILER_RESULT OR NOT EXISTS "${METALLIB_COMPILER}")
    message(FATAL_ERROR "METAL=ON requires both xcrun metal and metallib; install Xcode or the macOS Command Line Tools")
  endif()
  include(cmake/BuildMetalShaders.cmake)
endif()

message(STATUS "******** ${CMAKE_PROJECT_NAME} ********")
set(TARGET "Target OS: ${TARGET_OS} ${CMAKE_SYSTEM_PROCESSOR}")
if(TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios")
  set(TARGET "${TARGET} (SDK: ${CMAKE_OSX_SYSROOT}, architectures: ${CMAKE_OSX_ARCHITECTURES})")
endif()
message(STATUS ${TARGET})
message(STATUS "Compiler: ${CMAKE_CXX_COMPILER}")
message(STATUS "Rust version: ${RUST_VERSION_STRING}")
message(STATUS "Build type: ${CMAKE_BUILD_TYPE}")

message(STATUS "Dependencies:")
function(show_dependency_status OUTPUT_NAME NAME)
  if(${NAME}_FOUND)
    if(${NAME}_BUNDLED)
      message(STATUS " * ${OUTPUT_NAME} not found (using bundled version)")
    else()
      message(STATUS " * ${OUTPUT_NAME} found")
    endif()
  else()
    message(STATUS " * ${OUTPUT_NAME} not found")
  endif()
endfunction()

if(NOT TARGET_OS STREQUAL "emscripten")
  show_dependency_status("Curl" CURL)
endif()
if(CLIENT AND VIDEORECORDER)
  show_dependency_status("FFmpeg" FFMPEG)
endif()
show_dependency_status("Freetype" FREETYPE)
if(DOWNLOAD_GTEST)
  show_dependency_status("Git" GIT)
endif()
show_dependency_status("Glew" GLEW)
show_dependency_status("GTest" GTEST)
if(TARGET_OS AND TARGET_OS STREQUAL "mac")
  show_dependency_status("Dmgbuild" DMGBUILD)
endif()
if(UPNP)
  show_dependency_status("Miniupnpc" MINIUPNPC)
endif()
if(MYSQL)
  show_dependency_status("MySQL" MYSQL)
endif()
show_dependency_status("Ogg" OGG)
show_dependency_status("OpenSSL Crypto" CRYPTO)
show_dependency_status("Opus" OPUS)
show_dependency_status("Opusfile" OPUSFILE)
show_dependency_status("PNG" PNG)
show_dependency_status("Python3" Python3)
show_dependency_status("SDL3" SDL3)
show_dependency_status("SQLite3" SQLite3)
show_dependency_status("Wavpack" WAVPACK)
show_dependency_status("WebP" WebP)
show_dependency_status("Zlib" ZLIB)
if(DISCORD)
  show_dependency_status("DiscordSdk" DiscordSdk)
endif()
if(WEBSOCKETS)
  show_dependency_status("Websockets" WEBSOCKETS)
endif()
if(MPRIS AND TARGET_OS STREQUAL "linux")
  show_dependency_status("DBus" DBus)
endif()

if(CLIENT AND VULKAN)
  show_dependency_status("Vulkan" VULKAN)
endif()
if(NOT(CURL_FOUND) AND NOT TARGET_OS STREQUAL "emscripten")
  message(SEND_ERROR "You must install Curl to compile ${CMAKE_PROJECT_NAME}")
endif()
if(NOT(Python3_FOUND))
  message(SEND_ERROR "You must install Python to compile ${CMAKE_PROJECT_NAME}")
endif()
if(NOT(RUST_FOUND))
  message(SEND_ERROR "You must install Rust and Cargo to compile ${CMAKE_PROJECT_NAME}")
endif()
if(NOT(SQLite3_FOUND))
  message(SEND_ERROR "You must install SQLite3 to compile ${CMAKE_PROJECT_NAME}")
endif()

if(MYSQL AND NOT(MYSQL_FOUND))
  message(SEND_ERROR "You must install MySQL to compile the ${CMAKE_PROJECT_NAME} server with MySQL support")
endif()

if(WEBSOCKETS AND NOT(WEBSOCKETS_FOUND))
  message(SEND_ERROR "You must install libwebsockets to compile the ${CMAKE_PROJECT_NAME} server with websocket support")
endif()

if(UPNP AND NOT(MINIUPNPC_FOUND))
  message(SEND_ERROR "You must install miniupnpc to compile the ${CMAKE_PROJECT_NAME} server with UPnP support")
endif()
if(DISCORD AND NOT(DISCORDSDK_FOUND))
  message(SEND_ERROR "You must install the Discord SDK to compile the ${CMAKE_PROJECT_NAME} client with Discord support")
endif()
if(DISCORD_DYNAMIC)
  if(TARGET_OS STREQUAL "windows" OR TARGET_OS STREQUAL "mac")
    message(SEND_ERROR "Dynamically loading the Discord SDK is only supported on Linux")
  endif()
  if(NOT DISCORD)
    message(SEND_ERROR "You must enable the DISCORD flag if you want to link the Discord SDK")
  endif()
endif()
if((CLIENT OR TOOLS) AND NOT(PNG_FOUND))
  message(SEND_ERROR "You must install libpng to compile ${CMAKE_PROJECT_NAME}")
endif()
if(TOOLS)
  show_dependency_status("EGL" EGL)
endif()
if(CLIENT AND NOT(FREETYPE_FOUND))
  message(SEND_ERROR "You must install Freetype to compile the ${CMAKE_PROJECT_NAME} client")
endif()
if(CLIENT AND NOT(OGG_FOUND))
  message(SEND_ERROR "You must install Ogg to compile the ${CMAKE_PROJECT_NAME} client")
endif()
if(CLIENT AND NOT(OPUS_FOUND))
  message(SEND_ERROR "You must install Opus to compile the ${CMAKE_PROJECT_NAME} client")
endif()
if(CLIENT AND NOT(OPUSFILE_FOUND))
  message(SEND_ERROR "You must install Opusfile to compile the ${CMAKE_PROJECT_NAME} client")
endif()
if(CLIENT AND NOT(SDL3_FOUND))
  message(SEND_ERROR "You must install SDL3 to compile the ${CMAKE_PROJECT_NAME} client")
endif()
if(TARGET_OS STREQUAL "android" AND NOT(CRYPTO_FOUND))
  message(SEND_ERROR "You must install BoringSSL to compile ${CMAKE_PROJECT_NAME} for Android")
endif()
if(NOT(GTEST_FOUND))
  if(DOWNLOAD_GTEST)
    if(GIT_FOUND)
      message(STATUS "Automatically downloading GTest to be able to run tests")
    else()
      set(DOWNLOAD_GTEST OFF)
      message(WARNING "To automatically download GTest, you have to install Git")
    endif()
  else()
    message(STATUS "To run the tests, you have to install GTest")
  endif()
endif()

if(CLIENT AND VULKAN AND NOT(VULKAN_FOUND))
  message(SEND_ERROR "You must install Vulkan libraries to compile the ${CMAKE_PROJECT_NAME} client")
endif()

if(TARGET_OS STREQUAL "windows")
  set(PLATFORM_CLIENT)
  set(PLATFORM_CLIENT_LIBS opengl32.lib gdi32.lib winmm.lib imm32.lib oleaut32.lib ole32.lib windowscodecs.lib mfplat.lib mfreadwrite.lib mfuuid.lib)
  if(MSVC)
    list(APPEND PLATFORM_CLIENT_LIBS windowsapp.lib)
  endif()
  set(PLATFORM_LIBS)
  list(APPEND PLATFORM_LIBS shlwapi.lib) # PathIsRelativeW
  list(APPEND PLATFORM_LIBS version.lib) # GetFileVersionInfoSizeW
  list(APPEND PLATFORM_LIBS ws2_32.lib) # Windows sockets
  list(APPEND PLATFORM_LIBS advapi32.lib) # Reg* and Crypt* functions
  list(APPEND PLATFORM_LIBS bcrypt.lib userenv.lib) # for Rust (https://github.com/rust-lang/rust/issues/91974)
  list(APPEND PLATFORM_LIBS synchronization.lib) # for Rust
  list(APPEND PLATFORM_LIBS ole32.lib) # CoInitialize(Ex)
  list(APPEND PLATFORM_LIBS shell32.lib)
  list(APPEND PLATFORM_LIBS ntdll.lib) # https://github.com/ddnet/ddnet/issues/6725
  list(APPEND PLATFORM_LIBS uuid.lib) # FOLDERID_RoamingAppData
elseif(TARGET_OS STREQUAL "mac")
  find_library(CARBON Carbon)
  find_library(COCOA Cocoa)
  find_library(OPENGL OpenGL)
  find_library(SECURITY Security)
  find_library(USERNOTIFICATIONS UserNotifications)
  set(PLATFORM_CLIENT
    src/macos/client.mm
    src/macos/notifications.mm
  )
  set(PLATFORM_CLIENT_LIBS ${COCOA} ${OPENGL} ${USERNOTIFICATIONS})
  set(PLATFORM_LIBS ${CARBON} ${SECURITY})
elseif(TARGET_OS STREQUAL "ios")
  find_library(AUDIOTOOLBOX AudioToolbox)
  find_library(AVFOUNDATION AVFoundation)
  find_library(COREBLUETOOTH CoreBluetooth)
  find_library(COREFOUNDATION CoreFoundation)
  find_library(COREGRAPHICS CoreGraphics)
  find_library(COREHAPTICS CoreHaptics)
  find_library(COREMOTION CoreMotion)
  find_library(FOUNDATION Foundation)
  find_library(GAMECONTROLLER GameController)
  find_library(IOS_METAL Metal)
  find_library(OPENGLES OpenGLES)
  find_library(QUARTZCORE QuartzCore)
  find_library(SECURITY Security)
  find_library(SYSTEMCONFIGURATION SystemConfiguration)
  find_library(UIKIT UIKit)
  if(CMAKE_OSX_SYSROOT MATCHES "iphonesimulator")
    set(IOS_SDK_NAME iphonesimulator)
  else()
    set(IOS_SDK_NAME iphoneos)
  endif()
  execute_process(
    COMMAND xcrun --sdk ${IOS_SDK_NAME} --show-sdk-path
    OUTPUT_VARIABLE IOS_SDK_PATH
    OUTPUT_STRIP_TRAILING_WHITESPACE
    RESULT_VARIABLE IOS_SDK_RESULT
  )
  if(NOT IOS_SDK_RESULT EQUAL 0 OR NOT IS_DIRECTORY "${IOS_SDK_PATH}/System/Library/Frameworks/OpenGLES.framework")
    message(FATAL_ERROR "iOS OpenGLES framework not found in the selected SDK: ${IOS_SDK_PATH}")
  endif()
  set(IOS_OPENGLES_FRAMEWORK_DIR "${IOS_SDK_PATH}/System/Library/Frameworks")
  set(PLATFORM_CLIENT src/ios/ios_main.mm)
  set(PLATFORM_CLIENT_LIBS ${AUDIOTOOLBOX} ${AVFOUNDATION} ${COREBLUETOOTH} ${COREFOUNDATION} ${COREGRAPHICS} ${COREHAPTICS} ${COREMOTION} ${FOUNDATION} ${GAMECONTROLLER} ${IOS_METAL} ${OPENGLES} ${QUARTZCORE} ${SECURITY} ${SYSTEMCONFIGURATION} ${UIKIT})
  set(PLATFORM_LIBS)
  set(PLATFORM_CLIENT_INCLUDE_DIRS)
elseif(TARGET_OS STREQUAL "haiku")
    set(PLATFORM_CLIENT)
    find_package(OpenGL)
    set(PLATFORM_LIBS GL network)
    set(PLATFORM_CLIENT_LIBS ${OPENGL_gl_LIBRARY})
    set(PLATFORM_CLIENT_INCLUDE_DIRS ${OPENGL_INCLUDE_DIR})
elseif(TARGET_OS STREQUAL "android")
    set(PLATFORM_CLIENT
      src/android/android_main.cpp
      src/android/asset_unpack.h
      src/android/asset_integrity.h
      src/android/jni_calls.h
    )
    set(PLATFORM_LIBS ${TW_ANDROID_LIBS})
    set(PLATFORM_CLIENT_LIBS ${TW_ANDROID_LIBS_CLIENT})
    set(PLATFORM_CLIENT_INCLUDE_DIRS)
elseif(TARGET_OS STREQUAL "harmonyos")
    set(PLATFORM_CLIENT
      src/harmonyos/harmony_main.cpp
    )
    set(PLATFORM_CLIENT_LIBS EGL GLESv3)
    set(PLATFORM_CLIENT_INCLUDE_DIRS)
    set(PLATFORM_LIBS ${CMAKE_DL_LIBS})
elseif(TARGET_OS STREQUAL "emscripten")
  find_package(OpenGL)
  set(PLATFORM_CLIENT_LIBS GL)
  set(PLATFORM_CLIENT_INCLUDE_DIRS "")
  set(CMAKE_EXECUTABLE_SUFFIX ".html")
  set(PLATFORM_CLIENT)
  set(PLATFORM_LIBS)
  list(APPEND PLATFORM_LIBS rt) # clock_gettime for glibc < 2.17
  list(APPEND PLATFORM_LIBS dl) # for Rust
else()
  find_package(Notify)
  find_package(OpenGL)
  if(MPRIS)
    find_package(DBus)
  endif()
  set(PLATFORM_CLIENT_LIBS ${OPENGL_gl_LIBRARY} ${NOTIFY_LIBRARIES})
  set(PLATFORM_CLIENT_INCLUDE_DIRS ${OPENGL_INCLUDE_DIR} ${NOTIFY_INCLUDE_DIRS})
  if(MPRIS AND DBus_FOUND)
    list(APPEND PLATFORM_CLIENT_LIBS PkgConfig::DBUS)
  endif()
  set(PLATFORM_CLIENT)
  if(TARGET_OS STREQUAL "linux")
    set(PLATFORM_LIBS)
    list(APPEND PLATFORM_LIBS rt) # clock_gettime for glibc < 2.17
    list(APPEND PLATFORM_LIBS dl) # for Rust
  else()
    set(PLATFORM_LIBS)
  endif()
endif()

########################################################################
# DOWNLOAD GTEST
########################################################################

if(NOT(GTEST_FOUND) AND DOWNLOAD_GTEST)
  set(DDNET_GTEST_VERSION e5443e5c65f23bfd2a9d56a30bb5b1de91a48ff9)
  configure_file(cmake/Download_GTest_CMakeLists.txt.in googletest-download/CMakeLists.txt)
  set(GTEST_CMAKE_ARGS -G "${CMAKE_GENERATOR}")
  if(CMAKE_MAKE_PROGRAM)
    list(APPEND GTEST_CMAKE_ARGS "-DCMAKE_MAKE_PROGRAM:FILEPATH=${CMAKE_MAKE_PROGRAM}")
  endif()
  execute_process(COMMAND ${CMAKE_COMMAND} ${GTEST_CMAKE_ARGS} .
    RESULT_VARIABLE result
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}/googletest-download
  )
  if(result)
    message(WARNING "CMake step for googletest failed: ${result}")
    set(DOWNLOAD_GTEST OFF)
  else()
    execute_process(COMMAND ${CMAKE_COMMAND} --build .
      RESULT_VARIABLE result
      WORKING_DIRECTORY ${PROJECT_BINARY_DIR}/googletest-download
    )
    if(result)
      message(WARNING "Build step for googletest failed: ${result}")
      set(DOWNLOAD_GTEST OFF)
    else()
      # Prevent overriding the parent project's compiler/linker settings on Windows
      set(gtest_force_shared_crt ON CACHE BOOL "" FORCE)

      if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.5)
        cmake_diagnostic(PUSH)
        cmake_diagnostic(SET CMD_NON_TARGET_DIRECTIVE IGNORE)
      endif()
      # Add googletest directly to our build. This defines the gtest target.
      add_subdirectory(
        ${PROJECT_BINARY_DIR}/googletest-src
        ${PROJECT_BINARY_DIR}/googletest-build
        EXCLUDE_FROM_ALL
      )
      if(CMAKE_VERSION VERSION_GREATER_EQUAL 4.5)
        cmake_diagnostic(POP)
      endif()

      if(MSVC)
        foreach(target gtest gmock gtest_main gmock_main)
          if(TARGET ${target})
            set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded$<${DBG}:Debug>)
          endif()
          # `/w` disables all warnings. This is needed because `gtest` enables
          # `/WX` (equivalent of `-Werror`) for some reason, breaking builds
          # when MSVS adds new warnings.
          if(TARGET ${target})
            target_compile_options(${target} PRIVATE /w)
          endif()
        endforeach()
      endif()

      set(GTEST_LIBRARIES gtest gmock)
      set(GTEST_INCLUDE_DIRS)
    endif()
  endif()
endif()

include(cmake/QmGTest.cmake)
qm_resolve_gtest_targets(QM_GTEST_LIBRARIES QM_GTEST_MAIN_TARGET)

########################################################################
# DOWNLOAD BENCHMARK（可选，供 qm-benchmarks 目标使用）
########################################################################

find_package(benchmark 1.9 CONFIG QUIET)
if(NOT(TARGET benchmark::benchmark) AND DOWNLOAD_BENCHMARK)
  set(QM_BENCHMARK_VERSION v1.9.4)
  configure_file(cmake/Download_Benchmark_CMakeLists.txt.in benchmark-download/CMakeLists.txt)
  set(BENCHMARK_CMAKE_ARGS -G "${CMAKE_GENERATOR}")
  if(CMAKE_MAKE_PROGRAM)
    list(APPEND BENCHMARK_CMAKE_ARGS "-DCMAKE_MAKE_PROGRAM:FILEPATH=${CMAKE_MAKE_PROGRAM}")
  endif()
  execute_process(COMMAND ${CMAKE_COMMAND} ${BENCHMARK_CMAKE_ARGS} .
    RESULT_VARIABLE result
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}/benchmark-download
  )
  if(result)
    message(WARNING "CMake step for benchmark failed: ${result}")
    set(DOWNLOAD_BENCHMARK OFF)
  else()
    execute_process(COMMAND ${CMAKE_COMMAND} --build .
      RESULT_VARIABLE result
      WORKING_DIRECTORY ${PROJECT_BINARY_DIR}/benchmark-download
    )
    if(result)
      message(WARNING "Build step for benchmark failed: ${result}")
      set(DOWNLOAD_BENCHMARK OFF)
    else()
      # 关闭 benchmark 自带的测试与安装，必须在 add_subdirectory 之前设置
      set(BENCHMARK_ENABLE_TESTING OFF CACHE BOOL "" FORCE)
      set(BENCHMARK_ENABLE_GTEST_TESTS OFF CACHE BOOL "" FORCE)
      set(BENCHMARK_ENABLE_INSTALL OFF CACHE BOOL "" FORCE)
      set(BENCHMARK_ENABLE_WERROR OFF CACHE BOOL "" FORCE)

      # 将 benchmark 直接加入当前构建（定义 benchmark / benchmark_main 目标）
      add_subdirectory(
        ${PROJECT_BINARY_DIR}/benchmark-src
        ${PROJECT_BINARY_DIR}/benchmark-build
        EXCLUDE_FROM_ALL
      )

      if(MSVC)
        if(TARGET benchmark)
          # 运行库与主项目对齐（同 googletest 的 gtest_force_shared_crt 处理）
          set_property(TARGET benchmark PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded$<${DBG}:Debug>)
          # `/w` 关闭全部警告：benchmark 上游启用 -Werror，MSVC 新警告会破坏构建
          target_compile_options(benchmark PRIVATE /w)
        endif()
      endif()
    endif()
  endif()
endif()

########################################################################
# TRACY（可选，构建期开关；默认关闭时零依赖、零开销）
########################################################################

if(QMCLIENT_ENABLE_TRACY)
  set(QM_TRACY_VERSION v0.15.0)
  configure_file(cmake/Download_Tracy_CMakeLists.txt.in tracy-download/CMakeLists.txt)
  set(TRACY_CMAKE_ARGS -G "${CMAKE_GENERATOR}")
  if(CMAKE_MAKE_PROGRAM)
    list(APPEND TRACY_CMAKE_ARGS "-DCMAKE_MAKE_PROGRAM:FILEPATH=${CMAKE_MAKE_PROGRAM}")
  endif()
  execute_process(COMMAND ${CMAKE_COMMAND} ${TRACY_CMAKE_ARGS} .
    RESULT_VARIABLE result
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}/tracy-download
  )
  if(result)
    message(FATAL_ERROR "Tracy 下载配置失败（网络不可达时请预置 tracy-src 或关闭 QMCLIENT_ENABLE_TRACY）")
  endif()
  execute_process(COMMAND ${CMAKE_COMMAND} --build .
    RESULT_VARIABLE result
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}/tracy-download
  )
  if(result)
    message(FATAL_ERROR "Tracy 下载失败")
  endif()
  set(TRACY_STATIC ON CACHE BOOL "" FORCE)
  set(TRACY_ENABLE ON CACHE BOOL "" FORCE)
  add_subdirectory(
    ${PROJECT_BINARY_DIR}/tracy-src
    ${PROJECT_BINARY_DIR}/tracy-build
    EXCLUDE_FROM_ALL
  )
  if(NOT TARGET TracyClient)
    message(FATAL_ERROR "Tracy 子项目未提供 TracyClient 目标")
  endif()
  if(MSVC)
    set_property(TARGET TracyClient PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded$<${DBG}:Debug>)
  endif()
endif()

########################################################################
# DEPENDENCY COMPILATION
########################################################################

set_src(DEP_JSON_SRC GLOB src/engine/external/json-parser json.c json.h)
add_library(json EXCLUDE_FROM_ALL OBJECT ${DEP_JSON_SRC})

set_src(DEP_MD5_SRC GLOB src/engine/external/md5 md5.c md5.h)
add_library(md5 EXCLUDE_FROM_ALL OBJECT ${DEP_MD5_SRC})

list(APPEND TARGETS_DEP json md5)
set(DEP_JSON $<TARGET_OBJECTS:json>)
set(DEP_MD5)
if(NOT CRYPTO_FOUND)
  set(DEP_MD5 $<TARGET_OBJECTS:md5>)
endif()

########################################################################
# RUST
########################################################################

set_glob(RUST_BASE GLOB_RECURSE "rs;toml" src/base
  Cargo.toml
  color.rs
  dbg.rs
  lib.rs
  rust.rs
)

set_glob(RUST_ENGINE_INTERFACE GLOB "rs;toml" src/engine
  Cargo.toml
  console.rs
  lib.rs
)

set_glob(RUST_ENGINE_SHARED GLOB_RECURSE "rs;toml" src/engine/shared
  Cargo.toml
  build.rs
  config.rs
  lib.rs
  qm_rank_ghost.rs
  qm_update.rs
  qm_websocket.rs
  rust_version.rs
)

set_glob(RUST_QM_UPDATE GLOB_RECURSE "rs;toml" src/qm/update
  Cargo.toml
  lib.rs
)

set_glob(RUST_QM_RANK_GHOST GLOB_RECURSE "rs;toml" src/qm/rank_ghost
  Cargo.toml
  demo.rs
  fs_util.rs
  ghost.rs
  lib.rs
  manifest.rs
  team_metadata.rs
  tests/pipeline.rs
  view_timeline.rs
)

set_src(RUST_BRIDGE_SHARED GLOB_RECURSE src/rust-bridge
  cpp/console.cpp
  cpp/console.h
  engine/shared/rust_version.cpp
  engine/shared/rust_version.h
)

add_library(rust-bridge-shared EXCLUDE_FROM_ALL OBJECT ${RUST_BRIDGE_SHARED})
add_dependencies(rust-bridge-shared generate_protocol)
list(APPEND TARGETS_OWN rust-bridge-shared)

# 发布构建重映射 Rust 路径，避免暴露本机工具链、CARGO_HOME 与源码绝对路径。
function(qm_rust_remap_flag OUT PREFIX TARGET)
  if("${PREFIX}" STREQUAL "")
    set(${OUT} "" PARENT_SCOPE)
  elseif("${PREFIX}" MATCHES "[ \t;]")
    message(WARNING "Skipping Rust path remap for path containing whitespace or semicolon: ${PREFIX}")
    set(${OUT} "" PARENT_SCOPE)
  else()
    set(${OUT} "--remap-path-prefix=${PREFIX}=${TARGET}" PARENT_SCOPE)
  endif()
endfunction()

set(RUST_REMAP_FLAG_LIST)
if(NOT CMAKE_BUILD_TYPE STREQUAL "Debug" AND NOT DEV)
  if(DEFINED ENV{CARGO_HOME} AND NOT "$ENV{CARGO_HOME}" STREQUAL "")
    set(RUST_REMAP_CARGO_HOME "$ENV{CARGO_HOME}")
  elseif(WIN32)
    set(RUST_REMAP_CARGO_HOME "$ENV{USERPROFILE}/.cargo")
  else()
    set(RUST_REMAP_CARGO_HOME "$ENV{HOME}/.cargo")
  endif()
  if(DEFINED ENV{RUSTUP_HOME} AND NOT "$ENV{RUSTUP_HOME}" STREQUAL "")
    set(RUST_REMAP_RUSTUP_HOME "$ENV{RUSTUP_HOME}")
  elseif(WIN32)
    set(RUST_REMAP_RUSTUP_HOME "$ENV{USERPROFILE}/.rustup")
  else()
    set(RUST_REMAP_RUSTUP_HOME "$ENV{HOME}/.rustup")
  endif()
  qm_rust_remap_flag(_FLAG "${RUST_REMAP_CARGO_HOME}" "/cargo")
  list(APPEND RUST_REMAP_FLAG_LIST "${_FLAG}")
  qm_rust_remap_flag(_FLAG "${RUST_REMAP_RUSTUP_HOME}" "/rustup")
  list(APPEND RUST_REMAP_FLAG_LIST "${_FLAG}")
  qm_rust_remap_flag(_FLAG "${CMAKE_SOURCE_DIR}" "/${CMAKE_PROJECT_NAME}")
  list(APPEND RUST_REMAP_FLAG_LIST "${_FLAG}")
  qm_rust_remap_flag(_FLAG "${PROJECT_BINARY_DIR}" "/${CMAKE_PROJECT_NAME}")
  list(APPEND RUST_REMAP_FLAG_LIST "${_FLAG}")
  list(REMOVE_ITEM RUST_REMAP_FLAG_LIST "")
endif()
set(RUST_REMAP_FLAGS_STR "")
if(RUST_REMAP_FLAG_LIST)
  string(JOIN " " RUST_REMAP_FLAGS_STR ${RUST_REMAP_FLAG_LIST})
endif()
set(RUST_ENV_FLAGS "")
if(DEFINED ENV{RUSTFLAGS} AND NOT "$ENV{RUSTFLAGS}" STREQUAL "")
  string(STRIP "$ENV{RUSTFLAGS}" RUST_ENV_FLAGS)
endif()
set(RUST_BUILD_FLAGS "${RUST_ENV_FLAGS}")
if(NOT RUST_REMAP_FLAGS_STR STREQUAL "")
  if(RUST_BUILD_FLAGS STREQUAL "")
    set(RUST_BUILD_FLAGS "${RUST_REMAP_FLAGS_STR}")
  else()
    set(RUST_BUILD_FLAGS "${RUST_BUILD_FLAGS} ${RUST_REMAP_FLAGS_STR}")
  endif()
endif()
set(RUST_TEST_FLAGS "${RUST_BUILD_FLAGS}")
if(MSVC)
  if(RUST_TEST_FLAGS STREQUAL "")
    set(RUST_TEST_FLAGS "-Ctarget-feature=+crt-static")
  else()
    set(RUST_TEST_FLAGS "${RUST_TEST_FLAGS} -Ctarget-feature=+crt-static")
  endif()
endif()

set(CARGO_BUILD_ENV CARGO_TARGET_DIR=${PROJECT_BINARY_DIR} DDNET_TEST_NO_LINK=1)
set(CARGO_TEST_ENV --unset=DDNET_TEST_NO_LINK CARGO_TARGET_DIR=${PROJECT_BINARY_DIR} "DDNET_TEST_LIBRARIES_FILE=${PROJECT_BINARY_DIR}/rust_test_libraries.txt")
if(NOT TARGET_OS STREQUAL "harmonyos")
  if(NOT RUST_BUILD_FLAGS STREQUAL "")
    list(APPEND CARGO_BUILD_ENV "RUSTFLAGS=${RUST_BUILD_FLAGS}")
  endif()
  if(NOT RUST_TEST_FLAGS STREQUAL "")
    list(APPEND CARGO_TEST_ENV "RUSTFLAGS=${RUST_TEST_FLAGS}")
  endif()
endif()
if(APPLE)
  list(APPEND CARGO_BUILD_ENV MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET})
  list(APPEND CARGO_TEST_ENV MACOSX_DEPLOYMENT_TARGET=${CMAKE_OSX_DEPLOYMENT_TARGET})
  if(CMAKE_OSX_SYSROOT)
    list(APPEND CARGO_BUILD_ENV SDKROOT=${CMAKE_OSX_SYSROOT})
    list(APPEND CARGO_TEST_ENV SDKROOT=${CMAKE_OSX_SYSROOT})
  endif()
endif()

if(MSVC AND CMAKE_LINKER)
  # Cargo 按 --target 查找 CARGO_TARGET_<TRIPLE>_LINKER；交叉编译时必须用目标三元组，
  # 否则 ARM64 会回退到 PATH 里的 Git link.exe，在链接 sevenz-rust 时直接失败。
  set(RUST_LINK_TARGET "${RUST_TARGET_HOST}")
  if(DEFINED CMAKE_RUST_COMPILER_TARGET)
    set(RUST_LINK_TARGET "${CMAKE_RUST_COMPILER_TARGET}")
  endif()
  if(RUST_LINK_TARGET MATCHES "-pc-windows-msvc$")
    string(TOUPPER "${RUST_LINK_TARGET}" RUST_TARGET_ENV)
    string(REPLACE "-" "_" RUST_TARGET_ENV "${RUST_TARGET_ENV}")
    list(APPEND CARGO_BUILD_ENV "CARGO_TARGET_${RUST_TARGET_ENV}_LINKER=${CMAKE_LINKER}")
    list(APPEND CARGO_TEST_ENV "CARGO_TARGET_${RUST_TARGET_ENV}_LINKER=${CMAKE_LINKER}")
  endif()
endif()

if(TARGET_OS STREQUAL "harmonyos" AND NOT DEFINED CMAKE_RUST_COMPILER_TARGET)
  if(OHOS_ARCH STREQUAL "arm64-v8a")
    set(CMAKE_RUST_COMPILER_TARGET aarch64-unknown-linux-ohos)
  else()
    message(FATAL_ERROR "Set CMAKE_RUST_COMPILER_TARGET for HarmonyOS architecture ${OHOS_ARCH}")
  endif()
endif()
if(TARGET_OS STREQUAL "harmonyos")
  string(REPLACE "-" "_" OHOS_RUST_ENV_TARGET "${CMAKE_RUST_COMPILER_TARGET}")
  list(APPEND CARGO_BUILD_ENV
    "CC_${OHOS_RUST_ENV_TARGET}=${CMAKE_C_COMPILER}"
    "CXX_${OHOS_RUST_ENV_TARGET}=${CMAKE_CXX_COMPILER}"
    "CC_SHELL_ESCAPED_FLAGS=1"
    "CXXFLAGS_${OHOS_RUST_ENV_TARGET}=--target=${CMAKE_CXX_COMPILER_TARGET} --sysroot=${CMAKE_SYSROOT}"
  )
  string(TOUPPER "${CMAKE_RUST_COMPILER_TARGET}" OHOS_RUST_TARGET_ENV)
  string(REPLACE "-" "_" OHOS_RUST_TARGET_ENV "${OHOS_RUST_TARGET_ENV}")
  set(OHOS_RUSTFLAGS "-Clink-arg=--target=${CMAKE_CXX_COMPILER_TARGET} -Clink-arg=--sysroot=${CMAKE_SYSROOT} -Clink-arg=-fuse-ld=lld")
  if(NOT RUST_REMAP_FLAGS_STR STREQUAL "")
    string(APPEND OHOS_RUSTFLAGS " ${RUST_REMAP_FLAGS_STR}")
  endif()
  list(APPEND CARGO_BUILD_ENV
    "CARGO_TARGET_${OHOS_RUST_TARGET_ENV}_LINKER=${CMAKE_CXX_COMPILER}"
    # rustc 直接调用 clang++ 链接目标产物时不会带上 OHOS 工具链的 target/sysroot/lld 参数，
    # 缺失时会回退到 PATH 里的主机 GNU ld。这里只对目标三元组生效，避免污染宿主构建脚本。
    "CARGO_TARGET_${OHOS_RUST_TARGET_ENV}_RUSTFLAGS=${OHOS_RUSTFLAGS}"
  )
endif()

if(TARGET_OS STREQUAL "android")
  set(CARGO_BUILD_DIR "${CARGO_NDK_TARGET}/")
  set(CARGO_BUILD ${CMAKE_COMMAND} -E env ${CARGO_BUILD_ENV} ${RUST_CARGO} ndk --manifest-path "${PROJECT_SOURCE_DIR}/Cargo.toml" --target ${CARGO_NDK_TARGET} --platform ${CARGO_NDK_API} build --locked)
  set(CARGO_TEST ${CMAKE_COMMAND} -E env ${CARGO_TEST_ENV} ${RUST_CARGO} ndk --target ${CARGO_NDK_TARGET} --platform ${CARGO_NDK_API} test --locked)
else()
  set(CARGO_BUILD_DIR "")
  set(CARGO_BUILD ${CMAKE_COMMAND} -E env ${CARGO_BUILD_ENV} ${RUST_CARGO} build --locked --manifest-path "${PROJECT_SOURCE_DIR}/Cargo.toml")
  set(CARGO_TEST ${CMAKE_COMMAND} -E env ${CARGO_TEST_ENV} ${RUST_CARGO} test --locked)

endif()
if(TARGET_OS STREQUAL "ios")
  if(NOT DEFINED CMAKE_RUST_COMPILER_TARGET)
    message(SEND_ERROR "iOS builds require CMAKE_RUST_COMPILER_TARGET")
  endif()
  list(APPEND CARGO_BUILD --target ${CMAKE_RUST_COMPILER_TARGET})
  list(APPEND CARGO_TEST --target ${CMAKE_RUST_COMPILER_TARGET})
  set(CARGO_BUILD_DIR "${CMAKE_RUST_COMPILER_TARGET}/")
endif()
if(NOT ZLIB_BUNDLED)
  list(APPEND CARGO_BUILD --no-default-features)
  list(APPEND CARGO_TEST --no-default-features)
endif()
if(MSVC)
  list(INSERT CARGO_BUILD 0 ${CMAKE_COMMAND} -E env $<$<CONFIG:Debug>:CFLAGS=/MTd> $<$<CONFIG:Debug>:CXXFLAGS=/MTd>)
endif()
if(RUST_NIGHTLY)
  list(APPEND CARGO_BUILD -Z build-std=std,panic_abort)
endif()
if(NOT CMAKE_OSX_ARCHITECTURES AND (DEFINED CMAKE_RUST_COMPILER_TARGET OR RUST_NIGHTLY))
  if(DEFINED CMAKE_RUST_COMPILER_TARGET)
    list(APPEND CARGO_TEST --target ${CMAKE_RUST_COMPILER_TARGET})
    set(RUST_TARGET ${CMAKE_RUST_COMPILER_TARGET})
  else()
    set(RUST_TARGET ${RUST_TARGET_HOST})
  endif()
  list(APPEND CARGO_BUILD --target ${RUST_TARGET})
  set(CARGO_BUILD_DIR "${RUST_TARGET}/")
endif()
set(CARGO_BUILD_DIR_DEBUG "${CARGO_BUILD_DIR}debug")
set(CARGO_BUILD_DIR_RELEASE "${CARGO_BUILD_DIR}release")
set(CARGO_BUILD_DIR_RELWITHDEBINFO "${CARGO_BUILD_DIR}relwithdebinfo")
set(CARGO_BUILD_DIR_MINSIZEREL "${CARGO_BUILD_DIR}minsizerel")

# We can't check this directly; it is a cmake property, not a variable
get_cmake_property(MULTI_CONFIG_BUILD GENERATOR_IS_MULTI_CONFIG)
if(MULTI_CONFIG_BUILD)
  if(CMAKE_VERSION VERSION_LESS 3.20)
    message(SEND_ERROR "Multi-config generators only supported from CMake 3.20 and up")
  else()
    set(CARGO_BUILD_DIR "${CARGO_BUILD_DIR}$<IF:$<CONFIG:Debug>,debug,$<IF:$<CONFIG:RelWithDebInfo>,relwithdebinfo,$<IF:$<CONFIG:MinSizeRel>,minsizerel,release>>>")
    list(APPEND CARGO_BUILD
      $<$<CONFIG:RelWithDebInfo>:--profile>
      $<$<CONFIG:RelWithDebInfo>:relwithdebinfo>
      $<$<CONFIG:MinSizeRel>:--profile>
      $<$<CONFIG:MinSizeRel>:minsizerel>
      $<$<NOT:$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>>:--release>)
  endif()
else()
  if(CMAKE_BUILD_TYPE STREQUAL Debug)
    set(CARGO_BUILD_DIR "${CARGO_BUILD_DIR_DEBUG}")
  elseif(CMAKE_BUILD_TYPE STREQUAL RelWithDebInfo)
    set(CARGO_BUILD_DIR "${CARGO_BUILD_DIR_RELWITHDEBINFO}")
    list(APPEND CARGO_BUILD --profile relwithdebinfo)
  elseif(CMAKE_BUILD_TYPE STREQUAL MinSizeRel)
    set(CARGO_BUILD_DIR "${CARGO_BUILD_DIR_MINSIZEREL}")
    list(APPEND CARGO_BUILD --profile minsizerel)
  else()
    set(CARGO_BUILD_DIR "${CARGO_BUILD_DIR_RELEASE}")
    list(APPEND CARGO_BUILD --release)
  endif()
endif()
if(MULTI_CONFIG_BUILD)
  list(APPEND CARGO_TEST
    $<$<CONFIG:RelWithDebInfo>:--profile>
    $<$<CONFIG:RelWithDebInfo>:relwithdebinfo>
    $<$<CONFIG:MinSizeRel>:--profile>
    $<$<CONFIG:MinSizeRel>:minsizerel>
    $<$<NOT:$<OR:$<CONFIG:Debug>,$<CONFIG:RelWithDebInfo>,$<CONFIG:MinSizeRel>>>:--release>)
else()
  if(CMAKE_BUILD_TYPE STREQUAL RelWithDebInfo)
    list(APPEND CARGO_TEST --profile relwithdebinfo)
  elseif(CMAKE_BUILD_TYPE STREQUAL MinSizeRel)
    list(APPEND CARGO_TEST --profile minsizerel)
  elseif(NOT CMAKE_BUILD_TYPE STREQUAL Debug)
    list(APPEND CARGO_TEST --release)
  endif()
endif()

if(CMAKE_OSX_ARCHITECTURES AND TARGET_OS STREQUAL "mac")
  set(RUST_OSX_ARCHITECTURES)
  foreach(arch ${CMAKE_OSX_ARCHITECTURES})
    if(${arch} STREQUAL arm64)
      list(APPEND RUST_OSX_ARCHITECTURES aarch64-apple-darwin)
    elseif(${arch} STREQUAL x86_64)
      list(APPEND RUST_OSX_ARCHITECTURES x86_64-apple-darwin)
    else()
      message(SEND_ERROR "CMAKE_OSX_ARCHITECTURES' architecture ${arch} unknown, can't build Rust code (known: arm64, x86_64)")
    endif()
  endforeach()
endif()

set(RUST_SRC
      ${RUST_BASE}
      ${RUST_ENGINE_INTERFACE}
      ${RUST_ENGINE_SHARED}
      ${RUST_QM_RANK_GHOST}
      ${RUST_QM_UPDATE}
      Cargo.toml
      Cargo.lock
)
set(RUST_TARGETS engine_shared)
if(TARGET_OS STREQUAL "windows")
  list(APPEND RUST_TARGETS qm_update)
endif()
# CMake 只链接引擎包（以及 Windows 安装器的 qm-update）；显式限定包，避免非 Windows
# 构建顺带编译未被链接的 workspace 成员（qm-update 的 7z 依赖树、测试桥接）。
list(APPEND CARGO_BUILD -p ddnet-engine-shared)
if(TARGET_OS STREQUAL "windows")
  list(APPEND CARGO_BUILD -p qm-update)
endif()
if(NOT CMAKE_OSX_ARCHITECTURES OR TARGET_OS STREQUAL "ios")
  set(RUST_OUTPUTS)
  foreach(rust_target ${RUST_TARGETS})
    if(rust_target STREQUAL "qm_update")
      set(LIBRARY_NAME "${CMAKE_STATIC_LIBRARY_PREFIX}qm_update${CMAKE_STATIC_LIBRARY_SUFFIX}")
    else()
      set(LIBRARY_NAME "${CMAKE_STATIC_LIBRARY_PREFIX}ddnet_${rust_target}${CMAKE_STATIC_LIBRARY_SUFFIX}")
    endif()
    add_library(rust_${rust_target} STATIC IMPORTED GLOBAL)
    add_custom_target(rust_${rust_target}_target DEPENDS "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR}/${LIBRARY_NAME}")
    add_dependencies(rust_${rust_target} rust_${rust_target}_target)
    set_target_properties(rust_${rust_target} PROPERTIES
      IMPORTED_LOCATION "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR_RELEASE}/${LIBRARY_NAME}"
      IMPORTED_LOCATION_DEBUG "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR_DEBUG}/${LIBRARY_NAME}"
      IMPORTED_LOCATION_RELWITHDEBINFO "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR_RELWITHDEBINFO}/${LIBRARY_NAME}"
      IMPORTED_LOCATION_MINSIZEREL "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR_MINSIZEREL}/${LIBRARY_NAME}"
    )
    list(APPEND RUST_OUTPUTS "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR}/${LIBRARY_NAME}")
  endforeach()
  add_custom_command(
    OUTPUT ${RUST_OUTPUTS}
    COMMAND ${CARGO_BUILD}
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}
    USES_TERMINAL
    DEPENDS ${RUST_SRC} ${RUST_EXTRA_DEPENDS}
  )
else()
  foreach(rust_target ${RUST_TARGETS})
    if(rust_target STREQUAL "qm_update")
      set(LIBRARY_NAME "${CMAKE_STATIC_LIBRARY_PREFIX}qm_update${CMAKE_STATIC_LIBRARY_SUFFIX}")
    else()
      set(LIBRARY_NAME "${CMAKE_STATIC_LIBRARY_PREFIX}ddnet_${rust_target}${CMAKE_STATIC_LIBRARY_SUFFIX}")
    endif()
    add_library(rust_${rust_target} STATIC IMPORTED GLOBAL)
    set_target_properties(rust_${rust_target} PROPERTIES
      IMPORTED_LOCATION "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR_RELEASE}/${LIBRARY_NAME}"
      IMPORTED_LOCATION_DEBUG "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR_DEBUG}/${LIBRARY_NAME}"
      IMPORTED_LOCATION_RELWITHDEBINFO "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR_RELWITHDEBINFO}/${LIBRARY_NAME}"
      IMPORTED_LOCATION_MINSIZEREL "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR_MINSIZEREL}/${LIBRARY_NAME}"
    )
    add_custom_target(rust_${rust_target}_target DEPENDS "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR}/${LIBRARY_NAME}")
    add_dependencies(rust_${rust_target} rust_${rust_target}_target)
    set(ARCH_LIBRARIES)
    foreach(arch ${RUST_OSX_ARCHITECTURES})
      list(APPEND ARCH_LIBRARIES "${PROJECT_BINARY_DIR}/${arch}/${CARGO_BUILD_DIR}/${LIBRARY_NAME}")
    endforeach()
    add_custom_command(
      OUTPUT "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR}/${LIBRARY_NAME}"
      COMMAND lipo ${ARCH_LIBRARIES} -create -output "${PROJECT_BINARY_DIR}/${CARGO_BUILD_DIR}/${LIBRARY_NAME}"
      DEPENDS ${ARCH_LIBRARIES} ${RUST_EXTRA_DEPENDS}
    )
  endforeach()
  foreach(arch ${RUST_OSX_ARCHITECTURES})
    set(RUST_OUTPUTS)
    foreach(rust_target ${RUST_TARGETS})
      if(rust_target STREQUAL "qm_update")
        set(LIBRARY_NAME "${CMAKE_STATIC_LIBRARY_PREFIX}qm_update${CMAKE_STATIC_LIBRARY_SUFFIX}")
      else()
        set(LIBRARY_NAME "${CMAKE_STATIC_LIBRARY_PREFIX}ddnet_${rust_target}${CMAKE_STATIC_LIBRARY_SUFFIX}")
      endif()
      list(APPEND RUST_OUTPUTS "${PROJECT_BINARY_DIR}/${arch}/${CARGO_BUILD_DIR}/${LIBRARY_NAME}")
    endforeach()
    add_custom_command(
      OUTPUT ${RUST_OUTPUTS}
      COMMAND ${CARGO_BUILD} --target=${arch}
      WORKING_DIRECTORY ${PROJECT_BINARY_DIR}
      USES_TERMINAL
      DEPENDS ${RUST_SRC}
    )
  endforeach()
endif()

########################################################################
# DATA
########################################################################

set(EXPECTED_DATA
  announcement.txt
  arrow.png
  assets/entities/comfort/ddnet.png
  assets/entities/license.txt
  assets/game/game_06.png
  audio/foley_body_impact-01.wv
  audio/foley_body_impact-02.wv
  audio/foley_body_impact-03.wv
  audio/foley_body_splat-01.wv
  audio/foley_body_splat-02.wv
  audio/foley_body_splat-03.wv
  audio/foley_body_splat-04.wv
  audio/foley_dbljump-01.wv
  audio/foley_dbljump-02.wv
  audio/foley_dbljump-03.wv
  audio/foley_foot_left-01.wv
  audio/foley_foot_left-02.wv
  audio/foley_foot_left-03.wv
  audio/foley_foot_left-04.wv
  audio/foley_foot_right-01.wv
  audio/foley_foot_right-02.wv
  audio/foley_foot_right-03.wv
  audio/foley_foot_right-04.wv
  audio/foley_land-01.wv
  audio/foley_land-02.wv
  audio/foley_land-03.wv
  audio/foley_land-04.wv
  audio/hook_attach-01.wv
  audio/hook_attach-02.wv
  audio/hook_attach-03.wv
  audio/hook_loop-01.wv
  audio/hook_loop-02.wv
  audio/hook_noattach-01.wv
  audio/hook_noattach-02.wv
  audio/hook_noattach-03.wv
  audio/music_menu.wv
  audio/crash_music/qm_festive_haoyunlai.opus
  audio/sfx_ctf_cap_pl.wv
  audio/sfx_ctf_drop.wv
  audio/sfx_ctf_grab_en.wv
  audio/sfx_ctf_grab_pl.wv
  audio/sfx_ctf_rtn.wv
  audio/sfx_hit_strong-01.wv
  audio/sfx_hit_strong-02.wv
  audio/sfx_hit_weak-01.wv
  audio/sfx_hit_weak-02.wv
  audio/sfx_hit_weak-03.wv
  audio/sfx_msg-client.wv
  audio/sfx_msg-highlight.wv
  audio/sfx_msg-server.wv
  audio/sfx_pickup_arm-01.wv
  audio/sfx_pickup_arm-02.wv
  audio/sfx_pickup_arm-03.wv
  audio/sfx_pickup_arm-04.wv
  audio/sfx_pickup_gun.wv
  audio/sfx_pickup_hrt-01.wv
  audio/sfx_pickup_hrt-02.wv
  audio/sfx_pickup_launcher.wv
  audio/sfx_pickup_ninja.wv
  audio/sfx_pickup_sg.wv
  audio/sfx_skid-01.wv
  audio/sfx_skid-02.wv
  audio/sfx_skid-03.wv
  audio/sfx_skid-04.wv
  audio/sfx_spawn_wpn-01.wv
  audio/sfx_spawn_wpn-02.wv
  audio/sfx_spawn_wpn-03.wv
  audio/vo_teefault_cry-01.wv
  audio/vo_teefault_cry-02.wv
  audio/vo_teefault_ninja-01.wv
  audio/vo_teefault_ninja-02.wv
  audio/vo_teefault_ninja-03.wv
  audio/vo_teefault_ninja-04.wv
  audio/vo_teefault_pain_long-01.wv
  audio/vo_teefault_pain_long-02.wv
  audio/vo_teefault_pain_short-01.wv
  audio/vo_teefault_pain_short-02.wv
  audio/vo_teefault_pain_short-03.wv
  audio/vo_teefault_pain_short-04.wv
  audio/vo_teefault_pain_short-05.wv
  audio/vo_teefault_pain_short-06.wv
  audio/vo_teefault_pain_short-07.wv
  audio/vo_teefault_pain_short-08.wv
  audio/vo_teefault_pain_short-09.wv
  audio/vo_teefault_pain_short-10.wv
  audio/vo_teefault_pain_short-11.wv
  audio/vo_teefault_pain_short-12.wv
  audio/vo_teefault_sledge-01.wv
  audio/vo_teefault_sledge-02.wv
  audio/vo_teefault_sledge-03.wv
  audio/vo_teefault_spawn-01.wv
  audio/vo_teefault_spawn-02.wv
  audio/vo_teefault_spawn-03.wv
  audio/vo_teefault_spawn-04.wv
  audio/vo_teefault_spawn-05.wv
  audio/vo_teefault_spawn-06.wv
  audio/vo_teefault_spawn-07.wv
  audio/wp_flump_explo-01.wv
  audio/wp_flump_explo-02.wv
  audio/wp_flump_explo-03.wv
  audio/wp_flump_launch-01.wv
  audio/wp_flump_launch-02.wv
  audio/wp_flump_launch-03.wv
  audio/wp_gun_fire-01.wv
  audio/wp_gun_fire-02.wv
  audio/wp_gun_fire-03.wv
  audio/wp_hammer_hit-01.wv
  audio/wp_hammer_hit-02.wv
  audio/wp_hammer_hit-03.wv
  audio/wp_hammer_swing-01.wv
  audio/wp_hammer_swing-02.wv
  audio/wp_hammer_swing-03.wv
  audio/wp_laser_bnce-01.wv
  audio/wp_laser_bnce-02.wv
  audio/wp_laser_bnce-03.wv
  audio/wp_laser_fire-01.wv
  audio/wp_laser_fire-02.wv
  audio/wp_laser_fire-03.wv
  audio/wp_ninja_attack-01.wv
  audio/wp_ninja_attack-02.wv
  audio/wp_ninja_attack-03.wv
  audio/wp_ninja_attack-04.wv
  audio/wp_ninja_hit-01.wv
  audio/wp_ninja_hit-02.wv
  audio/wp_ninja_hit-03.wv
  audio/wp_ninja_hit-04.wv
  audio/wp_noammo-01.wv
  audio/wp_noammo-02.wv
  audio/wp_noammo-03.wv
  audio/wp_noammo-04.wv
  audio/wp_noammo-05.wv
  audio/wp_shotty_fire-01.wv
  audio/wp_shotty_fire-02.wv
  audio/wp_shotty_fire-03.wv
  audio/wp_switch-01.wv
  audio/wp_switch-02.wv
  audio/wp_switch-03.wv
  autoexec_server.cfg
  background_noise.png
  blob.png
  censorlist.txt
  communityicons/none.png
  countryflags/AD.png
  countryflags/AE.png
  countryflags/AF.png
  countryflags/AG.png
  countryflags/AI.png
  countryflags/AL.png
  countryflags/AM.png
  countryflags/AO.png
  countryflags/AQ.png
  countryflags/AR.png
  countryflags/AS.png
  countryflags/AT.png
  countryflags/AU.png
  countryflags/AW.png
  countryflags/AX.png
  countryflags/AZ.png
  countryflags/BA.png
  countryflags/BB.png
  countryflags/BD.png
  countryflags/BE.png
  countryflags/BF.png
  countryflags/BG.png
  countryflags/BH.png
  countryflags/BI.png
  countryflags/BJ.png
  countryflags/BL.png
  countryflags/BM.png
  countryflags/BN.png
  countryflags/BO.png
  countryflags/BR.png
  countryflags/BS.png
  countryflags/BT.png
  countryflags/BW.png
  countryflags/BY.png
  countryflags/BZ.png
  countryflags/CA.png
  countryflags/CC.png
  countryflags/CD.png
  countryflags/CF.png
  countryflags/CG.png
  countryflags/CH.png
  countryflags/CI.png
  countryflags/CK.png
  countryflags/CL.png
  countryflags/CM.png
  countryflags/CN.png
  countryflags/CO.png
  countryflags/CR.png
  countryflags/CU.png
  countryflags/CV.png
  countryflags/CW.png
  countryflags/CX.png
  countryflags/CY.png
  countryflags/CZ.png
  countryflags/DE.png
  countryflags/DJ.png
  countryflags/DK.png
  countryflags/DM.png
  countryflags/DO.png
  countryflags/DZ.png
  countryflags/EC.png
  countryflags/EE.png
  countryflags/EG.png
  countryflags/EH.png
  countryflags/ER.png
  countryflags/ES-CT.png
  countryflags/ES-GA.png
  countryflags/ES.png
  countryflags/ET.png
  countryflags/EU.png
  countryflags/FI.png
  countryflags/FJ.png
  countryflags/FK.png
  countryflags/FM.png
  countryflags/FO.png
  countryflags/FR.png
  countryflags/GA.png
  countryflags/GB-ENG.png
  countryflags/GB-NIR.png
  countryflags/GB-SCT.png
  countryflags/GB-WLS.png
  countryflags/GB.png
  countryflags/GD.png
  countryflags/GE.png
  countryflags/GF.png
  countryflags/GG.png
  countryflags/GH.png
  countryflags/GI.png
  countryflags/GL.png
  countryflags/GM.png
  countryflags/GN.png
  countryflags/GP.png
  countryflags/GQ.png
  countryflags/GR.png
  countryflags/GS.png
  countryflags/GT.png
  countryflags/GU.png
  countryflags/GW.png
  countryflags/GY.png
  countryflags/HK.png
  countryflags/HN.png
  countryflags/HR.png
  countryflags/HT.png
  countryflags/HU.png
  countryflags/ID.png
  countryflags/IE.png
  countryflags/IL.png
  countryflags/IM.png
  countryflags/IN.png
  countryflags/IO.png
  countryflags/IQ.png
  countryflags/IR.png
  countryflags/IS.png
  countryflags/IT.png
  countryflags/JE.png
  countryflags/JM.png
  countryflags/JO.png
  countryflags/JP.png
  countryflags/KE.png
  countryflags/KG.png
  countryflags/KH.png
  countryflags/KI.png
  countryflags/KM.png
  countryflags/KN.png
  countryflags/KP.png
  countryflags/KR.png
  countryflags/KW.png
  countryflags/KY.png
  countryflags/KZ.png
  countryflags/LA.png
  countryflags/LB.png
  countryflags/LC.png
  countryflags/LI.png
  countryflags/LK.png
  countryflags/LR.png
  countryflags/LS.png
  countryflags/LT.png
  countryflags/LU.png
  countryflags/LV.png
  countryflags/LY.png
  countryflags/MA.png
  countryflags/MC.png
  countryflags/MD.png
  countryflags/ME.png
  countryflags/MF.png
  countryflags/MG.png
  countryflags/MH.png
  countryflags/MK.png
  countryflags/ML.png
  countryflags/MM.png
  countryflags/MN.png
  countryflags/MO.png
  countryflags/MP.png
  countryflags/MQ.png
  countryflags/MR.png
  countryflags/MS.png
  countryflags/MT.png
  countryflags/MU.png
  countryflags/MV.png
  countryflags/MW.png
  countryflags/MX.png
  countryflags/MY.png
  countryflags/MZ.png
  countryflags/NA.png
  countryflags/NC.png
  countryflags/NE.png
  countryflags/NF.png
  countryflags/NG.png
  countryflags/NI.png
  countryflags/NL.png
  countryflags/NO.png
  countryflags/NP.png
  countryflags/NR.png
  countryflags/NU.png
  countryflags/NZ.png
  countryflags/OM.png
  countryflags/PA.png
  countryflags/PE.png
  countryflags/PF.png
  countryflags/PG.png
  countryflags/PH.png
  countryflags/PK.png
  countryflags/PL.png
  countryflags/PM.png
  countryflags/PN.png
  countryflags/PR.png
  countryflags/PS.png
  countryflags/PT.png
  countryflags/PW.png
  countryflags/PY.png
  countryflags/QA.png
  countryflags/RE.png
  countryflags/RO.png
  countryflags/RS.png
  countryflags/RU.png
  countryflags/RW.png
  countryflags/SA.png
  countryflags/SB.png
  countryflags/SC.png
  countryflags/SD.png
  countryflags/SE.png
  countryflags/SG.png
  countryflags/SH.png
  countryflags/SI.png
  countryflags/SK.png
  countryflags/SL.png
  countryflags/SM.png
  countryflags/SN.png
  countryflags/SO.png
  countryflags/SR.png
  countryflags/SS.png
  countryflags/ST.png
  countryflags/SV.png
  countryflags/SX.png
  countryflags/SY.png
  countryflags/SZ.png
  countryflags/TC.png
  countryflags/TD.png
  countryflags/TF.png
  countryflags/TG.png
  countryflags/TH.png
  countryflags/TJ.png
  countryflags/TK.png
  countryflags/TL.png
  countryflags/TM.png
  countryflags/TN.png
  countryflags/TO.png
  countryflags/TR.png
  countryflags/TT.png
  countryflags/TV.png
  countryflags/TW.png
  countryflags/TZ.png
  countryflags/UA.png
  countryflags/UG.png
  countryflags/US.png
  countryflags/UY.png
  countryflags/UZ.png
  countryflags/VA.png
  countryflags/VC.png
  countryflags/VE.png
  countryflags/VG.png
  countryflags/VI.png
  countryflags/VN.png
  countryflags/VU.png
  countryflags/WF.png
  countryflags/WS.png
  countryflags/YE.png
  countryflags/ZA.png
  countryflags/ZM.png
  countryflags/ZW.png
  countryflags/default.png
  countryflags/index.txt
  deadtee.png
  debug_font.png
  editor/audio_source.png
  editor/automap/basic_freeze.rules
  editor/automap/ddmax_freeze.rules
  editor/automap/ddnet_grass.rules
  editor/automap/ddnet_tiles.rules
  editor/automap/ddnet_walls.rules
  editor/automap/desert_main.rules
  editor/automap/fadeout.rules
  editor/automap/generic_clear.rules
  editor/automap/generic_unhookable.rules
  editor/automap/generic_unhookable_0.7.rules
  editor/automap/grass_main.rules
  editor/automap/jungle_main.rules
  editor/automap/jungle_midground.rules
  editor/automap/round_tiles.rules
  editor/automap/water.rules
  editor/automap/winter_main.rules
  editor/checker.png
  editor/cursor.png
  editor/cursor_resize.png
  editor/cursor_text.png
  editor/entities/DDNet.png
  editor/entities/F-DDrace.png
  editor/entities/FNG.png
  editor/entities/Race.png
  editor/entities/Vanilla.png
  editor/entities/blockworlds.png
  editor/entities_clear/blockworlds.png
  editor/entities_clear/ddnet.png
  editor/entities_clear/ddrace.png
  editor/entities_clear/f-ddrace.png
  editor/entities_clear/fng.png
  editor/entities_clear/race.png
  editor/entities_clear/vanilla.png
  editor/front.png
  editor/speed_arrow.png
  editor/speed_arrow_array.png
  editor/speedup.png
  editor/switch.png
  editor/tele.png
  editor/tune.png
  emoticons.png
  extras.png
  fonts/DejaVuSans.ttf
  fonts/GlowSansJ-Compressed-Book.otf
  fonts/NotoEmoji-Regular.ttf
  fonts/NotoSansMath-Regular.ttf
  fonts/NotoSansSymbols-Regular.ttf
  fonts/NotoSansSymbols2-Regular.ttf
  fonts/Phosphor/LICENSE.txt
  fonts/Phosphor/Phosphor-Bold.ttf
  fonts/Phosphor/Phosphor-Fill.ttf
  fonts/Phosphor/Phosphor-Light.ttf
  fonts/Phosphor/Phosphor-Regular.ttf
  fonts/SourceHanSans.ttc
  "fonts/霞鹜文楷/LXGWWenKai-Medium.ttf"
  "fonts/霞鹜文楷/OFL.txt"
  fonts/fonts_store/font_catalog.json
  fonts/index.json
  game.png
  gui_buttons.png
  gui_cursor.png
  gui_icons.png
  gui_logo.png
  hud.png
  "input overlay-Bongo/LICENSE.txt"
  "input overlay-Bongo/desk.png"
  "input overlay-Zac/mouse-no-movement.json"
  "input overlay-Zac/mouse.json"
  "input overlay-Zac/mouse.png"
  "input overlay-Zac/wasd.json"
  "input overlay-Zac/wasd.png"
  "input overlay-Zac/参数.txt"
  input_overlay.json
  languages/arabic.txt
  languages/azerbaijani.txt
  languages/belarusian.txt
  languages/bosnian.txt
  languages/brazilian_portuguese.txt
  languages/bulgarian.txt
  languages/catalan.txt
  languages/chuvash.txt
  languages/czech.txt
  languages/danish.txt
  languages/dutch.txt
  languages/esperanto.txt
  languages/estonian.txt
  languages/finnish.txt
  languages/french.txt
  languages/galician.txt
  languages/german.txt
  languages/greek.txt
  languages/hungarian.txt
  languages/index.txt
  languages/italian.txt
  languages/japanese.txt
  languages/korean.txt
  languages/kyrgyz.txt
  languages/license.txt
  languages/norwegian.txt
  languages/persian.txt
  languages/polish.txt
  languages/portuguese.txt
  languages/romanian.txt
  languages/russian.txt
  languages/serbian.txt
  languages/serbian_cyrillic.txt
  languages/simplified_chinese.txt
  languages/slovak.txt
  languages/spanish.txt
  languages/swedish.txt
  languages/traditional_chinese.txt
  languages/turkish.txt
  languages/ukrainian.txt
  mapres/basic_freeze.png
  mapres/bg_cloud1.png
  mapres/bg_cloud2.png
  mapres/bg_cloud3.png
  mapres/ddmax_freeze.png
  mapres/ddnet_grass.png
  mapres/ddnet_start.png
  mapres/ddnet_tiles.png
  mapres/ddnet_walls.png
  mapres/desert_background.png
  mapres/desert_doodads.png
  mapres/desert_main.png
  mapres/desert_mountains.png
  mapres/desert_mountains2.png
  mapres/desert_mountains_new_background.png
  mapres/desert_mountains_new_foreground.png
  mapres/desert_sun.png
  mapres/easter_0.7.png
  mapres/entities.png
  mapres/fadeout.png
  mapres/font_teeworlds.png
  mapres/font_teeworlds_alt.png
  mapres/generic_clear.png
  mapres/generic_deathtiles.png
  mapres/generic_lamps.png
  mapres/generic_shadows_0.7.png
  mapres/generic_unhookable.png
  mapres/generic_unhookable_0.7.png
  mapres/grass_doodads.png
  mapres/grass_doodads_0.7.png
  mapres/grass_main.png
  mapres/grass_main_0.7.png
  mapres/jungle_background.png
  mapres/jungle_deathtiles.png
  mapres/jungle_doodads.png
  mapres/jungle_main.png
  mapres/jungle_midground.png
  mapres/jungle_unhookables.png
  mapres/light.png
  mapres/mixed_tiles.png
  mapres/moon.png
  mapres/mountains.png
  mapres/round_tiles.png
  mapres/snow.png
  mapres/snow_mountain.png
  mapres/stars.png
  mapres/sun.png
  mapres/water.png
  mapres/winter_doodads.png
  mapres/winter_main.png
  mapres/winter_main_0.7.png
  mapres/winter_mountains.png
  mapres/winter_mountains2.png
  mapres/winter_mountains3.png
  "maps/Gold Mine.map"
  maps/LearnToPlay.map
  "maps/Sunny Side Up.map"
  maps/Tsunami.map
  maps/Tutorial.map
  maps/coverage.map
  maps/ctf1.map
  maps/ctf2.map
  maps/ctf3.map
  maps/ctf4.map
  maps/ctf5.map
  maps/ctf6.map
  maps/ctf7.map
  maps/dm1.map
  maps/dm2.map
  maps/dm6.map
  maps/dm7.map
  maps/dm8.map
  maps/dm9.map
  maps/fall.map
  maps/license.txt
  maps/moonnight.map
  maps/sea.map
  "maps7/Gold Mine.map"
  maps7/LearnToPlay.map
  "maps7/Sunny Side Up.map"
  maps7/Tsunami.map
  maps7/Tutorial.map
  maps7/readme.txt
  menuimages/demos.png
  menuimages/editor.png
  menuimages/keyboard_0.png
  menuimages/keyboard_1.png
  menuimages/keyboard_2.png
  menuimages/keyboard_3.png
  menuimages/keyboard_4.png
  menuimages/keyboard_5.png
  menuimages/keyboard_6.png
  menuimages/keyboard_7.png
  menuimages/keyboard_8.png
  menuimages/keyboard_9.png
  menuimages/keyboard_a.png
  menuimages/keyboard_alt.png
  menuimages/keyboard_apostrophe.png
  menuimages/keyboard_arrow_down.png
  menuimages/keyboard_arrow_left.png
  menuimages/keyboard_arrow_right.png
  menuimages/keyboard_arrow_up.png
  menuimages/keyboard_b.png
  menuimages/keyboard_backspace.png
  menuimages/keyboard_bracket_close.png
  menuimages/keyboard_bracket_open.png
  menuimages/keyboard_c.png
  menuimages/keyboard_capslock.png
  menuimages/keyboard_comma.png
  menuimages/keyboard_ctrl.png
  menuimages/keyboard_d.png
  menuimages/keyboard_delete.png
  menuimages/keyboard_e.png
  menuimages/keyboard_end.png
  menuimages/keyboard_equals.png
  menuimages/keyboard_escape.png
  menuimages/keyboard_f.png
  menuimages/keyboard_f1.png
  menuimages/keyboard_f10.png
  menuimages/keyboard_f11.png
  menuimages/keyboard_f12.png
  menuimages/keyboard_f2.png
  menuimages/keyboard_f3.png
  menuimages/keyboard_f4.png
  menuimages/keyboard_f5.png
  menuimages/keyboard_f6.png
  menuimages/keyboard_f7.png
  menuimages/keyboard_f8.png
  menuimages/keyboard_f9.png
  menuimages/keyboard_g.png
  menuimages/keyboard_h.png
  menuimages/keyboard_home.png
  menuimages/keyboard_i.png
  menuimages/keyboard_insert.png
  menuimages/keyboard_j.png
  menuimages/keyboard_k.png
  menuimages/keyboard_l.png
  menuimages/keyboard_m.png
  menuimages/keyboard_minus.png
  menuimages/keyboard_n.png
  menuimages/keyboard_numlock.png
  menuimages/keyboard_numpad_enter.png
  menuimages/keyboard_numpad_plus.png
  menuimages/keyboard_o.png
  menuimages/keyboard_page_down.png
  menuimages/keyboard_page_up.png
  menuimages/keyboard_p.png
  menuimages/keyboard_pause.png
  menuimages/keyboard_period.png
  menuimages/keyboard_plus.png
  menuimages/keyboard_printscreen.png
  menuimages/keyboard_q.png
  menuimages/keyboard_r.png
  menuimages/keyboard_return.png
  menuimages/keyboard_s.png
  menuimages/keyboard_scroll_lock.png
  menuimages/keyboard_semicolon.png
  menuimages/keyboard_shift.png
  menuimages/keyboard_slash_back.png
  menuimages/keyboard_slash_forward.png
  menuimages/keyboard_space.png
  menuimages/keyboard_t.png
  menuimages/keyboard_tab.png
  menuimages/keyboard_tilde.png
  menuimages/keyboard_u.png
  menuimages/keyboard_v.png
  menuimages/keyboard_w.png
  menuimages/keyboard_win.png
  menuimages/keyboard_x.png
  menuimages/keyboard_y.png
  menuimages/keyboard_z.png
  menuimages/local_server.png
  menuimages/mouse_horizontal.png
  menuimages/mouse_left.png
  menuimages/mouse_right.png
  menuimages/mouse_scroll.png
  menuimages/mouse_scroll_down.png
  menuimages/mouse_scroll_up.png
  menuimages/mouse_side_back.png
  menuimages/mouse_side_forward.png
  menuimages/play_game.png
  menuimages/settings.png
  particles.png
  qmclient/water_hammer.png
  qmclient/water_hook.png
  qmclient/builtinscripts/sayemoticon.chai
  qmclient/friendlinks/ddnet.webp
  qmclient/friendlinks/ddrace.webp
  qmclient/friendlinks/ddstats.webp
  qmclient/friendlinks/kexusama.webp
  qmclient/friendlinks/qmclient.webp
  qmclient/friendlinks/shengyan.webp
  qmclient/friendlinks/teedata.webp
  qmclient/chat_emojis/agree.webp
  qmclient/chat_emojis/angry.webp
  qmclient/chat_emojis/awkward.webp
  qmclient/chat_emojis/cute.webp
  qmclient/chat_emojis/dead.webp
  qmclient/chat_emojis/hehe.webp
  qmclient/chat_emojis/insult.webp
  qmclient/chat_emojis/kneel.webp
  qmclient/chat_emojis/love.webp
  qmclient/chat_emojis/no.webp
  qmclient/chat_emojis/oppose.webp
  qmclient/chat_emojis/question.webp
  qmclient/chat_emojis/shocked.webp
  qmclient/chat_emojis/smell.webp
  qmclient/chat_emojis/support.webp
  qmclient/chat_emojis/surrender.webp
  qmclient/developer_badge.png
  qmclient/gui_logo.png
  qmclient/search_logo.png
  qmclient/search_logo_signed.png
  qmclient/search_logo_silver_ear.png
  qmclient/map_difficulty.sql
  qmclient/title_badges/logo_sdf.png
  qmclient/ui/bind_keycaps.png
  qmclient/ui/password_icon_bold.png
  qmclient/ui/password_icon_light.png
  qmclient/ui/password_icon_regular.png
  qmclient/ui/chevron_swap_bold.png
  qmclient/ui/chevron_swap_light.png
  qmclient/ui/chevron_swap_regular.png
  qmclient/ui/clear_undo_swap_bold.png
  qmclient/ui/clear_undo_swap_light.png
  qmclient/ui/clear_undo_swap_regular.png
  qmclient/ui/play_pause_swap_bold.png
  qmclient/ui/play_pause_swap_light.png
  qmclient/ui/play_pause_swap_regular.png
  qmclient/ui/play_stop_swap_bold.png
  qmclient/ui/play_stop_swap_light.png
  qmclient/ui/play_stop_swap_regular.png
  qmclient/ui/star_favorite_swap_bold.png
  qmclient/ui/star_favorite_swap_light.png
  qmclient/ui/star_favorite_swap_regular.png
  qmclient/ui/plus_minus_swap_bold.png
  qmclient/ui/plus_minus_swap_light.png
  qmclient/ui/plus_minus_swap_regular.png
  race_flag.png
  shader/gaussian_blur.frag
  shader/gaussian_blur.vert
  shader/materialgrid.vert
  shader/media_island_sdf.frag
  shader/media_island_sdf.vert
  shader/rounded_rect_sdf.frag
  shader/rounded_rect_sdf.vert
  shader/procedural_entities.frag
  shader/procedural_entities.vert
  shader/procedural_ring.frag
  shader/procedural_ring.vert
  shader/pipeline.frag
  shader/pipeline.vert
  shader/prim.frag
  shader/prim.vert
  shader/prim3d_lit.frag
  shader/prim3d_lit.vert
  shader/primex.frag
  shader/primex.vert
  shader/quad.frag
  shader/quad.vert
  shader/spritelayers.frag
  shader/spritelayers.vert
  shader/spritemulti.frag
  shader/spritemulti.vert
  shader/text.frag
  shader/text.vert
  shader/tile.frag
  shader/tile.vert
  shader/tile_border.frag
  shader/tile_border.vert
  shader/vulkan/gaussian_blur.frag
  shader/vulkan/gaussian_blur.vert
  shader/vulkan/materialgrid.vert
  shader/vulkan/media_island_sdf.frag
  shader/vulkan/media_island_sdf.vert
  shader/vulkan/rounded_rect_sdf.frag
  shader/vulkan/rounded_rect_sdf.vert
  shader/vulkan/procedural_entities.frag
  shader/vulkan/procedural_entities.vert
  shader/vulkan/procedural_ring.frag
  shader/vulkan/procedural_ring.vert
  shader/vulkan/prim.frag
  shader/vulkan/prim.vert
  shader/vulkan/prim3d.frag
  shader/vulkan/prim3d.vert
  shader/vulkan/prim3d_lit.frag
  shader/vulkan/prim3d_lit.vert
  shader/vulkan/primex.frag
  shader/vulkan/primex.vert
  shader/vulkan/quad.frag
  shader/vulkan/quad.vert
  shader/vulkan/spritelayers.frag
  shader/vulkan/spritelayers.vert
  shader/vulkan/spritemulti.frag
  shader/vulkan/spritemulti.vert
  shader/vulkan/text.frag
  shader/vulkan/text.vert
  shader/vulkan/text_outline.frag
  shader/vulkan/text_outline.vert
  shader/vulkan/text_stream.vert
  shader/vulkan/tile.frag
  shader/vulkan/tile.vert
  shader/vulkan/tile_border.frag
  shader/vulkan/tile_border.vert
  skins/PaladiN.png
  skins/Vaporeon.png
  skins/antiantey.png
  skins/beast.png
  skins/blacktee.png
  skins/bluekitty.png
  skins/bluestripe.png
  skins/bomb.png
  skins/brownbear.png
  skins/cammo.png
  skins/cammostripes.png
  skins/chinese_by_whis.png
  skins/coala.png
  skins/coala_bluekitty.png
  skins/coala_bluestripe.png
  skins/coala_cammo.png
  skins/coala_cammostripes.png
  skins/coala_default.png
  skins/coala_limekitty.png
  skins/coala_pinky.png
  skins/coala_redbopp.png
  skins/coala_redstripe.png
  skins/coala_saddo.png
  skins/coala_toptri.png
  skins/coala_twinbop.png
  skins/coala_twintri.png
  skins/coala_warpaint.png
  skins/coala_x_ninja.png
  skins/default.png
  skins/demonlimekitty.png
  skins/dino.png
  skins/dragon.png
  skins/evil.png
  skins/evilwolfe.png
  skins/ghost.png
  skins/ghostjtj.png
  skins/giraffe.png
  skins/glow_mermyfox.png
  skins/greensward.png
  skins/greyfox.png
  skins/greyfox_2.png
  skins/hammie-chew.png
  skins/hammie-whis.png
  skins/jeet.png
  skins/kintaro_2.png
  skins/kitty_bluestripe.png
  skins/kitty_brownbear.png
  skins/kitty_cammo.png
  skins/kitty_cammostripes.png
  skins/kitty_coala.png
  skins/kitty_default.png
  skins/kitty_pinky.png
  skins/kitty_redbopp.png
  skins/kitty_redstripe.png
  skins/kitty_saddo.png
  skins/kitty_toptri.png
  skins/kitty_twinbop.png
  skins/kitty_twintri.png
  skins/kitty_warpaint.png
  skins/kitty_x_ninja.png
  skins/license.txt
  skins/limekitty.png
  skins/mermydon-coala.png
  skins/mermydon.png
  skins/mouse.png
  skins/musmann.png
  skins/nanami.png
  skins/nanas.png
  skins/nersif.png
  skins/oldman.png
  skins/oldschool.png
  skins/penguin.png
  skins/pinky.png
  skins/random.png
  skins/redbopp.png
  skins/redstripe.png
  skins/saddo.png
  skins/santa_bluekitty.png
  skins/santa_bluestripe.png
  skins/santa_brownbear.png
  skins/santa_cammo.png
  skins/santa_cammostripes.png
  skins/santa_coala.png
  skins/santa_default.png
  skins/santa_limekitty.png
  skins/santa_pinky.png
  skins/santa_redbopp.png
  skins/santa_redstripe.png
  skins/santa_saddo.png
  skins/santa_toptri.png
  skins/santa_twinbop.png
  skins/santa_twintri.png
  skins/santa_warpaint.png
  skins/teerasta.png
  skins/toptri.png
  skins/tuzi.png
  skins/twinbop.png
  skins/twintri.png
  skins/vaporeon_acqua.png
  skins/veteran.png
  skins/voodoo_tee.png
  skins/warpaint.png
  skins/wartee.png
  skins/whis.png
  skins/x_ninja.png
  skins/x_spec.png
  skins7/beaver.json
  skins7/bluekitty.json
  skins7/bluestripe.json
  skins7/body/bat.png
  skins7/body/bear.png
  skins7/body/beaver.png
  skins7/body/dog.png
  skins7/body/force.png
  skins7/body/fox.png
  skins7/body/greensward.png
  skins7/body/hippo.png
  skins7/body/kitty.png
  skins7/body/koala.png
  skins7/body/monkey.png
  skins7/body/mouse.png
  skins7/body/piglet.png
  skins7/body/raccoon.png
  skins7/body/spiky.png
  skins7/body/standard.png
  skins7/body/x_ninja.png
  skins7/bot.png
  skins7/brownbear.json
  skins7/bumbler.json
  skins7/cammo.json
  skins7/cammostripes.json
  skins7/cavebat.json
  skins7/decoration/hair.png
  skins7/decoration/twinbopp.png
  skins7/decoration/twinmello.png
  skins7/decoration/twinpen.png
  skins7/decoration/unibop.png
  skins7/decoration/unimelo.png
  skins7/decoration/unipento.png
  skins7/default.json
  skins7/eyes/colorable.png
  skins7/eyes/negative.png
  skins7/eyes/standard.png
  skins7/eyes/standardreal.png
  skins7/eyes/x_ninja.png
  skins7/feet/standard.png
  skins7/force.json
  skins7/fox.json
  skins7/greensward.json
  skins7/greycoon.json
  skins7/greyfox.json
  skins7/hands/standard.png
  skins7/hippo.json
  skins7/koala.json
  skins7/limedog.json
  skins7/limekitty.json
  skins7/marking/bear.png
  skins7/marking/belly1.png
  skins7/marking/belly2.png
  skins7/marking/blush.png
  skins7/marking/bug.png
  skins7/marking/cammo1.png
  skins7/marking/cammo2.png
  skins7/marking/cammostripes.png
  skins7/marking/coonfluff.png
  skins7/marking/donny.png
  skins7/marking/downdony.png
  skins7/marking/duodonny.png
  skins7/marking/fox.png
  skins7/marking/hipbel.png
  skins7/marking/lowcross.png
  skins7/marking/lowpaint.png
  skins7/marking/marksman.png
  skins7/marking/mice.png
  skins7/marking/mixture1.png
  skins7/marking/mixture2.png
  skins7/marking/monkey.png
  skins7/marking/panda1.png
  skins7/marking/panda2.png
  skins7/marking/purelove.png
  skins7/marking/saddo.png
  skins7/marking/setisu.png
  skins7/marking/sidemarks.png
  skins7/marking/singu.png
  skins7/marking/stripe.png
  skins7/marking/striped.png
  skins7/marking/stripes.png
  skins7/marking/stripes2.png
  skins7/marking/thunder.png
  skins7/marking/tiger1.png
  skins7/marking/tiger2.png
  skins7/marking/toptri.png
  skins7/marking/triangular.png
  skins7/marking/tricircular.png
  skins7/marking/tripledon.png
  skins7/marking/tritri.png
  skins7/marking/twinbelly.png
  skins7/marking/twincross.png
  skins7/marking/twintri.png
  skins7/marking/uppy.png
  skins7/marking/warpaint.png
  skins7/marking/warstripes.png
  skins7/marking/whisker.png
  skins7/marking/wildpaint.png
  skins7/marking/wildpatch.png
  skins7/marking/yinyang.png
  skins7/monkey.json
  skins7/paintgre.json
  skins7/pandabear.json
  skins7/panther.json
  skins7/pento.json
  skins7/piggy.json
  skins7/pinky.json
  skins7/raccoon.json
  skins7/redbopp.json
  skins7/redstripe.json
  skins7/saddo.json
  skins7/setisu.json
  skins7/snowti.json
  skins7/spiky.json
  skins7/swardy.json
  skins7/tiger.json
  skins7/tooxy.json
  skins7/toptri.json
  skins7/twinbop.json
  skins7/twintri.json
  skins7/warmouse.json
  skins7/warpaint.json
  skins7/x_ninja.json
  skins7/xmas_hat.png
  strong_weak.png
  themes/autumn_day.map
  themes/autumn_night.map
  themes/heavens_day.map
  themes/heavens_night.map
  themes/jungle_day.map
  themes/jungle_night.map
  themes/newyear.map
  themes/winter_day.map
  themes/winter_night.map
  touch_controls.json
  wiki/ddnet/english/binds.md
  wiki/ddnet/english/settings-and-commands.md
  wiki/ddnet/simplified_chinese/binds.md
  wiki/ddnet/simplified_chinese/settings-and-commands.md
  wordlist.txt
)

set_glob(DATA GLOB_RECURSE "cfg;chai;frag;html;json;map;md;mp3;opus;otf;OTF;png;rules;sql;ttc;TTC;ttf;TTF;txt;vert;webp;wv" data ${EXPECTED_DATA})

########################################################################
# COPY DATA AND SHARED LIBS
########################################################################

foreach(datafile ${DATA})
  file(RELATIVE_PATH OUT ${PROJECT_SOURCE_DIR}/data ${datafile})
  get_filename_component(DESTINATION data/${OUT} PATH)
  file(MAKE_DIRECTORY ${DESTINATION})
  file(COPY ${datafile} DESTINATION ${DESTINATION})
endforeach()

if(DATA)
  # Keep the whole runtime data directory in sync with the build directory on every build.
  # This custom target has no OUTPUT, so it always runs when game-client is built.
  set(SYNC_RUNTIME_DATA_COMMANDS
    COMMAND ${CMAKE_COMMAND} -E make_directory "${PROJECT_BINARY_DIR}"
    COMMAND ${CMAKE_COMMAND} -E copy_directory "${PROJECT_SOURCE_DIR}/data" "${PROJECT_BINARY_DIR}/data"
  )
  add_custom_target(sync_runtime_data
    ${SYNC_RUNTIME_DATA_COMMANDS}
    COMMENT "Sync data directory to build directory"
  )
endif()
set(COPY_FILES
  ${CURL_COPY_FILES}
  ${FREETYPE_COPY_FILES}
  ${OPUSFILE_COPY_FILES}
  ${PNG_COPY_FILES}
  ${SDL3_COPY_FILES}
  ${SQLite3_COPY_FILES}
  ${FFMPEG_COPY_FILES}
  ${WAVPACK_COPY_FILES}
  ${WEBSOCKETS_COPY_FILES}
  ${DISCORDSDK_COPY_FILES}
  ${VULKAN_COPY_FILES}
  ${WebP_COPY_FILES}
  ${CRASHDUMP_COPY_FILES}
  ${SSP_COPY_FILES}
)
file(COPY ${COPY_FILES} DESTINATION .)

set(QM_MSVC_RUNTIME_DLL_NAMES)
if(TARGET_OS STREQUAL "windows" AND MSVC AND QM_BUNDLE_MSVC_RUNTIME)
  set(QM_MSVC_RUNTIME_ARCH "x64")
  if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
    set(QM_MSVC_RUNTIME_ARCH "arm64")
  elseif(TARGET_BITS EQUAL 32)
    set(QM_MSVC_RUNTIME_ARCH "x86")
  endif()
  set(QM_MSVC_RUNTIME_DLL_NAMES vcruntime140.dll msvcp140.dll)
  if(NOT TARGET_BITS EQUAL 32)
    list(APPEND QM_MSVC_RUNTIME_DLL_NAMES vcruntime140_1.dll)
  endif()

  file(TO_CMAKE_PATH "${CMAKE_CXX_COMPILER}" QM_MSVC_COMPILER_PATH)
  string(REGEX REPLACE "/Tools/MSVC/[^/]+/bin/.*$" "/Redist/MSVC" QM_MSVC_REDIST_ROOT "${QM_MSVC_COMPILER_PATH}")
  set(QM_MSVC_REDIST_DIRS)
  if(QM_MSVC_REDIST_ROOT)
    file(GLOB QM_MSVC_REDIST_DIRS
      "${QM_MSVC_REDIST_ROOT}/${CMAKE_CXX_COMPILER_VERSION}/${QM_MSVC_RUNTIME_ARCH}/Microsoft.VC*.CRT")
  endif()
  if(NOT QM_MSVC_REDIST_DIRS AND DEFINED ENV{VCToolsRedistDir})
    file(TO_CMAKE_PATH "$ENV{VCToolsRedistDir}" QM_MSVC_REDIST_ENV)
    file(GLOB QM_MSVC_REDIST_DIRS
      "${QM_MSVC_REDIST_ENV}/${QM_MSVC_RUNTIME_ARCH}/Microsoft.VC*.CRT")
  endif()
  if(NOT QM_MSVC_REDIST_DIRS AND QM_MSVC_REDIST_ROOT)
    file(GLOB QM_MSVC_REDIST_DIRS
      "${QM_MSVC_REDIST_ROOT}/*/${QM_MSVC_RUNTIME_ARCH}/Microsoft.VC*.CRT")
    list(SORT QM_MSVC_REDIST_DIRS COMPARE NATURAL ORDER DESCENDING)
  endif()

  set(QM_MSVC_RUNTIME_DIR)
  foreach(qm_msvc_redist_dir ${QM_MSVC_REDIST_DIRS})
    set(qm_msvc_runtime_complete TRUE)
    foreach(qm_msvc_runtime_name ${QM_MSVC_RUNTIME_DLL_NAMES})
      if(NOT EXISTS "${qm_msvc_redist_dir}/${qm_msvc_runtime_name}")
        set(qm_msvc_runtime_complete FALSE)
      endif()
    endforeach()
    if(qm_msvc_runtime_complete)
      set(QM_MSVC_RUNTIME_DIR "${qm_msvc_redist_dir}")
      break()
    endif()
  endforeach()
  if(NOT QM_MSVC_RUNTIME_DIR)
    message(FATAL_ERROR
      "QM_BUNDLE_MSVC_RUNTIME is ON but the MSVC redistributable DLLs were not found. "
      "Install the Visual C++ Redistributable files in the Visual Studio VC/Redist tree, "
      "or configure with -DQM_BUNDLE_MSVC_RUNTIME=OFF.")
  endif()
  foreach(qm_msvc_runtime_name ${QM_MSVC_RUNTIME_DLL_NAMES})
    file(COPY "${QM_MSVC_RUNTIME_DIR}/${qm_msvc_runtime_name}" DESTINATION "${PROJECT_BINARY_DIR}")
  endforeach()
endif()

set(COPY_DIRS ${SDL3_COPY_DIRS})
file(COPY ${COPY_DIRS} DESTINATION .)

########################################################################
# CODE GENERATION
########################################################################

function(generate_source output_file script_parameter)
  add_custom_command(OUTPUT ${output_file}
    COMMAND ${Python3_EXECUTABLE} datasrc/compile.py ${script_parameter}
      > "${PROJECT_BINARY_DIR}/${output_file}"
    DEPENDS
      datasrc/compile.py
      datasrc/content.py
      datasrc/datatypes.py
      datasrc/network.py
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  )
endfunction()

function(generate_source7 output_file script_parameter)
  add_custom_command(OUTPUT ${output_file}
    COMMAND ${Python3_EXECUTABLE} -m datasrc.seven.compile ${script_parameter}
      > "${PROJECT_BINARY_DIR}/${output_file}"
    DEPENDS
      datasrc/seven/compile.py
      datasrc/seven/content.py
      datasrc/seven/datatypes.py
      datasrc/seven/network.py
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  )
endfunction()

function(generate_maps output_file script_parameter)
  add_custom_command(OUTPUT ${output_file}
    COMMAND ${Python3_EXECUTABLE} datasrc/crosscompile.py ${script_parameter}
      > "${PROJECT_BINARY_DIR}/${output_file}"
    DEPENDS
      datasrc/crosscompile.py
      datasrc/compile.py
      datasrc/content.py
      datasrc/datatypes.py
      datasrc/network.py
      datasrc/seven/compile.py
      datasrc/seven/content.py
      datasrc/seven/datatypes.py
      datasrc/seven/network.py
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  )
endfunction()

file(MAKE_DIRECTORY "${PROJECT_BINARY_DIR}/src/generated/")
execute_process(COMMAND git rev-parse --git-dir
  ERROR_QUIET
  WORKING_DIRECTORY "${PROJECT_SOURCE_DIR}"
  OUTPUT_VARIABLE PROJECT_GIT_DIR
  OUTPUT_STRIP_TRAILING_WHITESPACE
  RESULT_VARIABLE PROJECT_GIT_DIR_ERROR
)
if(NOT PROJECT_GIT_DIR_ERROR)
  set(GIT_REVISION_EXTRA_DEPS
    ${PROJECT_GIT_DIR}/index
    ${PROJECT_GIT_DIR}/logs/HEAD
  )
endif()
add_custom_command(OUTPUT ${PROJECT_BINARY_DIR}/src/generated/git_revision.cpp
  COMMAND ${Python3_EXECUTABLE}
    scripts/git_revision.py
    > ${PROJECT_BINARY_DIR}/src/generated/git_revision.cpp
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  DEPENDS
    ${GIT_REVISION_EXTRA_DEPS}
    scripts/git_revision.py
)
generate_source("src/generated/client_data.cpp" "client_content_source")
generate_source("src/generated/client_data.h" "client_content_header")
generate_source("src/generated/data_types.h" "content_types_header")
generate_source("src/generated/protocol.cpp" "network_source")
generate_source("src/generated/protocol.h" "network_header")
generate_source("src/generated/server_data.cpp" "server_content_source")
generate_source("src/generated/server_data.h" "server_content_header")

add_custom_target(generate_content_types
  DEPENDS
    src/generated/data_types.h
)


generate_source7("src/generated/protocol7.cpp" "network_source")
generate_source7("src/generated/protocol7.h" "network_header")
generate_source7("src/generated/client_data7.cpp" "client_content_source")
generate_source7("src/generated/client_data7.h" "client_content_header")

generate_maps("src/generated/protocolglue.h" "map_header")
generate_maps("src/generated/protocolglue_generated.cpp" "map_source")

add_custom_target(generate_protocol
  DEPENDS
    src/generated/protocol.h
    src/generated/protocol7.h
    src/generated/protocolglue.h
)

add_custom_command(OUTPUT "src/generated/wordlist.h"
  COMMAND ${Python3_EXECUTABLE} scripts/wordlist.py > ${PROJECT_BINARY_DIR}/src/generated/wordlist.h
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  DEPENDS
    scripts/wordlist.py
)

########################################################################
# SHARED
########################################################################

# Sources
set_src(BASE GLOB_RECURSE src/base
  aio_buffer.h
  assert_handler_slot.h
  borrowed_allocator.h
  aio.cpp
  aio.h
  bezier.cpp
  bezier.h
  bytes.cpp
  bytes.h
  color.cpp
  color.h
  crashdump.cpp
  crashdump.h
  crash_output.h
  crash_output_windows.h
  crashdump_windows.h
  dbg.cpp
  dbg.h
  detect.h
  dynamic.h
  fs.cpp
  fs.h
  fs_path.h
  hash.cpp
  hash.h
  hash_bundled.cpp
  hash_ctxt.h
  hash_libtomcrypt.cpp
  hash_openssl.cpp
  io.cpp
  io.h
  io_read_all.h
  lock.h
  log.cpp
  log.h
  log_color.h
  logger.h
  logger_async.h
  math.h
  mem.cpp
  mem.h
  os_locale.h
  os.cpp
  os.h
  perf_timer.h
  rust.h
  secure.cpp
  secure.h
  sphore.cpp
  sphore.h
  str.cpp
  str.h
  system.cpp
  system.h
  thread.cpp
  thread.h
  thread_startup.h
  time.cpp
  time.h
  types.h
  unicode/confusables.cpp
  unicode/confusables.h
  unicode/confusables_data.cpp
  unicode/tolower.cpp
  unicode/tolower_data.cpp
  unicode/tolower_data.h
  vmath.h
  windows.cpp
  windows.h
  windows_io.h
  windows_logger.h
  windows_udp_receive.h
)
set_src(ENGINE_INTERFACE GLOB src/engine
  antibot.h
  client.h
  completion_signal.h
  config.h
  console.h
  demo.h
  discord.h
  editor.h
  engine.h
  favorites.h
  friends.h
  ghost.h
  graphics.cpp
  graphics.h
  http.cpp
  http.h
  http_response_validation.h
  image.h
  input.h
  job_policy.h
  kernel.h
  keys.h
  map.h
  message.h
  notifications.h
  rust.h
  server.h
  serverbrowser.h
  sound.h
  sqlite.h
  steam.h
  storage.h
  textrender.h
  updater.h
  uuid.h
  warning.h
)
set_src(ENGINE_SHARED GLOB_RECURSE src/engine/shared
  assertion_logger.cpp
  assertion_logger.h
  client_brand.h
  compression.cpp
  compression.h
  config.cpp
  config.h
  config_domains.h
  config_includes.h
  config_tags.cpp
  config_tags.h
  config_variables.h
  config_variables_qmclient.h
  config_variables_tclient.h
  qm_legacy_config.cpp
  qm_default_profile.h
  qm_crash_context.h
  qm_loading_frame_budget.h
  qm_join_watchdog.h
  qm_legacy_config.h
  qm_legacy_config_aliases.h
  qm_storage_layout.cpp
  qm_storage_layout.h
  console.cpp
  console.h
  csv.cpp
  csv.h
  datafile.cpp
  datafile.h
  demo.cpp
  demo.h
  demo_output.h
  econ.cpp
  econ.h
  engine.cpp
  fifo.cpp
  fifo.h
  filecollection.cpp
  filecollection.h
  global_uuid_manager.cpp
  host_lookup.cpp
  host_lookup.h
  http_curl.cpp
  http_curl.h
  http_url.h
  http_range.h
  http_response_headers.h
  http_response_buffer_budget.h
  http_request_completion.h
  http_emscripten.cpp
  http_emscripten.h
  huffman.cpp
  huffman.h
  jobs.cpp
  jobs.h
  json.cpp
  json.h
  jsonwriter.cpp
  jsonwriter.h
  kernel.cpp
  linereader.cpp
  linereader.h
  localization.h
  map.cpp
  map.h
  masterserver.cpp
  masterserver.h
  memheap.cpp
  memheap.h
  netban.cpp
  netban.h
  network.cpp
  network.h
  network_client.cpp
  network_conn.cpp
  network_console.cpp
  network_console_conn.cpp
  network_server.cpp
  network_stun.cpp
  packer.cpp
  packer.h
  protocol.h
  protocol7.h
  protocol_ex.cpp
  protocol_ex.h
  protocol_ex_msgs.h
  protocolglue.cpp
  protocolglue.h
  ringbuffer.cpp
  ringbuffer.h
  serverinfo.cpp
  serverinfo.h
  sixup_translate_snapshot.cpp
  snapshot.cpp
  snapshot.h
  storage.cpp
  stun.cpp
  stun.h
  teehistorian_ex.cpp
  teehistorian_ex.h
  teehistorian_ex_chunks.h
  translation_context.cpp
  translation_context.h
  uuid_manager.cpp
  uuid_manager.h
  video.cpp
  video.h
  websocket_client.h
  websocket_client_parse.cpp
  websocket_client_rust.cpp
  websocket_client_runtime.h
  websocket_native_state.h
  websockets.cpp
  websockets.h
)
set_src(ENGINE_EXTERNAL GLOB src/engine/external
  regex.cpp
  regex.h
  spt.cpp
  spt.h
  tinyexpr.cpp
  tinyexpr.h
)
# ChaiScript for tclient
file(GLOB_RECURSE ENGINE_EXTERNAL_CHAISCRIPT
  "${PROJECT_SOURCE_DIR}/src/engine/external/chaiscript/*.hpp"
)
list(APPEND ENGINE_EXTERNAL ${ENGINE_EXTERNAL_CHAISCRIPT})

set_src(ENGINE_GFX GLOB src/engine/gfx
  image.cpp
  image_loader.cpp
  image_loader.h
  image_manipulation.cpp
  frame_stream.h
  image_manipulation.h
  material.cpp
  material.h
  material_filter.h
  material_projection.h
  text_texture_upload.h
)
set_src(GAME_SHARED GLOB src/game
  alloc.h
  client_id_set.h
  collision.cpp
  collision.h
  gamecore.cpp
  gamecore.h
  layers.cpp
  layers.h
  localization.cpp
  localization.h
  map_settings.h
  mapbugs.cpp
  mapbugs.h
  mapbugs_list.h
  mapitems.cpp
  mapitems.h
  mapitems_ex.cpp
  mapitems_ex.h
  mapitems_ex_types.h
  penalty_sampling.h
  player_area_index.h
  prng.cpp
  prng.h
  qm_axiom_quad_collision.cpp
  qm_axiom_quad_collision.h
  race_state.h
  team_state.h
  teamscore.cpp
  teamscore.h
  tuning.h
  version.h
  voting.h
)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "src/game/version.h")

# A bit hacky, but these are needed to register all the UUIDs, even for stuff
# that doesn't link game.
set(ENGINE_UUID_SHARED
  src/generated/protocolglue_generated.cpp
  src/generated/protocolglue.h
  src/generated/protocol7.cpp
  src/generated/protocol7.h
  src/generated/protocol.cpp
  src/generated/protocol.h
  src/game/mapitems_ex.cpp
  src/game/mapitems_ex.h
  src/game/mapitems_ex_types.h
)
foreach(s ${GAME_SHARED})
  if(s MATCHES "mapitems_(ex.cpp|ex.h|ex_types.h)$")
    list(REMOVE_ITEM GAME_SHARED ${s})
  endif()
endforeach()
list(REMOVE_ITEM GAME_SHARED ${ENGINE_UUID_SHARED})
set(GAME_GENERATED_SHARED
  src/generated/git_revision.cpp
)
set(DEPS ${DEP_JSON} ${DEP_MD5})

# Libraries
if(NOT ZLIB_BUNDLED)
  set(SYSTEM_ZLIB_LIBRARIES ${ZLIB_LIBRARIES})
endif()
set(LIBS
  ${CRYPTO_LIBRARIES}
  ${CURL_LIBRARIES}
  ${SQLite3_LIBRARIES}
  ${WEBSOCKETS_LIBRARIES}
  ${SYSTEM_ZLIB_LIBRARIES}
  # Add Rust part of our code.
  rust_engine_shared
  ${PLATFORM_LIBS}
  # Add pthreads (on non-Windows) at the end, so that other libraries can depend
  # on it.
  ${CMAKE_THREAD_LIBS_INIT}
)

# Targets
add_library(engine-gfx EXCLUDE_FROM_ALL OBJECT ${ENGINE_GFX})
if(QMCLIENT_ENABLE_TRACY)
  # 埋点落点目标之一：engine-gfx（Vulkan 后端呈现区）。game-client 目标在后文创建，
  # 其布线在 game-client 创建处补齐（见 QMCLIENT_ENABLE_TRACY 块）。
  target_compile_definitions(engine-gfx PRIVATE QMCLIENT_TRACY_ENABLED)
  target_link_libraries(engine-gfx PRIVATE TracyClient)
endif()
target_include_directories(engine-gfx PRIVATE ${PNG_INCLUDE_DIRS})
if(WebP_FOUND)
  target_compile_definitions(engine-gfx PRIVATE CONF_WEBP)
  target_include_directories(engine-gfx PRIVATE ${WebP_INCLUDE_DIRS})
endif()
if(VIDEORECORDER AND FFMPEG_FOUND)
  target_include_directories(engine-gfx PRIVATE ${FFMPEG_INCLUDE_DIRS})
endif()
add_library(engine-shared EXCLUDE_FROM_ALL OBJECT ${ENGINE_EXTERNAL} ${ENGINE_INTERFACE} ${ENGINE_SHARED} ${ENGINE_UUID_SHARED} ${BASE})
add_library(game-shared EXCLUDE_FROM_ALL OBJECT ${GAME_SHARED} ${GAME_GENERATED_SHARED})
add_dependencies(engine-shared generate_protocol)
add_dependencies(game-shared generate_protocol)
add_dependencies(engine-gfx generate_content_types)
add_dependencies(game-shared generate_content_types)
list(APPEND TARGETS_OWN engine-gfx engine-shared game-shared)

if(DISCORD AND NOT DISCORD_DYNAMIC)
  add_library(discord-shared SHARED IMPORTED)
  set_target_properties(discord-shared PROPERTIES
    IMPORTED_LOCATION "${DISCORDSDK_LIBRARIES}"
    IMPORTED_IMPLIB "${DISCORDSDK_LIBRARIES}"
  )
endif()

########################################################################
# CLIENT
########################################################################

if(CLIENT)
  # Sources
  set_src(STEAMAPI_SRC GLOB_RECURSE src/steam
    steam_api_flat.h
    steam_api_stub.cpp
  )

  if(STEAM OR TARGET_OS STREQUAL "windows" OR TARGET_OS STREQUAL "mac")
    set(STEAMAPI_KIND SHARED)
  else()
    set(STEAMAPI_KIND STATIC)
  endif()
  set(TARGET_STEAMAPI steam_api)
  set(STEAMAPI_RUNTIME_FILE)
  set(STEAMAPI_RUNTIME_FILE_NAME)
  # 仓库内的官方运行时是 x64。其他 Windows 架构随包携带当前目标编译的 stub。
  if(TARGET_OS STREQUAL "windows" AND STEAM AND TARGET_CPU_ARCHITECTURE STREQUAL "x86_64")
    set(STEAMAPI_RUNTIME_FILE_NAME steam_api.dll)
    set(STEAMAPI_RUNTIME_FILE "${PROJECT_SOURCE_DIR}/${STEAMAPI_RUNTIME_FILE_NAME}")
    if(NOT EXISTS "${STEAMAPI_RUNTIME_FILE}")
      message(FATAL_ERROR "STEAM=ON on Windows requires the official ${STEAMAPI_RUNTIME_FILE_NAME} in the project root. The generated ${TARGET_STEAMAPI} target is only a stub for linking.")
    endif()
  endif()
  add_library(${TARGET_STEAMAPI} ${STEAMAPI_KIND} ${STEAMAPI_SRC})
  list(APPEND TARGETS_OWN ${TARGET_STEAMAPI})

  set_src(ENGINE_CLIENT GLOB_RECURSE src/engine/client
    backend/backend_base.cpp
    backend/backend_base.h
    backend/readback_image.h
    backend/screenshot_image.h
    backend/target_readback.h
    backend/opengl/render_target_create.h
    backend/opengl/render_target_state.h
    backend/graphics_backend_contract.cpp
    backend/graphics_backend_contract.h
    backend/material_indices.h
    backend/graphics_command_execution.h
    backend/graphics_stream_run.h
    backend/metal/metal_frame_state.cpp
    backend/metal/metal_frame_state.h
    backend/metal/metal_gpu_completion.h
    backend/metal/metal_render_target_state.cpp
    backend/metal/metal_render_target_state.h
    backend/metal/metal_types.h
    backend/glsl_shader_compiler.cpp
    backend/glsl_shader_compiler.h
    backend/null/backend_null.cpp
    backend/null/backend_null.h
    backend/opengl/backend_opengl.cpp
    backend/opengl/backend_opengl.h
    backend/opengl/buffer_data.h
    backend/opengl/backend_opengl3.cpp
    backend/opengl/backend_opengl3.h
    backend/opengl/backend_opengl3_qm_pipelines.cpp
    backend/opengl/backend_opengl_qm_render_targets.cpp
    backend/opengl/opengl_qm_sl_program.h
    backend/opengl/opengl_sl.cpp
    backend/opengl/opengl_sl.h
    backend/opengl/opengl_sl_program.cpp
    backend/opengl/opengl_sl_program.h
    backend/opengles/backend_opengles.cpp
    backend/opengles/backend_opengles3.cpp
    backend/opengles/backend_opengles3.h
    backend/opengles/backend_opengles3_qm_pipelines.cpp
    backend/opengles/backend_opengles_qm_render_targets.cpp
    backend/opengles/gles_class_defines.h
    backend/opengles/opengles_sl.cpp
    backend/opengles/opengles_sl_program.cpp
    backend/vulkan/backend_vulkan.cpp
    backend/vulkan/backend_vulkan.h
    backend/vulkan/backend_vulkan_qm_ext.cpp
    backend/vulkan/backend_vulkan_qm_ext.h
    backend/vulkan/backend_vulkan_qm_pipelines_impl.h
    backend/vulkan/backend_vulkan_qm_render_targets_impl.h
    backend/vulkan/vulkan_descriptors.h
    backend/vulkan/vulkan_diagnostics.h
    backend/vulkan/vulkan_gpu_clock.h
    backend/vulkan/vulkan_image_uploads.h
    backend/vulkan/vulkan_multi_draw.h
    backend/vulkan/vulkan_pipeline_cache.h
    backend/vulkan/vulkan_pipeline_library.h
    backend/vulkan/vulkan_recording_batch.h
    backend/vulkan/vulkan_render_workers.h
    backend/vulkan/vulkan_rendering_lifecycle.h
    backend/vulkan/vulkan_result.h
    backend/vulkan/vulkan_timestamp_probe.h
    backend_egl.cpp
    backend_egl.h
    backend_sdl.cpp
    backend_sdl.h
    backend_threaded.cpp
    qm_festive_message_box.cpp
    qm_festive_message_box.h
    qm_festive_report_text.cpp
    qm_festive_report_text.h
    qm_crash_monitor.cpp
    qm_crash_monitor.h
    qm_crash_report_file.h
    qm_crash_report_marker.h
    qm_forced_exit_watchdog.h
    blocklist_driver.cpp
    blocklist_driver.h
    checksum.h
    client.cpp
    client.h
    map_download_resolver.h
    qm_hang_diagnostics.cpp
    qm_hang_diagnostics.h
    qm_input_margin.h
    qm_tracy.cpp
    qm_tracy.h
    qm_tracy_gpu.h
    qm_graphics_diagnostics.h
    qm_storage_mode.h
    demoedit.cpp
    demoedit.h
    replay_save.h
    discord.cpp
    enums.h
    favorites.cpp
    frame_pacer.h
    friends.cpp
    friends.h
    ghost.cpp
    ghost.h
    game_ping.h
    input_packet.h
    input_ring.h
    input_timing.h
    prediction_timeline.h
    prediction_window.h
    link_probe.h
    gpu_upload_limiter.h
    graph.cpp
    graph.h
    graphics_defines.h
    graphics_threaded.cpp
    graphics_threaded.h
    material_surface.cpp
    material_surface.h
    material_surface_pattern.h
    buffer_container_pool.h
    buffer_object_pool.h
    graphics_buffer_pair.h
    screenshot_save.h
    screenshot_path.h
    quad_container_render.h
    graphics_upload_data.h
    graphics_vertex_budget.h
    optional_backdrop.h
    graphics_threaded_sprites.cpp
    deferred_target_readback.h
    render_target_readback_queue.h
    graphics_readback_completion.h
    video_frame_readbacks.h
    render_target_pool.h
    input.cpp
    input.h
    keyboard.cpp
    keyboard.h
    input_ime.h
    input_mouse_motion.h
    input_sdl3.h
    input_tsf.cpp
    input_tsf.h
    input_tsf_sink.h
    ios_socket_recovery.h
    audio_sdl3.h
    sound_buffer.h
    keynames.cpp
    keynames.h
    network_wait.h
    notifications.cpp
    notifications.h
    serverbrowser.cpp
    serverbrowser.h
    serverbrowser_addresses.h
    serverbrowser_entry.h
    serverbrowser_filter.h
    qm_serverlist_cache.h
    serverbrowser_http.cpp
    serverbrowser_http.h
    serverbrowser_ping_cache.cpp
    serverbrowser_ping_cache.h
    sixup_map_change.h
    map_download_request.h
    map_download_file.h
    map_download_writer.h
    message_repack.h
    qm_demo_snapshot.h
    qm_snapshot_lookup.h
    snapshot_assembly.h
    snapshot_ticks.h
    sixup_connless.h
    sixup_server_info.h
    server_info_client.h
    server_info_update.h
    sixup_system_messages.h
    sixup_translate_system.cpp
    smooth_time.cpp
    smooth_time.h
    sound.cpp
    sound.h
    sqlite.cpp
    steam.cpp
    steam_probe.cpp
    steam_probe.h
    steam_startup.h
    steam_client_path.h
    text.cpp
    glyph_atlas.h
    glyph_atlas_growth.h
    glyph_render_retry.h
    text_geometry.h
    text_gradient.h
    qm_font_names.h
    qm_font_collection.h
    qm_font_face_registry.h
    qm_glyph_geometry.h
    qm_glyph_mesh.h
    qm_glyph_rasterizer.h
    qm_video_memory.cpp
    qm_video_memory.h
    qm_font_file_probe.h
    qm_recent_glyphs.h
    qm_font_restore.h
    qm_font_scan_job.h
    qm_system_fonts.h
    qm_font_name_match.h
    text_container_pool.h
    text_sweep.h
    text_utf8_cursor.h
    texture_slot_pool.h
    updater.cpp
    updater.h
    updater_file.h
    updater_data.cpp
    updater_data.h
    video_frame_capture.h
    video_frame_index_queue.h
    video_frame_time.h
    video_recorder_lifecycle.h
    warning.cpp
  )

  # 视频录制与导出模块依赖 FFmpeg：无 FFmpeg 目标（iOS/Android 及未来移动端）整体裁掉，
  # 保证 CLIENT 在 FFMPEG_FOUND=OFF 时仍可编译（视频功能经 CONF_VIDEORECORDER 优雅降级）。
  if(VIDEORECORDER AND FFMPEG_FOUND)
    list(APPEND ENGINE_CLIENT
      src/engine/client/video.cpp
      src/engine/client/video.h
      src/engine/client/video_frame_convert.h
      src/engine/client/video_encoder.cpp
      src/engine/client/video_encoder.h
      src/engine/client/video_encoder_probe_cache.h
      src/engine/client/video_export.cpp
      src/engine/client/video_export.h
    )
  endif()

  if((TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios") AND METAL)
    list(APPEND ENGINE_CLIENT
      src/engine/client/backend/metal/backend_metal.mm
    )
  endif()
  set_src(GAME_CLIENT GLOB_RECURSE src/game/client
    QmUi/QmDemoCameraPanel.cpp
    QmUi/QmDemoCutBar.cpp
    QmUi/QmDemoEncoderChoices.h
    QmUi/QmDemoExport.cpp
    QmUi/QmDemoExport.h
    QmUi/QmDemoExportVideoSettings.cpp
    QmUi/QmAnimationBackend.cpp
    QmUi/QmAnimationBackend.h
    QmUi/QmSeasonalSidebar.cpp
    QmUi/QmSeasonalSidebar.h
    QmUi/QmStableIdIndex.h
    QmUi/QmBadgeGeometry.cpp
    QmUi/QmBadgeGeometry.h
    QmUi/QmChatBubble.cpp
    QmUi/QmChatBubble.h
    QmUi/QmChatLineMenuLayout.h
    QmUi/QmCloudBubble.cpp
    QmUi/QmCloudBubble.h
    QmUi/QmBadgeGeometryData.h
    QmUi/QmAuthorName.cpp
    QmUi/QmAuthorName.h
    QmUi/QmAuthorTee.cpp
    QmUi/QmAuthorTee.h
    QmUi/QmAnim.cpp
    QmUi/QmAnim.h
    QmUi/QmUiPerf.cpp
    QmUi/QmUiPerf.h
    QmUi/QmUiLifetime.h
    QmUi/QmAnimCurves.h
    QmUi/QmDropdown.cpp
    QmUi/QmDropdown.h
    QmUi/QmAlert.cpp
    QmUi/QmAlert.h
    QmUi/QmChoiceDialog.cpp
    QmUi/QmChoiceDialog.h
    QmUi/QmDialogLayout.h
    QmUi/QmPopconfirm.cpp
    QmUi/QmPopconfirm.h
    QmUi/QmPopconfirmGeometry.h
    QmUi/QmSlotReflow.cpp
    QmUi/QmSlotReflow.h
    QmUi/QmToast.cpp
    QmUi/QmToast.h
    QmUi/QmToastRender.cpp
    QmUi/QmConsoleUi.h
    QmUi/QmVoteMenu.cpp
    QmUi/QmVoteMenu.h
    QmUi/QmServerVoteMenu.cpp
    QmUi/QmPlayersMenu.cpp
    QmUi/QmPlayersMenu.h
    QmUi/QmCardLabelHints.h
    QmUi/QmPopupSource.h
    QmUi/QmAnimResolve.cpp
    QmUi/QmAnimResolve.h
    QmUi/QmHookCountdownRender.h
    QmUi/QmLyricsHud.cpp
    QmUi/QmLyricsHud.h
    QmUi/QmLegacyMediaHud.cpp
    QmUi/QmLegacyMediaHud.h
    QmUi/QmColorGradient.h
    QmUi/QmNeonRainbow.h
    QmUi/QmGradientGeometry.h
    QmUi/QmImageView.cpp
    QmUi/QmImageView.h
    QmUi/QmImeAppearance.h
    QmUi/QmImeRenderState.h
    QmUi/QmChatCompletionAppearance.h
    QmUi/QmImeCandidateLayout.h
    QmUi/QmInputMotion.h
    QmUi/QmLineInputMotion.cpp
    QmUi/QmLineInputMotion.h
    QmUi/QmFinishSummary.cpp
    QmUi/QmFinishSummary.h
    QmUi/QmFinishSummaryCover.cpp
    QmUi/QmFinishSummaryCover.h
    QmUi/QmFinishSummaryMotion.h
    QmUi/QmFinishSummaryPresentation.h
    QmUi/QmFinishSummarySurface.cpp
    QmUi/QmFinishSummarySurface.h
    QmUi/QmIslandSurface.cpp
    QmUi/QmIslandSurface.h
    QmUi/QmIslandIdleEasterEgg.cpp
    QmUi/QmIslandIdleEasterEgg.h
    QmUi/QmIslandMessage.cpp
    QmUi/QmIslandMessage.h
    QmUi/QmIslandSwapSlice.cpp
    QmUi/QmIslandSwapSlice.h
    QmUi/QmIslandVotePanel.cpp
    QmUi/QmIslandVotePanel.h
    QmUi/QmIslandNotice.h
    QmUi/QmLayout.cpp
    QmUi/QmLayout.h
    QmUi/QmLegacy.cpp
    QmUi/QmLegacy.h
    QmUi/QmMotion.h
    QmUi/QmPieMenuGeometry.h
    QmUi/QmPieMenuRender.h
    QmUi/QmRender.cpp
    QmUi/QmRender.h
    QmUi/QmRt.cpp
    QmUi/QmRt.h
    QmUi/QmScroll.cpp
    QmUi/QmScroll.h
    QmUi/QmTheme.h
    QmUi/QmTree.cpp
    QmUi/QmTree.h
    QmUi/SecondaryPanel.h
    QmUi/ServerBrowserFilterForm.cpp
    QmUi/ServerBrowserFilterLayout.h
    QmUi/SettingsMenuWidgets.cpp
    QmUi/SettingsMenuPrewarm.cpp
    QmUi/SettingsMenuPrewarmScope.h
    QmUi/SettingsTextPlanCommit.h
    QmUi/SettingsGlyphPrewarm.h
    QmUi/UiCacheQuantization.h
    QmUi/SettingsRuntimeCache.cpp
    QmUi/SettingsCard.cpp
    QmUi/SettingsCardInfo.cpp
    QmUi/SettingsCardInfo.h
    QmUi/SettingsToggleGrid.h
    QmUi/SettingsToggleInput.h
    QmUi/SettingsIconFeedback.h
    QmUi/SettingsCard.h
    QmUi/SettingsCardSubtitle.h
    QmUi/SettingsCardMeasure.h
    QmUi/SettingsCardCollapseState.cpp
    QmUi/SettingsCardCollapseState.h
    QmUi/SettingsBindCache.h
    QmUi/SettingsCardWidthState.cpp
    QmUi/SettingsCardWidthState.h
    QmUi/SettingsCardWidth.h
    QmUi/SettingsCardGeometry.cpp
    QmUi/SettingsCardGeometry.h
    QmUi/QmEntryListEditor.cpp
    QmUi/QmEntryListEditor.h
    QmUi/QmTextSwap.cpp
    QmUi/QmTextSwap.h
    QmUi/UiButtons.cpp
    QmUi/UiButtons.h
    QmUi/ThemeSelectionLayout.h
    QmUi/UiContainers.h
    QmUi/UiContext.h
    QmUi/UiDiscreteSlider.cpp
    QmUi/UiDiscreteSlider.h
    QmUi/UiDiscreteSliderLogic.cpp
    QmUi/UiDogfood.cpp
    QmUi/UiDogfood.h
    QmUi/UiFormLogic.cpp
    QmUi/UiFormLogic.h
    QmUi/UiForms.cpp
    QmUi/UiForms.h
    QmUi/UiInlineEdit.cpp
    QmUi/UiInlineEdit.h
    QmUi/UiTextCaret.cpp
    QmUi/UiTextCaret.h
    QmUi/QmIconSwap.cpp
    QmUi/QmIconSwap.h
    QmUi/UiNavigation.cpp
    QmUi/UiNavigation.h
    QmUi/UiOverlays.h
    QmUi/UiScaledLabel.h
    QmUi/UiSurface.cpp
    QmUi/UiSurface.h
    QmUi/UiSwitchTipPolicy.h
    QmUi/UiTextRenderState.h
    QmUi/UiTag.cpp
    QmUi/UiTag.h
    QmUi/UiTokens.h
    QmUi/QmCardOrderModel.cpp
    QmUi/QmCardOrderModel.h
    QmUi/QmCardRegistry.cpp
    QmUi/QmCardRegistry.h
    QmUi/QmSearchHeader.cpp
    QmUi/QmSearchHeader.h
    QmUi/QmSearchMascot.cpp
    QmUi/QmSearchMascot.h
    QmUi/QmCardWiki.cpp
    QmUi/QmCardWiki.h
    QmUi/QmCardWikiPanel.cpp
    QmUi/QmCardWikiPanel.h
    QmUi/QmWikiDocs.cpp
    QmUi/QmWikiDocs.h
    QmUi/QmWikiEditor.cpp
    QmUi/QmWikiEditor.h
    QmUi/QmWikiMarkdown.cpp
    QmUi/QmWikiMarkdown.h
    QmUi/QmWikiMarkdownRender.cpp
    QmUi/QmWikiMarkdownRender.h
    QmUi/QmWikiMedia.cpp
    QmUi/QmWikiMedia.h
    QmUi/QmWikiStore.cpp
    QmUi/QmWikiStore.h
    QmUi/SettingsCardSearch.cpp
    QmUi/SettingsSearchQuery.h
    QmUi/MapTagsPanel.cpp
    QmUi/MapTagsPanel.h
    QmUi/QmMotdLayout.h
    QmUi/QmServerInfoGeometry.h
    QmUi/cards/QmCardCatalog.cpp
    QmUi/cards/QmCardCatalog.h
    QmUi/cards/QmCardCatalogIds.cpp
    QmUi/cards/QmCardCatalogSearch.cpp
    QmUi/cards/QmCardCatalogSearch.h
    QmUi/cards/QmSearchAnswerCard.cpp
    QmUi/cards/QmSearchAnswerCard.h
    QmUi/cards/QmCardCatalogBind.cpp
    QmUi/cards/QmCardCatalogSelfKillProtection.cpp
    QmUi/cards/QmCardCatalogFastPractice.cpp
    QmUi/cards/QmCardCatalogFunction.cpp
    QmUi/cards/QmWordFilterFileCard.cpp
    QmUi/cards/QmCardCatalogGeneral.cpp
    QmUi/cards/QmRecordingCardLayout.h
    QmUi/cards/QmMediaDirectorySettings.cpp
    QmUi/cards/QmConfigPackageCard.cpp
    QmUi/cards/QmFriendCodeCard.cpp
    QmUi/cards/QmCardCatalogPlayer.cpp
    QmUi/cards/QmCardCatalogGraphics.cpp
    QmUi/AssetsEditor.cpp
    QmUi/AssetsEditorInput.h
    QmUi/AssetsEditorLayout.h
    QmUi/AudioPackEditor.cpp
    QmUi/AudioPackEditorLayout.h
    components/qmclient/audio_pack_catalog.h
    QmUi/cards/QmCardCatalogSound.cpp
    QmUi/cards/QmCardCatalogAppearance.cpp
    QmUi/cards/QmCardCatalogDDNet.cpp
    QmUi/cards/QmCardCatalogStandard.cpp
    QmUi/cards/QmCardCatalogTClient.cpp
    QmUi/cards/QmCardCatalogTClientBindWheel.cpp
    QmUi/cards/QmCardCatalogTClientWarList.cpp
    QmUi/cards/QmCardCatalogTClientStatusBar.cpp
    QmUi/cards/QmCardCatalogTClientProfiles.cpp
    QmUi/cards/QmProfilesLayout.h
    QmUi/cards/QmCardCatalogTClientConfigs.cpp
    QmUi/cards/QmCardCatalogTClientMain.cpp
    QmUi/cards/QmCardCatalogTClientFont.cpp
    QmUi/cards/QmCardCatalogTClientContent.cpp
    QmUi/cards/QmCardCatalogTClientVisual.cpp
    QmUi/cards/QmCardCatalogTClientGameplay.cpp
    QmUi/cards/QmCardCatalogTClientInternal.h
    QmUi/cards/QmTClientDeclaredRegions.h
    QmUi/cards/QmWarListCardModel.h
    QmUi/cards/TClientConfigSource.h
    QmUi/cards/QmCardCatalogControls.cpp
    QmUi/cards/QmCardCatalogVisualContent.cpp
    QmUi/cards/QmCardCatalogFunctionContent.cpp
    QmUi/cards/QmCardCatalogTranslateContent.cpp
    QmUi/cards/QmCardCatalogHudContent.cpp
    QmUi/cards/QmCardCatalogVoiceContent.cpp
    QmUi/cards/QmCardCatalogBackground3DContent.cpp
    QmUi/cards/QmCardCatalogAutoReply.cpp
    QmUi/cards/QmCardCatalogBetterScoreboard.cpp
    QmUi/cards/QmCardCatalogSteam.cpp
    QmUi/cards/QmSteamProbeState.h
    QmUi/cards/QmAppearancePreset.h
    QmUi/cards/QmCardCatalogAppearancePreset.cpp
    QmUi/cards/QmCardCatalogIme.cpp
    QmUi/cards/QmColorGradientEditor.cpp
    QmUi/cards/QmColorGradientEditor.h
    QmUi/cards/QmChatGradientEditor.cpp
    QmUi/cards/QmCardCatalogConsole.cpp
    QmUi/cards/QmCardCatalogFunctionMetrics.h
    QmUi/cards/QmCardCatalogHud.cpp
    QmUi/cards/QmCardCatalogInternal.h
    QmUi/cards/QmCardCatalogNameplate.cpp
    QmUi/cards/QmCardCatalogSkin.cpp
    QmUi/cards/QmCardCatalogSkinMetrics.h
    QmUi/cards/QmCardCatalogTee.cpp
    QmUi/cards/QmCardCatalogTee7.cpp
    QmUi/cards/QmCardCatalogTeeMetrics.h
    QmUi/cards/QmCardCatalogTitle.cpp
    QmUi/cards/QmCardCatalogGlint.cpp
    QmUi/cards/QmCardCatalogVisual.cpp
    QmUi/cards/QmCardCatalogWaterHammer.cpp
    QmUi/cards/QmCardRenderBridge.cpp
    QmUi/cards/QmMapUpload.cpp
    QmUi/SettingsCardDeckLogic.cpp
    QmUi/SettingsCardDeckLogic.h
    QmUi/SettingsCardDeck.cpp
    QmUi/SettingsCardDeck.h
    QmUi/QmModuleLayoutAdapter.cpp
    QmUi/QmModuleLayoutAdapter.h
    QmUi/QmModuleTypes.h
    animstate.cpp
    animstate.h
    assets.cpp
    component.cpp
    component.h
    components/asset_sprite_atlas.h
    components/assets_editor_images.h
    components/assets_preview_scale.h
    components/assets_resource_registry.cpp
    components/assets_resource_registry.h
    components/background.cpp
    components/background.h
    components/binds.cpp
    components/binds_deepfly_mode.cpp
    components/binds_deepfly_mode.h
    components/binds.h
    components/broadcast.cpp
    components/broadcast.h
    components/qmclient/demo_camera.cpp
    components/qmclient/demo_camera.h
    components/qmclient/demo_camera_path.h
    components/qmclient/demo_camera_file.h
    components/qmclient/demo_camera_session.h
    components/qmclient/demo_clips.cpp
    components/qmclient/demo_clips.h
    components/qmclient/demo_export.cpp
    components/qmclient/demo_input_record.h
    components/qmclient/demo_render_queue.cpp
    components/qmclient/demo_render_queue.h
    components/qmclient/ghost_path.h
    components/qmclient/ghost_timeline.h
    components/qmclient/race_timing.h
    components/qmclient/race_start_detection.h
    components/qmclient/ghost_manual.h
    components/qmclient/ghost_render.h
    components/camera.cpp
    components/camera.h
    components/qmclient/camera_network.h
    components/censor.cpp
    components/censor.h
    components/chat.cpp
    components/chat.h
    components/community_icons.cpp
    components/community_icons.h
    components/console.cpp
    components/console.h
    components/controls.cpp
    components/controls.h
    components/countryflags.cpp
    components/countryflags.h
    components/countryflags_load_job.cpp
    components/damageind.cpp
    components/damageind.h
    components/debughud.cpp
    components/debughud.h
    components/effects.cpp
    components/effects.h
    components/emoticon.cpp
    components/emoticon.h
    components/envelope_state.cpp
    components/envelope_state.h
    components/freeze_overlay.h
    components/freezebars.cpp
    components/freezebars.h
    components/ghost.cpp
    components/ghost.h
    components/ghost_run.h
    components/qmclient/ghost_start_detection.h
    components/hud.cpp
    components/hud.h
    components/hud_frozen_tee_state.h
    components/hud_media_island_logic.h
    components/hud_editor.cpp
    components/hud_editor.h
    components/jump_hint_utils.cpp
    components/jump_hint_utils.h
    components/important_alert.cpp
    components/important_alert.h
    components/infomessages.cpp
    components/infomessages.h
    components/items.cpp
    components/items.h
    components/key_binder.cpp
    components/key_binder.h
    components/local_server.cpp
    components/local_server.h
    components/local_server_launch.h
    components/mapimages.cpp
    components/mapimages.h
    components/maplayers.cpp
    components/maplayers.h
    components/mapsounds.cpp
    components/mapsounds.h
    components/map_sound_decode_job.h
    components/map_sound_source_queue.h
    components/menu_background.cpp
    components/menu_background.h
    components/menus.cpp
    components/menus.h
    components/menus_assets_editor.cpp
    components/menus_browser.cpp
    components/qmclient/favorite_map_note_edit.h
    components/qmclient/favorite_map_note_input.cpp
    components/qmclient/favorite_map_note_input.h
    components/menus_credits.cpp
    components/menus_demo.cpp
    components/menus_demo_screenshots.cpp
    components/menus_ingame.cpp
    components/menus_ingame_touch_controls.cpp
    components/menus_ingame_touch_controls.h
    components/menus_settings.cpp
    components/menus_settings7.cpp
    components/menus_settings_assets.cpp
    components/menus_settings_controls.cpp
    components/menus_settings_controls.h
    components/menus_start.cpp
    components/menus_start.h
    components/message_gradient.cpp
    components/message_gradient.h
    components/motd.cpp
    components/motd.h
    components/motd_message.h
    components/multiview.cpp
    components/multiview.h
    components/nameplates.cpp
    components/nameplates.h
    components/particles.cpp
    components/particles.h
    components/pie_menu.cpp
    components/pie_menu.h
    components/pie_menu_logic.h
    components/player_points.cpp
    components/player_points.h
    components/qmclient/ddnet_activity.h
    components/qmclient/player_points_request.h
    components/qmclient/player_points_state.h
    components/qmclient/player_pose.h
    components/qmclient/item_render_math.h
    components/qmclient/qm_glint.cpp
    components/qmclient/qm_glint.h
    components/qmclient/qm_glint_mask.cpp
    components/qmclient/qm_laser_render.cpp
    components/qmclient/qm_laser_render.h
    components/qmclient/collision_position.h
    components/qmclient/gores_drown_tracker.h
    components/qmclient/gores_drown_observation.h
    components/qmclient/gores_rescue.h
    components/players.cpp
    components/players.h
    components/qm_console_log_filter.h
    components/qmclient/axiom_auto_login.cpp
    components/qmclient/axiom_auto_login.h
    components/qmclient/axiom_prediction.cpp
    components/qmclient/axiom_scores.cpp
    components/qmclient/axiom_scores.h
    components/qmclient/axiom_scores_data.cpp
    components/qmclient/axiom_scores_data.h
    components/qmclient/axiom_scores_parse_job.h
    components/qmclient/bestclient_detection.cpp
    components/qmclient/bestclient_detection.h
    components/qmclient/ddnet_player_search.cpp
    components/qmclient/ddnet_player_search.h
    components/qmclient/ddnet_player_search_data.cpp
    components/qmclient/ddnet_player_search_data.h
    components/qmclient/finish_summary.cpp
    components/qmclient/finish_summary.h
    components/qmclient/media_drives.cpp
    components/qmclient/media_drives.h
    components/qmclient/media_migration.cpp
    components/qmclient/finish_summary_data.cpp
    components/qmclient/finish_summary_data.h
    components/qmclient/finish_summary_state.h
    components/qmclient/friend_last_seen.cpp
    components/qmclient/friend_last_seen.h
    components/qmclient/friend_last_seen_service.cpp
    components/qmclient/friend_last_seen_data.cpp
    components/qmclient/friend_last_seen_data.h
    components/qmclient/bind_editor.cpp
    components/qmclient/bind_editor.h
    components/qmclient/chat_bind_config.h
    components/qmclient/bind_key_guide.h
    components/qmclient/bind_key_guide_renderer.h
    components/qmclient/bind_keyboard_2d.h
    components/qmclient/bind_keyboard_2d_blur.h
    components/qmclient/bind_keyboard_2d_keycap.h
    components/qmclient/bind_keyboard_2d_motion.h
    components/qmclient/bind_keyboard_2d_renderer.h
    components/qmclient/bind_keyboard_layouts.cpp
    components/qmclient/bind_keyboard_layouts.h
    components/qmclient/bind_mouse_diagram.cpp
    components/qmclient/bind_mouse_diagram.h
    components/qmclient/bind_overview.h
    components/qmclient/bind_settings.cpp
    components/qmclient/bind_studio_layout.h
    components/qmclient/bind_switch_sound.h
    components/qmclient/bind_workshop.cpp
    components/qmclient/bind_workshop.h
    components/qmclient/bind_workshop_ui.cpp
    components/qmclient/bind_workshop_layout.cpp
    components/qmclient/cfg_editor_ui.cpp
    components/qmclient/cfg_editor_ui.h
    components/qmclient/cfg_text_editor.cpp
    components/qmclient/cfg_text_editor.h
    components/qmclient/browser_friend_actions.h
    components/qmclient/browser_friend_list.h
    components/qmclient/browser_map_preview.h
    components/qmclient/browser_map_preview_loader.h
    components/qmclient/browser_row_cache.h
    components/qmclient/browser_score.h
    components/qmclient/browser_selection.h
    components/qmclient/browser_status_layout.h
    components/qmclient/chat_command_preview.h
    components/qmclient/chat_input_layout.h
    components/qmclient/chat_message_filter.h
    components/qmclient/pending_chat_messages.h
    components/qmclient/chat_translation_notes.h
    components/qmclient/chat_scrollbar.h
    components/qmclient/chat_gradient.h
    components/qmclient/chat_command_hud.h
    components/qmclient/chat_command_hud_render.h
    components/qmclient/chat_command_usage.h
    components/qmclient/chat_emoji.cpp
    components/qmclient/chat_emoji_hud.h
    components/qmclient/chat_emoji_hud_render.h
    components/qmclient/chat_emoji_load.cpp
    components/qmclient/chat_translate_button.h
    components/qmclient/chat_emoji.h
    components/qmclient/chat_history.h
    components/qmclient/chat_history_layout.h
    components/qmclient/chat_emoji_render.h
    components/qmclient/collision_hitbox.cpp
    components/qmclient/collision_hitbox.h
    components/qmclient/collision_hitbox_projectile_logic.h
    components/qmclient/colored_parts.h
    components/qmclient/console_selection.h
    components/qmclient/console_search_input.h
    components/qmclient/console_search_results.h
    components/qmclient/console_appearance.h
    components/qmclient/console_completion.cpp
    components/qmclient/console_completion.h
    components/qmclient/console_language.cpp
    components/qmclient/console_language.h
    components/qmclient/console_syntax.cpp
    components/qmclient/console_syntax.h
    components/qmclient/console_syntax_ui.h
    components/qmclient/console_text.h
    components/qmclient/streamer_word_filter.cpp
    components/qmclient/streamer_word_filter.h
    components/qmclient/map_tags.cpp
    components/qmclient/map_tags.h
    components/qmclient/local_map_tags.cpp
    components/qmclient/local_map_tags.h
    components/qmclient/public_word_filter.cpp
    components/qmclient/public_word_filter.h
    components/qmclient/word_filter_list.cpp
    components/qmclient/word_filter_list.h
    components/qmclient/data_version.h
    components/qmclient/demo_ui.h
    components/qmclient/emoticon_commands.h
    components/qmclient/dummy_distance_link.cpp
    components/qmclient/dummy_distance_link.h
    components/qmclient/dummy_distance_link_hook.h
    components/qmclient/dummy_distance_link_render.h
    components/qmclient/hammer_hit_detection.cpp
    components/qmclient/hammer_hit_detection.h
    components/qmclient/impact_sources.h
    components/qmclient/qm_hook_chain.h
    components/qmclient/qm_hook_coll_geometry.h
    components/qmclient/qm_hook_coll_tuning.h
    components/qmclient/hook_countdown.h
    components/qmclient/hud_notifications/hud_notification_catalog.cpp
    components/qmclient/hud_notifications/hud_notification_catalog.h
    components/qmclient/hud_notifications/hud_notification_rules.cpp
    components/qmclient/hud_notifications/hud_notification_rules.h
    components/qmclient/hud_notifications/hud_notification_static_rules.h
    components/qmclient/hud_notifications/hud_notifications.cpp
    components/qmclient/hud_notifications/hud_notifications.h
    components/qmclient/hud_notifications/hud_notification_queue.h
    components/qmclient/input_overlay.cpp
    components/qmclient/input_overlay.h
    components/qmclient/input_overlay_bongo.cpp
    components/qmclient/input_overlay_bongo.h
    components/qmclient/input_overlay_bongo_keys.h
    components/qmclient/island_messages/island_messages.cpp
    components/qmclient/island_messages/island_messages.h
    components/qmclient/island_messages/message_state.h
    components/qmclient/island_messages/qq_notifications.cpp
    components/qmclient/island_messages/qq_notifications.h
    components/qmclient/jelly_tee.cpp
    components/qmclient/jelly_tee.h
    components/qmclient/auto_reply.h
    components/qmclient/recent_tee_skins.cpp
    components/qmclient/recent_tee_skins.h
    components/qmclient/map_cover_art.cpp
    components/qmclient/map_cover_art.h
    components/qmclient/map_covers.cpp
    components/qmclient/map_covers.h
    components/qmclient/map_difficulty_catalog.cpp
    components/qmclient/map_difficulty_catalog.h
    components/qmclient/map_download_index.h
    components/qmclient/map_preview_panel.cpp
    components/qmclient/map_preview_panel.h
    components/qmclient/map_preview_save.h
    components/qmclient/map_preview_tiles.h
    components/qmclient/map_preview_upload.h
    components/qmclient/preview_image_upload.h
    components/qmclient/preview_map_images.h
    components/qmclient/entity_atlas.cpp
    components/qmclient/entity_atlas.h
    components/qmclient/map_image_decode_job.cpp
    components/qmclient/background_image_load_job.cpp
    components/qmclient/map_image_decode_job.h
    components/qmclient/map_image_requests.h
    components/qmclient/map_image_stream.h
    components/qmclient/vote_map_library.cpp
    components/qmclient/vote_map_library.h
    components/qmclient/server_vote_list.h
    components/qmclient/vote_menu_mode.h
    components/qmclient/vote_map_loader.cpp
    components/qmclient/vote_map_loader.h
    components/qmclient/map_vote_difficulty.h
    components/qmclient/markdown_cache_writer.h
    components/qmclient/statistics_save_job.h
    components/qmclient/media_volume_logic.h
    components/qmclient/media_command_queue.h
    components/qmclient/media_worker.h
    components/qmclient/smtc_process.cpp
    components/qmclient/smtc_process.h
    components/qmclient/media_cover_spin.h
    components/qmclient/player_volume.cpp
    components/qmclient/player_volume.h
    components/qmclient/scoreboard_client_marker.h
    components/qmclient/scoreboard_media_controls.cpp
    components/qmclient/scoreboard_media_controls.h
    components/qmclient/scoreboard_score_format.h
    components/qmclient/voting_hud.h
    components/qmclient/video_preset_labels.h
    components/qmclient/menus_qmclient.cpp
    components/qmclient/menus_qmclient_internal.h
    components/qmclient/menus_qmclient_popups.cpp
    components/qmclient/menus_qmclient_first_launch.cpp
    components/qmclient/first_launch_ui.h
    components/qmclient/menus_qmclient_onboarding.cpp
    components/qmclient/onboarding_ui.h
    components/qmclient/menus_qmclient_search.cpp
    components/qmclient/hud_map_progress.cpp
    components/qmclient/hud_map_progress.h
    components/qmclient/hud_readout.h
    components/qmclient/hud_weapon_bar_anim.h
    components/qmclient/hud_island_glow.h
    components/qmclient/hud_island_soft_body.h
    components/qmclient/player_state_hud_bounds.h
    components/qmclient/modes.cpp
    components/qmclient/modes.h
    components/qmclient/nameplate_layout.h
    components/qmclient/nameplate_coordinates.h
    components/qmclient/monitoring/monitoring.cpp
    components/qmclient/monitoring/monitoring_device_perf.cpp
    components/qmclient/monitoring/monitoring.h
    components/qmclient/music_app_watcher.cpp
    components/qmclient/music_app_watcher.h
    components/qmclient/music_lyrics/music_lyrics_chat.h
    components/qmclient/music_lyrics/music_lyrics_community.cpp
    components/qmclient/music_lyrics/music_lyrics_community.h
    components/qmclient/music_lyrics/music_lyrics_community_format.cpp
    components/qmclient/music_lyrics/music_lyrics_community_format.h
    components/qmclient/music_lyrics/music_lyrics_display.h
    components/qmclient/music_lyrics/music_humming_state.h
    components/qmclient/music_lyrics/music_lyrics_presentation.cpp
    components/qmclient/music_lyrics/music_lyrics_presentation.h
    components/qmclient/music_lyrics/music_singing_state.h
    components/qmclient/music_lyrics/music_world_lyrics.cpp
    components/qmclient/music_lyrics/music_world_lyrics.h
    components/qmclient/music_lyrics/music_world_lyrics_state.h
    components/qmclient/qm_text_effect_render.h
    components/qmclient/netease_hook/qm_netease_lyrics_channel.cpp
    components/qmclient/netease_hook/qm_netease_lyrics_channel.h
    components/qmclient/music_lyrics/music_lyrics_integration.cpp
    components/qmclient/music_lyrics/music_lyrics_integration.h
    components/qmclient/music_lyrics/music_lyrics_krc.cpp
    components/qmclient/music_lyrics/music_lyrics_krc.h
    components/qmclient/music_lyrics/music_lyrics_metadata.h
    components/qmclient/music_lyrics/music_lyrics_model.h
    components/qmclient/music_lyrics/music_lyrics_qrc.cpp
    components/qmclient/music_lyrics/music_lyrics_qrc.h
    components/qmclient/music_lyrics/qm_lxmusic_config.cpp
    components/qmclient/music_lyrics/qm_lxmusic_config.h
    components/qmclient/music_lyrics/qm_lxmusic_integration.cpp
    components/qmclient/music_lyrics/qm_lxmusic_integration.h
    components/qmclient/music_lyrics/qm_lxmusic_parser.cpp
    components/qmclient/music_lyrics/qm_lxmusic_parser.h
    components/qmclient/music_lyrics/qm_soda_hook_provider.cpp
    components/qmclient/music_lyrics/qm_soda_hook_provider.h
    components/qmclient/music_lyrics/qm_soda_lyric_file.cpp
    components/qmclient/music_lyrics/qm_soda_lyric_file.h
    components/qmclient/music_lyrics/qm_spotify_crypto.cpp
    components/qmclient/music_lyrics/qm_spotify_crypto.h
    components/qmclient/music_lyrics/qm_spotify_integration.cpp
    components/qmclient/music_lyrics/qm_spotify_integration.h
    components/qmclient/music_lyrics/qm_spotify_auth.cpp
    components/qmclient/music_lyrics/qm_spotify_auth.h
    components/qmclient/music_lyrics/qm_spotify_progress.h
    components/qmclient/music_lyrics/qm_spotify_parser.cpp
    components/qmclient/music_lyrics/qm_spotify_parser.h
    components/qmclient/music_lyrics/qm_spotify_token.cpp
    components/qmclient/music_lyrics/qm_spotify_token.h
    ../../qm/hooks/soda/qm_soda_protocol.cpp
    components/qmclient/nameplate_density.h
    components/qmclient/nameplate_text_cache.h
    components/qmclient/nameplate_text_build.h
    components/qmclient/nameplate_update.h
    components/qmclient/chat_bubble_state.h
    components/qmclient/chat_bubble_geometry.h
    components/qmclient/pie_menu_actions.cpp
    components/qmclient/pie_menu_friend_action.h
    components/qmclient/cross_server_follow.cpp
    components/qmclient/cross_server_follow.h
    components/qmclient/cross_server_follow_logic.h
    components/qmclient/pie_menu_points.h
    components/qmclient/pie_menu_settings.cpp
    components/qmclient/pending_hammer_hits.h
    components/qmclient/prediction_smoothing_samples.h
    components/qmclient/practice_cursor.h
    components/qmclient/netease/netease_integration.cpp
    components/qmclient/netease/netease_integration.h
    components/qmclient/netease/netease_lyric_parser.cpp
    components/qmclient/netease/netease_lyric_parser.h
    components/qmclient/netease/netease_lyric_state.cpp
    components/qmclient/netease/netease_lyric_state.h
    components/qmclient/netease/netease_lyric_timeline.cpp
    components/qmclient/netease/netease_lyric_timeline.h
    components/qmclient/netease/netease_shared_memory.cpp
    components/qmclient/netease/netease_shared_memory.h
    components/qmclient/netease_hook/qm_netease_hook_protocol.cpp
    components/qmclient/netease_hook/qm_netease_hook_protocol.h
    components/qmclient/netease_hook/qm_netease_hook_v5_writer.cpp
    components/qmclient/netease_hook/qm_netease_hook_v5_writer.h
    components/qmclient/netease_hook/qm_netease_hook_provider.cpp
    components/qmclient/netease_hook/qm_netease_hook_provider.h
    components/qmclient/qm_music_hook_registry.h
    components/qmclient/qm_sidebar_holiday.cpp
    components/qmclient/qm_sidebar_holiday.h
    components/qmclient/qm_sidebar_calendar_data.h
    components/qmclient/qm_sponsor_authors.cpp
    components/qmclient/qm_sponsor_authors.h
    components/qmclient/qm_markdown.cpp
    components/qmclient/qm_markdown.h
    components/qmclient/qm_markdown_broadcast.cpp
    components/qmclient/qm_markdown_broadcast.h
    components/qmclient/qm_markdown_broadcast_payload.h
    components/qmclient/qm_realtime.cpp
    components/qmclient/qm_realtime.h
    components/qmclient/qm_realtime_inbox.h
    components/qmclient/qm_realtime_service_data.h
    components/qmclient/qm_presence_prepare.h
    components/qmclient/qm_presence_send.h
    components/qmclient/qm_realtime_users.cpp
    components/qmclient/qm_realtime_users.h
    components/qmclient/qm_json_fields.h
    components/qmclient/qm_identity_file.h
    components/qmclient/qm_json_send.h
    components/qmclient/qmclient.cpp
    components/qmclient/qmclient.h
    components/qmclient/qmclient_utils.cpp
    components/qmclient/qm_map_upload.cpp
    components/qmclient/qm_developer_badge.cpp
    components/qmclient/qm_developer_badge.h
    components/qmclient/qm_developer_badge_motion.h
    components/qmclient/qm_title_badge.cpp
    components/qmclient/qm_title_badge.h
    components/qmclient/qm_title_badge_motion.cpp
    components/qmclient/qm_title_badge_motion.h
    components/qmclient/qm_title_appearance.h
    components/qmclient/qm_title_style.cpp
    components/qmclient/qm_title_render.cpp
    components/qmclient/sponsor_chat_render.cpp
    components/qmclient/sponsor_chat_render.h
    components/qmclient/sponsor_chat_style.h
    components/qmclient/qmclient_utils.h
    components/qmclient/bounded_file_reader.h
    components/qmclient/solid_quad_batch.h
    components/qmclient/solo_split_state.h
    components/qmclient/rank_view_timeline.h
    components/qmclient/rank_ghost.cpp
    components/qmclient/rank_ghost_view.cpp
    components/qmclient/rank_ghost_parse.cpp
    components/qmclient/rank_ghost_fetch.cpp
    components/qmclient/rank_ghost.h
    components/qmclient/map_mechanism_builder.cpp
    components/qmclient/map_mechanism_builder.h
    components/qmclient/practice_light_phase.h
    components/qmclient/shadow_gun_replay.cpp
    components/qmclient/shadow_gun_replay.h
    components/qmclient/local_world.cpp
    components/qmclient/local_world.h
    components/qmclient/world_event_gate.h
    components/qmclient/online_replay_player.h
    components/qmclient/route_render_cache.h
    components/qmclient/route_start_index.h
    components/qmclient/route_visited.h
    components/qmclient/settings_resource_preview.cpp
    components/qmclient/settings_resource_preview.h
    components/qmclient/settings_asset_image_job.h
    components/qmclient/settings_asset_list_job.h
    components/qmclient/settings_asset_hierarchy.h
    components/qmclient/settings_asset_memory.h
    components/qmclient/settings_asset_list_merge.h
    components/qmclient/settings_asset_queue.h
    components/qmclient/workshop_texture_catalog.cpp
    components/qmclient/workshop_texture_catalog.h
    components/qmclient/settings_asset_search_view.h
    components/qmclient/settings_text_gap_sampler.h
    components/qmclient/search_answers.cpp
    components/qmclient/search_answers.h
    components/qmclient/settings_global_search_cache.cpp
    components/qmclient/settings_global_search_cache.h
    components/qmclient/screenshot_clipboard.cpp
    components/qmclient/screenshot_clipboard.h
    components/qmclient/screenshot_image_job.cpp
    components/qmclient/screenshot_image_job.h
    components/qmclient/screenshot_preview_timing.h
    components/qmclient/background_image_load_job.h
    components/qmclient/background_video_playback.h
    components/qmclient/theme_icon_load_job.h
    components/qmclient/theme_list_load_request.h
    components/qmclient/theme_catalog.h
    components/qmclient/menu_background_prepare.h
    components/qmclient/screenshot_viewer.cpp
    components/qmclient/screenshot_viewer.h
    components/qmclient/screenshot_viewer_viewport.h
    components/qmclient/skin_source_job.cpp
    components/qmclient/skin_source_job.h
    components/qmclient/skin_usage_tracking.h
    components/qmclient/media_paths.h
    components/qmclient/race_demo_storage.h
    components/qmclient/mobile_spectator.cpp
    components/qmclient/mobile_spectator.h
    components/qmclient/mobile_spectator_controls.h
    components/qmclient/screenshot_manager.cpp
    components/qmclient/ime_gradient_probe.cpp
    components/qmclient/ime_gradient_probe.h
    components/qmclient/config_package.cpp
    components/qmclient/config_package.h
    components/qmclient/friend_code.cpp
    components/qmclient/friend_code.h
    components/qmclient/friend_code_publication.h
    components/qmclient/screenshot_manager.h
    components/qmclient/watermark_compositor.cpp
    components/qmclient/watermark_compositor.h
    QmUi/QmScreenshotEditor.cpp
    QmUi/QmScreenshotEditor.h
    components/qmclient/scripting.cpp
    components/qmclient/scripting.h
    components/qmclient/skin_catalog_job.cpp
    components/qmclient/skin_catalog_job.h
    components/qmclient/skin_download_session.h
    components/qmclient/skin_name_index.h
    components/qmclient/skin_part_plan.h
    components/qmclient/skin_pixel_prepare.h
    components/qmclient/skin_prepared_textures.h
    components/qmclient/skin_prepared_visuals.h
    components/qmclient/skin_queue_roster.h
    components/qmclient/skin_queue_rotation.h
    components/qmclient/skin_source.h
    components/qmclient/skin_source_registry.cpp
    components/qmclient/skin_source_registry.h
    components/qmclient/sixup_damage_display.h
    components/qmclient/snapshot_entities.cpp
    components/qmclient/snapshot_entities.h
    components/qmclient/snapshot_player_order.h
    components/qmclient/spawn_weapon.h
    components/qmclient/spectator_selector_layout.h
    components/qmclient/spectator_cursor.h
    components/qmclient/spectator_interpolation.h
    components/qmclient/spectator_selection.h
    components/qmclient/community_icon_scan.h
    components/qmclient/community_icon_store.h
    components/qmclient/community_icon_image.h
    components/qmclient/community_icon_limits.h
    components/qmclient/shortcut_held_bind.h
    components/qmclient/spectator_tele_search.h
    components/qmclient/stutter_capture.cpp
    components/qmclient/stutter_capture.h
    components/qmclient/stutter_diagnostics.h
    components/qmclient/perf_mouse.h
    components/qmclient/smoothness_probe.cpp
    components/qmclient/smoothness_probe.h
    components/qmclient/smoothness_samples.h
    components/qmclient/tee_hue_cycle.cpp
    components/qmclient/tee_hue_cycle.h
    components/qmclient/tee_trail_styles.cpp
    components/qmclient/tee_trail_styles.h
    components/qmclient/tee_trail_style_common.h
    components/qmclient/tee_trail_style_aurora.cpp
    components/qmclient/tee_trail_style_ink.cpp
    components/qmclient/tee_trail_style_ignis.cpp
    components/qmclient/tee_trail_style_stardust.cpp
    components/qmclient/tee_trail_style_blackflash.cpp
    components/qmclient/scripting/impl.cpp
    components/qmclient/scripting/impl.h
    components/qmclient/scripting/execution_scope.h
    components/qmclient/scripting/script_file.h
    components/qmclient/scripting/state.h
    components/qmclient/translate/translate.cpp
    components/qmclient/translate/translate_backend.cpp
    components/qmclient/translate/translate_backend_auto.cpp
    components/qmclient/translate/translate_backend.h
    components/qmclient/translate/translate_backend_http.cpp
    components/qmclient/translate/translate_backend_http.h
    components/qmclient/translate/translate_backend_cloud.cpp
    components/qmclient/translate/translate_probe.cpp
    components/qmclient/translate/translate_probe.h
    components/qmclient/translate/translate_jobs.cpp
    components/qmclient/translate/translate_jobs.h
    components/qmclient/translate/translate.h
    components/qmclient/translate/translate_detect.cpp
    components/qmclient/translate/translate_detect.h
    components/qmclient/translate/translate_parse.cpp
    components/qmclient/translate/translate_parse.h
    components/qmclient/translate/translate_ui_common.h
    components/qmclient/translate/translate_ui_popup.cpp
    components/qmclient/translate/translate_ui_popup.h
    components/qmclient/update_version.cpp
    components/qmclient/font_download_storage.h
    components/qmclient/auto_vote.h
    components/qmclient/bg_draw_state.h
    components/qmclient/bind_menu.h
    components/qmclient/bind_menu_layout.h
    components/qmclient/bind_menu_preview.cpp
    components/qmclient/bind_menu_preview.h
    components/qmclient/bindwheel_state.h
    components/qmclient/wheel_presets.cpp
    components/qmclient/wheel_presets.h
    components/qmclient/chat_wheel_shortcuts.h
    components/qmclient/statusbar_items.h
    components/qmclient/warlist_model.cpp
    components/qmclient/warlist_model.h
    components/qmclient/pose_file.cpp
    components/qmclient/pose_file.h
    components/qmclient/pose_scene.cpp
    components/qmclient/pose_scene.h
    components/qmclient/player_display_privacy.h
    components/qmclient/update_version.h
    components/qmclient/update_manifest.cpp
    components/qmclient/update_manifest.h
    components/qmclient/update_sources.h
    components/qmclient/update_package.h
    components/qmclient/update_request.h
    components/qmclient/update_survey.h
    components/qmclient/update_proxy.h
    components/qmclient/update_proxy.cpp
    components/qmclient/update_client.cpp
    components/qmclient/solo_split_component.cpp
    components/qmclient/solo_split_component.h
    components/qmclient/player_stats_component.cpp
    components/qmclient/player_stats_component.h
    components/qmclient/swap_countdown_component.cpp
    components/qmclient/swap_countdown_component.h
    components/qmclient/friend_notify_component.cpp
    components/qmclient/friend_notify_component.h
    components/qmclient/map_library_component.cpp
    components/qmclient/map_library_component.h
    components/qmclient/local_saves_component.cpp
    components/qmclient/local_saves_component.h
    components/qmclient/freeze_wakeup_component.cpp
    components/qmclient/freeze_wakeup_component.h
    components/qmclient/finish_rename_component.cpp
    components/qmclient/finish_rename_component.h
    components/qmclient/chat_automation_component.cpp
    components/qmclient/chat_automation_component.h
    components/qmclient/client_commands_component.cpp
    components/qmclient/client_commands_component.h
    components/qmclient/aspect_component.cpp
    components/qmclient/aspect_component.h
    components/qmclient/waterfall_component.cpp
    components/qmclient/waterfall_component.h
    components/qmclient/practice_rescue_component.cpp
    components/qmclient/practice_rescue_component.h
    components/qmclient/focus_mode_component.cpp
    components/qmclient/focus_mode_component.h
    components/qmclient/render_helpers_component.cpp
    components/qmclient/render_helpers_component.h
    components/qmclient/gores_component.cpp
    components/qmclient/gores_component.h
    components/qmclient/vote_automation_component.cpp
    components/qmclient/vote_automation_component.h
    components/qmclient/client_runtime_component.cpp
    components/qmclient/client_runtime_component.h
    components/qmclient/volleyball_component.cpp
    components/qmclient/volleyball_component.h
    components/qmclient/voice/voice_capture_pipeline.cpp
    components/qmclient/voice/voice_capture_pipeline.h
    components/qmclient/voice/voice_component.cpp
    components/qmclient/voice/voice_component.h
    components/qmclient/voice/voice_core.cpp
    components/qmclient/voice/voice_audio_retry.h
    components/qmclient/voice/voice_core.h
    components/qmclient/voice/voice_stream.h
    components/qmclient/voice/voice_utils.cpp
    components/qmclient/voice/voice_utils.h
    components/qmclient/voice/voice_vad_state.h
    components/qmclient/voice/voice_worker.h
    components/qmclient/water_hammer_indicator.cpp
    components/qmclient/water_hammer_indicator.h
    components/qmclient/weapon_trajectory.cpp
    components/qmclient/weapon_trajectory.h
    components/qmclient/weapon_trajectory_geometry.h
    components/qmclient/checkpoint_guide.cpp
    components/qmclient/checkpoint_guide.h
    components/qmclient/checkpoint_guide_geometry.h
    components/qmclient/checkpoint_guide_logic.h
    components/qmclient/checkpoint_guide_render.h
    components/qmclient/speedup_reverse_hint.cpp
    components/qmclient/speedup_reverse_hint.h
    components/qmclient/speedup_reverse_hint_logic.h
    components/qmclient/friend_heart_icon.h
    components/race_demo.cpp
    components/race_demo.h
    components/scoreboard.cpp
    components/scoreboard.h
    components/section_loader.cpp
    components/section_loader.h
    components/settings_runtime_cache.cpp
    components/settings_runtime_cache.h
    components/settings_resource_jobs.cpp
    components/settings_resource_jobs.h
    components/settings_warmup.cpp
    components/settings_warmup.h
    components/skins.cpp
    components/skins.h
    components/skins7.cpp
    components/skins7.h
    components/sounds.cpp
    components/sounds.h
    components/spectator.cpp
    components/spectator.h
    components/statboard.cpp
    components/statboard.h
    components/system_media_controls.cpp
    components/system_media_controls.h
    components/system_media_controls_timeline.h
    components/system_media_controls_mpris_policy.h
    components/tclient/background_particles.cpp
    components/tclient/background_particles.h
    components/tclient/bg_draw.cpp
    components/tclient/bg_draw.h
    components/tclient/bg_draw_file.cpp
    components/tclient/bg_draw_file.h
    components/tclient/bindchat.cpp
    components/tclient/bindchat.h
    components/tclient/bindwheel.cpp
    components/tclient/bindwheel.h
    components/tclient/custom_communities.cpp
    components/tclient/custom_communities.h
    components/tclient/fast_practice.cpp
    components/tclient/fast_practice_commands.cpp
    components/tclient/fast_practice_recording.cpp
    components/tclient/fast_practice_input.cpp
    components/qmclient/practice_tick_shift.cpp
    components/qmclient/practice_tick_shift.h
    components/tclient/fast_practice.h
    components/tclient/map_history.cpp
    components/tclient/map_history.h
    components/tclient/menus_tclient.cpp
    components/tclient/menus_tclient_internal.h
    components/tclient/menus_tclient_preview.cpp
    components/tclient/mod.cpp
    components/tclient/mod.h
    components/tclient/moving_tiles.cpp
    components/tclient/moving_tiles.h
    components/tclient/outlines.cpp
    components/tclient/outlines.h
    components/tclient/pet.cpp
    components/tclient/pet.h
    components/tclient/player_indicator.cpp
    components/tclient/player_indicator.h
    components/tclient/rainbow.cpp
    components/tclient/rainbow.h
    components/tclient/skinprofiles.cpp
    components/tclient/skinprofiles.h
    components/tclient/statusbar.cpp
    components/tclient/statusbar.h
    components/tclient/swap_countdown_message.cpp
    components/tclient/swap_countdown_message.h
    components/tclient/qm_tee_trail.cpp
    components/tclient/qm_tee_trail.h
    components/tclient/trails.cpp
    components/tclient/trails.h
    components/tclient/warlist.cpp
    components/tclient/warlist.h
    components/theme_scan.h
    components/tooltips.cpp
    components/tooltips.h
    components/qm_tooltip_text_layout.h
    components/touch_controls.cpp
    components/touch_controls.h
    components/ui_effects.cpp
    components/ui_effects.h
    components/voting.cpp
    components/voting.h
    frame_scheduler.cpp
    frame_scheduler.h
    backdrop_graph.h
    client_scene.h
    client_scene_time.h
    client_map_settings.h
    component_dispatch.h
    ordered_spatial_index.h
    player_directory.h
    gameclient.cpp
    gameclient.h
    laser_data.cpp
    laser_data.h
    lineinput.cpp
    lineinput.h
    managed_tee_registry.h
    pickup_data.cpp
    pickup_data.h
    prediction/entities/character.cpp
    prediction/entities/character.h
    prediction/entities/door.cpp
    prediction/entities/door.h
    prediction/entities/dragger.cpp
    prediction/entities/dragger.h
    prediction/entities/laser.cpp
    prediction/entities/laser.h
    prediction/entities/pickup.cpp
    prediction/entities/pickup.h
    prediction/entities/plasma.cpp
    prediction/entities/plasma.h
    prediction/entities/practice_light.cpp
    prediction/entities/practice_light.h
    prediction/entities/projectile.cpp
    prediction/entities/projectile.h
    prediction/copy_links.h
    prediction/entity.cpp
    prediction/entity.h
    prediction/event_queue.h
    prediction/gameworld.cpp
    prediction/gameworld.h
    prediction/practice_gun_settings.h
    prediction/practice_guns.cpp
    prediction/practice_guns.h
    prediction/input_preview.h
    prediction/input_step.h
    prediction/interactions.h
    prediction/player_motion.cpp
    prediction/player_motion.h
    prediction/pose_history.h
    prediction/position_track.h
    prediction/pre_input_history.h
    prediction/prediction_prefix.h
    prediction/qpi_branch.h
    prediction/qpi_clock.h
    prediction/qpi_frame.h
    prediction/qpi_input.h
    prediction/qpi_motion.h
    prediction/qpi_outcome.h
    prediction/qpi_samples.h
    prediction/render_frame.h
    prediction/shot_interval.h
    prediction/snapshot_evolution.cpp
    prediction/snapshot_evolution.h
    prediction/switch_timeline.h
    prediction/tick_shift.h
    projectile_data.cpp
    projectile_data.h
    qm_icon.h
    qm_icon_prewarm.h
    qm_icon_color_policy.h
    qm_icon_font_render.h
    qm_icon_label.h
    qm_icon_label_runs.h
    qm_icon_registry.inc
    qm_ime_candidate_popup.cpp
    qm_ime_candidate_popup.h
    qm_ime_manager.cpp
    qm_ime_manager.h
    race.cpp
    race.h
    race_parse.cpp
    render.cpp
    render_tee_geometry.cpp
    render.h
    sixup_translate_connless.cpp
    sixup_translate_game.cpp
    sixup_translate_snapshot.cpp
    skin.cpp
    skin.h
    skin_binding.cpp
    skin_binding.h
    skin_descriptor.cpp
    skin_presentation.cpp
    skin_presentation.h
    skin_transition.h
    ui.cpp
    ui.h
    ui_popups.cpp
    ui_listbox.cpp
    ui_listbox.h
    ui_rect.cpp
    ui_rect.h
    ui_scrollregion.cpp
    ui_scrollregion.h
  )
  set_src(GAME_EDITOR GLOB_RECURSE src/game/editor
    auto_map.cpp
    auto_map.h
    collab_camera.cpp
    collab_camera.h
    collab_join.h
    collab_camera_map_capture.cpp
    component.cpp
    component.h
    drawing_tools.cpp
    drawing_tools.h
    editor.cpp
    editor.h
    editor_action.h
    editor_actions.cpp
    editor_actions.h
    editor_history.cpp
    editor_history.h
    editor_object.cpp
    editor_object.h
    editor_props.cpp
    editor_server_settings.cpp
    editor_server_settings.h
    editor_trackers.cpp
    editor_trackers.h
    editor_ui.cpp
    editor_ui.h
    enums.h
    explanations.cpp
    explanations.h
    file_browser.cpp
    file_browser.h
    font_typer.cpp
    font_typer.h
    layer_selector.cpp
    layer_selector.h
    map_grid.cpp
    map_grid.h
    map_object.cpp
    map_object.h
    map_view.cpp
    map_view.h
    mapitems.h
    envelope_editor.cpp
    envelope_editor.h
    mapitems/envelope.cpp
    mapitems/envelope.h
    mapitems/envelope_evaluator.cpp
    mapitems/envelope_evaluator.h
    mapitems/image.cpp
    mapitems/image.h
    mapitems/image_decode_job.cpp
    mapitems/image_decode_job.h
    mapitems/layer.cpp
    mapitems/layer.h
    mapitems/layer_front.cpp
    mapitems/layer_front.h
    mapitems/layer_game.cpp
    mapitems/layer_game.h
    mapitems/layer_group.cpp
    mapitems/layer_group.h
    mapitems/layer_quads.cpp
    mapitems/layer_quads.h
    mapitems/layer_sounds.cpp
    mapitems/layer_sounds.h
    mapitems/layer_speedup.cpp
    mapitems/layer_speedup.h
    mapitems/layer_switch.cpp
    mapitems/layer_switch.h
    mapitems/layer_tele.cpp
    mapitems/layer_tele.h
    mapitems/layer_tiles.cpp
    mapitems/layer_tiles.h
    mapitems/layer_tune.cpp
    mapitems/layer_tune.h
    mapitems/legacy_sound_source.h
    mapitems/load_envelopes.h
    mapitems/load_info.h
    mapitems/load_resources.h
    mapitems/map.cpp
    mapitems/map.h
    mapitems/map_io.cpp
    mapitems/save_job.cpp
    mapitems/save_job.h
    mapitems/save_submission.h
    mapitems/map_setting.h
    mapitems/sound.cpp
    mapitems/sound.h
    popups.cpp
    prompt.cpp
    prompt.h
    proof_mode.cpp
    proof_mode.h
    quadart.cpp
    quadart.h
    quad_knife.cpp
    quad_knife.h
    quad_slice.h
    quick_action.h
    quick_actions.cpp
    quick_actions.h
    references.cpp
    references.h
    smooth_value.cpp
    smooth_value.h
    tileart.cpp
  )
  set_src(GAME_MAP GLOB_RECURSE src/game/map
    envelope_eval.cpp
    envelope_extrema.cpp
    envelope_extrema.h
    envelope_manager.h
    map_preview_common.cpp
    map_preview_common.h
    map_preview_camera.h
    map_render_items.h
    map_load_task.h
    map_renderer.cpp
    map_renderer.h
    prepared_map.h
    qm_entity_neighbors.h
    qm_entity_overlay_build_plan.h
    qm_entity_procedural.h
    qm_outline_gradient.h
    qm_outline_gradient_render.h
    qm_outline_palette.h
    render_component.cpp
    render_component.h
    render_interfaces.h
    render_layer.cpp
    render_layer.h
    render_map.cpp
    render_map.h
  )
  set(GAME_GENERATED_CLIENT
    src/generated/checksum.cpp
    src/generated/client_data.cpp
    src/generated/client_data.h
    src/generated/client_data7.cpp
    src/generated/client_data7.h
  )
  set(CLIENT_SRC ${ENGINE_CLIENT} ${PLATFORM_CLIENT} ${GAME_CLIENT} ${GAME_EDITOR} ${GAME_MAP} ${GAME_GENERATED_CLIENT})

  set(DEPS_CLIENT ${DEPS} ${GLEW_DEP} ${WAVPACK_DEP})

  # Libraries
  set(LIBS_CLIENT
    ${FREETYPE_LIBRARIES}
    ${GLEW_LIBRARIES}
    ${PNG_LIBRARIES}
    ${SDL3_LIBRARIES}
    ${WAVPACK_LIBRARIES}
    ${FFMPEG_LIBRARIES}
    ${WebP_LIBRARIES}

    # Order of these three is important.
    ${OPUSFILE_LIBRARIES}
    ${OPUS_LIBRARIES}
    ${OGG_LIBRARIES}

    ${VULKAN_LIBRARIES}

    ${TARGET_STEAMAPI}

    ${PLATFORM_CLIENT_LIBS}
    ${LIBS}
  )

  if(DISCORD)
    if(NOT DISCORD_DYNAMIC)
      list(APPEND LIBS_CLIENT discord-shared)
    else()
      list(APPEND LIBS_CLIENT ${CMAKE_DL_LIBS})
    endif()
  endif()

  add_library(game-client-common INTERFACE)
  target_link_libraries(game-client-common INTERFACE ${LIBS_CLIENT})
  target_compile_definitions(game-client-common INTERFACE _USE_MATH_DEFINES)

  # Silence warnings from ChaiScript
  target_include_directories(game-client-common SYSTEM INTERFACE
    ${PROJECT_SOURCE_DIR}/src/engine/external/chaiscript)

  target_include_directories(game-client-common SYSTEM INTERFACE
    ${FREETYPE_INCLUDE_DIRS}
    ${GLEW_INCLUDE_DIRS}
    ${OGG_INCLUDE_DIRS}
    ${OPUSFILE_INCLUDE_DIRS}
    ${OPUS_INCLUDE_DIRS}
    ${PNG_INCLUDE_DIRS}
    ${SDL3_INCLUDE_DIRS}
    ${WAVPACK_INCLUDE_DIRS}
    ${FFMPEG_INCLUDE_DIRS}
    ${WebP_INCLUDE_DIRS}
    ${DISCORDSDK_INCLUDE_DIRS}

    ${VULKAN_INCLUDE_DIRS}

    ${PLATFORM_CLIENT_INCLUDE_DIRS}
  )

  set(PARAMS "${WAVPACK_INCLUDE_DIRS};${WAVPACK_INCLUDE_DIRS}")
  if(NOT(WAVPACK_OPEN_FILE_INPUT_EX_PARAMS STREQUAL PARAMS))
    unset(WAVPACK_OPEN_FILE_INPUT_EX CACHE)
  endif()
  set(WAVPACK_OPEN_FILE_INPUT_EX_PARAMS "${PARAMS}" CACHE INTERNAL "")

  set(CMAKE_REQUIRED_INCLUDES ${ORIGINAL_CMAKE_REQUIRED_INCLUDES} ${WAVPACK_INCLUDE_DIRS})
  set(CMAKE_REQUIRED_LIBRARIES ${ORIGINAL_CMAKE_REQUIRED_LIBRARIES} ${WAVPACK_LIBRARIES})
  check_symbol_exists(WavpackOpenFileInputEx wavpack.h WAVPACK_OPEN_FILE_INPUT_EX)
  check_symbol_exists(WavpackCloseFile wavpack.h WAVPACK_CLOSE_FILE)
  set(CMAKE_REQUIRED_INCLUDES ${ORIGINAL_CMAKE_REQUIRED_INCLUDES})
  set(CMAKE_REQUIRED_LIBRARIES ${ORIGINAL_CMAKE_REQUIRED_LIBRARIES})

  if(WAVPACK_OPEN_FILE_INPUT_EX)
    target_compile_definitions(game-client-common INTERFACE CONF_WAVPACK_OPEN_FILE_INPUT_EX)
  endif()

  if(WAVPACK_CLOSE_FILE)
    target_compile_definitions(game-client-common INTERFACE CONF_WAVPACK_CLOSE_FILE)
  endif()

  if(GLEW_BUNDLED)
    target_compile_definitions(game-client-common INTERFACE CONF_GLEW_HAS_CONTEXT_INIT)
  endif()

  if(VULKAN)
    target_compile_definitions(game-client-common INTERFACE CONF_BACKEND_VULKAN)
    target_compile_definitions(engine-shared PRIVATE CONF_BACKEND_VULKAN)
  endif()
  if(METAL)
    target_compile_definitions(game-client-common INTERFACE CONF_BACKEND_METAL)
    target_compile_definitions(game-client-common INTERFACE CONF_BACKEND_METAL_READY)
    target_compile_definitions(engine-shared PRIVATE CONF_BACKEND_METAL)
    target_compile_definitions(engine-shared PRIVATE CONF_BACKEND_METAL_READY)
    target_link_libraries(game-client-common INTERFACE "-framework Metal" "-framework QuartzCore")
  endif()
  # Linux/BSD 用 MPRIS 替代 Windows 的 SMTC；找不到 libdbus-1 时自动退化为无媒体集成。
  if(MPRIS AND DBus_FOUND)
    target_compile_definitions(game-client-common INTERFACE CONF_MPRIS)
  endif()

  if(TARGET_OS STREQUAL "windows")
    configure_file("other/manifest/client.manifest.in" "client.manifest")
    set(CLIENT_ICON "other/icons/DDNet.rc")
    if(NOT MINGW)
      set(CLIENT_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/client.manifest")
    else()
      set(CLIENT_MANIFEST "other/manifest/client.rc")
      set_target_properties(${TARGET_STEAMAPI} PROPERTIES PREFIX "")
    endif()
  else()
    set(CLIENT_ICON)
    set(CLIENT_MANIFEST)
  endif()

  # Target
  if(TARGET_OS STREQUAL "android" OR TARGET_OS STREQUAL "harmonyos")
    add_library(game-client SHARED
      ${CLIENT_SRC}
      ${CLIENT_ICON}
      ${CLIENT_MANIFEST}
      ${DEPS_CLIENT}
      $<TARGET_OBJECTS:engine-gfx>
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
    )
  elseif(TARGET_OS STREQUAL "ios")
    add_executable(game-client MACOSX_BUNDLE
      ${CLIENT_SRC}
      ${CLIENT_ICON}
      ${CLIENT_MANIFEST}
      ${DEPS_CLIENT}
      $<TARGET_OBJECTS:engine-gfx>
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
    )
  else()
    add_executable(game-client WIN32
      ${CLIENT_SRC}
      ${CLIENT_ICON}
      ${CLIENT_MANIFEST}
      ${DEPS_CLIENT}
      $<TARGET_OBJECTS:engine-gfx>
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
    )
  endif()
  add_dependencies(game-client generate_content_types)
  if(QMCLIENT_ENABLE_TRACY)
    # 主循环帧标记与 Swap 区（qm_tracy.cpp 实现亦在 CLIENT_SRC 内）
    target_compile_definitions(game-client PRIVATE QMCLIENT_TRACY_ENABLED)
    target_link_libraries(game-client TracyClient)
  endif()
  if(TARGET qm-nmt-hook64)
    add_dependencies(game-client qm-nmt-hook64 qm-nmt-helper qm-nmt-bootstrap)
    add_custom_command(TARGET game-client POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:qm-nmt-hook64>" "$<TARGET_FILE_DIR:game-client>/qm-nmt-hook64.dll"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:qm-nmt-helper>" "$<TARGET_FILE_DIR:game-client>/qm-nmt-helper.exe"
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:qm-nmt-bootstrap>" "$<TARGET_FILE_DIR:game-client>/$<TARGET_FILE_NAME:qm-nmt-bootstrap>"
      COMMENT "Copying Netease hook helper and bootstrap")
  endif()
  if(TARGET qm-soda-helper)
    add_dependencies(game-client qm-soda-helper)
    add_custom_command(TARGET game-client POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:qm-soda-helper>" "$<TARGET_FILE_DIR:game-client>/qm-soda-helper.exe"
      COMMENT "Copying SodaMusic hook helper")
  endif()
  if(TARGET qm-music-helper)
    add_dependencies(game-client qm-music-helper)
    add_custom_command(TARGET game-client POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "$<TARGET_FILE:qm-music-helper>" "$<TARGET_FILE_DIR:game-client>/qm-music-helper.exe"
      COMMENT "Copying Kugou and QQ Music helper")
  endif()
  if(VULKAN)
    add_dependencies(game-client build_vulkan_shaders)
  endif()
  if(METAL)
    add_dependencies(game-client build_metal_shaders)
  endif()
  set_property(TARGET game-client
      PROPERTY OUTPUT_NAME ${CLIENT_EXECUTABLE}
  )
  qm_attach_windows_versioninfo(game-client DESCRIPTION "QmClient")
  if(TARGET_OS STREQUAL "harmonyos")
    set_target_properties(game-client PROPERTIES OUTPUT_NAME main)
    target_link_libraries(game-client ace_napi.z ace_ndk.z hilog_ndk.z)
    include(src/harmonyos/StageClient.cmake)
  endif()
  target_link_libraries(game-client game-client-common)
  if(QMCLIENT_CANDIDATE_BUILD)
    target_compile_definitions(game-client PRIVATE QMCLIENT_CANDIDATE_BUILD=1)
  endif()
  if(QMCLIENT_PORTABLE)
    target_compile_definitions(game-client PRIVATE CONF_QMCLIENT_PORTABLE)
  elseif(QMCLIENT_TEST_STORAGE)
    target_compile_definitions(game-client PRIVATE CONF_QMCLIENT_TEST_STORAGE)
  endif()
  if(TARGET_OS STREQUAL "ios")
    set(IOS_INFO_PLIST "${PROJECT_BINARY_DIR}/ios-Info.plist")
    configure_file("${PROJECT_SOURCE_DIR}/scripts/ios/files/Info.plist.in" "${IOS_INFO_PLIST}")
    set_target_properties(game-client PROPERTIES
      MACOSX_BUNDLE_INFO_PLIST "${IOS_INFO_PLIST}"
      MACOSX_BUNDLE_GUI_IDENTIFIER "${IOS_BUNDLE_IDENTIFIER}"
      XCODE_ATTRIBUTE_PRODUCT_BUNDLE_IDENTIFIER "${IOS_BUNDLE_IDENTIFIER}"
      XCODE_ATTRIBUTE_TARGETED_DEVICE_FAMILY "1,2"
    )
    if(SDL3_COPY_DIRS)
      if(CMAKE_VERSION VERSION_LESS 3.20)
        message(FATAL_ERROR "iOS SDL3 framework embedding requires CMake 3.20 or newer")
      endif()
      set_target_properties(game-client PROPERTIES
        XCODE_ATTRIBUTE_LD_RUNPATH_SEARCH_PATHS "@executable_path/Frameworks"
        XCODE_EMBED_FRAMEWORKS "${SDL3_COPY_DIRS}"
        XCODE_EMBED_FRAMEWORKS_CODE_SIGN_ON_COPY ON
        XCODE_EMBED_FRAMEWORKS_REMOVE_HEADERS_ON_COPY ON
      )
    endif()
    if(IOS_USE_ASSET_CATALOG)
      target_sources(game-client PRIVATE "${PROJECT_SOURCE_DIR}/scripts/ios/files/Assets.xcassets")
      set_source_files_properties("${PROJECT_SOURCE_DIR}/scripts/ios/files/Assets.xcassets" PROPERTIES MACOSX_PACKAGE_LOCATION Resources)
      set_target_properties(game-client PROPERTIES XCODE_ATTRIBUTE_ASSETCATALOG_COMPILER_APPICON_NAME "AppIcon")
    endif()
    target_link_options(game-client PRIVATE "-ObjC")
    target_compile_options(game-client PRIVATE "-F${IOS_OPENGLES_FRAMEWORK_DIR}")
    add_custom_command(TARGET game-client POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/data $<TARGET_BUNDLE_DIR:game-client>/data
      COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/storage.cfg $<TARGET_BUNDLE_DIR:game-client>/storage.cfg
    )
    if(METAL)
      # data/ 源目录只有 qmclient.metal，运行期读取的是构建目录里链接出的
      # qmclient.metallib；不复制进 bundle 会让 iOS 上 Metal 初始化失败。
      foreach(file ${METAL_SHADER_FILE_LIST})
        get_filename_component(shader_dir "${file}" DIRECTORY)
        add_custom_command(TARGET game-client POST_BUILD
          COMMAND ${CMAKE_COMMAND} -E make_directory "$<TARGET_BUNDLE_DIR:game-client>/${shader_dir}"
          COMMAND ${CMAKE_COMMAND} -E copy_if_different "${PROJECT_BINARY_DIR}/${file}" "$<TARGET_BUNDLE_DIR:game-client>/${file}"
          COMMENT "Copying Metal shader library into the iOS bundle")
      endforeach()
    endif()
  endif()
  if(STEAMAPI_RUNTIME_FILE)
    add_custom_command(TARGET game-client POST_BUILD
      COMMAND ${CMAKE_COMMAND} -E copy_if_different "${STEAMAPI_RUNTIME_FILE}" "$<TARGET_FILE_DIR:game-client>/${STEAMAPI_RUNTIME_FILE_NAME}"
      COMMENT "Copying official Steam API runtime")
  endif()
  if(MSVC)
    target_compile_options(game-client PRIVATE /bigobj) # TClient, required for ChaiScript
    target_link_options(game-client PRIVATE /ENTRY:mainCRTStartup)
    # Work around MSVC LTCG ICEs in heavy client translation units by excluding only
    # those files from whole-program optimization while keeping IPO enabled elsewhere.
    set_source_files_properties(
      src/game/client/components/qmclient/jelly_tee.cpp
      src/game/client/components/qmclient/scripting/impl.cpp
      PROPERTIES
      COMPILE_OPTIONS "$<$<CONFIG:Release>:/GL->;$<$<CONFIG:RelWithDebInfo>:/GL->")
  endif()

  if(WIN32 AND NOT MSVC AND NOT ENABLE_IPO)
    target_compile_options(game-client PRIVATE -Wa,-mbig-obj) # TClient, required for ChaiScript
  endif()

  if(STEAMAPI_KIND STREQUAL SHARED OR DISCORD_DYNAMIC)
    set_own_rpath(game-client)
  endif()

  if(TARGET sync_runtime_data)
    add_dependencies(game-client sync_runtime_data)
  endif()

  if(GLEW_BUNDLED)
    target_compile_definitions(game-client PRIVATE CONF_GLEW_HAS_CONTEXT_INIT)
  endif()

  if(VULKAN)
    target_compile_definitions(game-client PRIVATE CONF_BACKEND_VULKAN)
  endif()

  if(TARGET_OS STREQUAL "emscripten")
    target_link_options(game-client PRIVATE
      "-sEXPORTED_FUNCTIONS=['_main','_EmscriptenCallbackDropFile','_EmscriptenCallbackQuit']")
  endif()

  list(APPEND TARGETS_OWN game-client)
  list(APPEND TARGETS_LINK game-client)

  if(TARGET_OS STREQUAL "windows")
    # 显式真实网络验收工具，不加入默认构建或离线测试。
    add_executable(qm-update-download-probe EXCLUDE_FROM_ALL
      qmclient_scripts/integration/update_download_probe.cpp
      src/game/client/components/qmclient/update_proxy.cpp
      src/game/client/components/qmclient/update_manifest.cpp
      src/game/client/components/qmclient/update_version.cpp
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
      ${DEPS}
    )
    target_link_libraries(qm-update-download-probe PRIVATE ${LIBS} winhttp bcrypt ws2_32)
    qm_attach_windows_versioninfo(qm-update-download-probe DESCRIPTION "QmClient Update Download Probe")
    list(APPEND TARGETS_OWN qm-update-download-probe)
    list(APPEND TARGETS_LINK qm-update-download-probe)
    # 更新窗口跟安装器共用同一套自绘外观：图标和左侧品牌图直接取安装器素材，
    # 清单负责 PerMonitorV2，否则 D2D 画出来会被系统按位图放大成糊的。
    set(QM_UPDATER_ICON "${CMAKE_CURRENT_SOURCE_DIR}/qmclient_scripts/installer/assets/setup-icon.ico")
    set(QM_UPDATER_ARTWORK "${CMAKE_CURRENT_SOURCE_DIR}/qmclient_scripts/installer/assets/setup-mascot.png")
    if(CMAKE_CXX_COMPILER_ARCHITECTURE_ID STREQUAL "ARM64")
      set(QM_UPDATER_MANIFEST_ARCH "arm64")
    else()
      set(QM_UPDATER_MANIFEST_ARCH "amd64")
    endif()
    set(QM_UPDATER_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/updater.manifest")
    configure_file(src/qm/update/updater.manifest.in "${QM_UPDATER_MANIFEST}" @ONLY)
    # 版本资源：窗口左侧品牌区读 FileVersion，缺了那行就不显示。
    set(QM_UPDATER_VERSION ${QMCLIENT_PACKAGE_VERSION})
    configure_file(src/qm/update/updater.rc.in "${CMAKE_CURRENT_BINARY_DIR}/updater.rc" @ONLY)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/updater.rc" PROPERTIES OBJECT_DEPENDS "${QM_UPDATER_ICON};${QM_UPDATER_ARTWORK};${QM_UPDATER_MANIFEST}")
    add_executable(qm-client-updater WIN32 src/qm/update/updater_main.cpp src/qm/update/update_window.cpp src/qm/ui/self_drawn_window.cpp "${CMAKE_CURRENT_BINARY_DIR}/updater.rc")
    set_property(TARGET qm-client-updater PROPERTY OUTPUT_NAME QmClient-Updater)
    target_link_libraries(qm-client-updater rust_qm_update ${PLATFORM_LIBS} comctl32.lib d2d1 dwrite dwmapi windowscodecs ole32 shell32 uxtheme d3d11 dxgi dcomp)
    # 更新器走 D3D11 + DXGI 交换链 + DirectComposition，这套 API 是 Win8 才有的。
    # dcomp.h 整体被 #if NTDDI_VERSION >= NTDDI_WIN8 包住，工程全局的 Vista 目标
    # 会让它变成空文件，所以只给这一个目标提高门槛（不影响客户端本体）。
    target_compile_definitions(qm-client-updater PRIVATE NTDDI_VERSION=0x06020000 _WIN32_WINNT=0x0602)
    if(MSVC)
      target_link_options(qm-client-updater PRIVATE /ENTRY:wWinMainCRTStartup /MANIFEST:NO)
    endif()
    list(APPEND TARGETS_OWN qm-client-updater)
    list(APPEND TARGETS_LINK qm-client-updater)
    # 卸载器复用更新窗口的自绘管线，只替换标题和确认/完成按钮。
    set(QM_UNINSTALLER_ICON "${QM_UPDATER_ICON}")
    set(QM_UNINSTALLER_ARTWORK "${QM_UPDATER_ARTWORK}")
    set(QM_UNINSTALLER_MANIFEST_ARCH "${QM_UPDATER_MANIFEST_ARCH}")
    set(QM_UNINSTALLER_MANIFEST "${CMAKE_CURRENT_BINARY_DIR}/uninstaller.manifest")
    configure_file(src/qm/uninstall/uninstall.manifest.in "${QM_UNINSTALLER_MANIFEST}" @ONLY)
    set(QM_UNINSTALLER_VERSION ${QMCLIENT_PACKAGE_VERSION})
    configure_file(src/qm/uninstall/uninstall.rc.in "${CMAKE_CURRENT_BINARY_DIR}/uninstaller.rc" @ONLY)
    set_source_files_properties("${CMAKE_CURRENT_BINARY_DIR}/uninstaller.rc" PROPERTIES OBJECT_DEPENDS "${QM_UPDATER_ICON};${QM_UPDATER_ARTWORK};${QM_UNINSTALLER_MANIFEST}")
    add_executable(qm-client-uninstaller WIN32 src/qm/uninstall/uninstall_main.cpp src/qm/update/update_window.cpp src/qm/ui/self_drawn_window.cpp "${CMAKE_CURRENT_BINARY_DIR}/uninstaller.rc")
    set_property(TARGET qm-client-uninstaller PROPERTY OUTPUT_NAME QmClient-Uninstaller)
    target_link_libraries(qm-client-uninstaller PRIVATE ${PLATFORM_LIBS} comctl32.lib d2d1 dwrite dwmapi windowscodecs ole32 shell32 uxtheme d3d11 dxgi dcomp uuid)
    target_compile_definitions(qm-client-uninstaller PRIVATE
      "$<$<COMPILE_LANGUAGE:CXX>:NTDDI_VERSION=0x06020000>"
      "$<$<COMPILE_LANGUAGE:CXX>:_WIN32_WINNT=0x0602>")
    if(MSVC)
      target_link_options(qm-client-uninstaller PRIVATE /ENTRY:wWinMainCRTStartup /MANIFEST:NO)
    endif()
    list(APPEND TARGETS_OWN qm-client-uninstaller)
    list(APPEND TARGETS_LINK qm-client-uninstaller)
  endif()

endif()


########################################################################
# SERVER
########################################################################

if(SERVER)
  # Sources
  set_src(ANTIBOT_SRC GLOB src/antibot
    antibot_data.h
    antibot_interface.h
    antibot_null.cpp
  )

  set_src(ENGINE_SERVER_WITHOUT_MAIN GLOB_RECURSE src/engine/server
    antibot.cpp
    antibot.h
    authmanager.cpp
    authmanager.h
    databases/connection.cpp
    databases/connection.h
    databases/connection_pool.cpp
    databases/connection_pool.h
    databases/mysql.cpp
    databases/sqlite.cpp
    main.cpp
    name_ban.cpp
    name_ban.h
    qm_input_probe.h
    register.cpp
    register.h
    server.cpp
    server.h
    server_logger.cpp
    server_logger.h
    snap_id_pool.cpp
    snap_id_pool.h
    sql_string_helpers.cpp
    sql_string_helpers.h
    upnp.cpp
    upnp.h
  )

  list(REMOVE_ITEM ENGINE_SERVER_WITHOUT_MAIN "${PROJECT_SOURCE_DIR}/src/engine/server/main.cpp")

  set_src(GAME_SERVER GLOB_RECURSE src/game/server
    ddracechat.cpp
    ddracecommands.cpp
    entities/character.cpp
    entities/character.h
    entities/door.cpp
    entities/door.h
    entities/dragger.cpp
    entities/dragger.h
    entities/dragger_beam.cpp
    entities/dragger_beam.h
    entities/gun.cpp
    entities/gun.h
    entities/laser.cpp
    entities/laser.h
    entities/light.cpp
    entities/light.h
    entities/pickup.cpp
    entities/pickup.h
    entities/plasma.cpp
    entities/plasma.h
    entities/projectile.cpp
    entities/projectile.h
    entity.cpp
    entity.h
    eventhandler.cpp
    eventhandler.h
    gamecontext.cpp
    gamecontext.h
    gamecontroller.cpp
    gamecontroller.h
    gamemodes/ddnet.cpp
    gamemodes/ddnet.h
    gamemodes/mod.cpp
    gamemodes/mod.h
    gameworld.cpp
    gameworld.h
    interactions.cpp
    interactions.h
    mutes.cpp
    player.cpp
    player.h
    playermapping.cpp
    playermapping.h
    save.cpp
    save.h
    score.cpp
    score.h
    scoreworker.cpp
    scoreworker.h
    teams.cpp
    teams.h
    teehistorian.cpp
    teehistorian.h
    teeinfo.cpp
    teeinfo.h
  )
  set(GAME_GENERATED_SERVER
    "src/generated/server_data.cpp"
    "src/generated/server_data.h"
    "src/generated/wordlist.h"
  )
  set(SERVER_SRC ${ENGINE_SERVER_WITHOUT_MAIN} ${GAME_SERVER} ${GAME_GENERATED_SERVER})
  if(TARGET_OS STREQUAL "windows")
    set(SERVER_ICON "other/icons/DDNet-Server.rc")
  else()
    set(SERVER_ICON)
  endif()

  # Antibot
  if(ANTIBOT)
    set(TARGET_ANTIBOT antibot)
    add_library(${TARGET_ANTIBOT} SHARED ${ANTIBOT_SRC})
    list(APPEND TARGETS_OWN ${TARGET_ANTIBOT})
  endif()

  # Libraries
  set(LIBS_SERVER
    ${MINIUPNPC_LIBRARIES}
    ${MYSQL_LIBRARIES}
    ${TARGET_ANTIBOT}

    ${LIBS}
  )

  add_library(game-server-common INTERFACE)
  target_link_libraries(game-server-common INTERFACE ${LIBS_SERVER})

  add_library(game-server-without-main OBJECT
      ${DEPS}
      ${SERVER_SRC}
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
  )
  set_property(TARGET game-server-without-main
      PROPERTY OUTPUT_NAME ${SERVER_EXECUTABLE}
  )
  target_link_libraries(game-server-without-main game-server-common)
  if(QMCLIENT_TEST_STORAGE)
    # 只在隔离开发构建中编入回环服输入核对。正常服务端不保留探针分支。
    target_compile_definitions(game-server-without-main PRIVATE CONF_QMCLIENT_TEST_SERVER_INPUT)
  endif()
  list(APPEND TARGETS_OWN game-server-without-main)
  list(APPEND TARGETS_LINK game-server-without-main)

  # Target
  if(TARGET_OS STREQUAL "android")
    add_library(game-server SHARED
      ${DEPS}
      $<TARGET_OBJECTS:game-server-without-main>
      "${PROJECT_SOURCE_DIR}/src/engine/server/main.cpp"
      src/android/jni_calls.h
      src/android/jni_server.h
      ${SERVER_ICON}
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
    )
  else()
    add_executable(game-server
      ${DEPS}
      "${PROJECT_SOURCE_DIR}/src/engine/server/main.cpp"
      ${SERVER_ICON}
      $<TARGET_OBJECTS:game-server-without-main>
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
    )
  endif()
  set_property(TARGET game-server
      PROPERTY OUTPUT_NAME ${SERVER_EXECUTABLE}
  )
  qm_attach_windows_versioninfo(game-server DESCRIPTION "QmClient Server")
  target_link_libraries(game-server game-server-common)
  list(APPEND TARGETS_OWN game-server)
  list(APPEND TARGETS_LINK game-server)

  if(TARGET_OS AND TARGET_OS STREQUAL "mac")
    set(SERVER_LAUNCHER_SRC src/macos/server.mm)
    add_executable(game-server-launcher ${SERVER_LAUNCHER_SRC})
    set_property(TARGET game-server-launcher
        PROPERTY OUTPUT_NAME ${SERVER_EXECUTABLE}-Launcher
    )
    target_link_libraries(game-server-launcher ${COCOA})
    list(APPEND TARGETS_OWN game-server-launcher)
    list(APPEND TARGETS_LINK game-server-launcher)
  endif()
endif()

# Targets for compatibility with build commands previously available with Makefiles
if(CMAKE_GENERATOR MATCHES ".*Makefiles.*")
  if(TARGET game-client)
    add_custom_target(${CLIENT_EXECUTABLE})
    add_dependencies(${CLIENT_EXECUTABLE} game-client)
  endif()
  if(TARGET game-server)
    add_custom_target(${SERVER_EXECUTABLE})
    add_dependencies(${SERVER_EXECUTABLE} game-server)
  endif()
endif()

########################################################################
# VARIOUS TARGETS
########################################################################

if(TOOLS)
  set(TARGETS_TOOLS)
  set_src(TOOLS_SRC GLOB src/tools
    config_common.h
    config_retrieve.cpp
    config_store.cpp
    crapnet.cpp
    demo_extract_chat.cpp
    dilate.cpp
    dummy_map.cpp
    map_convert_07.cpp
    map_diff.cpp
    map_extract.cpp
    map_find_env.cpp
    map_render.cpp
    map_generator.cpp
    map_optimize.cpp
    map_replace_area.cpp
    map_replace_image.cpp
    map_resave.cpp
    map_test.cpp
    packetgen.cpp
    stun.cpp
    twping.cpp
    unicode_confusables.cpp
    uuid.cpp
  )
  set(MAP_RENDER_NATIVE OFF)
  if(CLIENT AND TARGET_OS STREQUAL "mac" AND METAL)
    set(MAP_RENDER_NATIVE METAL)
  elseif(CLIENT AND VULKAN AND TARGET_OS MATCHES "^(windows|linux)$")
    set(MAP_RENDER_NATIVE VULKAN)
  endif()
  foreach(ABS_T ${TOOLS_SRC})
    file(RELATIVE_PATH T "${PROJECT_SOURCE_DIR}/src/tools/" ${ABS_T})
    if(T MATCHES "\\.cpp$")
      string(REGEX REPLACE "\\.cpp$" "" TOOL "${T}")
      if(TOOL MATCHES "^map_render$" AND NOT EGL_FOUND AND NOT MAP_RENDER_NATIVE)
        continue()
      endif()
      set(TOOL_DEPS ${DEPS})
      set(TOOL_LIBS ${LIBS} rust_engine_shared)
      unset(EXTRA_TOOL_SRC)
      if(TOOL MATCHES "^(dilate|map_convert_07|map_optimize|map_extract|map_replace_image)$")
        list(APPEND TOOL_INCLUDE_DIRS ${PNG_INCLUDE_DIRS} ${WebP_INCLUDE_DIRS})
        list(APPEND TOOL_DEPS $<TARGET_OBJECTS:engine-gfx>)
        list(APPEND TOOL_LIBS ${PNG_LIBRARIES} ${WebP_LIBRARIES})
      endif()
      if(TOOL MATCHES "^config_")
        list(APPEND EXTRA_TOOL_SRC "src/tools/config_common.h")
      endif()
      if(TOOL MATCHES "^map_generator$")
        list(APPEND EXTRA_TOOL_SRC
          "src/tools/map_generator/generator.cpp"
          "src/tools/map_generator/generator.h"
        )
      endif()
      if(TOOL MATCHES "^map_render$")
        list(APPEND TOOL_INCLUDE_DIRS ${PNG_INCLUDE_DIRS} ${FREETYPE_INCLUDE_DIRS} ${GLEW_INCLUDE_DIRS})
        list(APPEND TOOL_DEPS $<TARGET_OBJECTS:engine-gfx>)
        list(APPEND TOOL_LIBS ${PNG_LIBRARIES} ${FREETYPE_LIBRARIES} ${WebP_LIBRARIES} ${CMAKE_DL_LIBS})
        if(EGL_FOUND)
          list(APPEND TOOL_DEPS ${GLEW_DEP})
          list(APPEND TOOL_LIBS ${GLEW_LIBRARIES} EGL::EGL ${OPENGL_gl_LIBRARY})
        endif()
        if(MAP_RENDER_NATIVE)
          list(APPEND TOOL_INCLUDE_DIRS ${SDL3_INCLUDE_DIRS})
          list(APPEND TOOL_LIBS ${SDL3_LIBRARIES})
        endif()
      endif()
      set(EXCLUDE_FROM_ALL)
      if(DEV)
        set(EXCLUDE_FROM_ALL EXCLUDE_FROM_ALL)
      endif()
      add_executable(${TOOL} ${EXCLUDE_FROM_ALL}
        ${TOOL_DEPS}
        src/tools/${TOOL}.cpp
        ${EXTRA_TOOL_SRC}
        $<TARGET_OBJECTS:engine-shared>
        $<TARGET_OBJECTS:game-shared>
        $<TARGET_OBJECTS:rust-bridge-shared>
      )
      qm_attach_windows_versioninfo(${TOOL} DESCRIPTION "QmClient ${TOOL}")
      target_include_directories(${TOOL} SYSTEM PRIVATE ${TOOL_INCLUDE_DIRS})
      target_link_libraries(${TOOL} ${TOOL_LIBS})
      if(TOOL MATCHES "^map_render$")
        target_sources(map_render PRIVATE
          src/engine/client/graphics_threaded.cpp
          src/engine/client/material_surface.cpp
          src/engine/client/backend_egl.cpp
          src/engine/client/backend/backend_base.cpp
          src/engine/client/backend_threaded.cpp
          src/engine/client/blocklist_driver.cpp
          src/engine/client/warning.cpp
          src/game/map/map_renderer.cpp
          src/game/map/render_layer.cpp
          src/game/map/render_map.cpp
          src/game/map/envelope_eval.cpp
          src/game/map/render_component.cpp
          src/game/map/envelope_extrema.cpp
          ${PROJECT_BINARY_DIR}/src/generated/client_data.h
        )
        target_include_directories(map_render PRIVATE ${PROJECT_BINARY_DIR})
        target_compile_definitions(map_render PRIVATE BACKEND_NO_SDL)
        if(EGL_FOUND)
          target_compile_definitions(map_render PRIVATE CONF_HEADLESS_EGL)
          target_sources(map_render PRIVATE
          src/engine/client/backend/opengl/backend_opengl.cpp
          src/engine/client/backend/opengl/backend_opengl3.cpp
          src/engine/client/backend/opengl/backend_opengl3_qm_pipelines.cpp
          src/engine/client/backend/opengl/backend_opengl_qm_render_targets.cpp
          src/engine/client/backend/opengl/opengl_sl.cpp
          src/engine/client/backend/opengl/opengl_sl_program.cpp
          src/engine/client/backend/glsl_shader_compiler.cpp
          )
        endif()
        if(MAP_RENDER_NATIVE STREQUAL "VULKAN")
          target_sources(map_render PRIVATE src/engine/client/backend/vulkan/backend_vulkan.cpp src/engine/client/backend/vulkan/backend_vulkan_qm_ext.cpp)
          target_compile_definitions(map_render PRIVATE CONF_BACKEND_VULKAN)
          target_include_directories(map_render SYSTEM PRIVATE ${VULKAN_INCLUDE_DIRS})
          target_link_libraries(map_render ${VULKAN_LIBRARIES})
          if(TARGET build_vulkan_shaders)
            add_dependencies(map_render build_vulkan_shaders)
          endif()
        elseif(MAP_RENDER_NATIVE STREQUAL "METAL")
          target_sources(map_render PRIVATE
            src/engine/client/backend/metal/backend_metal.mm
            src/engine/client/backend/metal/metal_frame_state.cpp
            src/engine/client/backend/metal/metal_render_target_state.cpp
          )
          target_compile_definitions(map_render PRIVATE CONF_BACKEND_METAL CONF_BACKEND_METAL_READY)
          target_link_libraries(map_render "-framework Metal" "-framework QuartzCore" "-framework Foundation")
          if(TARGET build_metal_shaders)
            add_dependencies(map_render build_metal_shaders)
          endif()
        endif()
        if(GLEW_BUNDLED)
          target_compile_definitions(map_render PRIVATE CONF_GLEW_HAS_CONTEXT_INIT)
        endif()
      endif()
      list(APPEND TARGETS_TOOLS ${TOOL})
    endif()
  endforeach()

  list(APPEND TARGETS_OWN ${TARGETS_TOOLS})
  list(APPEND TARGETS_LINK ${TARGETS_TOOLS})

  add_custom_target(tools DEPENDS ${TARGETS_TOOLS})
endif()
add_custom_target(everything DEPENDS ${TARGETS_OWN})

########################################################################
# CHECKSUM
########################################################################

if(DEV)
  # Only do minimal checksumming in a DEV build.
  set(CHECKSUM_SRC)
endif()
list(APPEND CHECKSUM_SRC
  ${PROJECT_SOURCE_DIR}/CMakeLists.txt
  ${PROJECT_SOURCE_DIR}/scripts/checksum.py
)
configure_file(cmake/checksummed_extra.txt checksummed_extra.txt)
string(REPLACE ";" "\n" CHECKSUM_SRC_FILE "${CHECKSUM_SRC}")
file(WRITE ${PROJECT_BINARY_DIR}/checksummed_files.txt ${CHECKSUM_SRC_FILE})

add_custom_command(OUTPUT ${PROJECT_BINARY_DIR}/src/generated/checksum.cpp
  COMMAND ${Python3_EXECUTABLE}
    scripts/checksum.py
    ${PROJECT_BINARY_DIR}/checksummed_files.txt
    ${PROJECT_BINARY_DIR}/checksummed_extra.txt
    > ${PROJECT_BINARY_DIR}/src/generated/checksum.cpp
  WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
  DEPENDS
    ${CHECKSUM_SRC}
    ${PROJECT_BINARY_DIR}/checksummed_files.txt
    ${PROJECT_BINARY_DIR}/checksummed_extra.txt
    scripts/checksum.py
)

########################################################################
# TESTS
########################################################################

if(QM_GTEST_LIBRARIES AND SERVER)
  # 测试显式注册；目录递归发现和遗漏清单由 test_inventory.py 核对。
  set(TESTS
    src/test/unit/qmclient/settings/qm_card_wiki_test.cpp
    src/test/unit/qmclient/settings/qm_wiki_markdown_test.cpp
    src/test/unit/qmclient/settings/qm_assets_library_sort_test.cpp
    src/test/unit/qmclient/settings/qm_assets_preview_layout_test.cpp
    src/test/unit/qmclient/settings/qm_anti_ping_players_settings_test.cpp
    src/test/integration/qmclient/settings/qm_wiki_editor_test.cpp
    src/test/unit/qmclient/ui/settings_card_info_test.cpp
    src/test/unit/qmclient/ui/settings_card_text_state_test.cpp
    src/test/unit/qmclient/ui/qm_list_entry_animation_test.cpp
    src/test/unit/qmclient/ui/qm_localized_labels_test.cpp
    src/test/unit/engine/steam_client_path_test.cpp
    src/test/unit/client/android_asset_unpack_test.cpp
    src/test/unit/client/android_asset_integrity_test.cpp
    src/test/unit/client/android_jni_calls_test.cpp
    src/test/unit/client/android_jni_string_test.cpp
    src/test/unit/client/client_scene_test.cpp
    src/test/unit/client/frame_scheduler_test.cpp
    src/test/unit/client/player_profiles_test.cpp
    src/test/unit/client/controls_input_reset_test.cpp
    src/test/unit/client/qpi_input_test.cpp
    src/test/unit/client/qpi_prediction_test.cpp
    src/test/unit/client/qpi_presentation_test.cpp
    src/test/unit/client/shot_interval_test.cpp
    src/test/unit/client/local_server_launch_test.cpp
    src/test/unit/client/android_jni_server_string_test.cpp
    src/test/unit/client/android_jni_server_test.cpp
    src/test/integration/client/android_jni_roundtrip_test.cpp
    src/test/integration/client/local_server_launch_jni_test.cpp
    src/test/integration/client/android_asset_integrity_test.cpp
    src/test/integration/engine/linereader_budget_test.cpp
    src/test/integration/engine/sixup_map_change_test.cpp
    src/test/integration/engine/map_download_request_test.cpp
    src/test/integration/engine/map_download_file_test.cpp
    src/test/integration/engine/message_repack_test.cpp
    src/test/integration/engine/client_snapshot_ticks_test.cpp
    src/test/unit/engine/network_wait_test.cpp
    src/test/unit/engine/snapshot_assembly_test.cpp
    src/test/unit/engine/map_download_progress_test.cpp
    src/test/unit/engine/qm_background_refresh_test.cpp
    src/test/unit/engine/qm_input_margin_test.cpp
    src/test/unit/engine/frame_pacer_test.cpp
    src/test/unit/engine/input_timing_test.cpp
    src/test/unit/engine/prediction_timeline_test.cpp
    src/test/unit/engine/graphics/vulkan_gpu_clock_test.cpp
    src/test/unit/engine/prediction_window_test.cpp
    src/test/unit/engine/qm_join_watchdog_test.cpp
    src/test/unit/engine/unpacker_raw_test.cpp
    src/test/unit/engine/packer_boundary_test.cpp
    src/test/unit/engine/unpacker_boundary_test.cpp
    src/test/integration/engine/sixup_server_info_test.cpp
    src/test/unit/engine/unpacker_remaining_test.cpp
    src/test/unit/engine/server_info_update_test.cpp
    src/test/integration/engine/server_info_client_test.cpp
    src/test/integration/engine/sixup_connless_test.cpp
    src/test/integration/engine/stun_controller_test.cpp
    src/test/integration/engine/uuid_boundaries_test.cpp
    src/test/integration/client/android_asset_unpack_test.cpp
    src/test/integration/engine/steam_client_path_test.cpp
    src/test/unit/engine/steam_startup_test.cpp
    src/test/unit/engine/sixup_system_messages_test.cpp
    src/test/unit/qmclient/ui/settings_toggle_grid_test.cpp
    src/test/unit/qmclient/ui/settings_choice_grid_test.cpp
    src/test/unit/qmclient/ui/QmAnimTest.cpp
    src/test/unit/qmclient/ui/QmAnimSpringTest.cpp
    src/test/unit/qmclient/ui/QmAnimCoreTest.cpp
    src/test/unit/qmclient/ui/qm_animation_completion_test.cpp
    src/test/unit/qmclient/ui/qm_animation_resolver_lifetime_test.cpp
    src/test/unit/qmclient/ui/qm_animation_motion_disable_test.cpp
    src/test/contract/qmclient/ui/qm_anim_contract_test.cpp
    src/test/unit/qmclient/ui/QmAnimDropdownTest.cpp
    src/test/unit/qmclient/ui/qm_dropdown_search_allocation_test.cpp
    src/test/unit/qmclient/ui/qm_dropdown_selection_bounds_test.cpp
    src/test/unit/qmclient/ui/QmAnimFormsTest.cpp
    src/test/unit/qmclient/ui/QmDiscreteSliderTest.cpp
    src/test/unit/qmclient/ui/QmAnimScrollTest.cpp
    src/test/unit/qmclient/ui/QmListRowFeedbackTest.cpp
    src/test/unit/qmclient/ui/QmAnimTreeTest.cpp
    src/test/unit/qmclient/ui/qm_icon_policy_test.cpp
    src/test/unit/qmclient/ui/qm_password_icon_test.cpp
    src/test/unit/qmclient/ui/qm_icon_swap_test.cpp
    src/test/unit/qmclient/ui/qm_icon_diagnostics_test.cpp
    src/test/unit/qmclient/ui/qm_signal_icon_font_size_test.cpp
    src/test/unit/qmclient/ui/qm_signal_icon_color_test.cpp
    src/test/unit/qmclient/ui/qm_font_icon_cmap_test.cpp
    src/test/unit/qmclient/client/qm_render_pipeline_contract_test.cpp
    src/test/contract/qmclient/client/qm_phosphor_resource_contract_test.cpp
    src/test/contract/qmclient/ui/qm_font_icon_resource_contract_test.cpp
    src/test/unit/qmclient/ui/QmLayoutTest.cpp
    src/test/unit/qmclient/ui/QmColorPickerColorTest.cpp
    src/test/unit/qmclient/ui/QmColorPickerPaletteTest.cpp
    src/test/unit/qmclient/ui/qm_input_focus_glow_test.cpp
    src/test/unit/qmclient/ui/qm_secondary_button_style_test.cpp
    src/test/unit/qmclient/ui/qm_first_launch_layout_test.cpp
    src/test/unit/qmclient/ui/qm_onboarding_layout_test.cpp
    src/test/unit/qmclient/ui/qm_list_card_layout_test.cpp
    src/test/unit/qmclient/ui/qm_font_fit_test.cpp
    src/test/unit/qmclient/ui/qm_page_title_group_test.cpp
    src/test/unit/qmclient/ui/qm_browser_bottom_inset_test.cpp
    src/test/unit/qmclient/ui/qm_browser_friend_actions_test.cpp
    src/test/unit/qmclient/ui/qm_gallery_layout_test.cpp
    src/test/unit/qmclient/ui/qm_ui_tag_test.cpp
    src/test/unit/qmclient/ui/qm_icon_action_strip_test.cpp
    src/test/unit/qmclient/ui/qm_local_map_tags_test.cpp
    src/test/integration/qmclient/client/qm_local_map_tags_storage_test.cpp
    src/test/unit/qmclient/ui/qm_media_cover_spin_test.cpp
    src/test/unit/qmclient/ui/qm_media_session_pick_test.cpp
    src/test/unit/qmclient/ui/qm_button_surface_radius_test.cpp
    src/test/unit/qmclient/ui/qm_dropdown_trigger_layout_test.cpp
    src/test/contract/qmclient/client/qm_afk_presentation_contract_test.cpp
    src/test/unit/qmclient/client/qm_blank_asset_fallback_test.cpp
    src/test/unit/qmclient/client/qm_spectator_selector_layout_test.cpp
    src/test/unit/qmclient/client/qm_shortcut_held_bind_test.cpp
    src/test/unit/qmclient/client/qm_spectator_tele_search_test.cpp
    src/test/unit/qmclient/client/qm_spectator_friend_priority_test.cpp
    src/test/unit/qmclient/client/qm_mobile_spectator_test.cpp
    src/test/unit/qmclient/client/qm_media_open_test.cpp
    src/test/unit/qmclient/client/qm_friend_enter_tracker_test.cpp
    src/test/integration/qmclient/client/qm_friend_enter_notify_test.cpp
    src/test/unit/qmclient/client/qm_friend_online_tracker_test.cpp
    src/test/unit/qmclient/client/qm_friend_online_transaction_test.cpp
    src/test/integration/qmclient/client/qm_friend_online_scan_test.cpp
    src/test/integration/qmclient/client/qm_friend_online_notify_test.cpp
    src/test/unit/qmclient/client/qm_friend_last_seen_test.cpp
    src/test/integration/qmclient/client/qm_friend_last_seen_service_test.cpp
    src/test/unit/qmclient/client/qm_friends_category_drag_test.cpp
    src/test/unit/qmclient/client/qm_browser_friend_ui_id_test.cpp
    src/test/unit/qmclient/client/qm_browser_selection_test.cpp
    src/test/unit/engine/friends_revision_test.cpp
    src/test/unit/engine/friends_identity_test.cpp
    src/test/unit/engine/friends_pin_test.cpp
    src/test/unit/engine/input_packet_test.cpp
    src/test/unit/engine/input_ring_test.cpp
    src/test/integration/engine/friends_pin_persistence_test.cpp
    src/test/integration/engine/friends_note_persistence_test.cpp
    src/test/integration/qmclient/client/qm_browser_friend_pin_test.cpp
    src/test/integration/qmclient/client/qm_browser_friend_snapshot_test.cpp
    src/test/unit/qmclient/monitoring/qm_perf_diagnostics_test.cpp
    src/test/unit/qmclient/monitoring/qm_perf_config_snapshot_test.cpp
    src/test/unit/qmclient/monitoring/qm_perf_frame_batch_failure_test.cpp
    src/test/unit/qmclient/monitoring/qm_perf_mouse_test.cpp
    src/test/unit/qmclient/monitoring/qm_perf_json_test.cpp
    src/test/unit/qmclient/monitoring/qm_device_sampler_lifecycle_test.cpp
    src/test/unit/qmclient/monitoring/qm_device_sampler_failure_test.cpp
    src/test/integration/qmclient/monitoring/qm_device_sampler_recovery_test.cpp
    src/test/integration/qmclient/monitoring/qm_stutter_capture_logging_test.cpp
    src/test/unit/client/player_points_parse_test.cpp
    src/test/unit/qmclient/client/qm_ddnet_activity_test.cpp
    src/test/unit/qmclient/client/qm_player_points_cache_test.cpp
    src/test/integration/client/player_points_controller_test.cpp
    src/game/client/components/player_points.cpp
    src/test/support/player_points_component_boundary.cpp
    # 与独立分配故障目标同一实现：让 testrunner 里的原生分配注入真正生效。
    src/test/support/allocation_failure_new.cpp
    src/test/unit/qmclient/client/qm_item_render_math_test.cpp
    src/test/unit/qmclient/client/qm_glint_test.cpp
    src/test/integration/qmclient/client/qm_glint_graphics_test.cpp
    src/game/client/components/qmclient/qm_glint.cpp
    src/game/client/components/qmclient/qm_glint_mask.cpp
    src/test/unit/qmclient/client/qm_laser_render_test.cpp
    src/test/integration/qmclient/client/qm_laser_graphics_test.cpp
    src/game/client/components/qmclient/qm_laser_render.cpp
    src/test/unit/qmclient/client/qm_sixup_damage_display_test.cpp
    src/test/unit/qmclient/client/qm_particle_position_test.cpp
    src/test/integration/client/item_render_inputs_test.cpp
    src/test/unit/client/laser_positions_test.cpp
    src/test/unit/client/projectile_positions_test.cpp
    src/test/unit/client/collision_line_domain_test.cpp
    src/test/unit/client/map_settings_test.cpp
    src/test/unit/client/prediction_tick_shift_test.cpp
    src/test/unit/client/pickup_positions_test.cpp
    src/test/unit/client/plasma_movement_test.cpp
    src/test/integration/client/projectile_position_inputs_test.cpp
    src/test/integration/client/pickup_position_inputs_test.cpp
    src/test/integration/client/laser_position_inputs_test.cpp
    src/test/integration/client/camera_zoom_inputs_test.cpp
    src/test/unit/qmclient/client/qm_spectator_cursor_test.cpp
    src/test/unit/qmclient/client/qm_spectator_interpolation_test.cpp
    src/test/unit/qmclient/client/qm_spectator_selection_test.cpp
    src/test/unit/qmclient/client/qm_emoticon_deadline_test.cpp
    src/test/unit/qmclient/client/qm_emoticon_collision_bounds_test.cpp
    src/test/unit/qmclient/client/qm_emoticon_mask_build_test.cpp
    src/test/unit/qmclient/client/qm_community_icon_scan_test.cpp
    src/test/unit/qmclient/client/qm_community_icon_load_queue_test.cpp
    src/test/unit/qmclient/client/qm_community_icon_store_test.cpp
    src/test/integration/client/emoticon_collision_inputs_test.cpp
    src/test/integration/client/spectator_selection_inputs_test.cpp
    src/test/integration/qmclient/client/qm_extension_players_test.cpp
    src/test/integration/client/practice_gun_settings_test.cpp
    src/test/integration/client/vote_option_packet_test.cpp
    src/test/integration/client/translated_game_message_test.cpp
    src/test/integration/client/sound_pack_storage_test.cpp
    src/test/integration/qmclient/client/qm_audio_pack_export_test.cpp
    src/test/integration/qmclient/client/qm_audio_pack_candidates_test.cpp
    src/test/unit/qmclient/client/audio_pack_candidate_scan_test.cpp
    src/test/unit/qmclient/client/audio_pack_candidate_publication_test.cpp
    src/test/integration/base/directory_enumeration_resources_test.cpp
    src/test/integration/base/directory_checked_test.cpp
    src/test/integration/engine/storage_read_checked_test.cpp
    src/test/integration/engine/websocket_native_buffers_test.cpp
    src/test/integration/base/net_socket_allocation_test.cpp
    src/test/unit/base/socket_descriptor_test.cpp
    src/test/unit/client/skins/skin_resize_plan_test.cpp
    src/test/unit/qmclient/client/qm_player_points_request_test.cpp
    src/test/unit/qmclient/client/qm_gores_drown_tracker_test.cpp
    src/test/unit/qmclient/client/qm_gores_rescue_test.cpp
    src/test/unit/qmclient/client/qm_trail_geometry_test.cpp
    src/test/integration/qmclient/client/qm_map_upload_lifecycle_test.cpp
    src/test/integration/qmclient/client/qm_chat_emoji_resource_test.cpp
    src/test/integration/qmclient/client/qm_chat_emoji_load_test.cpp
    src/game/client/components/qmclient/chat_emoji_load.cpp
    src/test/integration/qmclient/client/qm_chat_post_send_failure_test.cpp
    src/test/integration/qmclient/client/qm_chat_history_test.cpp
    src/test/integration/qmclient/client/qm_chatbind_config_console_test.cpp
    src/test/integration/qmclient/client/qm_pie_menu_friend_command_test.cpp
    src/test/integration/qmclient/client/qm_markdown_cache_writer_test.cpp
    src/test/integration/qmclient/client/qm_skin_download_session_test.cpp
    src/test/integration/qmclient/client/qm_skin_outline_render_test.cpp
    src/test/integration/qmclient/client/qm_font_download_storage_test.cpp
    src/test/integration/qmclient/client/qm_font_store_catalog_test.cpp
    src/test/integration/qmclient/client/qmclient_users_parse_job_test.cpp
    src/test/integration/qmclient/client/qm_statistics_save_test.cpp
    src/test/integration/qmclient/client/qm_statistics_save_failure_test.cpp
    src/test/integration/qmclient/client/qm_statistics_file_test.cpp
    src/test/integration/engine/config_migration_backup_test.cpp
    src/test/integration/engine/qm_storage_layout_test.cpp
    src/test/integration/engine/qm_userdir_migration_test.cpp
    src/test/integration/qmclient/client/bounded_file_reader_test.cpp
    src/test/integration/qmclient/client/custom_community_info_test.cpp
    src/test/integration/qmclient/client/custom_community_cache_download_test.cpp
    src/test/integration/qmclient/client/qm_sponsors_draft_test.cpp
    src/test/integration/qmclient/client/rank_view_timeline_test.cpp
    src/test/integration/qmclient/client/qm_rank_demo_cache_test.cpp
    src/test/integration/qmclient/music/netease_shared_memory_readonly_test.cpp
    src/test/integration/qmclient/client/qm_screenshot_image_job_test.cpp
    src/test/integration/qmclient/client/qm_pose_capture_save_test.cpp
    src/test/unit/qmclient/client/qm_nameplate_text_cache_test.cpp
    src/test/unit/qmclient/client/qm_nameplate_layout_test.cpp
    src/test/unit/qmclient/client/qm_nameplate_coordinates_test.cpp
    src/test/integration/qmclient/client/qm_nameplate_coordinates_test.cpp
    src/test/integration/qmclient/client/qm_switch_countdown_timing_test.cpp
    src/test/unit/qmclient/client/qm_nameplate_text_effects_test.cpp
    src/test/unit/qmclient/client/qm_route_visited_test.cpp
    src/test/unit/qmclient/client/qm_ghost_start_detection_test.cpp
    src/test/unit/qmclient/client/qm_route_render_cache_test.cpp
    src/test/integration/qmclient/client/qm_client_lifecycle_marker_write_test.cpp
    src/test/integration/qmclient/client/qm_client_news_draft_file_test.cpp
    src/test/integration/qmclient/client/qm_map_route_cache_test.cpp
    src/test/unit/qmclient/monitoring/qm_stutter_sample_series_test.cpp
    src/test/unit/qmclient/monitoring/qm_stutter_capture_test.cpp
    src/test/unit/qmclient/monitoring/qm_stutter_episode_test.cpp
    src/test/unit/qmclient/client/qm_map_upload_multipart_test.cpp
    src/test/unit/qmclient/client/qm_map_upload_response_test.cpp
    src/test/unit/qmclient/music/qm_music_hook_protocol_test.cpp
    src/test/contract/qmclient/ui/qm_dither_banding_contract_test.cpp
    src/test/contract/qmclient/ui/qm_ui_presentation_contract_test.cpp
    src/test/unit/qmclient/ui/QmUiTokensTest.cpp
    src/test/unit/qmclient/ui/qm_bind_studio_layout_test.cpp
    src/test/unit/qmclient/ui/qm_progress_ring_test.cpp
    src/test/unit/qmclient/ui/qm_ime_candidate_layout_test.cpp
    src/test/unit/qmclient/ui/qm_ime_render_state_test.cpp
    src/test/unit/qmclient/ui/qm_ime_popup_snapshot_test.cpp
    src/test/unit/qmclient/ui/qm_input_motion_test.cpp
    src/test/unit/qmclient/ui/qm_color_gradient_test.cpp
    src/test/unit/qmclient/ui/qm_dither_banding_test.cpp
    src/test/unit/qmclient/client/qm_chat_gradient_test.cpp
    src/test/unit/qmclient/ui/qm_card_order_model_test.cpp
    src/test/unit/qmclient/ui/qm_player_action_press_test.cpp
    src/test/unit/qmclient/settings/settings_alpha_color_picker_external_config_test.cpp
    src/test/unit/qmclient/ui/qm_card_registry_test.cpp
    src/test/unit/qmclient/ui/qm_server_info_layout_test.cpp
    src/test/unit/qmclient/ui/qm_motd_layout_test.cpp
    src/test/unit/qmclient/ui/qm_console_scroll_test.cpp
    src/test/unit/qmclient/ui/qm_console_caret_test.cpp
    src/test/unit/qmclient/settings/qm_search_header_test.cpp
    src/test/unit/qmclient/settings/qm_search_mascot_test.cpp
    src/test/unit/qmclient/settings/qm_search_answers_test.cpp
    src/test/unit/qmclient/ui/qm_interaction_source_test.cpp
    src/test/unit/qmclient/ui/qm_console_ui_layout_test.cpp
    src/test/unit/qmclient/ui/qm_console_settings_layout_test.cpp
    src/test/unit/qmclient/client/qm_credits_layout_test.cpp
    src/test/unit/qmclient/client/qm_favorite_map_vote_test.cpp
    src/test/unit/qmclient/client/qm_favorite_map_note_edit_test.cpp
    src/test/unit/qmclient/client/qm_module_layout_adapter_test.cpp
    src/test/unit/base/aio_buffer_test.cpp
    src/test/unit/base/future_logger_test.cpp
    src/test/unit/base/log_dispatch_test.cpp
    src/test/unit/base/logger_prepare_test.cpp
    src/test/integration/base/aio_test.cpp
    src/test/integration/base/async_logger_test.cpp
    src/test/integration/base/logger_file_creation_test.cpp
    src/test/unit/client/assets_editor_gesture_test.cpp
    src/test/unit/client/assets_editor_layout_test.cpp
    src/test/unit/client/assets_preview_scale_test.cpp
    src/test/unit/client/assets_preview_budget_conversion_test.cpp
    src/test/unit/client/assets_author_persistence_test.cpp
    src/test/unit/client/assets_resource_migration_test.cpp
    src/test/unit/client/assets_resource_registry_test.cpp
    src/test/unit/client/qm_assets_editor_export_composition_test.cpp
    src/test/unit/client/qm_assets_editor_filter_selection_test.cpp
    src/test/unit/client/audio_pack_editor_test.cpp
    src/test/unit/client/sound_queue_test.cpp
    src/test/unit/base/bezier_test.cpp
    src/test/unit/client/binds_test.cpp
    src/test/unit/client/binds_rebind_test.cpp
    src/test/integration/client/binds_rebind_test.cpp
    src/test/unit/client/binds_active_test.cpp
    src/test/unit/client/menus_close_reset_gate_test.cpp
    src/test/unit/client/countryflags_load_test.cpp
    src/test/integration/client/countryflags_load_job_test.cpp
    src/test/integration/client/bind_command_lifetime_test.cpp
    src/test/unit/engine/blocklist_driver_test.cpp
    src/test/unit/engine/game_ping_test.cpp
    src/test/unit/engine/ringbuffer_test.cpp
    src/test/unit/engine/favorites_group_test.cpp
    src/test/integration/client/graph_allocation_test.cpp
    src/test/unit/base/bytes_be_test.cpp
    src/test/unit/engine/chunk_header_test.cpp
    src/test/unit/engine/checksum_test.cpp
    src/test/unit/client/color_test.cpp
    src/test/unit/engine/compression_test.cpp
    src/test/unit/engine/console_test.cpp
    src/test/integration/engine/fifo_lifecycle_test.cpp
    src/test/integration/engine/filecollection_storage_test.cpp
    src/test/unit/engine/memheap_allocation_test.cpp
    src/test/integration/engine/console_temp_command_allocation_test.cpp
    src/test/integration/engine/localization_storage_transaction_test.cpp
    src/test/integration/engine/assertion_logger_path_test.cpp
    src/test/integration/engine/console_nested_script_test.cpp
    src/test/integration/engine/engine_network_log_test.cpp
    src/test/integration/engine/storage_path_bounds_test.cpp
    src/test/integration/client/sqlite_open_failure_test.cpp
    src/test/integration/engine/config_allocation_failure_test.cpp
    src/test/unit/engine/console_command_test.cpp
    src/test/unit/engine/config_tags_test.cpp
    src/test/unit/engine/qm_legacy_config_test.cpp
    src/test/unit/qmclient/settings/qm_appearance_preset_test.cpp
    src/test/unit/qmclient/settings/qm_console_scheme_list_test.cpp
    src/test/unit/engine/csv_test.cpp
    src/test/unit/engine/datafile_test.cpp
    src/test/integration/engine/datafile_writer_failure_test.cpp
    src/test/integration/engine/datafile_reader_move_test.cpp
    src/test/integration/engine/datafile_open_allocation_test.cpp
    src/test/integration/engine/datafile_reader_limits_test.cpp
    src/test/integration/engine/datafile_processor_bounds_test.cpp
    src/test/integration/engine/map_load_allocation_test.cpp
    src/test/integration/engine/map_tile_input_budget_test.cpp
    src/test/integration/engine/render_target_capture_queue_test.cpp
    src/test/integration/engine/render_target_completion_prepare_test.cpp
    src/test/integration/client/editor_save_job_test.cpp
    src/test/integration/client/editor_save_submission_test.cpp
    src/test/unit/base/dbg_test.cpp
    src/test/unit/base/assert_handler_slot_test.cpp
    src/test/unit/base/crash_output_path_test.cpp
    src/test/unit/base/crash_output_writer_test.cpp
    src/test/contract/base/ddnet_19_9_sync_contract_test.cpp
    src/test/unit/engine/demo_player_test.cpp
    src/test/integration/engine/demo_recorder_io_test.cpp
    src/test/integration/engine/demo_map_read_test.cpp
    src/test/integration/engine/demo_map_extract_test.cpp
    src/test/integration/engine/demo_slice_segments_test.cpp
    src/test/integration/engine/demo_seek_test.cpp
    src/test/integration/engine/ghost_loader_test.cpp
    src/test/integration/engine/ghost_recorder_io_test.cpp
    src/test/integration/engine/demo_startup_test.cpp
    src/test/integration/engine/demo_load_allocation_test.cpp
    src/test/integration/engine/demo_output_transaction_test.cpp
    src/test/integration/engine/demoedit_job_test.cpp
    src/test/integration/engine/replay_save_submission_test.cpp
    src/test/unit/engine/replay_save_test.cpp
    src/test/unit/engine/video_frame_capture_test.cpp
    src/test/unit/engine/video_frame_index_queue_test.cpp
    src/test/unit/engine/editor_test.cpp
    src/test/unit/client/editor_collab_camera_test.cpp
    src/test/unit/client/editor_collab_camera_reload_test.cpp
    src/test/unit/client/editor_collab_join_test.cpp
    src/test/unit/client/editor_quad_slice_test.cpp
    src/test/unit/client/editor_envelope_values_test.cpp
    src/test/unit/client/editor_server_settings_validation_test.cpp
    src/test/unit/client/editor_value_selector_test.cpp
    src/test/unit/client/binds_deepfly_mode_test.cpp
    src/test/integration/qmclient/client/qm_bind_workshop_cfg_save_test.cpp
    src/test/integration/client/statboard_csv_test.cpp
    src/test/integration/client/map_immediate_tile_budget_test.cpp
    src/test/unit/base/str_number_parse_test.cpp
    src/test/unit/qmclient/music/qm_media_smtc_recovery_test.cpp
    src/test/unit/qmclient/client/qm_spectator_demo_row_test.cpp
    src/test/integration/client/section_loader_cache_open_test.cpp
    src/test/integration/client/local_server_port_file_test.cpp
    src/test/unit/client/envelope_state_time_test.cpp
    src/test/unit/client/info_message_lifetime_test.cpp
    src/test/unit/client/key_reader_state_test.cpp
    src/test/unit/client/player_ninja_muzzle_test.cpp
    src/test/unit/client/editor_quad_art_layout_test.cpp
    src/test/unit/client/editor_map_append_image_name_test.cpp
    src/test/unit/client/editor_map_normalize_selection_test.cpp
    src/test/unit/client/editor_history_test.cpp
    src/test/unit/client/editor_map_group_import_test.cpp
    src/test/unit/client/editor_image_decode_job_test.cpp
    src/test/unit/client/editor_automapper_tile_test.cpp
    src/test/unit/client/editor_tile_selection_brush_test.cpp
    src/test/unit/client/editor_brush_dispatch_test.cpp
    src/test/unit/client/editor_envelope_export_order_test.cpp
    src/test/unit/client/editor_file_browser_path_test.cpp
    src/test/unit/client/editor_font_cursor_bounds_test.cpp
    src/test/unit/client/editor_layer_hover_test.cpp
    src/test/unit/client/character_core_test.cpp
    src/test/integration/client/character_core_switcher_test.cpp
    src/test/unit/client/editor_envelope_channels_test.cpp
    src/test/integration/client/editor_envelope_channel_io_test.cpp
    src/test/unit/base/fs_test.cpp
    src/test/unit/server/gameworld_test.cpp
    src/test/unit/base/gameinfo_ex_test.cpp
    src/test/unit/base/git_revision_test.cpp
    src/test/contract/engine/graphics/graphics_backend_contract_test.cpp
    src/test/unit/engine/graphics/graphics_backend_policy_test.cpp
    src/test/unit/engine/graphics/graphics_diagnostic_transfer_test.cpp
    src/test/unit/engine/graphics/vulkan_diagnostics_test.cpp
    src/test/unit/engine/graphics/vulkan_deferred_device_loss_test.cpp
    src/test/unit/engine/graphics/vulkan_recording_batch_test.cpp
    src/test/unit/engine/graphics/vulkan_render_workers_test.cpp
    src/test/unit/engine/graphics/readback_image_test.cpp
    src/test/unit/engine/graphics/render_target_capture_image_test.cpp
    src/test/unit/engine/graphics/opengl_render_target_create_test.cpp
    src/test/unit/engine/graphics/gpu_upload_limiter_test.cpp
    src/test/unit/engine/graphics/render_component_test.cpp
    src/test/unit/engine/graphics/screenshot_image_test.cpp
    src/test/unit/engine/graphics/screenshot_submit_test.cpp
    src/test/integration/engine/screenshot_save_test.cpp
    src/test/integration/engine/screenshot_atomic_save_test.cpp
    src/test/integration/client/community_icon_image_test.cpp
    src/test/integration/client/entity_bg_install_path_test.cpp
    src/test/unit/engine/graphics/qm_graphics_adapters_test.cpp
    src/test/unit/engine/graphics/graphics_vulkan_scheduler_test.cpp
    src/test/integration/client/graphics_fatal_error_test.cpp
    src/test/integration/client/graphics_command_exception_test.cpp
    src/test/integration/client/graphics_readback_completion_test.cpp
    src/test/integration/client/graphics_processor_preparation_test.cpp
    src/test/integration/client/metal_gpu_completion_test.cpp
    src/test/integration/client/vulkan_deferred_device_loss_test.cpp
    src/test/integration/client/graphics_diagnostic_failure_test.cpp
    src/test/integration/client/graphics_thread_startup_test.cpp
    src/test/integration/client/graphics_thread_shutdown_test.cpp
    src/test/support/threaded_graphics_backend.h
    src/test/support/thread_creation_probe.h
    src/test/integration/client/graphics_error_report_test.cpp
    src/test/unit/engine/graphics/graphics_backdrop_copy_test.cpp
    src/test/unit/engine/graphics/graphics_command_batch_test.cpp
    src/test/unit/engine/graphics/graphics_command_execution_test.cpp
    src/test/unit/engine/graphics/graphics_stream_run_test.cpp
    src/test/unit/engine/graphics/graphics_command_buffer_allocation_test.cpp
    src/test/unit/engine/graphics/frame_stream_test.cpp
    src/test/unit/engine/graphics/graphics_upload_data_test.cpp
    src/test/unit/engine/graphics/buffer_container_pool_test.cpp
    src/test/unit/engine/graphics/buffer_object_pool_test.cpp
    src/test/unit/engine/graphics/graphics_buffer_pair_test.cpp
    src/test/unit/engine/graphics/quad_container_render_test.cpp
    src/test/unit/engine/graphics/graphics_vertex_budget_test.cpp
    src/test/unit/engine/graphics/graphics_vertex_batches_test.cpp
    src/test/integration/client/graphics_vertex_command_stream_test.cpp
    src/test/integration/client/quad_container_command_stream_test.cpp
    src/test/integration/client/graphics_buffer_container_creation_test.cpp
    src/test/integration/client/graphics_buffer_object_creation_test.cpp
    src/test/unit/engine/graphics/glyph_atlas_test.cpp
    src/test/unit/engine/graphics/glyph_atlas_growth_test.cpp
    src/test/unit/engine/graphics/glyph_render_retry_test.cpp
    src/test/unit/base/hash_test.cpp
    src/test/unit/engine/huffman_test.cpp
    src/test/unit/engine/stun_message_test.cpp
    src/test/contract/base/http_shutdown_lifecycle_contract_test.cpp
    src/test/unit/engine/image_test.cpp
    src/test/unit/engine/sound_buffer_test.cpp
    src/test/unit/base/io_test.cpp
    src/test/unit/base/borrowed_allocator_test.cpp
    src/test/unit/base/io_read_all_test.cpp
    src/test/contract/base/ios_runtime_contract_test.cpp
    src/test/support/qm_crashdump_process_probe.cpp
    src/test/support/qm_crashdump_process_probe.h
    src/test/support/qm_exit_process_probe.cpp
    src/test/support/qm_exit_process_probe.h
    src/test/support/qm_open_link_probe.cpp
    src/test/support/qm_open_link_probe.h
    src/test/unit/engine/jobs_test.cpp
    src/test/integration/engine/job_pool_startup_test.cpp
    src/test/integration/engine/job_pool_failure_test.cpp
    src/test/integration/engine/http_startup_test.cpp
    src/test/integration/engine/http_response_buffer_test.cpp
    src/test/integration/engine/http_completion_test.cpp
    src/test/integration/engine/http_file_result_test.cpp
    src/test/integration/engine/http_scheduler_test.cpp
    src/test/integration/engine/http_request_body_test.cpp
    src/test/integration/engine/http_request_headers_test.cpp
    src/test/unit/engine/json_test.cpp
    src/test/unit/engine/jsonwriter_test.cpp
    src/test/unit/engine/link_probe_test.cpp
    src/test/unit/qmclient/client/qm_auto_reply_test.cpp
    src/test/integration/qmclient/client/qm_friend_greet_flow_test.cpp
    src/test/unit/engine/logger_test.cpp
    src/test/unit/engine/perf_file_switch_test.cpp
    src/test/unit/client/map_difficulty_catalog_test.cpp
    src/test/unit/qmclient/ui/qm_map_cover_art_test.cpp
    src/test/unit/qmclient/ui/qm_map_cover_result_test.cpp
    src/test/unit/qmclient/ui/vote_map_library_test.cpp
    src/test/unit/qmclient/ui/browser_workspace_route_test.cpp
    src/test/unit/qmclient/ui/server_vote_list_test.cpp
    src/test/unit/qmclient/ui/qm_scoreboard_team_mode_lifecycle_test.cpp
    src/test/unit/qmclient/ui/vote_menu_mode_test.cpp
    src/test/unit/qmclient/ui/players_menu_test.cpp
    src/test/unit/qmclient/ui/vote_player_targets_test.cpp
    src/test/integration/qmclient/ui/map_covers_test.cpp
    src/test/integration/qmclient/ui/vote_map_loader_test.cpp
    src/test/unit/client/map_history_test.cpp
    src/test/unit/client/map_history_json_test.cpp
    src/test/unit/client/map_history_merge_test.cpp
    src/test/unit/client/map_history_text_test.cpp
    src/test/unit/client/map_history_id_test.cpp
    src/test/integration/qmclient/client/qm_map_history_session_test.cpp
    src/test/unit/client/map_tile_border_test.cpp
    src/test/unit/client/map_render_screen_test.cpp
    src/test/unit/client/map_group_clip_test.cpp
    src/test/integration/client/map_group_clip_test.cpp
    src/test/integration/client/map_world_screen_test.cpp
    src/test/unit/engine/graphics/viewport_geometry_test.cpp
    src/test/integration/client/graphics_viewport_test.cpp
    src/test/integration/client/map_render_screen_test.cpp
    src/test/integration/client/map_layer_render_resources_test.cpp
    src/test/integration/client/map_entity_overlay_alpha_test.cpp
    src/test/integration/client/map_renderer_loading_test.cpp
    src/test/unit/engine/map_load_test.cpp
    src/test/unit/engine/map_tileskip_test.cpp
    src/test/integration/engine/map_tileskip_test.cpp
    src/test/unit/engine/map_render_items_test.cpp
    src/test/integration/client/map_render_items_test.cpp
    src/test/integration/client/editor_map_resources_test.cpp
    src/test/integration/client/editor_map_automapper_test.cpp
    src/test/integration/client/editor_map_tile_data_test.cpp
    src/test/integration/client/editor_map_sounds_test.cpp
    src/test/integration/client/map_sound_source_queue_test.cpp
    src/test/integration/client/map_envelope_items_test.cpp
    src/test/integration/client/map_tile_layer_read_failure_test.cpp
    src/test/integration/client/map_envelope_extrema_budget_test.cpp
    src/test/integration/client/map_quad_render_transform_test.cpp
    src/test/integration/client/editor_map_info_test.cpp
    src/test/integration/engine/datafile_string_processor_test.cpp
    src/test/integration/engine/map_group_load_test.cpp
    src/test/unit/engine/linereader_test.cpp
    src/test/unit/base/mapbugs_test.cpp
    src/test/unit/base/mapitems_test.cpp
    src/test/unit/base/math_test.cpp
    src/test/contract/engine/graphics/metal_backend_contract_test.cpp
    src/test/unit/engine/graphics/metal_backend_runtime_test.cpp
    src/test/unit/engine/graphics/metal_frame_state_test.cpp
    src/test/unit/engine/graphics/metal_render_target_state_test.cpp
    src/test/unit/engine/graphics/metal_types_test.cpp
    src/test/unit/base/mem_test.cpp
    src/test/unit/server/mutes_test.cpp
    src/test/unit/engine/name_ban_test.cpp
    src/test/unit/engine/ios_socket_recovery_test.cpp
    src/test/unit/engine/net_test.cpp
    src/test/integration/engine/net_dup_upstream_test.cpp
    src/test/contract/base/net_protocol_contract_test.cpp
    src/test/unit/base/netaddr_test.cpp
    src/test/unit/engine/network_test.cpp
    src/test/unit/engine/qm_timeout_disconnect_test.cpp
    src/test/unit/base/os_test.cpp
    src/test/unit/base/os_locale_test.cpp
    src/test/unit/engine/packer_test.cpp
    src/test/unit/base/prng_test.cpp
    src/test/unit/qmclient/client/qm_bind_editor_console_test.cpp
    src/test/unit/qmclient/client/qm_bind_editor_test.cpp
    src/test/unit/qmclient/client/qm_bind_keyboard_test.cpp
    src/test/unit/qmclient/client/qm_bind_mouse_diagram_test.cpp
    src/test/unit/qmclient/client/qm_bind_overview_test.cpp
    src/test/unit/qmclient/client/qm_bind_workshop_catalog_test.cpp
    src/test/unit/qmclient/client/qm_bind_workshop_plan_test.cpp
    src/test/unit/qmclient/client/qm_cfg_text_editor_test.cpp
    src/test/unit/qmclient/client/qm_cfg_row_metrics_test.cpp
    src/test/integration/qmclient/client/qm_bind_workshop_cfg_file_test.cpp
    src/test/unit/qmclient/client/qm_background_particles_test.cpp
    src/test/unit/qmclient/client/qm_outline_gradient_test.cpp
    src/test/unit/qmclient/client/qm_outline_neighbors_test.cpp
    src/test/unit/qmclient/client/qm_outline_viewport_test.cpp
    src/test/unit/qmclient/client/qm_mod_weapon_text_test.cpp
    src/test/unit/qmclient/client/qm_axiom_scores_test.cpp
    src/test/unit/qmclient/client/qm_ddnet_player_search_test.cpp
    src/game/client/components/qmclient/ddnet_player_search_data.cpp
    src/test/integration/qmclient/client/qm_axiom_parse_dispatch_test.cpp
    src/test/integration/qmclient/client/qm_axiom_cache_budget_test.cpp
    src/test/integration/qmclient/client/qm_axiom_persistence_test.cpp
    src/test/integration/qmclient/client/qm_axiom_request_lifecycle_test.cpp
    src/test/unit/qmclient/client/qm_finish_summary_data_test.cpp
    src/test/unit/qmclient/client/qm_finish_summary_state_test.cpp
    src/test/unit/engine/graphics/material_test.cpp
    src/test/unit/engine/render_target_projection_test.cpp
    src/test/unit/qmclient/ui/qm_finish_summary_cover_test.cpp
    src/test/unit/qmclient/ui/qm_finish_summary_layout_test.cpp
    src/test/unit/qmclient/ui/qm_finish_summary_presentation_test.cpp
    src/test/integration/qmclient/client/qm_axiom_quad_collision_test.cpp
    src/test/integration/qmclient/client/qm_dummy_distance_link_hook_test.cpp
    src/test/contract/qmclient/client/qm_axiom_scores_contract_test.cpp
    src/test/unit/qmclient/client/qm_chat_emoji_test.cpp
    src/test/unit/qmclient/client/qm_chat_emoji_render_test.cpp
    src/test/unit/qmclient/client/qm_pet_frame_test.cpp
    src/test/unit/qmclient/client/qm_chat_interactions_test.cpp
    src/test/unit/qmclient/client/qm_chat_message_filter_test.cpp
    src/test/integration/qmclient/client/qm_chat_command_usage_storage_test.cpp
    src/test/unit/qmclient/client/qm_chat_command_policy_test.cpp
    src/test/unit/qmclient/client/qm_axiom_login_reply_test.cpp
    src/test/unit/qmclient/client/qm_chat_command_hud_test.cpp
    src/test/unit/qmclient/client/qm_chat_completion_test.cpp
    src/test/unit/qmclient/client/qm_chat_history_layout_test.cpp
    src/test/unit/qmclient/client/qm_chat_emoji_hud_test.cpp
    src/test/unit/qmclient/client/qm_chat_presentation_test.cpp
    src/test/unit/qmclient/client/qm_chat_spacing_test.cpp
    src/test/unit/qmclient/client/qm_pending_chat_messages_test.cpp
    src/test/unit/qmclient/client/qm_pending_chat_preparation_test.cpp
    src/test/unit/qmclient/client/qm_outgoing_chat_annotations_test.cpp
    src/test/unit/qmclient/client/qm_playback_shortcuts_test.cpp
    src/test/unit/qmclient/client/qm_outgoing_chat_annotation_failure_test.cpp
    src/test/unit/qmclient/client/qm_chat_text_layout_test.cpp
    src/test/unit/qmclient/client/qm_console_log_filter_test.cpp
    src/test/unit/qmclient/client/qm_console_selection_test.cpp
    src/test/unit/qmclient/client/qm_console_search_input_test.cpp
    src/test/unit/qmclient/client/qm_console_search_results_test.cpp
    src/test/integration/qmclient/client/qm_console_search_pipeline_test.cpp
    src/test/unit/qmclient/client/qm_console_appearance_test.cpp
    src/test/unit/qmclient/client/qm_console_completion_test.cpp
    src/test/unit/qmclient/client/qm_console_syntax_test.cpp
    src/test/unit/qmclient/client/qm_console_text_test.cpp
    src/test/unit/qmclient/client/qm_console_color_preparation_test.cpp
    src/test/unit/qmclient/client/qm_console_wheel_test.cpp
    src/test/unit/qmclient/client/qm_console_slide_test.cpp
    src/test/unit/qmclient/client/qm_streamer_word_filter_test.cpp
    src/test/unit/qmclient/client/qm_map_tags_test.cpp
    src/test/integration/qmclient/client/axiom_browser_difficulty_test.cpp
    src/test/integration/qmclient/client/ddnet_browser_difficulty_test.cpp
    src/test/support/map_http_recorder.h
    src/test/integration/qmclient/client/qm_map_tags_lifecycle_test.cpp
    src/test/unit/qmclient/client/qm_public_word_filter_test.cpp
    src/test/unit/qmclient/client/qm_word_filter_list_test.cpp
    src/test/integration/qmclient/client/qm_word_filter_file_test.cpp
    src/test/integration/qmclient/client/qm_public_word_filter_cache_test.cpp
    src/test/integration/qmclient/client/qm_public_word_filter_cache_write_test.cpp
    src/test/integration/qmclient/client/qm_word_filter_persistence_test.cpp
    src/test/integration/qmclient/client/qm_console_text_pipeline_test.cpp
    src/test/integration/client/important_alert_logging_test.cpp
    src/test/unit/qmclient/client/qm_red_packet_auto_claim_test.cpp
    src/test/unit/qmclient/client/qm_tclient_warlist_test.cpp
    src/test/integration/qmclient/client/qm_tclient_map_data_save_test.cpp
    src/test/integration/qmclient/client/qm_tclient_favorite_map_console_test.cpp
    src/test/unit/qmclient/client/qm_tclient_random_flag_test.cpp
    src/test/unit/qmclient/client/qm_auto_vote_test.cpp
    src/test/unit/qmclient/client/qm_bg_draw_state_test.cpp
    src/test/unit/qmclient/client/qm_bg_draw_geometry_test.cpp
    src/test/unit/qmclient/client/qm_bg_draw_file_test.cpp
    src/test/unit/qmclient/client/qm_bindwheel_state_test.cpp
    src/test/unit/qmclient/client/qm_bindwheel_geometry_test.cpp
    src/test/unit/qmclient/client/qm_wheel_presets_test.cpp
    src/test/unit/qmclient/ui/qm_profile_card_test.cpp
    src/test/integration/qmclient/client/qm_wheel_presets_console_test.cpp
    src/test/unit/qmclient/client/qm_statusbar_items_test.cpp
    src/test/unit/qmclient/client/qm_warlist_model_test.cpp
    src/test/unit/qmclient/settings/tclient_config_source_test.cpp
    src/test/contract/qmclient/client/qm_chat_contract_test.cpp
    src/test/contract/qmclient/client/qm_chat_message_merge_contract_test.cpp
    src/test/unit/qmclient/client/qm_gores_mode_test.cpp
    src/test/unit/qmclient/client/qm_hammer_hit_detection_test.cpp
    src/test/unit/qmclient/client/qm_impact_sources_test.cpp
    src/test/unit/qmclient/client/qm_hammer_hit_boundaries_test.cpp
    src/test/unit/qmclient/client/qm_water_hammer_indicator_test.cpp
    src/test/unit/qmclient/client/qm_water_hammer_sampling_test.cpp
    src/test/integration/client/water_hammer_collision_sampling_test.cpp
    src/test/unit/qmclient/client/qm_demo_display_test.cpp
    src/test/unit/qmclient/client/qm_demo_input_record_test.cpp
    src/test/unit/qmclient/client/qm_demo_ui_test.cpp
    src/test/unit/client/qm_demo_browser_metadata_order_test.cpp
    src/test/unit/qmclient/client/qm_pose_file_test.cpp
    src/test/unit/qmclient/client/qm_pose_scene_test.cpp
    src/test/unit/qmclient/client/qm_pose_map_test.cpp
    src/test/unit/qmclient/client/qm_pose_capture_test.cpp
    src/test/integration/qmclient/client/qm_pose_map_console_test.cpp
    src/test/integration/qmclient/client/qm_rank_ghost_legacy_cleanup_test.cpp
    src/test/unit/qmclient/client/qm_axiom_checkpoint_test.cpp
    src/test/unit/qmclient/client/qm_video_preset_labels_test.cpp
    src/test/unit/client/online_replay_player_test.cpp
    src/test/unit/qmclient/client/qm_jump_hint_utils_test.cpp
    src/test/unit/qmclient/client/qm_dummy_distance_link_test.cpp
    src/test/unit/qmclient/client/qm_dummy_mini_view_layout_test.cpp
    src/test/unit/qmclient/client/qm_browser_map_preview_test.cpp
    src/test/unit/qmclient/client/qm_browser_map_preview_path_test.cpp
    src/test/unit/qmclient/client/qm_map_download_index_test.cpp
    src/test/unit/qmclient/client/qm_map_render_pass_test.cpp
    src/test/unit/qmclient/client/qm_entity_overlay_build_plan_test.cpp
    src/test/unit/qmclient/client/qm_entity_overlay_tint_test.cpp
    src/test/integration/qmclient/client/qm_browser_map_preview_loader_test.cpp
    src/test/unit/qmclient/client/qm_hud_editor_visible_bounds_test.cpp
    src/test/unit/qmclient/client/qm_hud_editor_visible_frame_test.cpp
    src/test/unit/qmclient/client/qm_hud_boundaries_test.cpp
    src/test/unit/qmclient/client/qm_hud_hook_countdown_test.cpp
    src/test/unit/qmclient/client/qm_self_kill_protection_test.cpp
    src/test/unit/qmclient/client/qm_spawn_weapon_test.cpp
    src/test/contract/qmclient/ui/qm_media_island_shader_contract_test.cpp
    src/test/unit/qmclient/client/qm_media_island_render_params_test.cpp
    src/test/integration/qmclient/client/qm_netease_lyrics_channel_test.cpp
    src/test/unit/qmclient/music/music_lyrics_display_test.cpp
    src/test/unit/qmclient/music/music_humming_state_test.cpp
    src/test/unit/qmclient/music/music_singing_state_test.cpp
    src/test/unit/qmclient/music/music_world_lyrics_state_test.cpp
    src/test/unit/qmclient/music/music_lyrics_community_format_test.cpp
    src/test/integration/qmclient/music/music_lyrics_community_test.cpp
    src/test/integration/qmclient/music/qm_qqmusic_qrc_pipeline_test.cpp
    src/test/unit/qmclient/client/qm_lyrics_hud_layout_test.cpp
    src/test/unit/qmclient/client/qm_fast_practice_hook_input_test.cpp
    src/test/unit/qmclient/client/qm_fast_practice_cursor_test.cpp
    src/test/unit/qmclient/client/qm_fast_practice_rescue_test.cpp
    src/test/unit/qmclient/client/qm_fast_practice_branch_state_test.cpp
    src/test/unit/qmclient/client/qm_fast_practice_commands_test.cpp
    src/test/unit/qmclient/client/qm_practice_switch_carry_test.cpp
    src/test/unit/qmclient/client/qm_dummy_input_owner_test.cpp
    src/test/unit/qmclient/client/qm_dummy_input_test.cpp
    src/test/unit/qmclient/client/qm_practice_input_lock_test.cpp
    src/test/unit/qmclient/client/qm_replay_session_test.cpp
    src/test/unit/qmclient/client/qm_practice_recorder_test.cpp
    src/test/unit/qmclient/client/qm_practice_timeline_test.cpp
    src/test/unit/qmclient/client/qm_local_world_frame_test.cpp
    src/test/unit/qmclient/client/qm_ghost_team_metadata_test.cpp
    src/test/unit/qmclient/client/qm_island_messages_test.cpp
    src/test/unit/qmclient/client/qm_media_island_content_test.cpp
    src/test/unit/qmclient/client/qm_media_island_satellite_test.cpp
    src/test/unit/qmclient/client/qm_switch_countdown_timing_test.cpp
    src/test/unit/qmclient/client/qm_media_island_motion_test.cpp
    src/test/unit/qmclient/client/qm_media_island_track_state_test.cpp
    src/test/unit/qmclient/client/qm_media_volume_test.cpp
    src/test/unit/qmclient/client/qm_media_timeline_test.cpp
    src/test/unit/qmclient/client/qm_media_command_queue_test.cpp
    src/test/integration/qmclient/client/qm_media_command_handoff_test.cpp
    src/test/unit/qmclient/client/qm_media_worker_startup_test.cpp
    src/test/unit/qmclient/client/qm_mpris_request_context_test.cpp
    src/test/integration/qmclient/client/qm_media_worker_lifecycle_test.cpp
    src/test/unit/qmclient/client/qm_mpris_policy_test.cpp
    src/test/unit/qmclient/client/qm_media_island_layout_test.cpp
    src/test/integration/qmclient/client/qm_media_island_editor_placement_test.cpp
    src/test/unit/qmclient/client/qm_legacy_media_hud_test.cpp
    src/test/unit/qmclient/client/qm_hud_media_island_visibility_test.cpp
    src/test/contract/qmclient/client/qm_hud_media_island_contract_test.cpp
    src/test/unit/qmclient/client/qm_hud_frozen_tee_state_test.cpp
    src/test/unit/qmclient/client/qm_hud_recording_presentation_test.cpp
    src/test/unit/qmclient/client/qm_hud_connection_signal_slot_test.cpp
    src/test/contract/qmclient/client/qm_vulkan_enhanced_contract_test.cpp
    src/test/unit/qmclient/client/qm_vulkan_enhanced_test.cpp
    src/test/unit/qmclient/client/qm_hud_notifications_catalog_test.cpp
    src/test/unit/qmclient/client/qm_hud_notifications_formatting_test.cpp
    src/test/unit/client/component_dispatch_test.cpp
    src/test/unit/qmclient/client/qm_hud_notifications_state_test.cpp
    src/test/unit/qmclient/client/qm_hud_notification_queue_test.cpp
    src/test/unit/qmclient/client/qm_colored_parts_test.cpp
    src/test/unit/qmclient/client/qm_hud_notifications_presentation_test.cpp
    src/test/unit/qmclient/client/qm_hud_notifications_geometry_test.cpp
    src/test/unit/qmclient/client/qm_hud_editor_geometry_test.cpp
    src/test/unit/qmclient/client/qm_hud_notifications_rules_test.cpp
    src/test/contract/qmclient/client/qm_hud_notifications_contract_test.cpp
    src/test/unit/qmclient/client/qm_hud_notifications_legacy_contract_test.cpp
    src/test/contract/qmclient/client/qm_hud_editor_contract_test.cpp
    src/test/unit/qmclient/client/country_flag_anim_start_time_test.cpp
    src/test/unit/qmclient/client/qm_local_time_format_test.cpp
    src/test/unit/qmclient/client/qm_ime_candidate_failure_test.cpp
    src/test/unit/qmclient/client/qm_ime_platform_test.cpp
    src/test/unit/qmclient/client/qm_serverlist_cache_test.cpp
    src/test/unit/qmclient/client/qm_input_overlay_bongo_test.cpp
    src/test/unit/qmclient/client/qm_input_overlay_count_test.cpp
    src/test/unit/qmclient/client/qm_input_overlay_layout_test.cpp
    src/test/unit/qmclient/ui/qm_ui_scale_test.cpp
    src/test/unit/qmclient/ui/qm_ui_lifetime_test.cpp
    src/test/integration/qmclient/settings/qm_card_search_config_keys_test.cpp
    src/test/unit/qmclient/client/qm_localization_policy_test.cpp
    src/test/unit/qmclient/client/qm_storage_path_test.cpp
    src/test/unit/qmclient/client/qm_media_paths_test.cpp
    src/test/integration/qmclient/client/qm_media_paths_storage_test.cpp
    src/test/unit/qmclient/client/qm_media_drives_test.cpp
    src/test/integration/qmclient/client/qm_media_migration_test.cpp
    src/test/integration/qmclient/client/qm_race_demo_storage_test.cpp
    src/test/unit/qmclient/client/qm_demo_camera_path_test.cpp
    src/test/unit/qmclient/client/qm_demo_camera_file_test.cpp
    src/test/unit/qmclient/client/qm_demo_camera_session_test.cpp
    src/test/unit/qmclient/client/qm_ghost_path_test.cpp
    src/test/integration/client/demo_snapshot_write_guard_test.cpp
    src/test/integration/engine/checksum_file_test.cpp
    src/test/integration/engine/foes_config_persistence_test.cpp
    src/test/unit/qmclient/client/qm_ghost_run_test.cpp
    src/test/unit/qmclient/client/qm_ghost_timeline_test.cpp
    src/test/unit/qmclient/client/qm_ghost_manual_test.cpp
    src/test/integration/qmclient/client/qm_ghost_manual_path_test.cpp
    src/test/unit/qmclient/client/qm_ghost_render_test.cpp
    src/test/integration/qmclient/client/qm_demo_camera_storage_test.cpp
    src/test/unit/qmclient/client/qm_camera_effects_test.cpp
    src/test/unit/qmclient/client/qm_touch_controls_state_test.cpp
    src/test/integration/qmclient/client/qm_touch_controls_persistence_test.cpp
    src/test/unit/qmclient/client/qm_camera_boundaries_test.cpp
    src/test/unit/qmclient/client/qm_camera_network_test.cpp
    src/test/unit/qmclient/client/qm_camera_dynamic_fov_test.cpp
    src/test/unit/qmclient/client/qm_camera_zoom_curve_test.cpp
    src/test/unit/qmclient/client/qm_rank_view_camera_test.cpp
    src/test/integration/qmclient/client/rank_view_camera_screen_test.cpp
    src/test/integration/client/camera_network_messages_test.cpp
    src/test/integration/client/camera_boundary_inputs_test.cpp
    src/test/unit/qmclient/client/qm_cursor_rotation_test.cpp
    src/test/unit/qmclient/client/qm_snap_guides_test.cpp
    src/test/contract/qmclient/ui/qm_capsule_tab_wiring_contract_test.cpp
    src/test/unit/qmclient/ui/qm_capsule_tab_geometry_test.cpp
    src/test/unit/qmclient/ui/qm_scroll_content_drag_test.cpp
    src/test/contract/qmclient/ui/qm_ui_form_wiring_contract_test.cpp
    src/test/integration/qmclient/settings/settings_switch_tooltip_test.cpp
    src/test/unit/qmclient/ui/qm_switch_tooltip_test.cpp
    src/test/unit/qmclient/ui/qm_tooltip_ownership_test.cpp
    src/test/contract/qmclient/client/qm_camera_effects_contract_test.cpp
    src/test/contract/qmclient/ui/qm_ui_scale_contract_test.cpp
    src/test/contract/qmclient/settings/settings_card_translation_contract_test.cpp
    src/test/unit/qmclient/settings/graphics_card_split_test.cpp
    src/test/unit/qmclient/settings/settings_font_selection_test.cpp
    src/test/unit/qmclient/settings/settings_icon_options_test.cpp
    src/test/unit/qmclient/settings/settings_color_picker_test.cpp
    src/test/unit/qmclient/settings/settings_page_layout_test.cpp
    src/test/unit/qmclient/settings/qm_settings_mobile_pages_test.cpp
    src/test/unit/qmclient/settings/settings_content_metrics_test.cpp
    src/test/unit/qmclient/settings/settings_label_metadata_test.cpp
    src/test/unit/qmclient/settings/settings_content_layout_test.cpp
    src/test/unit/qmclient/settings/settings_search_reveal_scope_test.cpp
    src/test/unit/qmclient/settings/settings_tee_emote_slider_test.cpp
    src/test/unit/qmclient/settings/settings_tee_layout_test.cpp
    src/test/unit/qmclient/settings/settings_tee_skin_list_state_test.cpp
    src/test/unit/qmclient/client/qm_plausible_sizes_contract_test.cpp
    src/test/unit/qmclient/client/qm_tclient_statusbar_score_contract_test.cpp
    src/test/unit/qmclient/client/qm_crashdump_shutdown_suppression_test.cpp
    src/test/unit/qmclient/client/qm_crashdump_fatal_report_test.cpp
    src/test/unit/qmclient/client/qm_hang_watchdog_state_test.cpp
    src/test/contract/qmclient/client/qm_graphics_backend_fallback_contract_test.cpp
    src/test/unit/qmclient/client/qm_graphics_opengl_probe_contract_test.cpp
    src/test/unit/qmclient/client/qm_font_category_test.cpp
    src/test/unit/qmclient/client/qm_font_resource_policy_test.cpp
    src/test/unit/qmclient/client/qm_font_scan_job_test.cpp
    src/test/integration/qmclient/client/qm_font_scan_failure_test.cpp
    src/test/integration/qmclient/client/qm_font_scan_cancellation_test.cpp
    src/test/unit/qmclient/client/qm_font_restore_test.cpp
    src/test/unit/qmclient/client/qm_scripting_state_test.cpp
    src/test/unit/qmclient/client/qm_scripting_file_test.cpp
    src/test/unit/qmclient/client/qm_scripting_execution_scope_test.cpp
    src/test/integration/qmclient/client/qm_scripting_execution_test.cpp
    src/test/unit/qmclient/client/qm_demo_clips_test.cpp
    src/test/unit/qmclient/client/qm_demo_render_queue_test.cpp
    src/test/integration/qmclient/client/qm_demo_cut_output_directory_test.cpp
    src/test/unit/qmclient/client/qm_local_saves_test.cpp
    src/test/unit/qmclient/client/qm_local_save_post_send_test.cpp
    src/test/unit/qmclient/client/qm_local_save_removal_test.cpp
    src/test/unit/qmclient/client/qm_local_save_display_read_test.cpp
    src/test/unit/qmclient/client/qm_local_save_display_request_test.cpp
    src/test/integration/qmclient/client/qm_local_save_display_test.cpp
    src/test/unit/qmclient/client/qm_race_timing_test.cpp
    src/test/unit/qmclient/client/qm_game_timer_test.cpp
    src/test/unit/qmclient/client/qm_game_timer_width_test.cpp
    src/test/unit/qmclient/client/qm_race_recording_timing_test.cpp
    src/test/contract/qmclient/client/qm_storage_path_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_cards_surface_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_cards_deck_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_cards_catalogue_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_gameplay_prediction_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_gameplay_hud_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_gameplay_scoreboard_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_gameplay_blur_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_gameplay_social_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_localization_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_render_engine_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_render_browser_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_render_dropdown_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_render_surface_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_settings_colors_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_settings_features_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_shell_chrome_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_shell_browser_contract_test.cpp
    src/test/contract/qmclient/ui/qm_new_ui_menu_shell_settings_contract_test.cpp
    src/test/unit/client/ddnet_19_9_sync_test.cpp
    src/test/unit/qmclient/client/qm_update_arguments_test.cpp
    src/test/unit/qmclient/client/qm_setup_options_test.cpp
    src/test/unit/qmclient/client/qm_setup_motion_test.cpp
    src/test/unit/qmclient/music/netease_lyric_parser_test.cpp
    src/test/unit/qmclient/music/netease_lyric_timeline_test.cpp
    src/test/unit/qmclient/music/netease_lyric_state_test.cpp
    src/test/unit/qmclient/music/netease_shared_memory_test.cpp
    src/test/unit/qmclient/music/qm_netease_hook_protocol_test.cpp
    src/test/unit/qmclient/music/qm_netease_hook_numeric_validation_test.cpp
    src/test/unit/qmclient/music/qm_netease_bridge_startup_test.cpp
    src/test/unit/qmclient/music/qm_netease_remote_injection_test.cpp
    src/test/unit/qmclient/music/qm_netease_helper_input_test.cpp
    src/test/unit/qmclient/music/qm_netease_cdp_io_test.cpp
    src/test/unit/qmclient/music/qm_netease_cdp_http_body_test.cpp
    src/test/integration/qmclient/music/qm_netease_bridge_lifecycle_test.cpp
    src/test/unit/qmclient/music/qm_music_app_watcher_test.cpp
    src/test/unit/qmclient/music/qm_qqmusic_protocol_test.cpp
    src/test/unit/qmclient/music/qm_qqmusic_lyric_request_test.cpp
    src/test/unit/qmclient/music/qm_music_transport_test.cpp
    src/test/unit/qmclient/music/qm_kugou_protocol_test.cpp
    src/test/unit/qmclient/music/qm_kugou_patch_test.cpp
    src/test/unit/qmclient/music/qm_lxmusic_parser_test.cpp
    src/test/unit/qmclient/music/qm_music_registry_test.cpp
    src/test/unit/qmclient/music/music_lyrics_krc_test.cpp
    src/test/unit/qmclient/music/music_lyrics_qrc_test.cpp
    src/test/unit/qmclient/music/qm_spotify_crypto_test.cpp
    src/test/unit/qmclient/music/qm_spotify_token_test.cpp
    src/test/integration/qmclient/music/qm_spotify_auth_test.cpp
    src/test/unit/qmclient/music/qm_spotify_progress_test.cpp
    src/test/unit/qmclient/music/qm_spotify_numeric_test.cpp
    src/test/unit/qmclient/music/qm_spotify_parser_test.cpp
    src/test/unit/qmclient/music/qm_spotify_translation_test.cpp
    src/test/unit/qmclient/client/qm_modes_test.cpp
    src/test/unit/qmclient/client/qm_map_progress_test.cpp
    src/test/unit/qmclient/client/qm_checkpoint_guide_test.cpp
    src/test/unit/qmclient/client/qm_checkpoint_guide_geometry_test.cpp
    src/test/unit/qmclient/client/qm_hud_map_progress_test.cpp
    src/test/unit/qmclient/client/qm_hud_weapon_bar_anim_test.cpp
    src/test/unit/qmclient/client/qm_island_idle_easter_egg_test.cpp
    src/test/unit/qmclient/client/qm_config_save_value_override_test.cpp
    src/test/integration/qmclient/client/qm_removed_ui_config_test.cpp
    src/test/integration/qmclient/client/qm_legacy_config_load_test.cpp
    src/test/integration/engine/config_persistence_test.cpp
    src/test/integration/engine/legacy_updater_file_test.cpp
    src/test/integration/engine/legacy_updater_manifest_test.cpp
    src/test/integration/engine/console_script_storage_test.cpp
    src/test/contract/qmclient/client/qm_prediction_contract_test.cpp
    src/test/unit/qmclient/client/qm_predicted_event_queue_test.cpp
    src/test/unit/qmclient/client/qm_prediction_smoothing_samples_test.cpp
    src/test/unit/client/prediction_copy_links_test.cpp
    src/test/unit/qmclient/client/qm_predicted_event_positions_test.cpp
    src/test/unit/qmclient/client/qm_predicted_event_matching_test.cpp
    src/test/integration/client/predicted_event_inputs_test.cpp
    src/test/unit/qmclient/client/qm_tee_hue_cycle_test.cpp
    src/test/unit/qmclient/client/qm_tee_trail_test.cpp
    src/test/unit/qmclient/client/qm_tee_trail_split_cap_test.cpp
    src/test/unit/qmclient/client/qm_tee_trail_time_test.cpp
    src/test/unit/qmclient/client/qm_tee_trail_style_index_test.cpp
    src/test/unit/qmclient/client/qm_tee_trail_pixel_cache_test.cpp
    src/test/unit/qmclient/client/qm_sidebar_holiday_test.cpp
    src/test/unit/qmclient/ui/qm_badge_geometry_test.cpp
    src/test/integration/qmclient/client/qm_badge_geometry_render_test.cpp
    src/test/unit/qmclient/client/qm_sponsor_authors_test.cpp
    src/test/unit/qmclient/client/qm_sponsors_test.cpp
    src/test/unit/qmclient/client/qm_solo_split_test.cpp
    src/test/unit/qmclient/client/qm_auto_team_lock_test.cpp
    src/test/unit/qmclient/client/qm_markdown_test.cpp
    src/test/unit/qmclient/client/qm_markdown_broadcast_test.cpp
    src/test/unit/qmclient/client/qm_emoticon_projectile_test.cpp
    src/test/unit/qmclient/client/qm_realtime_test.cpp
    src/test/unit/qmclient/client/qm_realtime_envelope_test.cpp
    src/test/unit/qmclient/client/qm_realtime_budget_test.cpp
    src/test/unit/qmclient/client/qm_server_address_test.cpp
    src/test/unit/qmclient/client/qm_realtime_queue_capacity_test.cpp
    src/test/unit/qmclient/client/qm_realtime_users_test.cpp
    src/test/unit/qmclient/client/qm_users_json_test.cpp
    src/test/unit/qmclient/client/qm_json_number_test.cpp
    src/test/unit/qmclient/client/qm_json_text_equals_test.cpp
    src/test/unit/qmclient/client/qm_presence_prepare_test.cpp
    src/test/unit/qmclient/client/qm_presence_send_test.cpp
    src/test/unit/qmclient/client/qm_json_send_test.cpp
    src/test/integration/qmclient/client/qm_json_send_roundtrip_test.cpp
    src/test/integration/qmclient/client/qm_identity_file_test.cpp
    src/test/integration/qmclient/client/qm_map_history_storage_test.cpp
    src/test/integration/qmclient/client/qm_map_history_load_test.cpp
    src/test/integration/qmclient/client/qm_map_history_rows_test.cpp
    src/test/integration/qmclient/client/qm_bg_draw_persistence_test.cpp
    src/test/integration/qmclient/client/qm_bg_draw_camera_geometry_test.cpp
    src/test/integration/qmclient/client/qm_outline_viewport_test.cpp
    src/test/integration/qmclient/client/qm_users_sync_text_test.cpp
    src/test/integration/qmclient/client/qm_realtime_service_data_test.cpp
    src/test/integration/qmclient/client/qm_realtime_budget_test.cpp
    src/test/integration/qmclient/client/qm_anonymous_emoticon_queue_test.cpp
    src/test/integration/qmclient/client/qm_realtime_users_lease_test.cpp
    src/test/integration/qmclient/client/qm_users_legacy_text_test.cpp
    src/test/integration/qmclient/client/qm_title_presence_text_test.cpp
    src/test/integration/qmclient/client/qm_developer_presence_text_test.cpp
    src/test/unit/qmclient/music/qm_prepared_media_art_test.cpp
    src/test/unit/engine/websocket_client_test.cpp
    src/test/unit/engine/websocket_log_test.cpp
    src/test/unit/engine/websocket_native_state_test.cpp
    src/test/unit/engine/graphics/glsl_shader_compiler_test.cpp
    src/test/unit/engine/graphics/image_byte_reader_test.cpp
    src/test/unit/engine/graphics/image_byte_writer_test.cpp
    src/test/integration/engine/image_encode_failure_test.cpp
    src/test/integration/engine/image_file_save_test.cpp
    src/test/integration/engine/glsl_shader_source_test.cpp
    src/test/unit/engine/websocket_client_lifecycle_test.cpp
    src/test/unit/qmclient/client/qm_map_upload_test.cpp
    src/test/unit/qmclient/client/qm_developer_badge_test.cpp
    src/test/unit/qmclient/client/qm_title_badge_test.cpp
    src/test/unit/qmclient/client/qm_title_badge_render_test.cpp
    src/test/unit/qmclient/client/qm_title_style_test.cpp
    src/test/unit/qmclient/ui/qm_chat_bubble_test.cpp
    src/test/unit/qmclient/client/qm_sponsor_chat_style_test.cpp
    src/test/unit/qmclient/client/qm_skin_name_index_test.cpp
    src/test/unit/qmclient/client/qm_skin_source_registry_test.cpp
    src/test/unit/qmclient/client/qm_skin_outline_test.cpp
    src/test/unit/qmclient/client/qm_scoreboard_client_marker_test.cpp
    src/test/unit/qmclient/client/qm_scoreboard_skin_test.cpp
    src/test/unit/qmclient/client/qm_scoreboard_media_test.cpp
    src/test/unit/qmclient/client/qm_voting_hud_test.cpp
    src/test/unit/qmclient/client/qm_scoreboard_presentation_test.cpp
    src/test/unit/qmclient/client/qm_scoreboard_score_format_test.cpp
    src/test/unit/qmclient/client/qm_snapshot_player_order_test.cpp
    src/test/unit/qmclient/client/recent_tee_skins_test.cpp
    src/test/unit/qmclient/client/tee_skin_collection_cache_test.cpp
    src/test/unit/qmclient/client/tee_skin_apply_test.cpp
    src/test/contract/qmclient/client/qm_weapon_trajectory_contract_test.cpp
    src/test/unit/qmclient/client/qm_rank_demo_manifest_test.cpp
    src/test/unit/qmclient/client/qm_rank_demo_search_test.cpp
    src/test/unit/qmclient/client/qm_rank_demo_sort_test.cpp
    src/test/unit/qmclient/client/qm_rank_list_layout_test.cpp
    src/test/unit/qmclient/client/qm_rank_list_controller_test.cpp
    src/test/unit/qmclient/client/qm_ghost_freeze_bar_test.cpp
    src/test/unit/qmclient/client/qm_ghost_extra_data_test.cpp
    src/test/unit/qmclient/client/qmclient_update_version_test.cpp
    src/test/unit/qmclient/client/qmclient_update_manifest_test.cpp
    src/test/unit/qmclient/client/qmclient_update_sources_test.cpp
    src/test/unit/qmclient/client/qmclient_update_http_test.cpp
    src/test/unit/engine/http/http_url_test.cpp
    src/test/unit/qmclient/client/qmclient_update_proxy_test.cpp
    src/test/integration/qmclient/client/qm_serverlist_follow_test.cpp
    src/test/integration/qmclient/client/qm_serverlist_recovery_test.cpp
    src/test/integration/qmclient/client/qmclient_update_request_test.cpp
    src/test/integration/qmclient/client/qmclient_update_request_failure_test.cpp
    src/test/integration/qmclient/client/qmclient_update_survey_failure_test.cpp
    src/test/integration/qmclient/client/qmclient_update_survey_test.cpp
    src/test/integration/qmclient/client/qmclient_update_package_test.cpp
    src/test/integration/qmclient/client/qmclient_update_package_failure_test.cpp
    src/test/integration/qmclient/client/qmclient_update_batch_test.cpp
    src/test/unit/engine/http/http_range_test.cpp
    src/test/unit/engine/http/http_response_buffer_test.cpp
    src/test/unit/engine/http/http_request_body_test.cpp
    src/test/unit/engine/http/http_response_headers_test.cpp
    src/test/unit/engine/http/http_completion_test.cpp
    src/test/unit/engine/http/http_url_escape_test.cpp
    src/test/unit/qmclient/client/qmclient_update_package_plan_test.cpp
    src/test/integration/qmclient/settings/settings_resource_preview_pipeline_test.cpp
    src/test/integration/qmclient/settings/settings_resource_preview_upload_test.cpp
    src/test/integration/qmclient/settings/settings_resource_preview_invalidation_test.cpp
    src/test/integration/qmclient/settings/settings_resource_preview_memory_test.cpp
    src/test/integration/qmclient/settings/settings_asset_list_merge_test.cpp
    src/test/integration/qmclient/settings/settings_asset_search_view_test.cpp
    src/test/integration/qmclient/settings/qm_nameplate_cards_test.cpp
    src/test/integration/qmclient/settings/qm_general_cards_test.cpp
    src/test/integration/qmclient/settings/qm_catalog_search_test.cpp
    src/test/integration/qmclient/settings/qm_search_answer_cards_test.cpp
    src/test/integration/qmclient/settings/qm_search_placeholder_results_test.cpp
    src/test/integration/qmclient/settings/qm_title_cards_test.cpp
    src/test/integration/qmclient/settings/qm_spectator_cards_test.cpp
    src/test/integration/qmclient/settings/qm_tee_cards_test.cpp
    src/test/integration/qmclient/settings/qm_card_tab_recovery_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_card_order_contract_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_graphics_contract_test.cpp
    src/test/integration/qmclient/monitoring/qm_menu_ui_perf_logging_test.cpp
    src/test/integration/qmclient/monitoring/qm_perf_diagnostics_logging_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_misc_contract_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_settings_structure_contract_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_settings_plan_contract_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_settings_perf_contract_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_text_plan_contract_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_text_runtime_contract_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_motd_contract_test.cpp
    src/test/unit/qmclient/monitoring/qmclient_monitoring_runtime_test.cpp
    src/test/unit/qmclient/monitoring/qm_fps_curve_test.cpp
    src/test/contract/qmclient/monitoring/qmclient_monitoring_font_store_contract_test.cpp
    src/test/unit/client/race_demo_filename_test.cpp
    src/test/unit/client/race_test.cpp
    src/test/unit/server/score_test.cpp
    src/test/unit/engine/image_decode_budget_test.cpp
    src/test/unit/engine/image_decode_result_test.cpp
    src/test/unit/engine/storage_replace_test.cpp
    src/test/integration/engine/storage_replace_transaction_test.cpp
    src/test/unit/engine/legacy_updater_test.cpp
    src/engine/client/updater.cpp
    src/engine/client/updater_data.cpp
    src/test/unit/engine/legacy_updater_data_test.cpp
    src/test/unit/client/section_loader_test.cpp
    src/test/integration/client/section_loader_session_cache_test.cpp
    src/test/integration/client/section_loader_session_cache_failure_test.cpp
    src/test/contract/qmclient/settings/section_loader_cleanup_contract_test.cpp
    src/test/unit/client/swap_countdown_message_test.cpp
    src/test/unit/base/secure_random_test.cpp
    src/test/unit/engine/server_test.cpp
    src/test/unit/engine/serverbrowser_country_filter_test.cpp
    src/test/unit/client/serverbrowser_addresses_test.cpp
    src/test/unit/client/serverbrowser_score_test.cpp
    src/test/unit/client/serverbrowser_test.cpp
    src/test/integration/client/serverbrowser_ping_cache_test.cpp
    src/test/integration/client/serverbrowser_publication_test.cpp
    src/test/integration/client/serverbrowser_entry_update_test.cpp
    src/test/integration/client/serverbrowser_entry_publication_test.cpp
    src/test/integration/client/serverbrowser_add_recovery_test.cpp
    src/test/integration/client/serverbrowser_entry_replace_test.cpp
    src/test/integration/client/serverbrowser_replace_recovery_test.cpp
    src/test/integration/client/serverbrowser_lan_response_test.cpp
    src/test/integration/client/serverbrowser_sort_recovery_test.cpp
    src/test/integration/client/serverbrowser_community_load_test.cpp
    src/test/integration/client/serverbrowser_metadata_recovery_test.cpp
    src/test/integration/client/serverbrowser_info_download_test.cpp
    src/test/unit/client/motd_message_test.cpp
    src/test/integration/client/motd_message_test.cpp
    src/test/unit/client/qm_hang_snapshot_test.cpp
    src/test/unit/client/qm_hang_watchdog_start_test.cpp
    src/test/unit/client/qm_forced_exit_watchdog_test.cpp
    src/test/integration/client/qm_forced_exit_watchdog_test.cpp
    src/test/integration/client/qm_hang_watchdog_lifecycle_test.cpp
    src/test/integration/client/qm_hang_dump_report_test.cpp
    src/test/unit/engine/serverinfo_test.cpp
    src/test/unit/qmclient/settings/settings_card_collapse_state_test.cpp
    src/test/unit/qmclient/settings/settings_card_collapse_config_test.cpp
    src/test/integration/qmclient/settings/settings_bind_cache_test.cpp
    src/test/unit/qmclient/settings/settings_card_width_state_test.cpp
    src/test/unit/client/pie_menu_logic_test.cpp
    src/test/unit/client/pie_menu_geometry_test.cpp
    src/test/unit/client/pie_menu_points_test.cpp
    src/test/unit/qmclient/client/qm_collision_hitbox_geometry_test.cpp
    src/test/unit/qmclient/client/qm_collision_hitbox_tile_range_test.cpp
    src/test/unit/qmclient/client/qm_collision_hitbox_projectile_test.cpp
    src/test/unit/qmclient/settings/settings_form_state_test.cpp
    src/test/unit/qmclient/settings/settings_card_surface_geometry_test.cpp
    src/test/unit/qmclient/settings/settings_card_placement_test.cpp
    src/test/unit/qmclient/settings/settings_card_width_test.cpp
    src/test/unit/qmclient/client/qm_weapon_trajectory_test.cpp
    src/test/unit/qmclient/client/qm_weapon_trajectory_geometry_test.cpp
    src/test/unit/qmclient/client/qm_jelly_tee_test.cpp
    src/test/unit/qmclient/client/qm_weapon_animation_tune_zone_test.cpp
    src/test/unit/qmclient/client/qm_weapon_animation_test.cpp
    src/test/unit/qmclient/client/qm_snapshot_sample_position_test.cpp
    src/test/unit/qmclient/client/qm_screenshot_watermark_test.cpp
    src/test/unit/qmclient/client/qm_screenshot_export_cleanup_test.cpp
    src/test/unit/qmclient/client/qm_watermark_compositor_test.cpp
    src/test/unit/qmclient/client/qm_config_package_test.cpp
    src/test/unit/qmclient/client/qm_friend_code_test.cpp
    src/test/integration/qmclient/client/qm_friend_code_import_test.cpp
    src/test/integration/qmclient/client/qm_config_package_storage_test.cpp
    src/test/unit/qmclient/client/qm_screenshot_clipboard_test.cpp
    src/test/unit/qmclient/client/qm_screenshot_image_policy_test.cpp
    src/test/unit/qmclient/client/qm_screenshot_preview_timing_test.cpp
    src/test/unit/qmclient/client/qm_screenshot_viewer_viewport_test.cpp
    src/test/integration/qmclient/client/qm_screenshot_viewer_process_test.cpp
    src/test/integration/qmclient/client/qm_screenshot_gallery_viewer_path_test.cpp
    src/test/integration/qmclient/client/qm_screenshot_thumbnail_submission_test.cpp
    src/test/integration/qmclient/client/qm_screenshot_thumbnail_upload_test.cpp
    src/test/unit/qmclient/client/qm_image_view_test.cpp
    src/test/unit/qmclient/client/qm_friend_menu_policy_test.cpp
    src/test/unit/qmclient/client/qm_cross_server_follow_test.cpp
    src/test/unit/qmclient/ui/qm_rounded_surface_geometry_test.cpp
    src/test/unit/qmclient/ui/qm_rounded_surface_render_test.cpp
    src/test/unit/qmclient/ui/qm_rounded_surface_matrix_test.cpp
    src/test/unit/qmclient/ui/settings_search_reveal_test.cpp
    src/test/unit/qmclient/ui/pie_option_pool_test.cpp
    src/test/unit/qmclient/ui/qm_player_card_geometry_test.cpp
    src/test/unit/qmclient/ui/ui_text_caret_test.cpp
    src/test/contract/qmclient/settings/settings_resource_jobs_assets_contract_test.cpp
    src/test/unit/qmclient/settings/settings_resource_jobs_assets_test.cpp
    src/test/unit/qmclient/settings/settings_resource_jobs_skin_plan_test.cpp
    src/test/unit/qmclient/settings/settings_resource_jobs_skin_throughput_test.cpp
    src/test/unit/qmclient/settings/settings_resource_jobs_adaptive_budget_test.cpp
    src/test/unit/qmclient/settings/settings_resource_jobs_background_test.cpp
    src/test/unit/qmclient/settings/settings_loading_prewarm_test.cpp
    src/test/unit/qmclient/settings/settings_text_prewarm_test.cpp
    src/test/unit/qmclient/settings/settings_skin_plan_test.cpp
    src/test/unit/qmclient/settings/settings_skin_preview_test.cpp
    src/test/unit/qmclient/settings/settings_card_order_revision_test.cpp
    src/test/unit/qmclient/settings/settings_card_order_drop_test.cpp
    src/test/unit/qmclient/settings/settings_card_interaction_test.cpp
    src/test/unit/qmclient/settings/settings_card_animation_test.cpp
    src/test/integration/qmclient/settings/settings_card_entry_animation_test.cpp
    src/test/unit/qmclient/settings/settings_card_view_key_test.cpp
    src/test/unit/qmclient/settings/settings_country_flag_plan_test.cpp
    src/test/unit/qmclient/settings/settings_resource_budget_test.cpp
    src/test/unit/qmclient/settings/settings_asset_loading_test.cpp
    src/test/unit/qmclient/settings/settings_asset_preview_budget_test.cpp
    src/test/unit/client/assets_preview_memory_accounting_test.cpp
    src/test/unit/qmclient/settings/settings_asset_preview_lifecycle_test.cpp
    src/test/unit/qmclient/settings/settings_asset_priority_test.cpp
    src/test/unit/qmclient/settings/workshop_texture_catalog_test.cpp
    src/test/unit/qmclient/settings/settings_asset_admission_test.cpp
    src/test/unit/qmclient/settings/settings_resource_visible_range_test.cpp
    src/test/unit/qmclient/settings/settings_runtime_cache_test.cpp
    src/test/unit/qmclient/settings/settings_warmup_test.cpp
    src/test/contract/qmclient/settings/settings_warmup_loading_contract_test.cpp
    src/test/contract/qmclient/settings/settings_warmup_cleanup_contract_test.cpp
    src/test/unit/client/skins/managed_tee_registry_test.cpp
    src/test/unit/client/skins/skin_binding_test.cpp
    src/test/unit/client/skins/skin_presentation_test.cpp
    src/test/unit/client/skins/skin_transition_test.cpp
    src/test/unit/client/skins/skin_download_registration_test.cpp
    src/test/unit/client/skins/skin_usage_tracking_test.cpp
    src/test/unit/client/skins/skins_test.cpp
    src/test/unit/client/skins/tee_render_geometry_test.cpp
    src/test/integration/client/skins/skin_source_job_test.cpp
    src/test/integration/client/skins/skin7_info_job_test.cpp
    src/test/integration/client/skins/skin7_part_load_job_test.cpp
    src/test/integration/client/skins/skin7_part_publisher_test.cpp
    src/test/integration/client/skins/skin7_accessory_publication_test.cpp
    src/test/integration/client/skins/skin7_refresh_admission_test.cpp
    src/test/integration/client/skins/skin7_refresh_retirement_test.cpp
    src/test/integration/client/skins/skin7_descriptor_publication_test.cpp
    src/test/integration/client/skins/skin7_completion_lifecycle_test.cpp
    src/test/integration/client/skins/skin7_scan_retry_test.cpp
    src/test/integration/client/skins/skin7_part_job_admission_test.cpp
    src/test/integration/client/skins/skin7_save_test.cpp
    src/test/unit/client/skin7_resource_lifecycle_test.cpp
    src/test/unit/client/skin7_load_completion_test.cpp
    src/test/integration/client/map_design_tile_skips_test.cpp
    src/test/integration/client/map_image_decode_test.cpp
    src/test/integration/client/map_layer_buffer_ownership_test.cpp
    src/test/integration/client/map_preview_layer_retry_test.cpp
    src/test/integration/client/map_quad_culling_test.cpp
    src/test/unit/client/map_load_task_test.cpp
    src/test/unit/client/connection_resource_preparation_test.cpp
    src/test/unit/client/skins/skins_preview_layers_test.cpp
    src/test/contract/client/skins/skins_resource_contract_test.cpp
    src/test/contract/client/skins/skins_render_contract_test.cpp
    src/test/contract/client/skins/skins_queue_contract_test.cpp
    src/test/contract/client/skins/skins_preview_contract_test.cpp
    src/test/contract/client/skins/skins_preset_contract_test.cpp
    src/test/contract/client/skins/skins_official_index_contract_test.cpp
    src/test/contract/engine/graphics/render_target_contract_test.cpp
    src/test/unit/engine/graphics/render_target_geometry_test.cpp
    src/test/unit/engine/graphics/opengl_buffer_data_test.cpp
    src/test/unit/engine/graphics/render_target_policy_test.cpp
    src/test/unit/engine/graphics/render_target_readback_allocation_test.cpp
    src/test/unit/engine/graphics/render_target_readback_initialization_test.cpp
    src/test/unit/engine/graphics/render_target_readback_queue_test.cpp
    src/test/unit/engine/graphics/graphics_readback_completion_test.cpp
    src/test/integration/engine/video_frame_readbacks_test.cpp
    src/test/unit/engine/graphics/render_target_pool_test.cpp
    src/test/unit/qmclient/client/dummy_miniview_render_test.cpp
    src/test/unit/qmclient/client/qm_quad_rotation_cache_test.cpp
    src/test/unit/base/windows_test.cpp
    src/test/unit/base/windows_registry_string_test.cpp
    src/test/integration/base/windows_com_lifecycle_test.cpp
    src/test/integration/base/windows_io_handle_test.cpp
    src/test/integration/base/regular_file_open_test.cpp
    src/test/support/regular_file_open_timeout.h
    src/test/integration/base/windows_exception_snapshot_test.cpp
    src/test/integration/base/windows_stdout_logger_test.cpp
    src/test/unit/engine/netobj_secure_unpack_test.cpp
    src/test/unit/engine/snapshot_test.cpp
    src/test/unit/engine/qm_snapshot_lookup_test.cpp
    src/test/contract/base/steam_presence_contract_test.cpp
    src/test/contract/base/detect_contract_test.cpp
    src/test/unit/engine/str_search_test.cpp
    src/test/unit/engine/str_utf8_test.cpp
    src/test/unit/engine/str_format_test.cpp
    src/test/unit/engine/str_codec_test.cpp
    src/test/unit/engine/str_copy_test.cpp
    src/test/unit/engine/str_whitespace_test.cpp
    src/test/unit/engine/str_filename_test.cpp
    src/test/unit/engine/str_integer_packing_test.cpp
    src/test/unit/engine/strip_path_and_extension_test.cpp
    src/test/unit/base/swap_endian_test.cpp
    src/test/unit/server/teehistorian_test.cpp
    src/test/unit/engine/graphics/text_char_transform_test.cpp
    src/test/unit/engine/graphics/text_container_lifetime_test.cpp
    src/test/unit/engine/graphics/text_container_pool_test.cpp
    src/test/unit/engine/graphics/text_layout_string_test.cpp
    src/test/unit/engine/graphics/text_utf8_cursor_test.cpp
    src/test/unit/engine/graphics/texture_slot_pool_test.cpp
    src/test/integration/client/texture_handle_lifetime_test.cpp
    src/test/unit/engine/graphics/text_sweep_test.cpp
    src/test/unit/engine/graphics/text_geometry_test.cpp
    src/test/unit/engine/graphics/text_gradient_geometry_test.cpp
    src/test/unit/qmclient/client/qm_nameplate_effect_lod_test.cpp
    src/test/unit/qmclient/client/qm_scoreboard_footer_test.cpp
    src/test/unit/engine/graphics/glyph_outline_test.cpp
    src/test/unit/qmclient/client/qm_nameplate_density_test.cpp
    src/test/unit/qmclient/client/qm_team_tee_glow_test.cpp
    src/test/unit/engine/graphics/glyph_lookup_cache_test.cpp
    src/test/unit/engine/graphics/font_size_cache_test.cpp
    src/test/unit/qmclient/client/qm_hook_chain_test.cpp
    src/test/unit/qmclient/client/qm_hook_coll_intersection_test.cpp
    src/test/unit/qmclient/client/qm_hook_coll_tuning_test.cpp
    src/test/unit/qmclient/client/qm_chat_avatar_test.cpp
    src/test/unit/qmclient/client/qm_chat_export_test.cpp
    src/test/integration/qmclient/client/qm_chat_log_jobs_test.cpp
    src/test/test.cpp
    src/test/test_info.cpp
    src/test/support/qm_test_terminate_diagnostics.cpp
    src/test/test.h
    src/test/unit/client/theme_scan_test.cpp
    src/test/integration/qmclient/client/qm_theme_icon_job_test.cpp
    src/test/integration/qmclient/client/qm_theme_icon_admission_test.cpp
    src/test/integration/qmclient/client/qm_theme_list_request_test.cpp
    src/test/integration/qmclient/client/qm_settings_asset_image_job_test.cpp
    src/test/integration/qmclient/client/qm_settings_asset_list_job_test.cpp
    src/test/integration/qmclient/client/qm_theme_catalog_release_test.cpp
    src/test/integration/qmclient/client/theme_map_preview_cache_test.cpp
    src/test/unit/client/theme_catalog_test.cpp
    src/test/unit/client/menu_background_prepare_test.cpp
    src/test/unit/client/entity_background_load_test.cpp
    src/test/integration/client/menu_background_recovery_test.cpp
    src/test/unit/base/thread_test.cpp
    src/test/unit/base/semaphore_creation_test.cpp
    src/test/unit/base/thread_startup_test.cpp
    src/test/integration/base/qm_test_terminate_diagnostics_test.cpp
    src/test/integration/base/qm_mac_exception_recovery_test.cpp
    src/test/unit/base/time_test.cpp
    src/test/unit/base/timestamp_test.cpp
    src/test/integration/qmclient/translate/translate_backend_test.cpp
    src/test/integration/qmclient/translate/translate_services_test.cpp
    src/test/integration/qmclient/translate/translate_local_test.cpp
    src/test/integration/qmclient/translate/translate_probe_memory_test.cpp
    src/test/integration/qmclient/translate/translate_auto_backend_test.cpp
    src/test/support/translate_http_test_support.h
    src/test/unit/qmclient/translate/translate_detect_test.cpp
    src/test/unit/qmclient/translate/translate_history_test.cpp
    src/test/unit/qmclient/translate/translate_outgoing_request_test.cpp
    src/test/integration/qmclient/translate/translate_jobs_integration_test.cpp
    src/test/integration/qmclient/translate/translate_creation_memory_test.cpp
    src/test/integration/qmclient/translate/translate_retry_memory_test.cpp
    src/test/integration/qmclient/translate/translate_json_identity_test.cpp
    src/test/integration/qmclient/translate/translate_service_codes_test.cpp
    src/test/integration/qmclient/translate/translate_provider_identity_test.cpp
    src/test/integration/qmclient/translate/translate_language_metadata_test.cpp
    src/test/integration/qmclient/translate/translate_native_body_failure_test.cpp
    src/test/unit/qmclient/translate/translate_responses_test.cpp
    src/test/unit/qmclient/translate/translate_completion_memory_test.cpp
    src/test/unit/qmclient/translate/translate_submission_memory_test.cpp
    src/test/unit/qmclient/translate/translate_outgoing_target_test.cpp
    src/test/unit/qmclient/translate/translate_json_metadata_test.cpp
    src/test/unit/qmclient/translate/translate_service_code_test.cpp
    src/test/unit/qmclient/translate/translate_language_metadata_test.cpp
    src/test/unit/qmclient/translate/translate_llm_parse_test.cpp
    src/test/unit/qmclient/client/qm_practice_light_phase_test.cpp
    src/test/unit/qmclient/translate/translate_local_endpoint_test.cpp
    src/test/unit/base/unix_test.cpp
    src/test/unit/engine/uuid_test.cpp
    src/test/unit/engine/uuid_registry_test.cpp
    src/test/unit/base/vmath_test.cpp
    src/test/unit/client/voice_core_test.cpp
    src/test/unit/client/voice_vad_state_test.cpp
    src/test/unit/client/voice_transport_test.cpp
    src/test/unit/client/voice_worker_test.cpp
    src/test/unit/client/voice_audio_retry_test.cpp
    src/test/unit/client/voice_audio_subsystem_test.cpp
    src/test/unit/client/voice_sequence_test.cpp
    src/test/unit/client/voice_qmclient_test.cpp
    src/test/unit/client/voice_packet_utils_test.cpp
    src/test/unit/client/voice_state_utils_test.cpp
    src/test/unit/client/voice_stream_test.cpp
    src/test/unit/client/voice_processing_utils_test.cpp
    src/test/unit/client/voice_audio_utils_test.cpp
    src/test/unit/client/voice_spatial_utils_test.cpp
  )
  set(TESTS_EXTRA
    src/game/client/prediction/player_motion.cpp
    src/game/client/components/qmclient/jelly_tee.cpp
    src/game/client/components/qmclient/local_world.cpp
    src/game/client/laser_data.cpp
    src/game/client/projectile_data.cpp
    src/game/client/pickup_data.cpp
    src/game/client/components/countryflags_load_job.cpp
    src/game/client/components/qmclient/demo_clips.cpp
    src/game/client/components/qmclient/demo_render_queue.cpp
    src/engine/client/demoedit.cpp
    src/engine/client/ghost.cpp
    src/game/editor/collab_camera.cpp
    src/game/editor/mapitems/save_job.cpp
    src/game/editor/mapitems/image_decode_job.cpp
    src/game/editor/mapitems/envelope.cpp
    src/game/editor/map_object.cpp
    src/game/editor/mapitems/layer.cpp
    src/game/map/envelope_eval.cpp
    src/game/map/envelope_extrema.cpp
    src/game/map/render_map.cpp
    src/game/map/render_component.cpp
    src/game/map/map_renderer.cpp
    src/game/map/render_layer.cpp
    src/engine/client/backend_threaded.cpp
    src/engine/client/backend/vulkan/backend_vulkan_qm_ext.cpp
    src/engine/client/backend/graphics_backend_contract.cpp
    src/engine/client/backend/glsl_shader_compiler.cpp
    src/engine/client/backend/metal/metal_frame_state.cpp
    src/engine/client/backend/metal/metal_render_target_state.cpp
    src/game/client/animstate.cpp
    src/qm/music/qm_kugou_protocol.cpp
    src/qm/music/qm_qqmusic_protocol.cpp
    src/game/client/race_parse.cpp
    src/game/client/skin.cpp
    src/game/client/components/tclient/map_history.cpp
    src/game/client/components/tclient/bg_draw_file.cpp
    src/game/client/components/qmclient/warlist_model.cpp
    src/game/client/components/qmclient/pose_file.cpp
    src/game/client/components/qmclient/pose_scene.cpp
    src/game/client/components/tclient/swap_countdown_message.cpp
    src/game/client/components/tclient/qm_tee_trail.cpp
    src/game/client/components/qmclient/tee_trail_styles.cpp
    src/game/client/components/qmclient/tee_trail_style_aurora.cpp
    src/game/client/components/qmclient/tee_trail_style_ink.cpp
    src/game/client/components/qmclient/tee_trail_style_ignis.cpp
    src/game/client/components/qmclient/tee_trail_style_stardust.cpp
    src/game/client/components/qmclient/tee_trail_style_blackflash.cpp
    src/game/client/components/qmclient/qm_developer_badge.cpp
    src/game/client/components/qmclient/qm_title_badge.cpp
    src/game/client/components/qmclient/qm_title_badge_motion.cpp
    src/game/client/components/qmclient/screenshot_clipboard.cpp
    src/game/client/components/qmclient/screenshot_image_job.cpp
    src/game/client/components/important_alert.cpp
    src/game/client/components/qmclient/watermark_compositor.cpp
    src/game/client/components/qmclient/skin_catalog_job.cpp
    src/game/client/components/qmclient/skin_source_job.cpp
    src/game/client/components/qmclient/skin_source_registry.cpp
    src/game/client/components/qmclient/scripting/impl.cpp
    src/game/client/components/qmclient/config_package.cpp
    src/game/client/components/qmclient/friend_code.cpp
    src/game/client/components/qmclient/search_answers.cpp
    src/game/client/components/qmclient/settings_global_search_cache.cpp
    src/game/client/components/jump_hint_utils.cpp
    src/game/client/render_tee_geometry.cpp
    src/game/client/skin_binding.cpp
    src/game/client/skin_descriptor.cpp
    src/game/client/skin_presentation.cpp
    src/game/client/components/section_loader.cpp
    src/game/client/components/settings_runtime_cache.cpp
    src/game/client/components/settings_resource_jobs.cpp
    src/game/client/components/settings_warmup.cpp
    src/game/client/ui_rect.cpp
    src/game/client/QmUi/UiSurface.cpp
    src/test/support/ui_rect_test_helpers.cpp
    src/game/client/QmUi/QmAnim.cpp
    src/game/client/QmUi/QmAnimationBackend.cpp
    src/game/client/QmUi/QmAnimResolve.cpp
    src/game/client/QmUi/QmLineInputMotion.cpp
    src/game/client/components/message_gradient.cpp
    src/game/client/QmUi/QmLayout.cpp
    src/game/client/QmUi/QmUiPerf.cpp
    src/game/client/QmUi/UiFormLogic.cpp
    src/game/client/QmUi/UiDiscreteSliderLogic.cpp
    src/game/client/QmUi/QmCardOrderModel.cpp
    src/game/client/QmUi/QmDropdown.cpp
    src/game/client/QmUi/QmScroll.cpp
    src/game/client/QmUi/QmImageView.cpp
    src/game/client/QmUi/QmTree.cpp
    src/game/client/QmUi/QmCardRegistry.cpp
    src/game/client/QmUi/SettingsCardSearch.cpp
    src/game/client/QmUi/QmCardWiki.cpp
    src/game/client/QmUi/QmWikiDocs.cpp
    src/game/client/QmUi/QmWikiEditor.cpp
    src/game/client/QmUi/QmWikiMarkdown.cpp
    src/game/client/QmUi/QmWikiStore.cpp
    src/game/client/QmUi/cards/QmCardCatalogIds.cpp
    src/game/client/QmUi/cards/QmCardCatalogSearch.cpp
    src/game/client/components/qmclient/media_drives.cpp
    src/game/client/components/qmclient/media_migration.cpp
    src/game/client/QmUi/SettingsCardDeckLogic.cpp
    src/game/client/QmUi/SettingsCardCollapseState.cpp
    src/game/client/QmUi/SettingsCardWidthState.cpp
    src/game/client/QmUi/QmModuleLayoutAdapter.cpp
    src/game/client/QmUi/SettingsCardGeometry.cpp
    src/game/client/components/assets_resource_registry.cpp
    src/game/client/components/binds_deepfly_mode.cpp
    src/generated/client_data.h
    src/generated/client_data7.h
    src/game/client/components/qmclient/hud_notifications/hud_notification_catalog.cpp
    src/game/client/components/qmclient/hud_notifications/hud_notification_rules.cpp
    src/game/client/QmUi/QmFinishSummaryCover.cpp
    src/game/client/components/qmclient/map_cover_art.cpp
    src/game/client/components/qmclient/map_covers.cpp
    src/game/client/components/qmclient/map_difficulty_catalog.cpp
    src/game/client/components/qmclient/entity_atlas.cpp
    src/game/client/components/qmclient/map_image_decode_job.cpp
    src/game/client/components/qmclient/vote_map_library.cpp
    src/game/client/components/qmclient/vote_map_loader.cpp
    src/game/client/components/qmclient/workshop_texture_catalog.cpp
    src/game/client/components/qmclient/hammer_hit_detection.cpp
    src/game/client/components/qmclient/axiom_scores.cpp
    src/game/client/components/qmclient/axiom_scores_data.cpp
    src/game/client/components/qmclient/bestclient_detection.cpp
    src/game/client/components/qmclient/finish_summary_data.cpp
    src/game/client/components/qmclient/friend_last_seen_data.cpp
    src/game/client/components/qmclient/friend_last_seen_service.cpp
    src/game/client/components/qmclient/streamer_word_filter.cpp
    src/game/client/components/qmclient/map_tags.cpp
    src/game/client/components/qmclient/local_map_tags.cpp
    src/game/client/components/qmclient/public_word_filter.cpp
    src/game/client/components/qmclient/word_filter_list.cpp
    src/test/support/ui_test_stubs.cpp
    src/test/support/datafile_writer_operations.h
    src/test/support/tracked_allocation_resource.h
    src/test/support/qm_animation_lifecycle_fixture.h
    src/test/support/datafile_reader_operations.h
    src/test/support/datafile_wire_fixture.h
    src/game/client/components/qmclient/monitoring/monitoring_device_perf.cpp
    src/game/client/components/qmclient/stutter_capture.cpp
    src/game/client/components/qmclient/music_lyrics/music_lyrics_krc.cpp
    src/game/client/components/qmclient/music_lyrics/music_lyrics_qrc.cpp
    src/game/client/components/qmclient/music_lyrics/qm_soda_lyric_file.cpp
    src/game/client/components/qmclient/music_lyrics/qm_lxmusic_parser.cpp
    src/game/client/components/qmclient/music_lyrics/qm_lxmusic_config.cpp
    src/qm/hooks/soda/qm_soda_protocol.cpp
    src/game/client/components/qmclient/music_lyrics/music_lyrics_community.cpp
    src/game/client/components/qmclient/music_lyrics/music_lyrics_community_format.cpp
    src/game/client/components/qmclient/music_lyrics/qm_spotify_crypto.cpp
    src/game/client/components/qmclient/music_lyrics/qm_spotify_token.cpp
    src/game/client/components/qmclient/music_lyrics/qm_spotify_auth.cpp
    src/game/client/components/qmclient/music_lyrics/qm_spotify_parser.cpp
    src/qm/music/qm_music_publication.cpp
    src/game/client/components/qmclient/netease_hook/qm_netease_lyrics_channel.cpp
    src/game/client/components/qmclient/netease/netease_lyric_parser.cpp
    src/qm/hooks/netease/qm_netease_frontend_bridge.cpp
    src/test/support/qm_netease_bridge_operations.h
    src/game/client/components/qmclient/netease/netease_lyric_state.cpp
    src/game/client/components/qmclient/netease/netease_lyric_timeline.cpp
    src/game/client/components/qmclient/netease/netease_shared_memory.cpp
    src/game/client/components/qmclient/netease_hook/qm_netease_hook_protocol.cpp
    src/qm/music/qm_music_source.h
    src/qm/music/qm_kugou_protocol.h
    src/qm/music/qm_qqmusic_protocol.h
    src/game/client/components/qmclient/modes.cpp
    src/game/client/components/qmclient/bind_editor.cpp
    src/game/client/components/qmclient/bind_keyboard_layouts.cpp
    src/game/client/components/qmclient/bind_mouse_diagram.cpp
    src/game/client/components/qmclient/bind_workshop.cpp
    src/game/client/components/qmclient/bind_workshop_layout.cpp
    src/game/client/components/qmclient/cfg_text_editor.cpp
    src/game/client/components/qmclient/console_completion.cpp
    src/game/client/components/qmclient/console_syntax.cpp
    src/game/client/components/qmclient/wheel_presets.cpp
    src/game/client/components/qmclient/settings_resource_preview.cpp
    src/game/client/components/qmclient/tee_hue_cycle.cpp
    src/game/client/QmUi/QmBadgeGeometry.cpp
    src/game/client/components/qmclient/qm_sidebar_holiday.cpp
    src/game/client/components/qmclient/qm_sponsor_authors.cpp
    src/game/client/components/qmclient/qm_markdown.cpp
    src/game/client/components/qmclient/qm_markdown_broadcast.cpp
    src/game/client/components/qmclient/qm_realtime.cpp
    src/game/client/components/qmclient/qm_realtime_users.cpp
    src/game/client/components/qmclient/update_version.cpp
    src/game/client/components/qmclient/update_manifest.cpp
    src/game/client/components/qmclient/update_proxy.cpp
    src/game/client/components/qmclient/qmclient_utils.cpp
    src/game/client/components/qmclient/qm_map_upload.cpp
    src/game/client/components/qmclient/qm_title_style.cpp
    src/game/client/components/qmclient/qm_title_render.cpp
    src/game/client/components/qmclient/sponsor_chat_render.cpp
    src/game/client/components/qmclient/translate/translate_parse.cpp
    src/game/client/components/qmclient/translate/translate_backend.cpp
    src/game/client/components/qmclient/translate/translate_backend_http.cpp
    src/game/client/components/qmclient/translate/translate_backend_cloud.cpp
    src/game/client/components/qmclient/translate/translate_probe.cpp
    src/game/client/components/qmclient/translate/translate_backend_auto.cpp
    src/game/client/components/qmclient/translate/translate_jobs.cpp
    src/game/client/components/qmclient/translate/translate_detect.cpp
    src/game/client/components/qmclient/voice/voice_capture_pipeline.cpp
    src/game/client/components/qmclient/voice/voice_utils.cpp
    src/game/client/frame_scheduler.cpp
    src/engine/client/blocklist_driver.cpp
    src/engine/client/blocklist_driver.h
    src/engine/client/graph.cpp
    src/engine/client/smooth_time.cpp
    src/engine/client/qm_hang_diagnostics.cpp
    src/engine/client/qm_festive_report_text.cpp
    src/test/unit/client/qm_festive_report_text_test.cpp
    src/test/unit/client/qm_crash_report_file_test.cpp
    src/test/integration/client/qm_crash_report_file_test.cpp
    src/test/integration/client/qm_crash_report_marker_test.cpp
    src/test/unit/client/qm_crash_report_baseline_test.cpp
    src/test/integration/client/qm_crash_report_baseline_test.cpp
    src/engine/client/favorites.cpp
    src/engine/client/friends.cpp
    src/engine/client/serverbrowser.cpp
    src/engine/client/serverbrowser.h
    src/engine/client/serverbrowser_http.cpp
    src/engine/client/serverbrowser_http.h
    src/engine/client/serverbrowser_ping_cache.cpp
    src/engine/client/serverbrowser_ping_cache.h
    src/engine/client/sqlite.cpp
  )
  # Windows 专用：bootstrap 无跨平台实现（winsock2/CreateFileW），仅 Windows 编入 testrunner
  if(TARGET_OS STREQUAL "windows")
    list(APPEND TESTS
      src/test/unit/qmclient/music/qm_netease_cdp_test.cpp
      src/test/integration/qmclient/music/qm_netease_cdp_socket_test.cpp
    )
    list(APPEND TESTS_EXTRA
      src/qm/hooks/netease/qm_netease_bootstrap.cpp
      src/qm/hooks/netease/qm_netease_cdp.cpp
      src/qm/hooks/netease/qm_netease_cdp_client.cpp
      src/qm/hooks/netease/qm_netease_cdp_io.h
      src/game/client/components/qmclient/netease_hook/qm_netease_hook_v5_writer.cpp
    )
  endif()

  # TSF 测试调用生产读取和回调接口，fake 只替代系统输入法的 COM 边界。
  if(TARGET_OS STREQUAL "windows" AND MSVC)
    list(APPEND TESTS
      src/test/unit/engine/input_tsf_test.cpp
      src/test/support/qm_tsf_test.h
      src/test/support/qm_tsf_sink_test.h
      src/test/integration/engine/input_tsf_lifecycle_test.cpp
    )
    list(APPEND TESTS_EXTRA src/engine/client/input_tsf.cpp)
  endif()

  # 视频导出测试依赖 FFmpeg（video_export.cpp/video_encoder.cpp 实现），无 FFmpeg 时随模块一起裁掉
  if(VIDEORECORDER AND FFMPEG_FOUND)
    list(APPEND TESTS
      src/test/unit/engine/video_audio_timeline_test.cpp
      src/test/unit/engine/video_export_test.cpp
      src/test/unit/engine/video_offscreen_plan_test.cpp
      src/test/integration/engine/video_export_storage_test.cpp
      src/test/integration/client/video_export_concat_worker_test.cpp
      src/test/integration/engine/video_audio_test.cpp
      src/test/integration/engine/video_frame_conversion_test.cpp
      src/test/unit/engine/video_encoder_test.cpp
      src/test/unit/engine/video_encoder_probe_cache_test.cpp
      src/test/unit/qmclient/ui/qm_demo_encoder_choices_test.cpp
      src/test/integration/qmclient/ui/qm_demo_encoder_recovery_test.cpp
    )
    list(APPEND TESTS_EXTRA
      src/engine/client/video_encoder.cpp
      src/engine/client/video_export.cpp
    )
  endif()

  if(CLIENT AND VULKAN)
    list(APPEND TESTS src/test/unit/engine/graphics/vulkan_descriptors_test.cpp)
    list(APPEND TESTS src/test/unit/engine/graphics/vulkan_multi_draw_test.cpp)
    list(APPEND TESTS src/test/unit/engine/graphics/vulkan_pipeline_cache_test.cpp)
    list(APPEND TESTS src/test/unit/engine/graphics/vulkan_rendering_lifecycle_test.cpp)
    list(APPEND TESTS src/test/unit/engine/graphics/vulkan_result_test.cpp)
  endif()

  if(METAL)
    list(APPEND TESTS_EXTRA
      src/engine/client/backend/backend_base.cpp
      src/engine/client/backend/metal/backend_metal.mm
    )
  endif()

  if(FREETYPE_FOUND)
    list(APPEND TESTS
      src/test/unit/qmclient/client/qm_font_face_registry_test.cpp
      src/test/integration/qmclient/client/qm_font_collection_test.cpp
    )
    list(APPEND TESTS src/test/integration/qmclient/client/qm_system_font_restore_test.cpp)
    list(APPEND TESTS src/test/integration/qmclient/client/qm_screenshot_watermark_render_test.cpp src/test/integration/qmclient/client/qm_screenshot_watermark_job_test.cpp src/test/unit/qmclient/client/qm_font_names_test.cpp)
    list(APPEND TESTS_EXTRA src/game/client/components/qmclient/screenshot_manager.cpp)
  endif()

  if(CLIENT)
    list(APPEND TESTS
      src/test/unit/engine/input_clipboard_test.cpp
      src/test/unit/engine/input_ime_test.cpp
      src/test/unit/engine/input_sdl3_test.cpp
      src/test/unit/engine/input_events_lifetime_test.cpp
      src/test/unit/engine/input_event_admission_test.cpp
      src/test/unit/engine/input_joystick_lifetime_test.cpp
      src/test/unit/engine/input_sdl3_boundaries_test.cpp
      src/test/integration/engine/input_mouse_motion_test.cpp
      src/test/integration/engine/audio_sdl3_test.cpp
      src/test/unit/engine/sound_voice_handle_test.cpp
    )
    list(APPEND TESTS_EXTRA src/engine/client/sound.cpp)
    if(VIDEORECORDER)
      list(APPEND TESTS
        src/test/integration/engine/audio_recording_routing_test.cpp
        src/test/unit/engine/video_recorder_lifecycle_test.cpp
      )
    endif()
    if(TARGET_OS STREQUAL "windows")
      list(APPEND TESTS src/test/unit/engine/sdl3_windows_audio_properties_test.cpp)
    endif()
  endif()
  if(CLIENT AND VULKAN)
    list(APPEND TESTS src/test/unit/engine/graphics/vulkan_backend_recovery_test.cpp)
    list(APPEND TESTS_EXTRA src/engine/client/backend/vulkan/backend_vulkan.cpp)
  endif()
  set(TARGET_TESTRUNNER testrunner)
  add_executable(${TARGET_TESTRUNNER} EXCLUDE_FROM_ALL
    ${TESTS}
    ${TESTS_EXTRA}
    src/generated/checksum.cpp
    $<TARGET_OBJECTS:game-server-without-main>
    $<TARGET_OBJECTS:engine-gfx>
    $<TARGET_OBJECTS:engine-shared>
    $<TARGET_OBJECTS:game-shared>
    $<TARGET_OBJECTS:rust-bridge-shared>
    src/engine/client/text.cpp
    src/engine/client/qm_video_memory.cpp
    src/generated/client_data.h
    src/generated/client_data7.h
    src/generated/data_types.h
    ${DEPS}
  )
  add_dependencies(${TARGET_TESTRUNNER} generate_protocol)
  if(TARGET_OS STREQUAL "windows" AND MSVC)
    target_sources(${TARGET_TESTRUNNER} PRIVATE
      src/game/client/components/qmclient/smtc_process.cpp
      src/test/integration/qmclient/music/qm_smtc_process_test.cpp
    )
    target_compile_definitions(${TARGET_TESTRUNNER} PRIVATE CONF_TEST_SMTC)
  endif()
  if(CLIENT AND VULKAN)
    target_compile_definitions(${TARGET_TESTRUNNER} PRIVATE CONF_TEST_VULKAN_LIFECYCLE)
  endif()
  target_link_libraries(${TARGET_TESTRUNNER} ${PNG_LIBRARIES} ${WebP_LIBRARIES} ${QM_GTEST_LIBRARIES} ${LIBS_SERVER})
  if(WebP_FOUND)
    target_compile_definitions(${TARGET_TESTRUNNER} PRIVATE CONF_WEBP)
    target_include_directories(${TARGET_TESTRUNNER} SYSTEM PRIVATE ${WebP_INCLUDE_DIRS})
  endif()
  if(TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios")
    # 线程后端的 autorelease pool 与 macOS 主循环等待需要这些系统框架。
    target_link_libraries(${TARGET_TESTRUNNER} "-framework Foundation" "-framework CoreFoundation")
  endif()
  if(FREETYPE_FOUND)
    target_link_libraries(${TARGET_TESTRUNNER} ${FREETYPE_LIBRARIES})
    target_include_directories(${TARGET_TESTRUNNER} SYSTEM PRIVATE ${FREETYPE_INCLUDE_DIRS})
  endif()
  if(CLIENT)
    target_link_libraries(${TARGET_TESTRUNNER}
      ${SDL3_LIBRARIES}
      ${WAVPACK_LIBRARIES}
      ${OPUSFILE_LIBRARIES}
      ${OPUS_LIBRARIES}
      ${OGG_LIBRARIES}
    )
    target_include_directories(${TARGET_TESTRUNNER} SYSTEM PRIVATE
      ${WAVPACK_INCLUDE_DIRS}
      ${OPUSFILE_INCLUDE_DIRS}
      ${OPUS_INCLUDE_DIRS}
      ${OGG_INCLUDE_DIRS}
    )
  endif()
  if(TARGET_OS STREQUAL "windows")
    target_link_libraries(${TARGET_TESTRUNNER} bcrypt winhttp ws2_32)
    target_sources(${TARGET_TESTRUNNER} PRIVATE
      src/engine/client/steam_probe.cpp
      src/test/unit/engine/steam_windows_path_probe_test.cpp
    )
    if(CLIENT)
      target_sources(${TARGET_TESTRUNNER} PRIVATE
        src/engine/client/qm_festive_message_box.cpp
        src/test/integration/client/qm_festive_message_box_test.cpp
      )
      target_link_libraries(${TARGET_TESTRUNNER} gdi32 user32 winmm)
    endif()
    if(MSVC)
      target_link_libraries(${TARGET_TESTRUNNER} oleaut32)
    endif()
  endif()
  if(CLIENT AND GLEW_FOUND AND NOT (TARGET_OS STREQUAL "android" OR TARGET_OS STREQUAL "ios" OR TARGET_OS STREQUAL "emscripten"))
    target_sources(${TARGET_TESTRUNNER} PRIVATE
      src/engine/client/backend/opengl/opengl_sl.cpp
      src/engine/client/backend/opengl/opengl_sl_program.cpp
      src/test/integration/engine/opengl_shader_lifecycle_test.cpp
      src/test/unit/engine/graphics/opengl_startup_test.cpp
      ${GLEW_DEP}
    )
    target_include_directories(${TARGET_TESTRUNNER} SYSTEM PRIVATE ${GLEW_INCLUDE_DIRS})
    target_link_libraries(${TARGET_TESTRUNNER} ${GLEW_LIBRARIES} ${OPENGL_gl_LIBRARY})
    if(TARGET_OS STREQUAL "windows")
      target_link_libraries(${TARGET_TESTRUNNER} opengl32)
    endif()
  endif()
  if(TARGET_OS STREQUAL "linux" AND TARGET steam_api)
    target_sources(${TARGET_TESTRUNNER} PRIVATE
      src/engine/client/steam.cpp
      src/engine/client/steam_probe.cpp
      src/test/integration/engine/steam_auto_launch_test.cpp
    )
    target_link_libraries(${TARGET_TESTRUNNER} steam_api)
  endif()
  if(CLIENT AND TARGET_OS STREQUAL "ios")
    target_sources(${TARGET_TESTRUNNER} PRIVATE
      src/ios/ios_main.mm
      src/test/unit/engine/ios_cutout_insets_test.cpp
    )
    target_compile_definitions(${TARGET_TESTRUNNER} PRIVATE QM_IOS_NO_MAIN)
    target_link_libraries(${TARGET_TESTRUNNER} ${UIKIT})
  endif()
  if(TARGET_OS STREQUAL "mac")
    target_sources(${TARGET_TESTRUNNER} PRIVATE
      src/macos/server.mm
      src/test/unit/server/macos_server_output_test.mm
    )
    target_compile_definitions(${TARGET_TESTRUNNER} PRIVATE QM_MACOS_SERVER_LAUNCHER_NO_MAIN)
    target_link_libraries(${TARGET_TESTRUNNER} ${COCOA})
  endif()
  if(FFMPEG_FOUND)
    target_link_libraries(${TARGET_TESTRUNNER} ${FFMPEG_LIBRARIES})
  endif()
  target_compile_definitions(${TARGET_TESTRUNNER} PRIVATE
    DDNET_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  )
  if(METAL)
    add_dependencies(${TARGET_TESTRUNNER} build_metal_shaders)
    target_compile_definitions(${TARGET_TESTRUNNER} PRIVATE CONF_BACKEND_METAL CONF_BACKEND_METAL_READY)
    target_link_libraries(${TARGET_TESTRUNNER} "-framework Metal" "-framework QuartzCore")
  endif()
  if(MSVC)
    target_compile_options(${TARGET_TESTRUNNER} PRIVATE /bigobj)
  endif()
  target_include_directories(${TARGET_TESTRUNNER} SYSTEM PRIVATE
    ${PROJECT_SOURCE_DIR}/src/engine/external/chaiscript
    ${GTEST_INCLUDE_DIRS}
    ${SDL3_INCLUDE_DIRS}
    ${VULKAN_INCLUDE_DIRS}
  )
  if(FFMPEG_FOUND)
    target_include_directories(${TARGET_TESTRUNNER} SYSTEM PRIVATE ${FFMPEG_INCLUDE_DIRS})
  endif()

  if(QM_GTEST_MAIN_TARGET AND TARGET_OS STREQUAL "windows" AND MSVC)
    add_executable(qm-tsf-allocation-tests EXCLUDE_FROM_ALL
      src/test/integration/engine/input_tsf_allocation_test.cpp
      src/test/support/allocation_failure_new.cpp
      src/engine/client/input_tsf.cpp
      ${DEPS}
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
    )
    target_compile_options(qm-tsf-allocation-tests PRIVATE /utf-8)
    target_link_libraries(qm-tsf-allocation-tests ${QM_GTEST_MAIN_TARGET} ${LIBS} bcrypt winhttp ws2_32 oleaut32 ole32)
    list(APPEND TARGETS_OWN qm-tsf-allocation-tests)
    list(APPEND TARGETS_LINK qm-tsf-allocation-tests)
    add_test(NAME qm-tsf-allocation-tests COMMAND $<TARGET_FILE:qm-tsf-allocation-tests>)
    set_tests_properties(qm-tsf-allocation-tests PROPERTIES LABELS cxx)
  endif()

  if(QM_GTEST_MAIN_TARGET AND TARGET_OS STREQUAL "windows")
    add_executable(qm-nmt-tests EXCLUDE_FROM_ALL
      src/test/unit/qmclient/music/music_lyrics_krc_test.cpp
      src/test/unit/qmclient/music/music_lyrics_qrc_test.cpp
      src/test/unit/qmclient/music/qm_soda_lyric_file_test.cpp
      src/test/unit/qmclient/music/qm_soda_probe_test.cpp
      src/test/unit/qmclient/music/qm_soda_protocol_test.cpp
      src/test/unit/qmclient/music/netease_lyric_parser_test.cpp
      src/test/unit/qmclient/music/netease_lyric_state_test.cpp
      src/test/unit/qmclient/music/netease_lyric_timeline_test.cpp
      src/test/unit/qmclient/music/netease_shared_memory_test.cpp
      src/test/unit/qmclient/music/qm_netease_hook_protocol_test.cpp
      src/test/unit/qmclient/music/qm_netease_hook_numeric_validation_test.cpp
      src/test/unit/qmclient/music/qm_netease_bridge_startup_test.cpp
      src/test/unit/qmclient/music/qm_netease_remote_injection_test.cpp
      src/test/unit/qmclient/music/qm_netease_helper_input_test.cpp
      src/test/unit/qmclient/music/qm_netease_cdp_io_test.cpp
      src/test/unit/qmclient/music/qm_netease_cdp_http_body_test.cpp
      src/test/integration/qmclient/music/qm_netease_bridge_lifecycle_test.cpp
      src/test/unit/qmclient/music/qm_spotify_crypto_test.cpp
      src/test/unit/qmclient/music/qm_spotify_token_test.cpp
      src/test/unit/qmclient/music/qm_spotify_parser_test.cpp
      src/test/unit/qmclient/music/qm_qqmusic_protocol_test.cpp
      src/test/unit/qmclient/music/qm_qqmusic_lyric_request_test.cpp
      src/test/unit/qmclient/music/qm_music_transport_test.cpp
      src/test/unit/qmclient/music/qm_kugou_protocol_test.cpp
      src/test/unit/qmclient/music/qm_kugou_patch_test.cpp
      src/test/unit/qmclient/music/qm_music_registry_test.cpp
      src/qm/hooks/soda/qm_soda_probe.cpp
      src/qm/hooks/soda/qm_soda_protocol.cpp
      src/game/client/components/qmclient/music_lyrics/qm_soda_lyric_file.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_krc.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_qrc.cpp
      src/game/client/components/qmclient/music_lyrics/qm_spotify_crypto.cpp
      src/game/client/components/qmclient/music_lyrics/qm_spotify_token.cpp
      src/game/client/components/qmclient/music_lyrics/qm_spotify_parser.cpp
      src/qm/music/qm_music_publication.cpp
      src/qm/music/qm_kugou_protocol.cpp
      src/qm/music/qm_qqmusic_protocol.cpp
      src/test/support/music_config_test_support.cpp
      src/base/io.cpp
      src/base/str.cpp
      src/base/mem.cpp
      src/base/dbg.cpp
      src/base/fs.cpp
      src/base/aio.cpp
      src/base/sphore.cpp
      src/base/thread.cpp
      src/base/time.cpp
      src/base/log.cpp
      src/base/secure.cpp
      src/base/windows.cpp
      src/base/unicode/tolower.cpp
      src/base/unicode/tolower_data.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_community_format.cpp
      src/game/client/components/qmclient/netease_hook/qm_netease_lyrics_channel.cpp
      src/game/client/components/qmclient/netease/netease_lyric_parser.cpp
      src/qm/hooks/netease/qm_netease_frontend_bridge.cpp
      src/test/support/qm_netease_bridge_operations.h
      src/game/client/components/qmclient/netease/netease_lyric_state.cpp
      src/game/client/components/qmclient/netease/netease_lyric_timeline.cpp
      src/game/client/components/qmclient/netease/netease_shared_memory.cpp
      src/game/client/components/qmclient/netease_hook/qm_netease_hook_protocol.cpp
      src/qm/hooks/netease/qm_netease_cdp.cpp
      src/qm/music/qm_music_source.h
      src/qm/music/qm_kugou_protocol.h
      src/qm/music/qm_qqmusic_protocol.h
      src/engine/external/json-parser/json.c
    )
    target_include_directories(qm-nmt-tests PRIVATE src)
    if(MSVC)
      target_compile_options(qm-nmt-tests PRIVATE /utf-8)
    endif()
    # 使用 plain 签名，与文件内 target_link_libraries 循环（无 keyword）保持一致
    target_link_libraries(qm-nmt-tests ${QM_GTEST_MAIN_TARGET})
    if(TARGET_OS STREQUAL "windows")
      target_sources(qm-nmt-tests PRIVATE
        src/test/unit/qmclient/music/qm_netease_cdp_test.cpp
        src/qm/hooks/netease/qm_netease_bootstrap.cpp
        src/qm/hooks/netease/qm_netease_cdp_client.cpp
        src/qm/hooks/netease/qm_netease_cdp_io.h
        src/game/client/components/qmclient/netease_hook/qm_netease_hook_v5_writer.cpp
      )
      target_compile_definitions(qm-nmt-tests PRIVATE UNICODE _UNICODE NOMINMAX WIN32_LEAN_AND_MEAN)
      target_link_libraries(qm-nmt-tests bcrypt winhttp ws2_32 shlwapi)
    endif()
    target_include_directories(qm-nmt-tests PRIVATE ${ZLIB_INCLUDE_DIRS})
    target_link_libraries(qm-nmt-tests ${ZLIB_LIBRARIES})
    list(APPEND TARGETS_OWN qm-nmt-tests)
    enable_testing()
    add_test(NAME qm-nmt-tests COMMAND $<TARGET_FILE:qm-nmt-tests>)
    set_tests_properties(qm-nmt-tests PROPERTIES LABELS cxx)
  endif()

  list(APPEND TARGETS_OWN ${TARGET_TESTRUNNER})
  list(APPEND TARGETS_LINK ${TARGET_TESTRUNNER})
  # 全部测试二进制都注册成独立 CTest 用例：ctest 可逐二进制并行调度（run_cxx_tests_parallel），
  # 而 run_cxx_tests 仍是逐个串行跑完所有失败点的权威入口。enable_testing 此前只在 Windows
  # 的 qm-nmt 分支里调用，别的平台没有 CTestTestfile，这里统一打开。
  enable_testing()
  add_test(NAME testrunner COMMAND $<TARGET_FILE:${TARGET_TESTRUNNER}>)
  set_tests_properties(testrunner PROPERTIES LABELS cxx)

  if(FREETYPE_FOUND)
    add_executable(qm-ui-popup-tests EXCLUDE_FROM_ALL
      src/game/client/QmUi/UiNavigation.cpp
      src/game/client/QmUi/UiDiscreteSlider.cpp
      src/game/client/QmUi/UiDiscreteSliderLogic.cpp
      src/test/test.cpp
      src/test/test_info.cpp
      src/test/support/qm_test_terminate_diagnostics.cpp
      src/test/support/qm_open_link_probe.cpp
      src/test/support/qm_popup_tooltip_boundary.cpp
      src/test/support/qm_crashdump_process_probe.cpp
      src/test/support/qm_crashdump_process_probe.h
      src/engine/client/qm_hang_diagnostics.cpp
      src/engine/client/qm_hang_diagnostics.h
      src/test/support/qm_exit_process_probe.cpp
      src/test/integration/qmclient/ui/qm_dropdown_popup_wheel_test.cpp
      src/test/integration/qmclient/ui/qm_dropdown_search_failure_test.cpp
      src/test/integration/qmclient/ui/qm_popup_selection_preparation_failure_test.cpp
      src/test/integration/qmclient/ui/qm_discrete_slider_spring_test.cpp
      src/test/integration/qmclient/ui/qm_settings_dependent_rows_test.cpp
      src/test/integration/qmclient/ui/qm_settings_personalization_test.cpp
      src/test/integration/qmclient/ui/qm_numeric_field_enter_test.cpp
      src/test/integration/qmclient/ui/qm_ime_menu_input_test.cpp
      src/test/integration/qmclient/ui/qm_font_combobox_test.cpp
      src/test/integration/qmclient/ui/qm_color_picker_text_input_test.cpp
      src/test/integration/qmclient/ui/qm_color_picker_palette_lifecycle_test.cpp
      src/test/integration/qmclient/client/qm_font_loading_test.cpp
      src/test/integration/qmclient/client/qm_text_measurement_test.cpp
      src/test/integration/qmclient/client/qm_text_layout_bounds_test.cpp
      src/test/integration/qmclient/client/qm_title_badge_text_test.cpp
      src/game/client/components/qmclient/qm_title_badge.cpp
      src/game/client/components/qmclient/qm_title_badge_motion.cpp
      src/game/client/components/qmclient/qm_title_render.cpp
      src/game/client/components/qmclient/qm_title_style.cpp
      src/game/client/QmUi/QmBadgeGeometry.cpp
      src/test/integration/qmclient/client/qm_text_bitmap_test.cpp
      src/test/integration/qmclient/client/qm_text_initialization_test.cpp
      src/test/integration/qmclient/client/qm_text_glyph_worker_test.cpp
      src/test/integration/qmclient/client/qm_text_device_recovery_test.cpp
      src/test/integration/engine/recent_glyph_file_test.cpp
      src/test/integration/client/map_difficulty_catalog_file_test.cpp
      src/test/integration/client/map_difficulty_axiom_file_test.cpp
      src/game/client/components/qmclient/map_difficulty_catalog.cpp
      src/game/client/components/qmclient/axiom_scores_data.cpp
src/game/client/components/settings_runtime_cache.cpp
      src/engine/client/sqlite.cpp
      src/test/integration/qmclient/client/qm_text_temporary_lifetime_test.cpp
      src/test/integration/qmclient/client/qm_text_unbuffered_passes_test.cpp
      src/test/integration/qmclient/client/qm_mod_weapon_text_test.cpp
      src/test/integration/qmclient/client/qm_text_screen_mapping_test.cpp
      src/test/integration/qmclient/client/qm_icon_font_lifetime_test.cpp
      src/test/integration/qmclient/client/qm_nameplate_text_build_test.cpp
      src/test/integration/qmclient/client/qm_nameplate_update_test.cpp
      src/test/integration/qmclient/client/qm_chat_bubble_state_test.cpp
      src/test/integration/qmclient/client/qm_chat_bubble_geometry_test.cpp
      src/test/integration/client/graph_rendering_test.cpp
      src/test/integration/qmclient/client/qm_map_upload_file_failure_test.cpp
      src/test/integration/qmclient/client/qm_sponsors_publication_allocation_test.cpp
      src/test/integration/engine/graphics_draw_stream_test.cpp
      src/test/integration/engine/graphics_frontend_lifecycle_test.cpp
      src/test/integration/engine/graphics_sprite_submission_test.cpp
      src/test/unit/engine/graphics/material_surface_test.cpp
      src/test/integration/qmclient/settings/qm_tclient_config_string_edit_test.cpp
      src/test/integration/qmclient/settings/settings_card_width_allocation_test.cpp
      src/test/integration/qmclient/settings/qm_warlist_card_removal_test.cpp
      src/test/unit/qmclient/settings/qm_bindwheel_card_selection_test.cpp
      src/test/unit/qmclient/settings/qm_sound_card_pack_selection_test.cpp
      src/test/integration/qmclient/settings/qm_player_indicator_war_group_test.cpp
      src/test/integration/qmclient/settings/qm_bind_command_card_commit_test.cpp
      src/test/unit/qmclient/settings/qm_graphics_mode_choice_test.cpp
      src/test/unit/qmclient/settings/qm_menu_settings_card_layout_migration_test.cpp
      src/test/integration/qmclient/ui/qm_popup_blur_scope_test.cpp
      src/test/integration/qmclient/ui/qm_real_ui_fixture_reuse_test.cpp
      src/test/integration/qmclient/ui/qm_clip_suspend_test.cpp
      src/test/integration/qmclient/ui/qm_author_name_blur_test.cpp
      src/game/client/QmUi/QmAuthorName.cpp
      src/game/client/components/qmclient/qm_sponsor_authors.cpp
      src/test/unit/qmclient/ui/qm_ui_overlay_semantics_test.cpp
      src/test/unit/qmclient/ui/qm_slot_reflow_test.cpp
      src/game/client/QmUi/QmToast.cpp
      src/game/client/QmUi/QmSlotReflow.cpp
      src/test/integration/qmclient/ui/qm_settings_search_session_test.cpp
      src/test/integration/qmclient/ui/qm_settings_paragraph_test.cpp
      src/test/integration/qmclient/ui/qm_console_settings_scroll_test.cpp
      src/test/integration/qmclient/ui/qm_scrollbar_color_submission_test.cpp
      src/test/integration/qmclient/ui/qm_scrollbar_reserve_transition_test.cpp
      src/test/integration/qmclient/ui/qm_scroll_display_test.cpp
      src/test/integration/qmclient/ui/qm_direct_touch_test.cpp
      src/test/integration/qmclient/ui/qm_background_controls_test.cpp
      src/test/integration/qmclient/ui/qm_vote_map_preview_test.cpp
      src/test/integration/qmclient/ui/qm_input_focus_glow_test.cpp
      src/test/integration/qmclient/ui/qm_password_field_test.cpp
      src/test/integration/qmclient/ui/qm_navigation_selection_test.cpp
      src/test/integration/qmclient/ui/qm_listbox_row_spacing_test.cpp
      src/test/integration/qmclient/ui/qm_editor_text_input_test.cpp
      src/test/integration/qmclient/ui/qm_ime_popup_snapshot_test.cpp
      src/test/integration/qmclient/ui/qm_offscreen_cursor_test.cpp
      src/test/unit/qmclient/ui/qm_line_input_multiline_test.cpp
      src/test/integration/qmclient/ui/qm_multiline_edit_scroll_test.cpp
      src/test/integration/qmclient/ui/qm_wiki_panel_test.cpp
      src/test/integration/qmclient/ui/qm_confirm_popup_result_test.cpp
      src/test/integration/qmclient/ui/qm_popup_transparent_shell_test.cpp
      src/test/integration/qmclient/ui/qm_entry_list_delete_lifetime_test.cpp
      src/test/integration/qmclient/ui/qm_popup_tooltip_source_test.cpp
      src/test/integration/qmclient/ui/qm_tooltip_text_layout_test.cpp
      src/test/integration/qmclient/ui/qm_card_summary_layout_test.cpp
      src/test/integration/qmclient/ui/qm_card_content_draw_failure_test.cpp
      src/test/integration/qmclient/ui/qm_visual_hover_visibility_test.cpp
      src/test/integration/qmclient/ui/qm_secondary_panel_actions_test.cpp
      src/test/integration/qmclient/ui/qm_secondary_panel_label_allocation_test.cpp
      src/test/integration/qmclient/ui/qm_popup_callback_lifetime_test.cpp
      src/test/integration/qmclient/ui/qm_measurement_clip_failure_test.cpp
      src/test/integration/qmclient/ui/qm_browser_map_preview_input_test.cpp
      src/test/integration/qmclient/ui/qm_browser_friend_input_test.cpp
      src/test/integration/qmclient/ui/qm_favorite_map_note_input_test.cpp
      src/game/client/components/qmclient/favorite_map_note_input.cpp
      src/test/integration/qmclient/ui/qm_map_preview_draw_scope_test.cpp
      src/game/client/components/qmclient/map_image_decode_job.cpp
      src/test/integration/client/map_preview_download_state_test.cpp
      src/test/unit/client/map_preview_allocation_test.cpp
      src/test/integration/qmclient/ui/qm_settings_action_group_test.cpp
      src/test/integration/qmclient/ui/qm_settings_text_columns_test.cpp
      src/test/integration/qmclient/ui/qm_settings_text_render_test.cpp
      src/test/integration/qmclient/ui/qm_adaptive_choice_test.cpp
      src/test/integration/qmclient/ui/qm_console_button_text_layout_test.cpp
      src/test/integration/qmclient/ui/qm_server_browser_filter_layout_test.cpp
      src/test/integration/qmclient/ui/qm_spectator_hud_text_test.cpp
      src/test/integration/qmclient/ui/qm_icon_text_test.cpp
      src/test/integration/qmclient/ui/qm_scaled_label_test.cpp
      src/test/integration/qmclient/ui/qm_search_answer_card_test.cpp
      src/test/integration/qmclient/ui/qm_settings_card_deck_consumer_test.cpp
      src/test/integration/qmclient/ui/qm_finish_summary_surface_test.cpp
      src/test/integration/qmclient/ui/qm_settings_reveal_text_test.cpp
      src/test/integration/qmclient/ui/qm_ui_tag_render_test.cpp
      src/test/integration/qmclient/client/qm_chat_cloud_renderer_test.cpp
      src/test/integration/qmclient/ui/qm_chat_bubble_text_test.cpp
      src/test/integration/qmclient/ui/qm_chat_command_hud_render_test.cpp
      src/test/integration/qmclient/ui/qm_chat_emoji_hud_render_test.cpp
      src/test/integration/qmclient/ui/qm_popconfirm_source_test.cpp
      src/test/unit/qmclient/settings/settings_card_projection_allocation_test.cpp
      src/test/unit/qmclient/ui/qm_card_registry_migration_allocation_test.cpp
      src/test/unit/qmclient/settings/settings_card_drop_allocation_test.cpp
      src/test/support/qm_settings_card_menu_boundary.cpp
      src/test/integration/qmclient/ui/qm_checkpoint_guide_text_test.cpp
      src/test/integration/qmclient/ui/qm_pie_menu_settings_text_test.cpp
      src/test/integration/engine/screenshot_path_test.cpp
      src/test/integration/qmclient/ui/map_covers_admission_test.cpp
      src/test/integration/qmclient/ui/map_covers_pipeline_test.cpp
      src/test/integration/qmclient/ui/map_covers_decode_retry_test.cpp
      src/test/integration/qmclient/music/music_lyrics_community_failure_test.cpp
      src/test/integration/qmclient/music/music_lyrics_community_admission_test.cpp
      src/test/integration/qmclient/music/qm_netease_lyrics_channel_allocation_test.cpp
      src/test/integration/qmclient/music/qm_soda_hook_provider_allocation_test.cpp
      src/test/integration/qmclient/music/qm_soda_lyric_file_load_test.cpp
      src/test/unit/qmclient/music/qm_music_publication_allocation_test.cpp
      src/test/unit/qmclient/music/qm_kugou_lyric_request_test.cpp
      src/test/integration/qmclient/music/music_world_lyrics_renderer_test.cpp
      src/test/unit/qmclient/music/netease_lyric_state_allocation_test.cpp
      src/test/unit/qmclient/music/music_lyrics_krc_allocation_test.cpp
      src/test/unit/qmclient/music/music_lyrics_qrc_allocation_test.cpp
      src/test/unit/qmclient/music/music_world_lyrics_state_allocation_test.cpp
      src/game/client/components/qmclient/map_covers.cpp
      src/game/client/components/qmclient/map_cover_art.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_community.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_community_format.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_krc.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_qrc.cpp
      src/game/client/components/qmclient/music_lyrics/qm_soda_hook_provider.cpp
      src/game/client/components/qmclient/music_lyrics/qm_soda_lyric_file.cpp
      src/qm/music/qm_music_publication.cpp
      src/qm/hooks/soda/qm_soda_protocol.cpp
      src/game/client/components/qmclient/music_lyrics/music_world_lyrics.cpp
      src/game/client/components/qmclient/netease_hook/qm_netease_hook_protocol.cpp
      src/game/client/components/qmclient/netease/netease_lyric_parser.cpp
      src/game/client/components/qmclient/netease/netease_lyric_state.cpp
      src/game/client/components/qmclient/netease/netease_lyric_timeline.cpp
      src/game/client/components/qmclient/netease_hook/qm_netease_lyrics_channel.cpp
      src/test/unit/qmclient/settings/settings_search_reveal_allocation_test.cpp
      src/test/integration/qmclient/ui/qm_streamed_label_color_test.cpp
      src/test/integration/qmclient/ui/qm_surface_text_test.cpp
      src/test/integration/qmclient/ui/qm_theme_selection_test.cpp
      src/test/integration/qmclient/ui/qm_ui_element_lifetime_test.cpp
      src/test/integration/qmclient/ui/qm_ui_element_allocation_test.cpp
      src/test/support/allocation_failure_new.cpp
      src/engine/client/text.cpp
      src/engine/client/qm_video_memory.cpp
      src/engine/client/backend_threaded.cpp
      src/engine/client/graphics_threaded.cpp
      src/engine/client/material_surface.cpp
      src/engine/client/graphics_threaded_sprites.cpp
      src/engine/client/warning.cpp
      src/generated/client_data.cpp
      src/generated/client_data7.cpp
      src/engine/client/graph.cpp
      src/game/client/ui.cpp
      src/game/client/lineinput.cpp
      src/game/client/ui_popups.cpp
      src/game/client/ui_rect.cpp
      src/game/client/ui_listbox.cpp
      src/game/client/ui_scrollregion.cpp
      src/game/client/components/qmclient/warlist_model.cpp
      src/game/client/components/qmclient/qm_map_upload.cpp
      src/game/client/components/qmclient/bind_editor.cpp
      src/game/client/QmUi/UiTextCaret.cpp
      src/game/client/QmUi/SettingsCardGeometry.cpp
      src/game/client/QmUi/SettingsCard.cpp
      src/game/client/QmUi/SettingsCardDeck.cpp
      src/game/client/QmUi/SettingsCardDeckLogic.cpp
      src/game/client/QmUi/SettingsCardInfo.cpp
      src/game/client/QmUi/SettingsCardCollapseState.cpp
      src/game/client/QmUi/SettingsCardWidthState.cpp
      src/game/client/QmUi/QmModuleLayoutAdapter.cpp
      src/game/client/QmUi/QmLineInputMotion.cpp
      src/test/unit/qmclient/ui/qm_entry_list_editor_test.cpp
      src/test/unit/qmclient/settings/qm_general_card_layout_test.cpp
      src/game/client/QmUi/QmTextSwap.cpp
      src/test/unit/qmclient/ui/qm_text_swap_test.cpp
      src/game/client/QmUi/UiButtons.cpp
      src/game/client/QmUi/QmEntryListEditor.cpp
      src/game/client/QmUi/UiSurface.cpp
      src/game/client/QmUi/UiForms.cpp
      src/game/client/QmUi/UiInlineEdit.cpp
      src/game/client/QmUi/QmIconSwap.cpp
      src/game/client/QmUi/UiFormLogic.cpp
      src/game/client/QmUi/QmAnim.cpp
      src/game/client/QmUi/QmAnimationBackend.cpp
      src/game/client/QmUi/QmAnimResolve.cpp
      src/game/client/QmUi/QmCardOrderModel.cpp
      src/game/client/QmUi/QmCardRegistry.cpp
      src/game/client/QmUi/SettingsCardSearch.cpp
      src/game/client/QmUi/QmCardWiki.cpp
      src/game/client/QmUi/cards/QmCardCatalogIds.cpp
      src/game/client/QmUi/cards/QmCardCatalogSearch.cpp
      src/game/client/QmUi/cards/QmSearchAnswerCard.cpp
      src/game/client/components/qmclient/search_answers.cpp
      src/game/client/QmUi/QmCardWikiPanel.cpp
      src/game/client/QmUi/QmFinishSummary.cpp
      src/game/client/QmUi/QmFinishSummarySurface.cpp
      src/game/client/QmUi/QmFinishSummaryCover.cpp
      src/game/client/QmUi/QmIslandSurface.cpp
      src/game/client/QmUi/UiDogfood.cpp
      src/test/integration/qmclient/ui/qm_ui_dogfood_interaction_test.cpp
      src/test/integration/qmclient/ui/qm_island_surface_fallback_test.cpp
      src/game/client/QmUi/UiTag.cpp
      src/game/client/components/qmclient/finish_summary_data.cpp
      src/game/client/QmUi/QmChatBubble.cpp
      src/game/client/QmUi/QmCloudBubble.cpp
      src/game/client/QmUi/QmPopconfirm.cpp
      src/game/client/QmUi/QmWikiDocs.cpp
      src/game/client/QmUi/QmWikiEditor.cpp
      src/game/client/QmUi/QmWikiMarkdown.cpp
      src/game/client/QmUi/QmWikiMarkdownRender.cpp
      src/game/client/QmUi/QmWikiMedia.cpp
      src/game/client/QmUi/QmWikiStore.cpp
      src/game/client/QmUi/QmDropdown.cpp
      src/game/client/QmUi/QmScroll.cpp
      src/game/client/QmUi/QmTree.cpp
      src/game/client/QmUi/QmUiPerf.cpp
      $<TARGET_OBJECTS:engine-gfx>
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
      ${DEPS}
    )
    add_dependencies(qm-ui-popup-tests generate_protocol generate_content_types)
    target_link_libraries(qm-ui-popup-tests ${PNG_LIBRARIES} ${WebP_LIBRARIES} ${QM_GTEST_LIBRARIES} ${LIBS_SERVER} ${FREETYPE_LIBRARIES})
    target_include_directories(qm-ui-popup-tests SYSTEM PRIVATE ${GTEST_INCLUDE_DIRS} ${FREETYPE_INCLUDE_DIRS} ${PNG_INCLUDE_DIRS} ${WebP_INCLUDE_DIRS})
    target_compile_definitions(qm-ui-popup-tests PRIVATE BACKEND_NO_SDL DDNET_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    if(TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios")
      target_link_libraries(qm-ui-popup-tests "-framework Foundation" "-framework CoreFoundation")
    endif()
    if(MSVC)
      target_compile_options(qm-ui-popup-tests PRIVATE /bigobj /utf-8)
    endif()
    if(TARGET_OS STREQUAL "windows")
      target_link_libraries(qm-ui-popup-tests bcrypt winhttp ws2_32)
    endif()
    list(APPEND TARGETS_OWN qm-ui-popup-tests)
    list(APPEND TARGETS_LINK qm-ui-popup-tests)
    add_test(NAME qm-ui-popup-tests COMMAND $<TARGET_FILE:qm-ui-popup-tests>)
    set_tests_properties(qm-ui-popup-tests PROPERTIES LABELS cxx)
  endif()

  if(TARGET_OS STREQUAL "windows" OR TARGET_OS STREQUAL "linux" OR TARGET_OS STREQUAL "mac")
    # 分配故障替换只进入独立进程，避免影响通用 testrunner 和客户端的堆。
    add_executable(qm-script-allocation-tests EXCLUDE_FROM_ALL
      src/test/support/script_allocation_main.cpp
      src/test/unit/qmclient/client/qm_scripting_allocation_test.cpp
    )
    target_include_directories(qm-script-allocation-tests PRIVATE src)
    target_include_directories(qm-script-allocation-tests SYSTEM PRIVATE
      ${PROJECT_SOURCE_DIR}/src/engine/external/chaiscript
      ${GTEST_INCLUDE_DIRS}
    )
    target_compile_definitions(qm-script-allocation-tests PRIVATE CHAISCRIPT_NO_THREADS CHAISCRIPT_NO_THREADS_WARNING)
    target_link_libraries(qm-script-allocation-tests ${QM_GTEST_LIBRARIES})
    list(APPEND TARGETS_OWN qm-script-allocation-tests)
    list(APPEND TARGETS_LINK qm-script-allocation-tests)
    add_test(NAME qm-script-allocation-tests COMMAND $<TARGET_FILE:qm-script-allocation-tests>)
    set_tests_properties(qm-script-allocation-tests PROPERTIES LABELS cxx)
  endif()

  if(CLIENT)
    # Rank 1 回放状态机：只链接网络/清单/解析状态机与必要的边界桩，不启动完整客户端。
    add_executable(qm-rank-ghost-tests EXCLUDE_FROM_ALL
      src/test/integration/qmclient/client/rank_ghost_state_test.cpp
      src/test/support/rank_ghost_state_boundaries.cpp
      src/test/test_info.cpp
      src/game/client/components/qmclient/rank_ghost.cpp
      src/game/client/components/qmclient/rank_ghost_fetch.cpp
      src/game/client/components/qmclient/rank_ghost_parse.cpp
      src/game/client/component.cpp
      src/game/client/laser_data.cpp
      src/game/client/projectile_data.cpp
      src/game/client/pickup_data.cpp
      $<TARGET_OBJECTS:engine-gfx>
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
      ${DEPS}
    )
    add_dependencies(qm-rank-ghost-tests generate_protocol)
    target_include_directories(qm-rank-ghost-tests SYSTEM PRIVATE ${GTEST_INCLUDE_DIRS} ${SDL3_INCLUDE_DIRS})
    target_compile_definitions(qm-rank-ghost-tests PRIVATE BACKEND_NO_SDL DDNET_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}")
    if(MSVC)
      target_compile_options(qm-rank-ghost-tests PRIVATE /bigobj /utf-8)
    endif()
    target_link_libraries(qm-rank-ghost-tests ${PNG_LIBRARIES} ${WebP_LIBRARIES} ${QM_GTEST_LIBRARIES} ${QM_GTEST_MAIN_TARGET} ${LIBS} ${SDL3_LIBRARIES})
    if(TARGET_OS STREQUAL "windows")
      target_link_libraries(qm-rank-ghost-tests bcrypt winhttp ws2_32)
    endif()
    if(TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios")
      target_link_libraries(qm-rank-ghost-tests "-framework Foundation" "-framework CoreFoundation")
    endif()
    list(APPEND TARGETS_OWN qm-rank-ghost-tests)
    list(APPEND TARGETS_LINK qm-rank-ghost-tests)
    add_test(NAME qm-rank-ghost-tests COMMAND $<TARGET_FILE:qm-rank-ghost-tests>)
    set_tests_properties(qm-rank-ghost-tests PROPERTIES LABELS cxx)
  endif()

  if(CLIENT)
    # 客户端与服务端有同名的预测/实体类，独立目标只链接客户端实现。
    add_executable(qm-prediction-tests EXCLUDE_FROM_ALL
      src/test/unit/qmclient/client/qm_favorite_map_note_edit_test.cpp
      src/test/unit/qmclient/client/qm_speedup_reverse_hint_test.cpp
      src/test/support/prediction_allocation_main.cpp
      src/test/support/allocation_failure_new.cpp
      src/test/support/prediction_allocation_failure.h
      src/test/integration/qmclient/client/qm_fast_practice_predict_loop_test.cpp
      src/test/integration/qmclient/client/qm_fast_practice_predict_publish_test.cpp
      src/test/integration/qmclient/client/qm_shadow_mechanism_test.cpp
      src/test/unit/qmclient/client/qm_practice_predict_plan_test.cpp
      src/test/unit/client/prediction_character_order_test.cpp
      src/test/unit/qmclient/monitoring/settings_perf_window_failure_test.cpp
      src/test/unit/qmclient/settings/settings_skin_load_viewport_failure_test.cpp
      src/test/unit/qmclient/ui/qm_vote_map_library_menu_failure_test.cpp
      src/test/unit/qmclient/client/qm_map_progress_allocation_test.cpp
      src/test/unit/engine/net_client_allocation_test.cpp
      src/test/unit/engine/favorites_allocation_test.cpp
      src/test/unit/qmclient/client/qm_pose_capture_allocation_test.cpp
      src/test/unit/qmclient/client/qm_public_word_filter_match_allocation_test.cpp
      src/test/integration/qmclient/client/qm_map_tags_write_completion_allocation_test.cpp
      src/test/unit/qmclient/client/qm_rank_demo_manifest_allocation_test.cpp
      src/test/unit/qmclient/client/qm_auto_reply_allocation_test.cpp
      src/test/unit/qmclient/client/qm_chat_avatar_allocation_test.cpp
      src/test/support/prediction_collision_map.h
      src/test/support/prediction_quad_map.h
      src/test/integration/client/prediction_world_copy_failure_test.cpp
      src/test/integration/client/prediction_entity_numeric_test.cpp
      src/test/integration/client/prediction_moving_map_test.cpp
      src/test/integration/client/prediction_snapshot_evolution_test.cpp
      src/test/integration/client/prediction_projectile_snapshot_test.cpp
      src/test/integration/client/practice_tick_shift_test.cpp
      src/test/integration/client/practice_guns_test.cpp
      src/test/integration/client/practice_gun_rebind_test.cpp
      src/test/integration/client/prediction_owner_inference_test.cpp
      src/test/integration/client/collision_sampling_test.cpp
      src/test/integration/client/prediction_character_timing_test.cpp
      src/test/integration/client/prediction_switch_state_test.cpp
      src/test/integration/client/prediction_dragger_geometry_test.cpp
      src/test/unit/client/prediction_door_geometry_test.cpp
      src/test/unit/client/version_compare_test.cpp
      src/game/client/components/tclient/version_compare.cpp
      src/test/unit/client/swap_countdown_tracker_failure_test.cpp
      src/test/unit/qmclient/client/qm_bindwheel_mutation_test.cpp
      src/test/unit/qmclient/client/qm_bindwheel_chat_shortcut_test.cpp
      src/game/client/components/qmclient/wheel_presets.cpp
      src/test/unit/qmclient/client/qm_chatbind_mutation_test.cpp
      src/test/unit/qmclient/client/qm_chatbind_config_test.cpp
      src/test/unit/qmclient/client/qm_markdown_allocation_test.cpp
      src/test/unit/qmclient/client/qm_checkpoint_guide_allocation_test.cpp
      src/test/unit/qmclient/client/qm_markdown_cache_allocation_test.cpp
      src/test/integration/qmclient/client/qm_chat_log_allocation_test.cpp
      src/test/unit/qmclient/client/qm_markdown_broadcast_allocation_test.cpp
      src/test/unit/qmclient/client/qm_console_search_input_allocation_test.cpp
      src/test/unit/qmclient/client/qm_console_input_colors_test.cpp
      src/game/client/components/qmclient/console_completion.cpp
      src/game/client/components/qmclient/console_syntax.cpp
      src/test/unit/qmclient/client/qm_settings_asset_queue_test.cpp
      src/test/unit/client/entity_bg_install_path_commit_test.cpp
      src/test/integration/qmclient/settings/settings_asset_hierarchy_transaction_test.cpp
      src/test/integration/qmclient/client/qm_friend_code_allocation_test.cpp
      src/test/unit/qmclient/client/qm_friend_code_publication_test.cpp
      src/test/unit/qmclient/client/qm_friend_last_seen_allocation_test.cpp
      src/test/unit/qmclient/settings/settings_asset_memory_test.cpp
      src/test/integration/qmclient/client/qm_friend_last_seen_allocation_service_test.cpp
      src/test/support/friend_last_seen_test_support.h
      src/game/client/components/qmclient/friend_last_seen_data.cpp
      src/game/client/components/qmclient/friend_last_seen_service.cpp
      src/game/client/components/qmclient/friend_code.cpp
      src/engine/client/friends.cpp
      src/engine/client/favorites.cpp
      src/game/client/components/assets_resource_registry.cpp
      src/test/unit/qmclient/client/qm_console_selection_copy_test.cpp
      src/test/unit/qmclient/ui/qm_line_input_motion_allocation_test.cpp
      src/test/unit/qmclient/ui/qm_selection_commit_allocation_test.cpp
      src/test/unit/qmclient/ui/qm_animation_cancel_allocation_test.cpp
      src/test/unit/qmclient/ui/settings_icon_feedback_allocation_test.cpp
      src/test/unit/qmclient/ui/qm_icon_font_failure_test.cpp
      src/test/unit/engine/graphics/quad_container_append_failure_test.cpp
      src/test/unit/qmclient/client/qm_bg_draw_quad_containers_test.cpp
      src/test/unit/qmclient/client/qm_outline_cache_test.cpp
      src/test/unit/client/map_history_allocation_test.cpp
      src/test/unit/client/map_history_id_allocation_test.cpp
      src/test/integration/qmclient/client/qm_map_history_session_allocation_test.cpp
      src/test/integration/qmclient/client/qm_race_start_detection_test.cpp
      src/test/unit/qmclient/client/qm_screenshot_request_test.cpp
      src/game/client/components/qmclient/screenshot_clipboard.cpp
      src/test/unit/qmclient/music/qm_spotify_parser_allocation_test.cpp
      src/test/unit/qmclient/music/qm_soda_lyric_file_allocation_test.cpp
      src/test/integration/qmclient/music/qm_soda_krc_translation_test.cpp
      src/game/client/components/qmclient/music_lyrics/qm_spotify_token.cpp
      src/game/client/components/qmclient/music_lyrics/qm_spotify_crypto.cpp
      src/game/client/components/qmclient/music_lyrics/qm_spotify_parser.cpp
      src/game/client/components/qmclient/netease/netease_lyric_parser.cpp
      src/game/client/components/qmclient/music_lyrics/qm_soda_lyric_file.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_krc.cpp
      src/game/client/components/qmclient/music_lyrics/music_lyrics_qrc.cpp
      src/test/integration/qmclient/client/qm_race_start_map_index_scan_test.cpp
      src/test/integration/qmclient/client/qm_gores_drown_observation_test.cpp
      src/test/integration/qmclient/client/qm_map_history_rows_allocation_test.cpp
      src/game/client/components/tclient/map_history.cpp
      src/test/unit/qmclient/client/qm_bg_draw_publication_test.cpp
      src/game/client/QmUi/QmLineInputMotion.cpp
      src/test/integration/qmclient/client/qm_markdown_broadcast_payload_test.cpp
      src/game/client/components/qmclient/qm_realtime.cpp
      src/game/client/components/qmclient/qm_markdown_broadcast.cpp
      src/game/client/components/qmclient/qm_markdown.cpp
      src/game/client/components/qmclient/bind_editor.cpp
      src/test/unit/qmclient/client/qm_tee_trail_frame_test.cpp
      src/game/client/components/tclient/swap_countdown_message.cpp
      src/test/integration/client/prediction_door_rebuild_test.cpp
      src/test/integration/client/prediction_event_allocation_test.cpp
      src/test/unit/qmclient/client/qm_pending_hammer_hits_test.cpp
      src/test/unit/qmclient/client/qm_hook_coll_geometry_test.cpp
      src/test/integration/client/hook_coll_prepare_test.cpp
      src/test/integration/client/weapon_trajectory_preparation_test.cpp
      src/test/unit/qmclient/client/qm_word_filter_allocation_test.cpp
      src/game/client/components/qmclient/map_tags.cpp
      src/game/client/components/qmclient/public_word_filter.cpp
      src/game/client/components/qmclient/word_filter_list.cpp
      src/engine/client/updater_data.cpp
      src/test/unit/engine/legacy_updater_allocation_test.cpp
      src/game/client/components/qmclient/streamer_word_filter.cpp
      src/test/unit/qmclient/client/qm_streamer_filter_allocation_test.cpp
      src/test/integration/qmclient/client/qm_streamer_filter_publication_test.cpp
      src/test/unit/qmclient/client/qm_warlist_allocation_test.cpp
      src/test/unit/qmclient/settings/settings_font_selection_allocation_test.cpp
      src/test/unit/qmclient/settings/settings_choice_width_failure_test.cpp
      src/test/unit/qmclient/settings/settings_card_collapse_allocation_test.cpp
      src/test/unit/qmclient/settings/settings_bind_cache_allocation_test.cpp
      src/test/unit/qmclient/settings/settings_content_layout_allocation_test.cpp
      src/test/unit/qmclient/settings/tclient_declared_regions_scope_test.cpp
      src/test/unit/client/binds_rebind_allocation_test.cpp
      src/test/unit/qmclient/client/qm_hud_editor_visible_frame_allocation_test.cpp
      src/test/unit/qmclient/client/qm_input_overlay_bongo_allocation_test.cpp
      src/test/integration/qmclient/settings/settings_bind_cache_allocation_test.cpp
      src/test/integration/qmclient/settings/settings_card_collapse_allocation_test.cpp
      src/test/integration/qmclient/settings/settings_global_search_cache_test.cpp
      src/test/integration/qmclient/settings/steam_probe_state_test.cpp
      src/test/integration/qmclient/settings/qm_card_search_cache_allocation_test.cpp
      src/test/unit/qmclient/settings/qm_search_answers_allocation_test.cpp
      src/test/unit/qmclient/ui/qm_card_order_model_swap_test.cpp
      src/test/unit/qmclient/ui/settings_card_definitions_cache_test.cpp
      src/game/client/components/qmclient/search_answers.cpp
      src/game/client/components/qmclient/settings_global_search_cache.cpp
      src/game/client/QmUi/QmWikiDocs.cpp
      src/game/client/QmUi/QmWikiMarkdown.cpp
      src/game/client/QmUi/SettingsCardCollapseState.cpp
      src/game/client/QmUi/QmModuleLayoutAdapter.cpp
      src/game/client/QmUi/QmCardOrderModel.cpp
      src/game/client/QmUi/QmCardRegistry.cpp
      src/game/client/QmUi/SettingsCardSearch.cpp
      src/game/client/QmUi/cards/QmCardCatalogIds.cpp
      src/game/client/QmUi/cards/QmCardCatalogSearch.cpp
      src/test/unit/qmclient/settings/settings_text_plan_scope_test.cpp
      src/test/unit/qmclient/settings/settings_text_plan_commit_test.cpp
      src/test/unit/qmclient/settings/settings_text_plan_progress_test.cpp
      src/test/unit/qmclient/settings/settings_glyph_prewarm_test.cpp
      src/test/unit/qmclient/client/qm_nameplate_text_build_test.cpp
      src/test/unit/qmclient/client/qm_nameplate_update_test.cpp
      src/test/unit/qmclient/client/qm_chat_bubble_state_test.cpp
      src/test/unit/qmclient/client/qm_chat_bubble_geometry_test.cpp
      src/test/unit/qmclient/client/qm_chat_emoji_load_state_test.cpp
      src/test/unit/qmclient/ui/ui_cache_quantization_test.cpp
      src/test/integration/qmclient/ui/qm_tree_allocation_failure_test.cpp
      src/game/client/QmUi/QmTree.cpp
      src/game/client/QmUi/QmAnimationBackend.cpp
      src/test/integration/qmclient/ui/vote_map_loader_failure_test.cpp
      src/game/client/components/qmclient/vote_map_loader.cpp
      src/game/client/components/qmclient/vote_map_library.cpp
      src/test/unit/client/map_difficulty_catalog_failure_test.cpp
      src/test/unit/client/map_difficulty_axiom_failure_test.cpp
      src/game/client/components/qmclient/map_difficulty_catalog.cpp
      src/test/unit/qmclient/client/qm_axiom_response_failure_test.cpp
      src/test/unit/qmclient/client/qm_statistics_file_read_test.cpp
      src/game/client/components/qmclient/axiom_scores_data.cpp
      src/game/client/components/qmclient/ddnet_player_search_data.cpp
      src/engine/client/sqlite.cpp
      src/test/unit/engine/recent_glyph_cache_test.cpp
      src/test/integration/qmclient/client/qm_warlist_cache_prepare_test.cpp
      src/test/integration/qmclient/client/qm_warlist_players_test.cpp
      src/test/integration/qmclient/settings/qm_warlist_card_form_test.cpp
      src/test/unit/qmclient/settings/qm_warlist_card_layout_test.cpp
      src/game/client/components/qmclient/warlist_model.cpp
      src/game/client/components/qmclient/practice_tick_shift.cpp
      src/game/client/components/qmclient/snapshot_entities.cpp
      src/test/integration/client/prediction_entity_copy_test.cpp
      src/test/integration/client/prediction_player_area_test.cpp
      src/test/integration/client/prediction_input_step_test.cpp
      src/test/integration/client/prediction_shots_test.cpp
      src/test/integration/client/prediction_world_copy_test.cpp
      src/game/client/prediction/entity.cpp
      src/game/client/prediction/gameworld.cpp
      src/game/client/prediction/practice_guns.cpp
      src/game/client/prediction/snapshot_evolution.cpp
      src/game/client/prediction/entities/character.cpp
      src/game/client/prediction/entities/door.cpp
      src/game/client/prediction/entities/dragger.cpp
      src/game/client/prediction/entities/laser.cpp
      src/game/client/prediction/entities/pickup.cpp
      src/game/client/prediction/entities/plasma.cpp
      src/game/client/prediction/entities/practice_light.cpp
      src/game/client/components/qmclient/map_mechanism_builder.cpp
      src/game/client/components/qmclient/shadow_gun_replay.cpp
      src/game/client/prediction/entities/projectile.cpp
      src/game/client/laser_data.cpp
      src/game/client/pickup_data.cpp
      src/game/client/projectile_data.cpp
      src/game/client/skin.cpp
      src/test/test_info.cpp
      src/generated/client_data.cpp
      src/generated/client_data.h
      $<TARGET_OBJECTS:engine-gfx>
      $<TARGET_OBJECTS:engine-shared>
      $<TARGET_OBJECTS:game-shared>
      $<TARGET_OBJECTS:rust-bridge-shared>
      ${DEPS}
    )
    add_dependencies(qm-prediction-tests generate_protocol)
    target_include_directories(qm-prediction-tests SYSTEM PRIVATE ${GTEST_INCLUDE_DIRS})
    target_link_libraries(qm-prediction-tests ${PNG_LIBRARIES} ${WebP_LIBRARIES} ${QM_GTEST_LIBRARIES} ${LIBS})
    if(TARGET_OS STREQUAL "windows")
      target_link_libraries(qm-prediction-tests bcrypt winhttp ws2_32)
    endif()
    if(TARGET_OS STREQUAL "mac" OR TARGET_OS STREQUAL "ios")
      target_link_libraries(qm-prediction-tests "-framework Foundation" "-framework CoreFoundation")
    endif()
    list(APPEND TARGETS_OWN qm-prediction-tests)
    list(APPEND TARGETS_LINK qm-prediction-tests)
    add_test(NAME qm-prediction-tests COMMAND $<TARGET_FILE:qm-prediction-tests>)
    set_tests_properties(qm-prediction-tests PROPERTIES LABELS cxx)
  endif()

  # 独立测试目标也进入日常 C++ gate，避免只有注册却从未执行。
  # 一个二进制失败后仍继续跑其余目标：一次 CI 运行就能拿到全部失败点，
  # 而不是每轮只暴露链上第一个失败的二进制。
  set(QM_CXX_TEST_BINARIES $<TARGET_FILE:${TARGET_TESTRUNNER}>)
  set(CXX_TEST_DEPENDS ${TARGET_TESTRUNNER})
  if(QM_GTEST_MAIN_TARGET)
    add_executable(qm-smoothness-tests EXCLUDE_FROM_ALL
      src/test/unit/qmclient/monitoring/qm_smoothness_test.cpp
    )
    target_include_directories(qm-smoothness-tests PRIVATE src)
    target_link_libraries(qm-smoothness-tests ${QM_GTEST_MAIN_TARGET})
    list(APPEND TARGETS_OWN qm-smoothness-tests)
    list(APPEND TARGETS_LINK qm-smoothness-tests)
    list(APPEND QM_CXX_TEST_BINARIES $<TARGET_FILE:qm-smoothness-tests>)
    list(APPEND CXX_TEST_DEPENDS qm-smoothness-tests)
    add_test(NAME qm-smoothness-tests COMMAND $<TARGET_FILE:qm-smoothness-tests>)
    set_tests_properties(qm-smoothness-tests PROPERTIES LABELS cxx)
    add_custom_target(run_qm_smoothness_tests
      COMMAND $<TARGET_FILE:qm-smoothness-tests>
      COMMAND ${Python3_EXECUTABLE} -m unittest qmclient_scripts.tests.test_motion_consistency
      WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
      DEPENDS qm-smoothness-tests
    )
  endif()
  if(TARGET qm-nmt-tests)
    list(APPEND QM_CXX_TEST_BINARIES $<TARGET_FILE:qm-nmt-tests>)
    list(APPEND CXX_TEST_DEPENDS qm-nmt-tests)
  endif()
  if(TARGET qm-ui-popup-tests)
    list(APPEND QM_CXX_TEST_BINARIES $<TARGET_FILE:qm-ui-popup-tests>)
    list(APPEND CXX_TEST_DEPENDS qm-ui-popup-tests)
  endif()
  if(TARGET qm-rank-ghost-tests)
    list(APPEND QM_CXX_TEST_BINARIES $<TARGET_FILE:qm-rank-ghost-tests>)
    list(APPEND CXX_TEST_DEPENDS qm-rank-ghost-tests)
  endif()
  if(TARGET qm-prediction-tests)
    list(APPEND QM_CXX_TEST_BINARIES $<TARGET_FILE:qm-prediction-tests>)
    list(APPEND CXX_TEST_DEPENDS qm-prediction-tests)
  endif()
  if(TARGET qm-script-allocation-tests)
    list(APPEND QM_CXX_TEST_BINARIES $<TARGET_FILE:qm-script-allocation-tests>)
    list(APPEND CXX_TEST_DEPENDS qm-script-allocation-tests)
  endif()
  if(TARGET qm-tsf-allocation-tests)
    list(APPEND QM_CXX_TEST_BINARIES $<TARGET_FILE:qm-tsf-allocation-tests>)
    list(APPEND CXX_TEST_DEPENDS qm-tsf-allocation-tests)
  endif()
  set(QM_CXX_TEST_SCRIPT "${CMAKE_BINARY_DIR}/run_cxx_tests.cmake")
  file(GENERATE OUTPUT "${QM_CXX_TEST_SCRIPT}" CONTENT
"set(Failed \"\")
foreach(Binary IN ITEMS ${QM_CXX_TEST_BINARIES})
  message(STATUS \"Running \${Binary}\")
  get_filename_component(BinaryName \"\${Binary}\" NAME_WE)
  set(BinaryArgs \"\${Binary}\")
  # 分片透传（GTEST_SHARD_INDEX/GTEST_TOTAL_SHARDS，gtest 官方分片变量名）：环境变量由 execute_process 原生继承，
  # 每个二进制只跑自己负责的子集，CI 矩阵分片据此并行。
  # 时长输出：设置 QM_GTEST_DURATION_DIR 时追加 --gtest_output=json:<目录>/<二进制>.json，
  # 分片运行时带分片下标防覆盖，供 qmclient_scripts/test_durations.py 汇总（等价 GTEST_OUTPUT）。
  if(DEFINED ENV{QM_GTEST_DURATION_DIR} AND NOT \"\$ENV{QM_GTEST_DURATION_DIR}\" STREQUAL \"\")
    file(MAKE_DIRECTORY \"\$ENV{QM_GTEST_DURATION_DIR}\")
    set(DurationFile \"\$ENV{QM_GTEST_DURATION_DIR}/\${BinaryName}\")
    if(DEFINED ENV{GTEST_SHARD_INDEX} AND NOT \"\$ENV{GTEST_SHARD_INDEX}\" STREQUAL \"\")
      string(APPEND DurationFile \".shard\$ENV{GTEST_SHARD_INDEX}\")
    endif()
    string(APPEND DurationFile \".json\")
    list(APPEND BinaryArgs \"--gtest_output=json:\${DurationFile}\")
  endif()
  execute_process(COMMAND \${BinaryArgs} RESULT_VARIABLE Result)
  if(NOT Result EQUAL 0)
    # 崩溃的测试二进制只留下退出码，日志里看不出是被信号打死还是断言失败。
    message(STATUS \"Test binary failed: \${Binary} (exit code \${Result})\")
    list(APPEND Failed \"\${Binary}\")
  endif()
endforeach()
if(Failed)
  message(FATAL_ERROR \"Failed test binaries: \${Failed}\")
endif()
")
  add_custom_target(run_cxx_tests
    COMMAND ${CMAKE_COMMAND} -P ${QM_CXX_TEST_SCRIPT}
    COMMENT Running unit tests
    DEPENDS ${CXX_TEST_DEPENDS}
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}
    USES_TERMINAL
  )
  # CTest 并行入口：6 个测试二进制各是一条 CTest 用例，-j 并行调度省的是二进制之间
  # 串行等待的墙钟；单个 testrunner 内部仍保持串行（分片见生成脚本）。并行度可用环境变量
  # QM_CXX_TEST_JOBS 覆盖，默认 6。同一构建目录内只通过这一个目标并行，不与其他
  # 构建/测试目标同时跑（见 scripts_overview 的串行约束）。
  if(DEFINED ENV{QM_CXX_TEST_JOBS} AND NOT "$ENV{QM_CXX_TEST_JOBS}" STREQUAL "")
    set(QM_CXX_TEST_JOBS "$ENV{QM_CXX_TEST_JOBS}")
  else()
    set(QM_CXX_TEST_JOBS 6)
  endif()
  # 纯构建入口：只编译全部测试二进制、不运行。Release CI 的构建腿用它产出工件，
  # 实际运行由下游分片 job 下载二进制后分片执行，避免"构建腿串行全跑一遍 +
  # 分片再跑一遍"的双倍成本。
  add_custom_target(build_cxx_test_binaries DEPENDS ${CXX_TEST_DEPENDS})
  add_custom_target(run_cxx_tests_parallel
    COMMAND ${CMAKE_COMMAND} -E chdir ${CMAKE_BINARY_DIR} ${CMAKE_CTEST_COMMAND} --output-on-failure -j ${QM_CXX_TEST_JOBS} -L cxx
    COMMENT "Running C++ tests in parallel via CTest"
    DEPENDS ${CXX_TEST_DEPENDS}
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}
    USES_TERMINAL
  )
  add_custom_target(run_cxx_tests_verbose
    COMMAND ${CMAKE_COMMAND} -E env QM_TEST_VERBOSE=1 GTEST_BRIEF=0 ${CMAKE_COMMAND} -P ${QM_CXX_TEST_SCRIPT}
    COMMENT "Running unit tests with full logs"
    DEPENDS ${CXX_TEST_DEPENDS}
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}
    USES_TERMINAL
  )
  add_custom_target(run_tests_verbose DEPENDS run_cxx_tests_verbose)
  add_custom_target(run_tests
    DEPENDS run_cxx_tests
  )
  if(NOT MSVC OR CMAKE_BUILD_TYPE STREQUAL Release OR CMAKE_BUILD_TYPE STREQUAL RelWithDebInfo OR CMAKE_BUILD_TYPE STREQUAL MinSizeRel)
    # On MSVC, Rust tests only work in the release mode because we link our C++
    # code with the debug C standard library (/MTd) but Rust only supports
    # linking to the release C standard library (/MT).
    #
    # Multi-config generators (e.g. Visual Studio) don't have a reliable
    # configure-time build type, so don't depend on Rust tests there.
    #
    # See also https://github.com/rust-lang/rust/issues/39016.
    add_dependencies(run_tests run_rust_tests)
    add_dependencies(run_tests_verbose run_rust_tests)
  endif()
endif()

########################################################################
# C++ BENCHMARKS（Google Benchmark，-DDOWNLOAD_BENCHMARK=ON 或系统已装 benchmark>=1.9 时启用）
########################################################################

if(TARGET benchmark::benchmark AND SERVER AND FREETYPE_FOUND)
  # 对象库集合与 testrunner 一致，基准可覆盖 base/engine/game 各层代码
  add_executable(qm-benchmarks EXCLUDE_FROM_ALL
    src/test/benchmark/qm_ghost_benchmark.cpp
    src/test/benchmark/qm_rank_ghost_benchmark.cpp
    src/test/benchmark/qm_local_world_benchmark.cpp
    src/test/benchmark/qm_practice_predict_benchmark.cpp
    src/game/client/components/qmclient/local_world.cpp
    src/test/benchmark/qm_skin_download_benchmark.cpp
    src/test/benchmark/qm_asset_names_benchmark.cpp
    src/game/client/components/assets_resource_registry.cpp
    src/test/benchmark/qm_startup_info_benchmark.cpp
    src/test/benchmark/qm_perf_logging_benchmark.cpp
    src/test/benchmark/qm_benchmark_main.cpp
    src/test/benchmark/qm_online_replay_benchmark.cpp
    src/test/benchmark/qm_route_render_cache_benchmark.cpp
    src/game/client/components/qmclient/bind_workshop.cpp
    src/game/client/components/qmclient/bind_editor.cpp
    src/test/benchmark/qm_str_benchmark.cpp
    src/test/benchmark/qm_update_benchmark.cpp
    src/game/client/components/qmclient/update_manifest.cpp
    src/game/client/components/qmclient/update_version.cpp
    src/test/benchmark/qm_anim_benchmark.cpp
    src/test/benchmark/qm_text_benchmark.cpp
    src/test/benchmark/qm_ime_layout_benchmark.cpp
    src/test/benchmark/qm_chat_layout_benchmark.cpp
    src/test/benchmark/qm_browser_map_preview_benchmark.cpp
    src/test/benchmark/qm_physics_benchmark.cpp
    src/test/benchmark/qm_image_resize_benchmark.cpp
    src/test/benchmark/qm_snapshot_entities_benchmark.cpp
    src/game/client/components/qmclient/map_image_decode_job.cpp
    src/test/benchmark/qm_scoreboard_layout_benchmark.cpp
    src/test/benchmark/qm_translate_benchmark.cpp
    src/game/client/components/qmclient/translate/translate_jobs.cpp
    src/game/client/components/qmclient/translate/translate_parse.cpp
    src/game/client/components/qmclient/translate/translate_backend.cpp
    src/game/client/components/qmclient/translate/translate_backend_http.cpp
    src/game/client/components/qmclient/translate/translate_backend_cloud.cpp
    src/game/client/components/qmclient/translate/translate_probe.cpp
    src/game/client/components/qmclient/translate/translate_backend_auto.cpp
    src/game/client/components/qmclient/translate/translate_detect.cpp
    src/test/benchmark/qm_net_benchmark.cpp
    src/test/benchmark/qm_snapshot_benchmark.cpp
    src/test/benchmark/qm_render_layer_batch_benchmark.cpp
    src/test/benchmark/qm_font_raster_benchmark.cpp
    src/test/benchmark/qm_glyph_geometry_benchmark.cpp
    src/test/benchmark/qm_font_search_benchmark.cpp
    src/test/benchmark/qm_skin_sort_benchmark.cpp
    src/test/benchmark/qm_skin_list_benchmark.cpp
    src/test/benchmark/qm_skin_glow_benchmark.cpp
    src/game/client/components/settings_resource_jobs.cpp
    src/game/client/components/settings_runtime_cache.cpp
    src/game/client/QmUi/QmDropdown.cpp
    src/test/benchmark/qm_icon_render_benchmark.cpp
    src/engine/client/text.cpp
    src/engine/client/qm_video_memory.cpp
    # 拖尾几何构建（BuildEffect 与样式分派的生产实现；每帧每玩家热路径）
    src/test/benchmark/qm_trail_style_benchmark.cpp
    src/game/client/components/tclient/qm_tee_trail.cpp
    src/game/client/components/qmclient/tee_trail_styles.cpp
    src/game/client/components/qmclient/tee_trail_style_aurora.cpp
    src/game/client/components/qmclient/tee_trail_style_ink.cpp
    src/game/client/components/qmclient/tee_trail_style_ignis.cpp
    src/game/client/components/qmclient/tee_trail_style_stardust.cpp
    src/game/client/components/qmclient/tee_trail_style_blackflash.cpp
    src/test/benchmark/qm_steam_benchmark.cpp
    src/test/benchmark/qm_datafile_benchmark.cpp
    # Steam 客户端探测链（SteamFindClient 基准；依赖 steam_api 的链接桩）
    src/engine/client/steam.cpp
    src/engine/client/steam_probe.cpp
    # 动画实现（testrunner 的 TESTS_EXTRA 同款集合）
    src/game/client/QmUi/QmLineInputMotion.cpp
    src/game/client/QmUi/QmAnim.cpp
    src/game/client/QmUi/QmAnimationBackend.cpp
    src/game/client/QmUi/QmAnimResolve.cpp
    src/game/client/QmUi/QmScroll.cpp
    src/game/client/QmUi/QmTree.cpp
    $<TARGET_OBJECTS:game-server-without-main>
    $<TARGET_OBJECTS:engine-gfx>
    $<TARGET_OBJECTS:engine-shared>
    $<TARGET_OBJECTS:game-shared>
    $<TARGET_OBJECTS:rust-bridge-shared>
    ${DEPS}
  )
  add_dependencies(qm-benchmarks generate_protocol)
  target_link_libraries(qm-benchmarks ${PNG_LIBRARIES} ${WebP_LIBRARIES} benchmark::benchmark ${FREETYPE_LIBRARIES} ${LIBS_SERVER})
  if(TARGET steam_api)
    # steam.cpp 只在链接期需要 SteamAPI 符号；探测链本身不调用任何 SteamAPI 函数
    target_link_libraries(qm-benchmarks steam_api)
  endif()
  target_include_directories(qm-benchmarks PRIVATE ${FREETYPE_INCLUDE_DIRS})
  if(TARGET_OS STREQUAL "windows")
    target_link_libraries(qm-benchmarks bcrypt winhttp ws2_32)
  endif()
  # 加入公共属性循环（src include 路径、MSVC 警告抑制、Windows 宏等）
  list(APPEND TARGETS_OWN qm-benchmarks)
  list(APPEND TARGETS_LINK qm-benchmarks)
  target_compile_definitions(qm-benchmarks PRIVATE
    DDNET_TEST_SOURCE_DIR="${PROJECT_SOURCE_DIR}"
  )
  if(MSVC)
    target_compile_options(qm-benchmarks PRIVATE /bigobj /utf-8)
  endif()
  if(PRECOMPILE_HEADERS)
    target_precompile_headers(qm-benchmarks PRIVATE <benchmark/benchmark.h>)
  endif()

  add_custom_target(run_cxx_benchmarks
    COMMAND $<TARGET_FILE:qm-benchmarks>
    COMMENT Running C++ benchmarks
    DEPENDS qm-benchmarks
    WORKING_DIRECTORY ${PROJECT_BINARY_DIR}
    USES_TERMINAL
  )
endif()

if(NOT TARGET_OS STREQUAL "ios")
  add_library(rust_test STATIC EXCLUDE_FROM_ALL
    $<TARGET_OBJECTS:engine-gfx>
    $<TARGET_OBJECTS:engine-shared>
    $<TARGET_OBJECTS:game-shared>
    $<TARGET_OBJECTS:rust-bridge-shared>
    ${DEPS}
  )
  # 避免在链接 doctest 时与 Rust 自带的 librust_test.a 冲突。
  set_target_properties(rust_test PROPERTIES OUTPUT_NAME ddnet_rust_test)

  list(APPEND TARGETS_OWN rust_test)
  list(APPEND TARGETS_LINK rust_test)

  set(RUST_TEST_LIBS ${WebP_LIBRARIES} ${LIBS} $<TARGET_FILE:rust_test>)
  list(REMOVE_ITEM RUST_TEST_LIBS "rust_engine_shared")
  list(REMOVE_ITEM RUST_TEST_LIBS "-pthread")
  if(MSVC)
    set(RUST_TEST_LIB_ALIAS_DIR "${PROJECT_BINARY_DIR}/rust_test_lib_aliases")
    file(MAKE_DIRECTORY "${RUST_TEST_LIB_ALIAS_DIR}")
    foreach(WebPLib ${WebP_LIBRARIES})
      get_filename_component(WebPLibName "${WebPLib}" NAME)
      if(WebPLibName MATCHES "^lib(.+)\\.lib$")
        set(WebPLibAlias "${RUST_TEST_LIB_ALIAS_DIR}/${CMAKE_MATCH_1}.lib")
        configure_file("${WebPLib}" "${WebPLibAlias}" COPYONLY)
        list(REMOVE_ITEM RUST_TEST_LIBS "${WebPLib}")
        list(APPEND RUST_TEST_LIBS "${WebPLibAlias}")
      endif()
    endforeach()
  endif()
  list(JOIN RUST_TEST_LIBS "\n" RUST_TEST_LIBS_FILE_CONTENT)
  file(GENERATE
    OUTPUT "${PROJECT_BINARY_DIR}/rust_test_libraries.txt"
    CONTENT "${RUST_TEST_LIBS_FILE_CONTENT}\n"
  )
  add_custom_target(run_rust_tests
    COMMAND ${CARGO_TEST}
    WORKING_DIRECTORY ${PROJECT_SOURCE_DIR}
    USES_TERMINAL
    DEPENDS rust_test
  )
endif()

########################################################################
# INSTALLATION
########################################################################

function(escape_regex VAR STRING)
  string(REGEX REPLACE "([][^$.+*?|()\\\\])" "\\\\\\1" ESCAPED "${STRING}")
  set(${VAR} ${ESCAPED} PARENT_SCOPE)
endfunction()

function(escape_backslashes VAR STRING)
  string(REGEX REPLACE "\\\\" "\\\\\\\\" ESCAPED "${STRING}")
  set(${VAR} ${ESCAPED} PARENT_SCOPE)
endfunction()

function(max_length VAR)
  set(MAX_LENGTH 0)
  foreach(str ${ARGN})
    string(LENGTH ${str} LENGTH)
    if(LENGTH GREATER MAX_LENGTH)
      set(MAX_LENGTH ${LENGTH})
    endif()
  endforeach()
  set(${VAR} ${MAX_LENGTH} PARENT_SCOPE)
endfunction()

# Tries to generate a list of regex that matches everything except the given
# parameters.
function(regex_inverted VAR)
  max_length(MAX_LENGTH ${ARGN})
  math(EXPR UPPER_BOUND "${MAX_LENGTH}-1")

  set(REMAINING ${ARGN})
  set(RESULT)

  foreach(i RANGE ${UPPER_BOUND})
    set(TEMP ${REMAINING})
    set(REMAINING)
    foreach(str ${TEMP})
      string(LENGTH ${str} LENGTH)
      if(i LESS LENGTH)
        list(APPEND REMAINING ${str})
      endif()
    endforeach()

    set(ADDITIONAL)
    foreach(outer ${REMAINING})
      string(SUBSTRING ${outer} 0 ${i} OUTER_PREFIX)
      set(CHARS "")
      foreach(inner ${REMAINING})
        string(SUBSTRING ${inner} 0 ${i} INNER_PREFIX)
        if(OUTER_PREFIX STREQUAL INNER_PREFIX)
          string(SUBSTRING ${inner} ${i} 1 INNER_NEXT)
          set(CHARS "${CHARS}${INNER_NEXT}")
        endif()
      endforeach()
      escape_regex(OUTER_PREFIX_ESCAPED "${OUTER_PREFIX}")

      list(APPEND ADDITIONAL "${OUTER_PREFIX_ESCAPED}([^${CHARS}]|$)")
    endforeach()
    list(REMOVE_DUPLICATES ADDITIONAL)
    list(APPEND RESULT ${ADDITIONAL})
  endforeach()
  set(${VAR} ${RESULT} PARENT_SCOPE)
endfunction()

set(CPACK_PACKAGE_NAME ${PROJECT_NAME})
set(CPACK_GENERATOR TGZ TXZ)
set(CPACK_ARCHIVE_COMPONENT_INSTALL ON)
if(TARGET_OS STREQUAL "mac")
  set(CPACK_STRIP_FILES FALSE)
elseif(TARGET_OS STREQUAL "windows" AND TARGET_CPU_ARCHITECTURE STREQUAL "arm64")
  set(CPACK_STRIP_FILES FALSE)
else()
  set(CPACK_STRIP_FILES TRUE)
endif()
set(CPACK_COMPONENTS_ALL portable)
set(CPACK_SOURCE_GENERATOR ZIP TGZ TBZ2 TXZ)
set(CPACK_PACKAGE_VERSION_MAJOR ${PROJECT_VERSION_MAJOR})
set(CPACK_PACKAGE_VERSION_MINOR ${PROJECT_VERSION_MINOR})
set(CPACK_PACKAGE_VERSION_PATCH ${PROJECT_VERSION_PATCH})
set(CPACK_PACKAGE_VERSION ${VERSION})
set(CPACK_SYSTEM_NAME ${CMAKE_SYSTEM_NAME})

if(TARGET_OS AND TARGET_BITS)
  if(TARGET_OS STREQUAL "windows")
    if (TARGET_CPU_ARCHITECTURE STREQUAL "arm64")
      set(CPACK_SYSTEM_NAME "win-arm64")
    else()
      set(CPACK_SYSTEM_NAME "win${TARGET_BITS}")
    endif()
    set(CPACK_GENERATOR ZIP)
  elseif(TARGET_OS STREQUAL "linux")
    # Let compiler tell its arch
    # Both gcc and clang support -dumpmachine
    execute_process(
      COMMAND ${CMAKE_C_COMPILER} -dumpmachine
      OUTPUT_VARIABLE ARCHITECTURE_TUPLE
      OUTPUT_STRIP_TRAILING_WHITESPACE
    )
    if(NOT ARCHITECTURE_TUPLE)
      # If you're really using a weird compiler, then assume Intel here.
      message(WARNING "Your compiler doesn't support -dumpmachine, this is weird")
      if(TARGET_BITS EQUAL 32)
        set(ARCHITECTURE "x86")
      elseif(TARGET_BITS EQUAL 64)
        set(ARCHITECTURE "x86_64")
      endif()
    else()
      string(REGEX MATCH "^[^-]*" ARCHITECTURE "${ARCHITECTURE_TUPLE}")
      if(ARCHITECTURE MATCHES "i.86")
        set(ARCHITECTURE "x86")
      endif()
    endif()
    set(CPACK_SYSTEM_NAME "linux_${ARCHITECTURE}")
  elseif(TARGET_OS STREQUAL "mac")
    set(CPACK_SYSTEM_NAME "macos")
    set(CPACK_GENERATOR DMG)
  endif()
endif()

if(QMCLIENT_PORTABLE)
  set(CPACK_PACKAGE_FILE_NAME ${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-portable-${CPACK_SYSTEM_NAME})
else()
  set(CPACK_PACKAGE_FILE_NAME ${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-${CPACK_SYSTEM_NAME})
endif()
set(CPACK_ARCHIVE_PORTABLE_FILE_NAME ${CPACK_PACKAGE_FILE_NAME})
set(CPACK_SOURCE_PACKAGE_FILE_NAME ${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-src)
set(CPACK_SOURCE_FILES
  CMakeLists.txt
  README.md
  cmake/
  data/
  datasrc/
  ddnet-libs/
  license.txt
  memcheck.supp
  other/
  scripts/
  src/
  storage.cfg
  valgrind.supp
)
set(CPACK_SOURCE_IGNORE_FILES
  "\\\\.pyc$"
  "/\\\\.git"
  "/__pycache__/"
)

regex_inverted(CPACK_SOURCE_FILES_INVERTED ${CPACK_SOURCE_FILES})
escape_regex(PROJECT_SOURCE_DIR_ESCAPED ${PROJECT_SOURCE_DIR})

foreach(str ${CPACK_SOURCE_FILES_INVERTED})
  escape_backslashes(STR_ESCAPED "${PROJECT_SOURCE_DIR_ESCAPED}/${str}")
  list(APPEND CPACK_SOURCE_IGNORE_FILES "${STR_ESCAPED}")
endforeach()

set(CMAKE_INSTALL_DEFAULT_COMPONENT_NAME ${PROJECT_NAME})

if(TOOLS)
  if(TARGET_OS STREQUAL "windows")
    # 普通归档收录完整实用工具；便携版只收运行依赖，工具从单一清单选择。
    set(TARGET_TOOLS)
    if(NOT QMCLIENT_PORTABLE)
      set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS "${PROJECT_SOURCE_DIR}/qmclient_scripts/windows_release_tools.txt")
      file(STRINGS "${PROJECT_SOURCE_DIR}/qmclient_scripts/windows_release_tools.txt" QMCLIENT_RELEASE_TOOLS)
      foreach(qm_tool ${QMCLIENT_RELEASE_TOOLS})
        if(TARGET ${qm_tool})
          list(APPEND TARGET_TOOLS ${qm_tool})
        elseif(NOT qm_tool STREQUAL "map_render")
          message(FATAL_ERROR "Missing Windows release tool target: ${qm_tool}")
        endif()
      endforeach()
    endif()
  else()
    set(TARGET_TOOLS config_retrieve config_store demo_extract_chat dilate map_convert_07 map_diff map_extract)
    if(TARGET map_render)
      list(APPEND TARGET_TOOLS map_render)
    endif()
  endif()
else()
  set(TARGET_TOOLS)
endif()

set(CPACK_TARGETS)
if(TARGET game-client)
  list(APPEND CPACK_TARGETS game-client)
  # 网易云注入运行时必须与客户端一起发布并保持同级。
  foreach(qm_nmt_runtime_target qm-nmt-helper qm-nmt-hook64 qm-nmt-bootstrap)
    if(TARGET ${qm_nmt_runtime_target})
      list(APPEND CPACK_TARGETS ${qm_nmt_runtime_target})
    endif()
  endforeach()
  # 汽水音乐 Hook Helper 与客户端同级发布。
  if(TARGET qm-soda-helper)
    list(APPEND CPACK_TARGETS qm-soda-helper)
  endif()
  if(TARGET qm-music-helper)
    list(APPEND CPACK_TARGETS qm-music-helper)
  endif()
endif()
if(TARGET qm-client-updater)
  list(APPEND CPACK_TARGETS qm-client-updater)
endif()
if(TARGET qm-client-uninstaller AND NOT QMCLIENT_PORTABLE)
  list(APPEND CPACK_TARGETS qm-client-uninstaller)
endif()
if(TARGET game-server)
  list(APPEND CPACK_TARGETS game-server)
endif()
if(STEAMAPI_KIND STREQUAL SHARED AND NOT STEAMAPI_RUNTIME_FILE_NAME)
  list(APPEND CPACK_TARGETS ${TARGET_STEAMAPI})
endif()
# 安装器与归档共享运行时目标清单，工具程序不进入 Setup。
if(TARGET_OS STREQUAL "windows" AND TARGET game-client AND TARGET game-server)
  set(QMCLIENT_SETUP_RUNTIME_FILES "")
  foreach(qm_setup_target ${CPACK_TARGETS})
    string(APPEND QMCLIENT_SETUP_RUNTIME_FILES "$<TARGET_FILE_NAME:${qm_setup_target}>\n")
  endforeach()
  file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/qmclient-setup-runtime.txt" CONTENT "${QMCLIENT_SETUP_RUNTIME_FILES}")
  # 归档不携带安装器专用卸载组件；它只在 Setup 安装目录内配合 unins000 使用。
  set(QMCLIENT_ARCHIVE_RUNTIME_TARGETS ${CPACK_TARGETS})
  list(REMOVE_ITEM QMCLIENT_ARCHIVE_RUNTIME_TARGETS qm-client-uninstaller)
  set(QMCLIENT_ARCHIVE_RUNTIME_FILES "")
  foreach(qm_archive_target ${QMCLIENT_ARCHIVE_RUNTIME_TARGETS})
    string(APPEND QMCLIENT_ARCHIVE_RUNTIME_FILES "$<TARGET_FILE_NAME:${qm_archive_target}>\n")
  endforeach()
  file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/qmclient-archive-runtime.txt" CONTENT "${QMCLIENT_ARCHIVE_RUNTIME_FILES}")
  # Setup 载荷只允许收录当前配置声明的运行时 DLL。构建目录可能留着旧版本
  # （例如已迁到 SDL3 的 SDL2.dll），按 glob 复制会把废弃运行时重新装回。
  set(QMCLIENT_SETUP_RUNTIME_DLLS "")
  foreach(qm_setup_runtime_file ${COPY_FILES})
    if(qm_setup_runtime_file)
      get_filename_component(qm_setup_runtime_name "${qm_setup_runtime_file}" NAME)
      string(APPEND QMCLIENT_SETUP_RUNTIME_DLLS "${qm_setup_runtime_name}\n")
    endif()
  endforeach()
  foreach(qm_msvc_runtime_name ${QM_MSVC_RUNTIME_DLL_NAMES})
    string(APPEND QMCLIENT_SETUP_RUNTIME_DLLS "${qm_msvc_runtime_name}\n")
  endforeach()
  # Steam 运行库由独立官方文件提供，不在 COPY_FILES 中，但客户端对它存在加载时依赖。
  if(STEAMAPI_RUNTIME_FILE_NAME)
    string(APPEND QMCLIENT_SETUP_RUNTIME_DLLS "${STEAMAPI_RUNTIME_FILE_NAME}\n")
  endif()
  file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/qmclient-setup-dlls.txt" CONTENT "${QMCLIENT_SETUP_RUNTIME_DLLS}")
endif()
if(TARGET_OS STREQUAL "windows")
  set(QMCLIENT_ARCHIVE_TOOL_FILES "")
  foreach(qm_tool ${TARGET_TOOLS})
    string(APPEND QMCLIENT_ARCHIVE_TOOL_FILES "$<TARGET_FILE_NAME:${qm_tool}>\n")
  endforeach()
  file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/qmclient-archive-tools.txt" CONTENT "${QMCLIENT_ARCHIVE_TOOL_FILES}")
endif()
list(APPEND CPACK_TARGETS ${TARGET_TOOLS})
set(CPACK_ARCHIVE_TARGETS ${CPACK_TARGETS})
list(REMOVE_ITEM CPACK_ARCHIVE_TARGETS qm-client-uninstaller)

set(CPACK_DIRS
  data
  ${COPY_DIRS}
)
set(CPACK_FILES
  license.txt
  steam_appid.txt
  ${COPY_FILES}
)
if(STEAMAPI_RUNTIME_FILE_NAME)
  list(APPEND CPACK_FILES ${STEAMAPI_RUNTIME_FILE_NAME})
endif()
set(CPACK_BINARY_FILES)
foreach(qm_msvc_runtime_name ${QM_MSVC_RUNTIME_DLL_NAMES})
  list(APPEND CPACK_BINARY_FILES "${PROJECT_BINARY_DIR}/${qm_msvc_runtime_name}")
endforeach()

set(CPACK_GEN_FILES
  ${VULKAN_SHADER_FILE_LIST}
  ${METAL_SHADER_FILE_LIST}
)
if(TARGET_OS STREQUAL "windows" AND TARGET game-client AND TARGET game-server)
  string(REPLACE ";" "\n" QMCLIENT_SETUP_GENERATED_FILES "${CPACK_GEN_FILES}")
  file(GENERATE OUTPUT "${PROJECT_BINARY_DIR}/qmclient-setup-generated.txt" CONTENT "${QMCLIENT_SETUP_GENERATED_FILES}")
endif()

if(TARGET_OS STREQUAL "windows")
  if(QMCLIENT_PORTABLE)
    list(APPEND CPACK_FILES qmclient_scripts/portable/config_directory.bat qmclient_scripts/portable/storage.cfg)
  else()
    list(APPEND CPACK_FILES other/config_directory.bat storage.cfg)
  endif()
else()
  list(APPEND CPACK_FILES other/config_directory.sh storage.cfg)
endif()

if(NOT DEV)
  include(GNUInstallDirs)
  install(DIRECTORY data DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/ddnet COMPONENT data)
  if(TARGET game-client)
    install(TARGETS game-client DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT client)
  endif()
  if(STEAMAPI_KIND STREQUAL SHARED)
    if(STEAMAPI_RUNTIME_FILE)
      install(FILES ${STEAMAPI_RUNTIME_FILE} DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT client)
    else()
      install(TARGETS ${TARGET_STEAMAPI} DESTINATION ${CMAKE_INSTALL_LIBDIR}/ddnet COMPONENT client)
    endif()
  endif()
  if(TARGET game-server)
    install(TARGETS game-server DESTINATION ${CMAKE_INSTALL_BINDIR} COMPONENT server)
  endif()
  if(ANTIBOT)
    install(TARGETS ${TARGET_ANTIBOT} DESTINATION ${CMAKE_INSTALL_LIBDIR}/ddnet COMPONENT server)
  endif()
  install(TARGETS ${TARGETS_TOOLS} DESTINATION ${CMAKE_INSTALL_LIBDIR}/ddnet COMPONENT tools)
  if(TARGET game-client)
    install(FILES other/ddnet.desktop DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/applications COMPONENT client)
  endif()
  foreach(SIZE 16 32 48 256)
    if(TARGET game-client)
      install(FILES other/icons/${CLIENT_EXECUTABLE}_${SIZE}x${SIZE}x32.png DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/${SIZE}x${SIZE}/apps RENAME ddnet.png COMPONENT client)
    endif()
    if(TARGET game-server)
      install(FILES other/icons/${SERVER_EXECUTABLE}_${SIZE}x${SIZE}x32.png DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/icons/hicolor/${SIZE}x${SIZE}/apps RENAME ddnet-server.png COMPONENT server)
    endif()
  endforeach()
  foreach(file ${VULKAN_SHADER_FILE_LIST})
    install(FILES "${PROJECT_BINARY_DIR}/${file}" DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/ddnet/data/shader/vulkan COMPONENT client)
  endforeach()
  foreach(file ${METAL_SHADER_FILE_LIST})
    install(FILES "${PROJECT_BINARY_DIR}/${file}" DESTINATION ${CMAKE_INSTALL_DATAROOTDIR}/ddnet/data/shader/metal COMPONENT client)
  endforeach()
endif()

if(DEV)
  # Don't generate CPack targets.
else()
  install(TARGETS ${CPACK_ARCHIVE_TARGETS} DESTINATION ${CPACK_PACKAGE_FILE_NAME} COMPONENT portable EXCLUDE_FROM_ALL)
  install(DIRECTORY ${CPACK_DIRS} DESTINATION ${CPACK_PACKAGE_FILE_NAME} COMPONENT portable EXCLUDE_FROM_ALL)
  install(FILES ${CPACK_FILES} DESTINATION ${CPACK_PACKAGE_FILE_NAME} COMPONENT portable EXCLUDE_FROM_ALL)
  if(CPACK_BINARY_FILES)
    install(FILES ${CPACK_BINARY_FILES} DESTINATION ${CPACK_PACKAGE_FILE_NAME} COMPONENT portable EXCLUDE_FROM_ALL)
  endif()
  foreach(file ${CPACK_GEN_FILES})
    get_filename_component(parent_path ${file} PATH)
    install(FILES "${PROJECT_BINARY_DIR}/${file}" DESTINATION "${CPACK_PACKAGE_FILE_NAME}/${parent_path}" COMPONENT portable EXCLUDE_FROM_ALL)
  endforeach()
endif()

set(PACKAGE_TARGETS)
if(CLIENT AND DMGBUILD_FOUND)
  file(MAKE_DIRECTORY bundle/client/)
  file(MAKE_DIRECTORY bundle/server/)
  configure_file(other/bundle/client/Info.plist.in bundle/client/Info.plist)
  configure_file(other/bundle/server/Info.plist.in bundle/server/Info.plist)

  set(DMG_TMPDIR pack_${CPACK_PACKAGE_FILE_NAME}_dmg)
  # SDL3 以 framework 形式随包分发；静态链接时期这段为空。
  if(SDL3_COPY_DIRS)
    # 用 ditto 而不是 cmake -E copy_directory：后者会把 framework 里的符号链接
    # （顶层 SDL3、Versions/Current、Resources）解引用成实体副本，出来的 bundle
    # 既不像 app 也不像 framework，codesign 直接报
    #   "bundle format is ambiguous (could be app or framework)"。
    # ditto 按原样保留链接与 bundle 结构，是 macOS 上拷 framework 的标准做法。
    set(DMG_SDL3_FRAMEWORK_COPY_COMMANDS
      COMMAND ditto ${SDL3_COPY_DIRS} ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/SDL3.framework)
    set(DMG_SDL3_FRAMEWORK_SIGN_COMMANDS
      COMMAND codesign --force --sign - ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/SDL3.framework)
  else()
    set(DMG_SDL3_FRAMEWORK_COPY_COMMANDS)
    set(DMG_SDL3_FRAMEWORK_SIGN_COMMANDS)
  endif()
  set(DMG_MKDIRS
    ${CLIENT_EXECUTABLE}.app
    ${CLIENT_EXECUTABLE}.app/Contents
    ${CLIENT_EXECUTABLE}.app/Contents/Frameworks
    ${CLIENT_EXECUTABLE}.app/Contents/MacOS
    ${CLIENT_EXECUTABLE}.app/Contents/Resources
    ${SERVER_EXECUTABLE}.app
    ${SERVER_EXECUTABLE}.app/Contents
    ${SERVER_EXECUTABLE}.app/Contents/MacOS
    ${SERVER_EXECUTABLE}.app/Contents/Resources
    ${SERVER_EXECUTABLE}.app/Contents/Resources/data
    ${SERVER_EXECUTABLE}.app/Contents/Resources/data/mapres
  )
  set(DMG_MKDIR_COMMANDS)
  foreach(dir ${DMG_MKDIRS})
    list(APPEND DMG_MKDIR_COMMANDS COMMAND ${CMAKE_COMMAND} -E make_directory ${DMG_TMPDIR}/${dir})
  endforeach()

  set(TARGET_TOOLS_FILES)
  foreach(target ${TARGET_TOOLS})
    list(APPEND TARGET_TOOLS_FILES $<TARGET_FILE:${target}>)
  endforeach()

  set(DMG_VULKAN_ICD_COMMANDS)
  set(DMG_VULKAN_RUNTIME_COPY_COMMANDS)
  set(DMG_WEBP_COPY_COMMANDS)


	# macOS DMG: resolve Homebrew library paths at configure time
  if(APPLE)
	  # WebP: use find_package results (works for both Homebrew and bundled)
	  if(WebP_FOUND AND WebP_LIBRARY)
	    get_filename_component(WEBP_LIB_DIR "${WebP_LIBRARY}" DIRECTORY)
	  else()
	    set(WEBP_LIB_DIR "${PROJECT_SOURCE_DIR}/ddnet-libs/webp/${LIB_DIR}")
	  endif()
	  file(GLOB WEBP_DYLIB_FILES "${WEBP_LIB_DIR}/*.dylib")
	  foreach(file ${WEBP_DYLIB_FILES})
	    # Copy ABI-named files only (for example libwebp.7.dylib), not the
	    # unversioned and fully-versioned symlink targets alongside them.
	    get_filename_component(file_name "${file}" NAME)
	    if(file_name MATCHES "^[^.]+\\.[0-9]+\\.dylib$")
	      list(APPEND DMG_WEBP_COPY_COMMANDS
	        COMMAND ${CMAKE_COMMAND} -E copy "${file}" "${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/")
	    endif()
	  endforeach()

	  # Vulkan: 打包与链接匹配的运行库。bundled 构建不能被主机的 Homebrew
	  # 库替换，否则版本或架构可能不一致。
	  if(VULKAN)
	    if(PREFER_BUNDLED_LIBS)
	      set(MACOS_MOLTENVK_LIB_DIR "${PROJECT_SOURCE_DIR}/ddnet-libs/vulkan/${LIB_DIR}")
	    elseif(VULKAN_LIBRARIES MATCHES "libMoltenVK\\.dylib$")
	      get_filename_component(MACOS_MOLTENVK_LIB_DIR "${VULKAN_LIBRARIES}" DIRECTORY)
	    else()
	      find_program(BREW brew)
	      if(BREW)
	        execute_process(COMMAND ${BREW} --prefix vulkan-loader
	          OUTPUT_VARIABLE VK_LOADER_PREFIX OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
	        execute_process(COMMAND ${BREW} --prefix molten-vk
	          OUTPUT_VARIABLE MOLTENVK_PREFIX OUTPUT_STRIP_TRAILING_WHITESPACE ERROR_QUIET)
	        if(VK_LOADER_PREFIX AND EXISTS "${VK_LOADER_PREFIX}/lib/libvulkan.1.dylib")
	          set(MACOS_VULKAN_LIB_DIR "${VK_LOADER_PREFIX}/lib")
	        endif()
	        if(MOLTENVK_PREFIX AND EXISTS "${MOLTENVK_PREFIX}/lib/libMoltenVK.dylib")
	          set(MACOS_MOLTENVK_LIB_DIR "${MOLTENVK_PREFIX}/lib")
	        endif()
	      endif()
	    endif()
	    if(NOT MACOS_MOLTENVK_LIB_DIR OR NOT EXISTS "${MACOS_MOLTENVK_LIB_DIR}/libMoltenVK.dylib")
	      message(FATAL_ERROR "Could not find the MoltenVK runtime required for macOS packaging.")
	    endif()
	    set(DMG_VULKAN_RUNTIME_COPY_COMMANDS
	      COMMAND ${CMAKE_COMMAND} -E copy ${MACOS_MOLTENVK_LIB_DIR}/libMoltenVK.dylib ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/)
	    if(MACOS_VULKAN_LIB_DIR AND EXISTS "${MACOS_VULKAN_LIB_DIR}/libvulkan.1.dylib")
	      list(APPEND DMG_VULKAN_RUNTIME_COPY_COMMANDS
		COMMAND ${CMAKE_COMMAND} -E copy ${MACOS_VULKAN_LIB_DIR}/libvulkan.1.dylib ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/)
	    endif()
	    # Generate MoltenVK ICD JSON at configure time
	    file(WRITE "${PROJECT_BINARY_DIR}/MoltenVK_icd.json"
	"{\n"
	"    \"file_format_version\": \"1.0.0\",\n"
	"    \"ICD\": {\n"
	"        \"library_path\": \"../../../Frameworks/libMoltenVK.dylib\",\n"
	"        \"api_version\": \"1.4.0\",\n"
	"        \"is_portability_driver\": true\n"
	"    }\n"
	"}\n")
	    list(APPEND DMG_VULKAN_ICD_COMMANDS
	      COMMAND ${CMAKE_COMMAND} -E make_directory ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Resources/vulkan/icd.d
	      COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_BINARY_DIR}/MoltenVK_icd.json ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Resources/vulkan/icd.d/)
	  endif()
	endif()

  set(DMG_VULKAN_SHADER_COPY_COMMANDS)
  if(VULKAN)
    list(APPEND DMG_VULKAN_SHADER_COPY_COMMANDS
      COMMAND ${CMAKE_COMMAND} -E make_directory ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Resources/data/shader/vulkan)
    foreach(file ${VULKAN_SHADER_FILE_LIST})
      list(APPEND DMG_VULKAN_SHADER_COPY_COMMANDS
        COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_BINARY_DIR}/${file} ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Resources/${file})
    endforeach()
  endif()

  set(DMG_METAL_SHADER_COPY_COMMANDS)
  if(METAL)
    list(APPEND DMG_METAL_SHADER_COPY_COMMANDS
      COMMAND ${CMAKE_COMMAND} -E make_directory ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Resources/data/shader/metal)
    foreach(file ${METAL_SHADER_FILE_LIST})
      list(APPEND DMG_METAL_SHADER_COPY_COMMANDS
        COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_BINARY_DIR}/${file} ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Resources/${file})
    endforeach()
  endif()

  set(DMG_FFMPEG_COPY_COMMANDS)
  if(VIDEORECORDER AND FFMPEG_FOUND AND FFMPEG_COPY_FILES)
    foreach(file ${FFMPEG_COPY_FILES})
      list(APPEND DMG_FFMPEG_COPY_COMMANDS
        COMMAND ${CMAKE_COMMAND} -E copy "${file}" "${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/")
    endforeach()
  endif()


  # 发布包剥离本地符号（保留导出符号），并裁掉 SDL3.framework 里运行期不需要的
  # Headers/CMake。两步都必须发生在下面的 ad-hoc codesign 之前，否则签名失效。
  set(DMG_STRIP_COMMANDS)
  set(DMG_SERVER_STRIP_COMMANDS)
  set(DMG_SDL3_PRUNE_COMMANDS)
  if(CMAKE_BUILD_TYPE MATCHES "^(Release|MinSizeRel|RelWithDebInfo)$")
    # ddnet-libs 里的 dylib 是只读权限，先放开再 strip，否则 macOS 上会 Permission denied。
    list(APPEND DMG_STRIP_COMMANDS
      COMMAND /bin/sh -c "chmod -R u+w '${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/MacOS' '${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks'"
      COMMAND /bin/sh -c "strip -x '${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/MacOS/'*"
      COMMAND /bin/sh -c "strip -x '${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/'*.dylib")
    set(DMG_SERVER_STRIP_COMMANDS
      COMMAND chmod u+w ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/MacOS/${SERVER_EXECUTABLE}
      COMMAND strip -x ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/MacOS/${SERVER_EXECUTABLE})
    if(SDL3_COPY_DIRS)
      list(APPEND DMG_STRIP_COMMANDS
        COMMAND strip -x ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/SDL3.framework/Versions/A/SDL3)
      list(APPEND DMG_SDL3_PRUNE_COMMANDS
        COMMAND ${CMAKE_COMMAND} -E remove_directory ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/SDL3.framework/Versions/A/Headers
        COMMAND ${CMAKE_COMMAND} -E remove ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/SDL3.framework/Headers
        COMMAND ${CMAKE_COMMAND} -E remove_directory ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/SDL3.framework/Versions/A/Resources/CMake)
    endif()
  endif()

  add_custom_command(OUTPUT ${CPACK_PACKAGE_FILE_NAME}.dmg
    COMMAND ${CMAKE_COMMAND} -E remove_directory ${DMG_TMPDIR}
    ${DMG_MKDIR_COMMANDS}

    # CLIENT
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/data ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Resources/data
    ${DMG_VULKAN_SHADER_COPY_COMMANDS}
    ${DMG_METAL_SHADER_COPY_COMMANDS}
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/other/icons/${CLIENT_EXECUTABLE}.icns ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Resources/
    COMMAND ${CMAKE_COMMAND} -E copy bundle/client/Info.plist ${PROJECT_SOURCE_DIR}/other/bundle/client/PkgInfo ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:game-client> ${TARGET_TOOLS_FILES} ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/MacOS/
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/ddnet-libs/discord/${LIB_DIR}/discord_game_sdk.dylib ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/ddnet-libs/freetype/${LIB_DIR}/libfreetype.6.dylib ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/ddnet-libs/png/${LIB_DIR}/libpng16.16.dylib ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/
    ${DMG_FFMPEG_COPY_COMMANDS}
    ${DMG_SDL3_FRAMEWORK_COPY_COMMANDS}
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_BINARY_DIR}/libsteam_api.dylib ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/
	${DMG_WEBP_COPY_COMMANDS}
	${DMG_VULKAN_RUNTIME_COPY_COMMANDS}
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/darwin_strip_rpath.py ${CMAKE_OTOOL} ${CMAKE_INSTALL_NAME_TOOL} ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/MacOS/${CLIENT_EXECUTABLE}
    COMMAND ${CMAKE_INSTALL_NAME_TOOL} -add_rpath @loader_path/../Frameworks ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/MacOS/${CLIENT_EXECUTABLE}
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/qmclient_scripts/darwin_fix_install_names.py ${CMAKE_OTOOL} ${CMAKE_INSTALL_NAME_TOOL} ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks --executable ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/MacOS/${CLIENT_EXECUTABLE}
    ${DMG_SDL3_PRUNE_COMMANDS}
    ${DMG_STRIP_COMMANDS}
    ${DMG_SDL3_FRAMEWORK_SIGN_COMMANDS}
    COMMAND codesign --force --sign - ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/Frameworks/*.dylib
    COMMAND codesign --force --sign - ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/MacOS/${CLIENT_EXECUTABLE}

    # SERVER
    COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/data/maps ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/Resources/data/maps
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/data/autoexec_server.cfg ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/Resources/data/
    COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/other/icons/${SERVER_EXECUTABLE}.icns ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/Resources/
    COMMAND ${CMAKE_COMMAND} -E copy bundle/server/Info.plist ${PROJECT_SOURCE_DIR}/other/bundle/server/PkgInfo ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/
    COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:game-server> $<TARGET_FILE:game-server-launcher> ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/MacOS/
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/scripts/darwin_strip_rpath.py ${CMAKE_OTOOL} ${CMAKE_INSTALL_NAME_TOOL} ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/MacOS/${SERVER_EXECUTABLE}
    ${DMG_SERVER_STRIP_COMMANDS}
    COMMAND codesign --force --sign - ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/MacOS/${SERVER_EXECUTABLE}
    COMMAND ${CMAKE_COMMAND} -E copy ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app/Contents/MacOS/${SERVER_EXECUTABLE} ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app/Contents/MacOS/${SERVER_EXECUTABLE}

	${DMG_VULKAN_ICD_COMMANDS}

	# Sign the completed bundles after nested binaries have been signed explicitly.
	COMMAND codesign --force --sign - ${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app
	COMMAND codesign --force --sign - ${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app

    # DMG
    COMMAND dmgbuild -s ${PROJECT_SOURCE_DIR}/other/dmgsettings.py -D client=${DMG_TMPDIR}/${CLIENT_EXECUTABLE}.app -D server=${DMG_TMPDIR}/${SERVER_EXECUTABLE}.app -D background=${PROJECT_SOURCE_DIR}/other/dmgbackground.png "${CPACK_PACKAGE_NAME} ${CPACK_PACKAGE_VERSION}" ${CPACK_PACKAGE_FILE_NAME}.dmg

    DEPENDS
      game-client
      ${TARGET_STEAMAPI}
      game-server-launcher
      game-server
      ${PROJECT_BINARY_DIR}/bundle/client/Info.plist
      ${PROJECT_BINARY_DIR}/bundle/server/Info.plist
      data
      other/bundle/client/PkgInfo
      other/bundle/server/PkgInfo
      other/dmgbackground.png
      other/dmgsettings.py
      other/icons/${CLIENT_EXECUTABLE}.icns
      other/icons/${SERVER_EXECUTABLE}.icns
  )
  add_custom_target(package_dmg DEPENDS ${CPACK_PACKAGE_FILE_NAME}.dmg)
  list(APPEND PACKAGE_TARGETS package_dmg)
endif()

if(TARGET_OS STREQUAL "windows")
  find_program(7Z_EXECUTABLE 7z)
endif()

# ddnet-libs 提供的 Windows x64 FFmpeg DLL 仍带 COFF 符号表与 DWARF 段，而 Windows
# 的打包默认不 strip（CPACK_STRIP_FILES 与下面的 STRIP_TARGET_COMMANDS 都排除了
# Windows）。这里在打包副本上补齐：只处理未签名的 FFmpeg 运行库，其余 DLL 要么已经
# 精简，要么带 Authenticode 签名，strip 会使签名失效。
set(STRIP_PREBUILT_DLL_NAMES)
if(TARGET_OS STREQUAL "windows" AND CMAKE_BUILD_TYPE MATCHES "^(Release|MinSizeRel|RelWithDebInfo)$")
  find_program(LLVM_STRIP_EXECUTABLE NAMES llvm-strip
    HINTS "$ENV{ProgramFiles}/LLVM/bin" "$ENV{ProgramW6432}/LLVM/bin")
  if(LLVM_STRIP_EXECUTABLE)
    foreach(file ${CPACK_FILES})
      get_filename_component(prebuilt_name ${file} NAME)
      if(prebuilt_name MATCHES "^(avcodec|avformat|avutil|swresample|swscale)-.*[.]dll$")
        list(APPEND STRIP_PREBUILT_DLL_NAMES ${prebuilt_name})
      endif()
    endforeach()
    list(REMOVE_DUPLICATES STRIP_PREBUILT_DLL_NAMES)
  elseif(DEFINED ENV{CI})
    message(FATAL_ERROR "CI release packaging requires llvm-strip to slim bundled FFmpeg DLLs")
  else()
    message(WARNING "llvm-strip not found; bundled FFmpeg DLLs keep debug symbols")
  endif()
endif()

foreach(ext zip tar.gz tar.xz 7z)
  string(REPLACE . _ EXT_SLUG ${ext})
  set(TMPDIR pack_${CPACK_PACKAGE_FILE_NAME}_${EXT_SLUG}/${CPACK_PACKAGE_FILE_NAME})

  set(COPY_FILE_COMMANDS)
  if(QMCLIENT_TEST_STORAGE)
    # 隔离测试客户端不允许作为发布包分发。
    list(APPEND COPY_FILE_COMMANDS COMMAND ${CMAKE_COMMAND} -E false)
  endif()
  set(COPY_DIR_COMMANDS)
  set(COPY_TARGET_COMMANDS)
  set(STRIP_TARGET_COMMANDS)
  set(STRIP_PREBUILT_FILE_COMMANDS)
  foreach(prebuilt_name ${STRIP_PREBUILT_DLL_NAMES})
    list(APPEND STRIP_PREBUILT_FILE_COMMANDS
      COMMAND ${LLVM_STRIP_EXECUTABLE} --strip-all ${TMPDIR}/${prebuilt_name})
  endforeach()
  foreach(file ${CPACK_FILES})
    list(APPEND COPY_FILE_COMMANDS COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_SOURCE_DIR}/${file} ${TMPDIR}/)
  endforeach()
  foreach(file ${CPACK_BINARY_FILES})
    list(APPEND COPY_FILE_COMMANDS COMMAND ${CMAKE_COMMAND} -E copy ${file} ${TMPDIR}/)
  endforeach()
  foreach(file ${CPACK_GEN_FILES})
    list(APPEND COPY_FILE_COMMANDS COMMAND ${CMAKE_COMMAND} -E copy ${PROJECT_BINARY_DIR}/${file} ${TMPDIR}/${file})
  endforeach()
  foreach(dir ${CPACK_DIRS})
    list(APPEND COPY_DIR_COMMANDS COMMAND ${CMAKE_COMMAND} -E copy_directory ${PROJECT_SOURCE_DIR}/${dir} ${TMPDIR}/${dir})
  endforeach()
  foreach(target ${CPACK_ARCHIVE_TARGETS})
    list(APPEND COPY_TARGET_COMMANDS COMMAND ${CMAKE_COMMAND} -E copy $<TARGET_FILE:${target}> ${TMPDIR}/)
    if(NOT TARGET_OS STREQUAL "mac" AND NOT (TARGET_OS STREQUAL "windows" AND TARGET_CPU_ARCHITECTURE STREQUAL "arm64") AND NOT TARGET_OS STREQUAL "windows")
      list(APPEND STRIP_TARGET_COMMANDS COMMAND strip -s ${TMPDIR}/$<TARGET_FILE_NAME:${target}>)
    endif()
  endforeach()

  set(PACKAGE_COMMAND)
  if(ext STREQUAL zip)
    # 不用 `cmake -E tar --format=zip`：它按宿主代码页写归档名，Windows 上会把
    # 非 ASCII 文件名写成 `?`，客户端因此找不到字体文件，发布校验也会看到重复条目。
    set(PACKAGE_COMMAND COMMAND ${CMAKE_COMMAND} -E chdir pack_${CPACK_PACKAGE_FILE_NAME}_${EXT_SLUG} ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/qmclient_scripts/zip_pack.py --source ${CPACK_PACKAGE_FILE_NAME} --output ../${CPACK_PACKAGE_FILE_NAME}.${ext})
  elseif(ext STREQUAL tar.gz)
    set(PACKAGE_COMMAND COMMAND ${CMAKE_COMMAND} -E chdir pack_${CPACK_PACKAGE_FILE_NAME}_${EXT_SLUG} ${CMAKE_COMMAND} -E tar cz ../${CPACK_PACKAGE_FILE_NAME}.${ext} -- ${CPACK_PACKAGE_FILE_NAME}/)
  elseif(ext STREQUAL tar.xz)
    set(PACKAGE_COMMAND COMMAND ${CMAKE_COMMAND} -E chdir pack_${CPACK_PACKAGE_FILE_NAME}_${EXT_SLUG} ${CMAKE_COMMAND} -E tar cJ ../${CPACK_PACKAGE_FILE_NAME}.${ext} -- ${CPACK_PACKAGE_FILE_NAME}/)
  elseif(ext STREQUAL 7z)
    if(NOT 7Z_EXECUTABLE)
      continue()
    endif()
    # 7z a 会保留旧归档中已从载荷删除的文件，重打包须先移除单个输出归档。
    set(PACKAGE_COMMAND
      COMMAND ${CMAKE_COMMAND} -E rm -f ${PROJECT_BINARY_DIR}/${CPACK_PACKAGE_FILE_NAME}.${ext}
      COMMAND ${CMAKE_COMMAND} -E chdir pack_${CPACK_PACKAGE_FILE_NAME}_${EXT_SLUG} ${7Z_EXECUTABLE} a -t7z -mx=9 -m0=lzma2 -ms=on ../${CPACK_PACKAGE_FILE_NAME}.${ext} ${CPACK_PACKAGE_FILE_NAME}/
    )
  endif()
  add_custom_command(OUTPUT ${CPACK_PACKAGE_FILE_NAME}.${ext}
    COMMAND ${CMAKE_COMMAND} -E remove_directory ${TMPDIR}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${TMPDIR}
    ${COPY_FILE_COMMANDS}
    ${COPY_DIR_COMMANDS}
    ${COPY_TARGET_COMMANDS}
    ${STRIP_TARGET_COMMANDS}
    ${STRIP_PREBUILT_FILE_COMMANDS}
    ${PACKAGE_COMMAND}
    DEPENDS ${CPACK_TARGETS} ${CPACK_FILES} ${CPACK_BINARY_FILES}
  )
  add_custom_target(package_${EXT_SLUG} DEPENDS ${CPACK_PACKAGE_FILE_NAME}.${ext})
  list(APPEND PACKAGE_TARGETS package_${EXT_SLUG})
endforeach()

set(PACKAGE_DEFAULT tar_xz)
if(TARGET_OS STREQUAL "windows")
  set(PACKAGE_DEFAULT zip)
  if(7Z_EXECUTABLE)
    add_custom_target(package_default DEPENDS package_zip package_7z)
  else()
    add_custom_target(package_default DEPENDS package_zip)
  endif()
elseif(TARGET_OS STREQUAL "mac")
  set(PACKAGE_DEFAULT dmg)
  add_custom_target(package_default DEPENDS package_${PACKAGE_DEFAULT})
else()
  add_custom_target(package_default DEPENDS package_${PACKAGE_DEFAULT})
endif()

# 本地 Windows 完整发布入口；普通客户端编译不触发打包和发布目录写入。
if(TARGET_OS STREQUAL "windows" AND NOT QMCLIENT_PORTABLE AND NOT QMCLIENT_TEST_STORAGE)
  set(QMCLIENT_RELEASE_DIRECTORY "${PROJECT_SOURCE_DIR}/QmClient_Release" CACHE PATH "Local Windows release artifact directory")
  set(QMCLIENT_RELEASE_JOBS 6 CACHE STRING "Jobs for the isolated portable release build")
  add_custom_target(package_windows_release
    COMMAND ${Python3_EXECUTABLE} ${PROJECT_SOURCE_DIR}/qmclient_scripts/package_windows_release.py
      --build-dir ${PROJECT_BINARY_DIR}
      --output-dir ${QMCLIENT_RELEASE_DIRECTORY}
      --package-name ${CPACK_PACKAGE_FILE_NAME}
      --portable-package-name ${CPACK_PACKAGE_NAME}-${CPACK_PACKAGE_VERSION}-portable-${CPACK_SYSTEM_NAME}
      --version ${CPACK_PACKAGE_VERSION}
      --jobs ${QMCLIENT_RELEASE_JOBS}
    DEPENDS package_7z
    VERBATIM
    USES_TERMINAL
  )
endif()

add_custom_target(package_all DEPENDS ${PACKAGE_TARGETS})

# Unset these variables, they might do something in the future of CPack.
unset(CPACK_SOURCE_FILES)
unset(CPACK_SOURCE_FILES_INVERTED)
unset(CPACK_TARGETS)
unset(CPACK_DIRS)
unset(CPACK_FILES)
unset(CPACK_GEN_FILES)
unset(CPACK_BINARY_FILES)

include(CPack)

########################################################################
# COMPILER-SPECIFICS
########################################################################

# In the future (CMake 3.8.0+), use source_group(TREE ...)
macro(source_group_tree dir)
  file(GLOB ents RELATIVE ${PROJECT_SOURCE_DIR}/${dir} ${PROJECT_SOURCE_DIR}/${dir}/*)
  foreach(ent ${ents})
    if(IS_DIRECTORY ${PROJECT_SOURCE_DIR}/${dir}/${ent})
      source_group_tree(${dir}/${ent})
    else()
      string(REPLACE "/" "\\" group ${dir})
      source_group(${group} FILES ${PROJECT_SOURCE_DIR}/${dir}/${ent})
    endif()
  endforeach()
endmacro()
source_group_tree(src)

if(ANTIBOT)
  # Allow the antibot library to use functions from the server binary.
  add_linker_flag_if_supported(OUR_FLAGS_LINK -rdynamic)
  set_own_rpath(game-server)
endif()

set(TARGETS ${TARGETS_OWN} ${TARGETS_DEP})

foreach(target ${TARGETS})
  if(MSVC)
    set_property(TARGET ${target} PROPERTY MSVC_RUNTIME_LIBRARY MultiThreaded$<${DBG}:Debug>) # Use static CRT
    if(QM_MSVC_OPTIMIZE_GLOBAL_DATA)
      # 分离全局数据，使链接器能够删除未引用数据并折叠相同常量。
      target_compile_options(${target} PRIVATE $<$<CONFIG:Release,RelWithDebInfo,MinSizeRel>:/Gw>)
    endif()
    target_compile_options(${target} PRIVATE /Zc:__cplusplus) # Fixes the __cplusplus macro
    if(NOT QM_DISABLE_PARALLEL_COMPILE)
      target_compile_options(${target} PRIVATE /MP) # Use multiple cores
    endif()
    target_compile_options(${target} PRIVATE /EHsc) # Only catch C++ exceptions with catch.
    target_compile_options(${target} PRIVATE /GS) # Protect the stack pointer.
    target_compile_options(${target} PRIVATE /wd4996) # Use of non-_s functions.
    target_compile_options(${target} PRIVATE /utf-8) # Use UTF-8 for source files.
    target_compile_definitions(${target} PRIVATE _USE_STD_VECTOR_ALGORITHMS=0) # Avoid unresolved MSVC STL vectorized algorithm helpers with some bundled toolchains.
    # Enable Edit & Continue (Hot Reload) support
    if(CMAKE_VERSION VERSION_GREATER_EQUAL 3.25)
      if(CMAKE_CXX_COMPILER_ID STREQUAL "Clang")
        if(QM_MSVC_USE_EMBEDDED_DEBUG_INFO)
          set_property(TARGET ${target} PROPERTY MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,Release,RelWithDebInfo>:Embedded>")
        else()
          set_property(TARGET ${target} PROPERTY MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,Release,RelWithDebInfo>:ProgramDatabase>")
        endif()
      else()
        if(QM_MSVC_USE_EMBEDDED_DEBUG_INFO)
          set_property(TARGET ${target} PROPERTY MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug,Release,RelWithDebInfo>:Embedded>")
        else()
          set_property(TARGET ${target} PROPERTY MSVC_DEBUG_INFORMATION_FORMAT "$<$<CONFIG:Debug>:EditAndContinue>$<$<CONFIG:Release,RelWithDebInfo>:ProgramDatabase>")
        endif()
      endif()
      target_link_options(${target} PRIVATE $<$<CONFIG:Debug>:/INCREMENTAL>)
      target_link_options(${target} PRIVATE
        $<$<CONFIG:Release,RelWithDebInfo>:/DEBUG>
        $<$<CONFIG:Release,RelWithDebInfo>:/OPT:REF>
        $<$<CONFIG:Release,RelWithDebInfo>:/OPT:ICF>
      )
    endif()
    # QmClient strict build options
    if(QM_MSVC_ANALYZE)
      target_compile_options(${target} PRIVATE /analyze)
    endif()
    if(QM_STRICT_WARNINGS)
      target_compile_options(${target} PRIVATE /WX)
    endif()
  endif()
	if(OUR_FLAGS_LINK)
		target_link_libraries(${target} ${OUR_FLAGS_LINK})
	endif()
  if(OUR_FLAGS)
    target_compile_options(${target} PRIVATE ${OUR_FLAGS})
  endif()
  # Android 17 的 bionic 对 strlen/memchr 做运行期 FORTIFY 检查，会和字符串工具
  # （str_length / str_utf8_*）在 -O2 下的对象大小推导打架：启动即在 CFriends
  # 构造函数里 abort（FORTIFY: memchr: prevented 63-byte read from 8-byte buffer）。
  # NDK 工具链默认往 FLAGS 注入 -D_FORTIFY_SOURCE=2，这里用 -U 抵消（后者生效）。
  if(CMAKE_SYSTEM_NAME STREQUAL "Android")
    target_compile_options(${target} PRIVATE -U_FORTIFY_SOURCE)
  endif()
  if(DEFINE_FORTIFY_SOURCE_3 OR DEFINE_FORTIFY_SOURCE)
    if(MINGW)
      target_compile_definitions(${target} PRIVATE $<$<NOT:$<CONFIG:Debug>>:_FORTIFY_SOURCE=0>) # Currently broken in MinGW, see https://sourceforge.net/p/mingw-w64/discussion/723798/thread/b9d24f041f/
    elseif(DEFINE_FORTIFY_SOURCE_3)
      target_compile_definitions(${target} PRIVATE $<$<NOT:$<CONFIG:Debug>>:_FORTIFY_SOURCE=3>) # 在支持的平台上检查动态大小缓冲区溢出。
    else()
      target_compile_definitions(${target} PRIVATE $<$<NOT:$<CONFIG:Debug>>:_FORTIFY_SOURCE=2>) # Detect some buffer overflows.
    endif()
  endif()
  if(ENABLE_PIE)
    set_property(TARGET ${target} PROPERTY POSITION_INDEPENDENT_CODE TRUE)
  endif()
  if(ENABLE_IPO)
    # Keep debug iteration fast and stable; use IPO/LTO for optimized configs.
    set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELEASE TRUE)
    set_property(TARGET ${target} PROPERTY INTERPROCEDURAL_OPTIMIZATION_RELWITHDEBINFO TRUE)
  endif()
  if(TARGET_OS STREQUAL "emscripten")
    # Preload data directory into the filesystem
    target_link_options(${target} PRIVATE --preload-file data)
  endif()
endforeach()

if(ENABLE_IPO AND CMAKE_CXX_COMPILER_ID STREQUAL "GNU")
  foreach(target engine-gfx engine-shared game-shared rust-bridge-shared json md5)
    if(TARGET ${target})
      target_compile_options(${target} PRIVATE -ffat-lto-objects)
    endif()
  endforeach()
endif()

foreach(target ${TARGETS_LINK})
  if(MSVC)
    set_property(TARGET ${target} APPEND PROPERTY LINK_FLAGS /SAFESEH:NO) # Disable SafeSEH because the shipped libraries don't support it (would cause error LNK2026 otherwise).
  endif()
  if(TARGET_OS STREQUAL "mac")
    target_link_libraries(${target} -stdlib=libc++)
    target_link_libraries(${target} "-framework SystemConfiguration") # Required by curl 7.79.0
  endif()
  if((MINGW OR TARGET_OS STREQUAL "linux") AND PREFER_BUNDLED_LIBS)
    # Statically link the standard libraries with on MinGW/Linux so we don't
    # have to ship them as DLLs.
    target_link_libraries(${target} -static-libgcc)
    target_link_libraries(${target} -static-libstdc++)
  endif()
endforeach()

if(PRECOMPILE_HEADERS AND NOT CMAKE_VERSION VERSION_LESS 3.16)
  foreach(target engine-shared game-client game-server-without-main game-shared testrunner)
    if(TARGET ${target})
      target_precompile_headers(${target} PRIVATE "$<$<COMPILE_LANGUAGE:CXX>:${CMAKE_CURRENT_SOURCE_DIR}/src/pch.h>")
    endif()
  endforeach()
  if(TARGET testrunner)
    target_precompile_headers(testrunner PRIVATE <gtest/gtest.h>)
  endif()
endif()

foreach(target ${TARGETS_OWN})
  set_property(TARGET ${target} PROPERTY CXX_STANDARD 20)
  set_property(TARGET ${target} PROPERTY CXX_STANDARD_REQUIRED ON)
  set_property(TARGET ${target} PROPERTY CXX_EXTENSIONS OFF)

  if(MSVC)
    target_compile_options(${target} PRIVATE /wd4244) # Possible loss of data (float -> int, int -> float, etc.).
    target_compile_options(${target} PRIVATE /wd4267) # Possible loss of data (size_t - int on win64).
    target_compile_options(${target} PRIVATE /wd4800) # Implicit conversion of int to bool.
    target_compile_options(${target} PRIVATE /wd5055) # C++20 operator deprecated between enumerations and floating-point types
  endif()
  if(TARGET_OS STREQUAL "windows")
    # See https://learn.microsoft.com/en-us/windows/win32/winprog/using-the-windows-headers
    target_compile_definitions(${target} PRIVATE NOMINMAX) # windows.h shouldn't define min/max macros
    target_compile_definitions(${target} PRIVATE WIN32_LEAN_AND_MEAN) # windows.h shouldn't define the name IStorage
    target_compile_definitions(${target} PRIVATE NOGDI) # wingdi.h shouldn't define the name ERROR
    # 0x0501 (Windows XP) is required for mingw to get getaddrinfo to work
    # 0x0600 (Windows Vista) is required to use RegGetValueW and RegDeleteTreeW
    target_compile_definitions(${target} PRIVATE NTDDI_VERSION=0x06000000) # Minimum OS version (new macro, since Vista)
    target_compile_definitions(${target} PRIVATE _WIN32_WINNT=0x0600) # Minimum OS version (old macro, both must be defined)
    target_compile_definitions(${target} PRIVATE UNICODE) # Windows headers
    target_compile_definitions(${target} PRIVATE _UNICODE) # C-runtime
  endif()
  if(OUR_FLAGS_OWN)
    target_compile_options(${target} PRIVATE $<$<COMPILE_LANGUAGE:CXX>:${OUR_FLAGS_OWN}>)
  endif()
  target_include_directories(${target} PRIVATE ${PROJECT_BINARY_DIR}/src)
  target_include_directories(${target} PRIVATE src)
  target_include_directories(${target} PRIVATE src/rust-bridge)
  target_compile_definitions(${target} PRIVATE $<$<CONFIG:Debug>:CONF_DEBUG>)
  set(COMMON_SYSTEM_INCLUDE_DIRS ${CURL_INCLUDE_DIRS} ${SQLite3_INCLUDE_DIRS} ${ZLIB_INCLUDE_DIRS})
  if(TARGET_OS STREQUAL "mac")
    # Do not pass SDK usr/include explicitly on macOS. libc++ expects to
    # control C/C++ header resolution and this explicit include can break it.
    list(FILTER COMMON_SYSTEM_INCLUDE_DIRS EXCLUDE REGEX "/SDKs/[^/]+\\.sdk/usr/include$")
  endif()
  target_include_directories(${target} SYSTEM PRIVATE ${COMMON_SYSTEM_INCLUDE_DIRS})
  target_compile_definitions(${target} PRIVATE GLEW_STATIC GLEW_NO_GLU)
  target_compile_definitions(${target} PRIVATE _FILE_OFFSET_BITS=64) # Ensure off_t is 64 bit for ftello and fseeko functions
  if(CRYPTO_FOUND)
    target_compile_definitions(${target} PRIVATE CONF_OPENSSL)
    target_include_directories(${target} SYSTEM PRIVATE ${CRYPTO_INCLUDE_DIRS})
  endif()
  if(WEBSOCKETS)
    target_compile_definitions(${target} PRIVATE CONF_WEBSOCKETS)
    target_include_directories(${target} SYSTEM PRIVATE ${WEBSOCKETS_INCLUDE_DIRS})
  endif()
  if(UPNP)
    target_compile_definitions(${target} PRIVATE CONF_UPNP)
    target_include_directories(${target} SYSTEM PRIVATE ${MINIUPNPC_INCLUDE_DIRS})
  endif()
  # 宏与真实能力一致：仅在 FFmpeg 实际找到时定义（否则 video.h 的 FFmpeg 头引用会编译失败）
  if(VIDEORECORDER AND FFMPEG_FOUND)
    target_compile_definitions(${target} PRIVATE CONF_VIDEORECORDER)
  endif()
  if(ANTIBOT)
    target_compile_definitions(${target} PRIVATE CONF_ANTIBOT)
  endif()
  if(EXCEPTION_HANDLING)
    target_compile_definitions(${target} PRIVATE CONF_CRASHDUMP)
  endif()
  if(HEADLESS_CLIENT)
    target_compile_definitions(${target} PRIVATE CONF_HEADLESS_CLIENT)
  endif()
  if(MYSQL)
    target_compile_definitions(${target} PRIVATE CONF_MYSQL)
    target_include_directories(${target} SYSTEM PRIVATE ${MYSQL_INCLUDE_DIRS})
  endif()
  if(TEST_MYSQL)
    target_compile_definitions(${target} PRIVATE CONF_TEST_MYSQL)
  endif()
  if(AUTOUPDATE)
    target_compile_definitions(${target} PRIVATE CONF_AUTOUPDATE)
  endif()
  if(INFORM_UPDATE)
    target_compile_definitions(${target} PRIVATE CONF_INFORM_UPDATE)
  endif()
  # if(STEAM)
  #   target_compile_definitions(${target} PRIVATE PLATFORM_SUFFIX=-steam)
  # endif()
  if(DISCORD)
    target_compile_definitions(${target} PRIVATE CONF_DISCORD)
    if(DISCORD_DYNAMIC)
      target_compile_definitions(${target} PRIVATE CONF_DISCORD_DYNAMIC)
    endif()
  endif()
  # if(VERSION)
  #   target_compile_definitions(${target} PRIVATE GAME_RELEASE_VERSION_INTERNAL=${VERSION})
  # endif()
  if(TARGET_OS STREQUAL "android")
    if(ANDROID_PACKAGE_NAME)
      target_compile_definitions(${target} PRIVATE ANDROID_PACKAGE_NAME="${ANDROID_PACKAGE_NAME}")
    else()
      message(FATAL_ERROR "ANDROID_PACKAGE_NAME must define the package name when compiling for Android (e.g. org.example.app)")
    endif()
    if(ANDROID_PACKAGE_NAME_JNI)
      target_compile_definitions(${target} PRIVATE ANDROID_PACKAGE_NAME_JNI=${ANDROID_PACKAGE_NAME_JNI})
    else()
      message(FATAL_ERROR "ANDROID_PACKAGE_NAME_JNI must define the package name when compiling for Android (using underscores instead of dots, e.g. org_example_app)")
    endif()
  endif()
endforeach()

foreach(target ${TARGETS_DEP})
  if(MSVC)
    target_compile_options(${target} PRIVATE /W0)
  endif()
  if(OUR_FLAGS_DEP)
    target_compile_options(${target} PRIVATE ${OUR_FLAGS_DEP})
  endif()
endforeach()
