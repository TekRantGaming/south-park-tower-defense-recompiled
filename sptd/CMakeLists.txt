# South Park: Let's Go Tower Defense Play!: the game, recompiled from the Xbox Live
# Arcade executable (0.0.1.2) by the ReXGlue SDK v0.12. The launcher is a separate
# project (../launcher) that installs the player's files and starts this program.

cmake_minimum_required(VERSION 3.25)
project(south_park_td VERSION 2.1.0 LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 23)
set(CMAKE_CXX_STANDARD_REQUIRED ON)

find_package(rexglue 0.12.0 REQUIRED CONFIG)
rexglue_project(south_park_td OUTPUT_DIR generated/default)

# Hooks and host code. OBJECT, never STATIC: an archive drops the strong hook
# symbols because the generated code already defines the weak ones.
set(SPTD_HOST_SOURCES
    src/settings.cpp
    src/paths.cpp
    src/hooks_input.cpp
    src/hooks_frame.cpp
    src/profile_fix.cpp
    src/launcher_link.cpp
    src/shader_prepare.cpp
    src/addons.cpp
    src/achievement_chime.cpp
    src/online_notice.cpp
    src/recomp_achievements.cpp
    src/test_window.cpp
    src/online/sdk_forward.cpp
    src/online/net_trace.cpp
    src/online/guest.cpp
    src/online/online.cpp
    src/online/router.cpp
    src/online/live_signin.cpp
    src/online/vnet.cpp
    src/online/sessions.cpp
    src/online/transport_direct.cpp
    src/online/transport_steam.cpp
)
add_library(south_park_td_common OBJECT ${SPTD_HOST_SOURCES})
rexglue_setup_host_library(south_park_td_common)
# Recomp Achievements (recomp_achievements.cpp), when its SDK is there: git submodule third_party/rl-achievements.
set(_rl_ach "${CMAKE_CURRENT_SOURCE_DIR}/../third_party/rl-achievements/sdk")
if(EXISTS "${_rl_ach}/CMakeLists.txt")
  enable_language(C)
  add_subdirectory("${_rl_ach}" rl_achievements EXCLUDE_FROM_ALL)
  target_link_libraries(south_park_td_common PRIVATE rl_achievements)
  target_compile_definitions(south_park_td_common PRIVATE SPTD_RECOMP_ACHIEVEMENTS=1)
else()
  target_compile_definitions(south_park_td_common PRIVATE SPTD_RECOMP_ACHIEVEMENTS=0)
endif()
# SDL3 is the SDK's own (SDL3.dll / libSDL3.so ship with it): the achievement chime's sound on Linux, and hiding the
# window of the shader warm-up (shader_prepare.cpp).
if(TARGET SDL3::SDL3-shared)
  target_link_libraries(south_park_td_common PRIVATE SDL3::SDL3-shared)
elseif(TARGET SDL3::SDL3)
  target_link_libraries(south_park_td_common PRIVATE SDL3::SDL3)
else()
  message(FATAL_ERROR "The SDK's SDL3 target is missing")
endif()
# Online co-op over Steam (src/online/transport_steam.cpp), when the Steamworks SDK is in tools/steamworks (its
# public headers and redistributable_bin; not in git). steam_api is loaded at run time, never linked: without the SDK
# the game still plays online over direct UDP.
set(SPTD_STEAMWORKS "${CMAKE_CURRENT_SOURCE_DIR}/../tools/steamworks" CACHE PATH "The Steamworks SDK's sdk folder")
if(EXISTS "${SPTD_STEAMWORKS}/public/steam/steam_api_flat.h")
  target_include_directories(south_park_td_common PRIVATE "${SPTD_STEAMWORKS}/public")
  target_compile_definitions(south_park_td_common PRIVATE SPTD_HAS_STEAM=1)
  if(WIN32)
    set(SPTD_STEAM_REDIST "${SPTD_STEAMWORKS}/redistributable_bin/win64/steam_api64.dll")
  else()
    set(SPTD_STEAM_REDIST "${SPTD_STEAMWORKS}/redistributable_bin/linux64/libsteam_api.so")
  endif()
  message(STATUS "Steamworks SDK found: online co-op over Steam (app 480) is built in")
else()
  target_compile_definitions(south_park_td_common PRIVATE SPTD_HAS_STEAM=0)
  message(STATUS "No Steamworks SDK in ${SPTD_STEAMWORKS}: online co-op is direct UDP only")
endif()
if(WIN32)
  target_link_libraries(south_park_td_common PRIVATE ws2_32 iphlpapi)  # iphlpapi: each adapter's LAN broadcast
else()
  target_link_libraries(south_park_td_common PRIVATE ${CMAKE_DL_LIBS})  # dlopen of libsteam_api.so (glibc < 2.34)
endif()
target_compile_definitions(south_park_td_common PRIVATE SPTD_VERSION="${PROJECT_VERSION}"
  SPTD_DEV_AIDS=$<CONFIG:RelWithDebInfo>)  # test aids (SPTD_DEV_INPUT, SPTD_DUMP_IMAGE) in test builds only

if(WIN32)
  add_executable(south_park_td WIN32 src/main.cpp src/game.rc)
else()
  add_executable(south_park_td src/main.cpp)
  # Libraries shipped beside the program (AppImage, tarball, RecompLauncher's unpacked folder).
  set_target_properties(south_park_td PROPERTIES BUILD_RPATH "$ORIGIN;$ORIGIN/lib" INSTALL_RPATH "$ORIGIN;$ORIGIN/lib")
endif()
# south_park_td_game: the launcher is south_park_td (launcher/CMakeLists.txt), the name players start.
set_target_properties(south_park_td PROPERTIES OUTPUT_NAME south_park_td_game)
rexglue_setup_target(south_park_td)
# The title uses Win32 SEH (generate_exception_handlers): the recompiled code needs <excpt.h> (src/seh_prelude.h).
if(WIN32 AND TARGET south_park_td_recompiled)  # made by rexglue_setup_target
  target_compile_options(south_park_td_recompiled PRIVATE "SHELL:-include \"${CMAKE_CURRENT_SOURCE_DIR}/src/seh_prelude.h\"")
endif()
target_link_libraries(south_park_td PRIVATE south_park_td_common)
if(SPTD_STEAM_REDIST AND EXISTS "${SPTD_STEAM_REDIST}")
  add_custom_command(TARGET south_park_td POST_BUILD
    COMMAND "${CMAKE_COMMAND}" -E copy_if_different "${SPTD_STEAM_REDIST}" "$<TARGET_FILE_DIR:south_park_td>")
endif()
target_compile_definitions(south_park_td PRIVATE SPTD_VERSION="${PROJECT_VERSION}" SPTD_DEV_AIDS=$<CONFIG:RelWithDebInfo>)
string(REPLACE "." "," _sptd_commas "${PROJECT_VERSION}")
if(WIN32)
  set_source_files_properties(src/game.rc PROPERTIES COMPILE_DEFINITIONS "SPTD_VERSION_COMMAS=${_sptd_commas},0")
  # Built like ordinary release software, as antivirus scanners expect (NOTES.md, Antivirus): a PE checksum, a
  # CodeView record naming the PDB (not shipped) and shadow stack compatible. No /guard:cf here: it would check
  # every indirect call of the recompiled code.
  target_link_options(south_park_td PRIVATE "LINKER:/RELEASE" "LINKER:/DEBUG" "LINKER:/PDBALTPATH:%_PDB%"
                      "LINKER:/CETCOMPAT")
endif()
