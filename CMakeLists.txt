cmake_minimum_required(VERSION 3.16)
# release version: VERSION in the source root (raised for every release, see CHANGELOG.md)
file(STRINGS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION NGL_VERSION LIMIT_COUNT 1)
project(neogeo_launcher VERSION ${NGL_VERSION} LANGUAGES C CXX)
set_property(DIRECTORY APPEND PROPERTY CMAKE_CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/VERSION)
# no build-machine paths in the binaries (__FILE__ in asserts, debug info)
add_compile_options(-ffile-prefix-map=${CMAKE_SOURCE_DIR}=. -ffile-prefix-map=${CMAKE_BINARY_DIR}=.)
set(CMAKE_C_STANDARD 11)
set(CMAKE_CXX_STANDARD 17)
if(NOT CMAKE_BUILD_TYPE)
  set(CMAKE_BUILD_TYPE Release)
endif()

find_package(PkgConfig REQUIRED)
pkg_check_modules(SDL2 REQUIRED sdl2)
option(NGL_REFERENCE_CPUS "Developer build with CPU interpreters for differential testing" OFF)
option(NGL_GLES3 "Use OpenGL ES 3.0 instead of desktop OpenGL 3.3" OFF)
set(NGL_Z80_GAME_SOURCE "" CACHE FILEPATH "Local tests only: static Z80 table of one cartridge (tools/recomp_z80.py)")

# --- Musashi: m68kops.c/h are generated from m68k_in.c -------------------
set(MUSASHI ${CMAKE_SOURCE_DIR}/third_party/musashi)
# m68kmake runs during the build; when cross-compiling (Windows) a host build of it is passed in
if(CMAKE_CROSSCOMPILING)
  if(NOT NGL_HOST_M68KMAKE)
    message(FATAL_ERROR "cross build: pass -DNGL_HOST_M68KMAKE=<m68kmake built for the build machine>")
  endif()
  get_filename_component(M68KMAKE ${NGL_HOST_M68KMAKE} ABSOLUTE)
  set(M68KMAKE_DEP ${M68KMAKE})
else()
  add_executable(m68kmake ${MUSASHI}/m68kmake.c)
  set(M68KMAKE m68kmake)
  set(M68KMAKE_DEP m68kmake)
endif()
add_custom_command(
  OUTPUT ${CMAKE_BINARY_DIR}/musashi/m68kops.c ${CMAKE_BINARY_DIR}/musashi/m68kops.h
  COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_BINARY_DIR}/musashi
  COMMAND ${M68KMAKE} ${CMAKE_BINARY_DIR}/musashi ${MUSASHI}/m68k_in.c
  DEPENDS ${M68KMAKE_DEP} ${MUSASHI}/m68k_in.c)
if(NGL_REFERENCE_CPUS)
  add_library(musashi STATIC
    ${MUSASHI}/m68kcpu.c ${MUSASHI}/m68kdasm.c ${MUSASHI}/softfloat/softfloat.c
    ${CMAKE_BINARY_DIR}/musashi/m68kops.c ${CMAKE_SOURCE_DIR}/src/musashi_glue_ngl.c)
  target_include_directories(musashi PUBLIC ${MUSASHI} ${CMAKE_BINARY_DIR}/musashi ${CMAKE_SOURCE_DIR}/src)
  target_compile_definitions(musashi PUBLIC MUSASHI_CNF="m68kconf_ngl.h")
  target_compile_options(musashi PRIVATE -w)
endif()

# --- ymfm (YM2610) --------------------------------------------------------
set(YMFM ${CMAKE_SOURCE_DIR}/third_party/ymfm/src)
add_library(ymfm STATIC ${YMFM}/ymfm_opn.cpp ${YMFM}/ymfm_adpcm.cpp ${YMFM}/ymfm_ssg.cpp)
target_include_directories(ymfm PUBLIC ${YMFM})
target_compile_options(ymfm PRIVATE -w)

# --- libchdr (read CHD images directly) ------------------------------------
set(BUILD_SHARED_LIBS OFF CACHE BOOL "" FORCE)
set(CHDR_WANT_TESTS OFF CACHE BOOL "" FORCE)
set(CHDR_WANT_RAW_DATA_SECTOR ON CACHE BOOL "" FORCE)
# ZIP reader for cartridge sets (MAME/FBNeo) from the same miniz
set(MINIZ_ARCHIVE_APIS ON CACHE BOOL "" FORCE)
set(MINIZ_STDIO ON CACHE BOOL "" FORCE)
# compression for save states
set(MINIZ_DEFLATE_APIS ON CACHE BOOL "" FORCE)
add_subdirectory(third_party/libchdr EXCLUDE_FROM_ALL)

# --- LZMA SDK 7z decoder (public domain): cartridge sets packed as .7z -------
set(LZMA7Z ${CMAKE_SOURCE_DIR}/third_party/lzma)
# GekkoNet (rollback for online play, BSD-2-Clause; bundles zpp_bits, MIT), without its asio UDP adapter: the
# launcher brings its own socket (src/netplay.c)
file(GLOB GEKKONET_SRC ${CMAKE_SOURCE_DIR}/third_party/gekkonet/src/*.cpp)
add_library(gekkonet STATIC ${GEKKONET_SRC})
set_target_properties(gekkonet PROPERTIES CXX_STANDARD 20 CXX_STANDARD_REQUIRED ON CXX_EXTENSIONS ON
                      CXX_SCAN_FOR_MODULES OFF)
target_include_directories(gekkonet PUBLIC ${CMAKE_SOURCE_DIR}/third_party/gekkonet/include
                           PRIVATE ${CMAKE_SOURCE_DIR}/third_party/gekkonet/include/private
                                   ${CMAKE_SOURCE_DIR}/third_party/gekkonet/thirdparty)
target_compile_definitions(gekkonet PUBLIC GEKKONET_STATIC GEKKONET_NO_ASIO)
target_compile_options(gekkonet PRIVATE -w)
if(WIN32)
  target_link_libraries(gekkonet PUBLIC ws2_32)
endif()

# libjuice (ICE/STUN for online play without port forwarding, MPL-2.0), static, without its server part
file(GLOB LIBJUICE_SRC ${CMAKE_SOURCE_DIR}/third_party/libjuice/src/*.c)
add_library(juice STATIC ${LIBJUICE_SRC})
target_include_directories(juice PUBLIC ${CMAKE_SOURCE_DIR}/third_party/libjuice/include
                           PRIVATE ${CMAKE_SOURCE_DIR}/third_party/libjuice/include/juice)
target_compile_definitions(juice PUBLIC JUICE_STATIC PRIVATE NO_SERVER USE_NETTLE=0 RELEASE=1)
target_compile_options(juice PRIVATE -w)
if(WIN32)
  target_compile_definitions(juice PRIVATE WIN32_LEAN_AND_MEAN NOMINMAX)
  target_link_libraries(juice PUBLIC ws2_32 bcrypt)
else()
  find_package(Threads REQUIRED)
  target_link_libraries(juice PUBLIC Threads::Threads)
endif()

add_library(lzma7z STATIC ${LZMA7Z}/7zAlloc.c ${LZMA7Z}/7zArcIn.c ${LZMA7Z}/7zBuf.c ${LZMA7Z}/7zBuf2.c
  ${LZMA7Z}/7zCrc.c ${LZMA7Z}/7zCrcOpt.c ${LZMA7Z}/7zDec.c ${LZMA7Z}/7zStream.c ${LZMA7Z}/Bcj2.c ${LZMA7Z}/Bra.c
  ${LZMA7Z}/Bra86.c ${LZMA7Z}/BraIA64.c ${LZMA7Z}/CpuArch.c ${LZMA7Z}/Delta.c ${LZMA7Z}/Lzma2Dec.c
  ${LZMA7Z}/LzmaDec.c ${LZMA7Z}/Ppmd7.c ${LZMA7Z}/Ppmd7Dec.c)
target_include_directories(lzma7z PUBLIC ${LZMA7Z})
target_compile_definitions(lzma7z PUBLIC Z7_PPMD_SUPPORT Z7_EXTRACT_ONLY)
target_compile_options(lzma7z PRIVATE -w)

# --- Dear ImGui (MIT): library frontend --------------------------------------
set(IMGUI ${CMAKE_SOURCE_DIR}/third_party/imgui)
add_library(imgui STATIC ${IMGUI}/imgui.cpp ${IMGUI}/imgui_draw.cpp ${IMGUI}/imgui_tables.cpp
  ${IMGUI}/imgui_widgets.cpp ${IMGUI}/backends/imgui_impl_sdl2.cpp ${IMGUI}/backends/imgui_impl_sdlrenderer2.cpp
  ${IMGUI}/backends/imgui_impl_opengl3.cpp)
target_include_directories(imgui PUBLIC ${IMGUI} ${IMGUI}/backends ${SDL2_INCLUDE_DIRS})
target_compile_options(imgui PRIVATE -w)
if(NGL_GLES3)
  target_compile_definitions(imgui PUBLIC IMGUI_IMPL_OPENGL_ES3)
endif()

# --- Port ------------------------------------------------------------------
add_executable(neogeo-launcher
  src/main.c src/netplay.c src/rewind.c src/bus68k.c src/hle_bios.c src/video.c src/disc.c src/archive.c src/cart.c src/cart_prot.c src/sound.cpp
  src/recomp_rt.c src/savestate.c src/gui.cpp src/datfile.cpp src/settings.cpp src/neoui.cpp src/controls_ui.cpp src/present.cpp src/fullscreen.cpp
  src/platform.c third_party/neogeorecomp/src/cpu.c)
target_compile_definitions(neogeo-launcher PRIVATE NGL_VERSION="${NGL_VERSION}")
if(NGL_GLES3)
  target_compile_definitions(neogeo-launcher PRIVATE NGL_GLES3)
endif()
# Every Z80 encoding as native code, generated from the reference core (chips z80.h).
find_package(Python3 REQUIRED COMPONENTS Interpreter)
set(NGL_Z80_GENERIC ${CMAKE_BINARY_DIR}/z80_generic.inc)
add_custom_command(OUTPUT ${NGL_Z80_GENERIC}
  COMMAND ${Python3_EXECUTABLE} -IB ${CMAKE_SOURCE_DIR}/tools/recomp_z80.py --generic ${NGL_Z80_GENERIC}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/recomp_z80.py ${CMAKE_SOURCE_DIR}/third_party/chips/chips/z80.h
  COMMENT "Generating the Z80 encodings" VERBATIM)
set_source_files_properties(src/sound.cpp PROPERTIES OBJECT_DEPENDS ${NGL_Z80_GENERIC})
target_sources(neogeo-launcher PRIVATE ${NGL_Z80_GENERIC})
target_compile_definitions(neogeo-launcher PRIVATE NGL_Z80_AOT_SOURCE="${NGL_Z80_GENERIC}")
target_sources(neogeo-launcher PRIVATE src/z80_game.c)
if(NGL_Z80_GAME_SOURCE)
  get_filename_component(NGL_Z80_GAME_SOURCE "${NGL_Z80_GAME_SOURCE}" ABSOLUTE)
  set_property(SOURCE src/z80_game.c APPEND PROPERTY COMPILE_DEFINITIONS NGL_Z80_GAME_SOURCE="${NGL_Z80_GAME_SOURCE}")
  set_property(SOURCE src/z80_game.c APPEND PROPERTY OBJECT_DEPENDS ${NGL_Z80_GAME_SOURCE})
endif()
if(NOT NGL_REFERENCE_CPUS)
  target_compile_definitions(neogeo-launcher PRIVATE NGL_AOT_ONLY_68K NGL_AOT_ONLY_Z80)
else()
  target_link_libraries(neogeo-launcher PRIVATE musashi)
endif()
find_package(OpenGL REQUIRED)
target_include_directories(neogeo-launcher PRIVATE src src/rt third_party/librashader ${CMAKE_SOURCE_DIR}/third_party/libchdr/deps/miniz-3.1.2 third_party/neogeorecomp/include third_party/dr_libs ${SDL2_INCLUDE_DIRS} ${CMAKE_SOURCE_DIR}/third_party/chips/chips)
if(WIN32)
  # no console window; UTF-8 code page and icon from the resource file; runtime DLLs of MinGW linked in
  target_sources(neogeo-launcher PRIVATE packaging/windows/neogeo-launcher.rc)
  find_library(NGL_SDL2_IMPLIB NAMES libSDL2.dll.a REQUIRED)       # import library: SDL2.dll ships next to the .exe
  target_link_libraries(neogeo-launcher PRIVATE gekkonet juice ymfm chdr-static miniz lzma7z imgui OpenGL::GL ${NGL_SDL2_IMPLIB} winmm)
  target_link_options(neogeo-launcher PRIVATE -mwindows -static)   # only SDL2.dll and system DLLs stay dynamic
else()
  target_link_libraries(neogeo-launcher PRIVATE gekkonet juice ymfm chdr-static miniz lzma7z imgui OpenGL::GL ${CMAKE_DL_LIBS} ${SDL2_LIBRARIES} m)
endif()
target_compile_options(neogeo-launcher PRIVATE -Wall -Wno-unused-function)
# Generated game libraries access runtime symbols (ng_cpu, bus_read*, ...)
set_target_properties(neogeo-launcher PROPERTIES ENABLE_EXPORTS ON)
# installed: bundled libraries (AppImage) in ../lib
set_target_properties(neogeo-launcher PROPERTIES INSTALL_RPATH "\$ORIGIN/../lib")

# --- Static recompiler (68k -> C), based on neogeorecomp (MIT) ----
set(NGR ${CMAKE_SOURCE_DIR}/third_party/neogeorecomp)
# Only the timings are needed by the emitter. Never link the opcode handlers into the translator.
set(NGL_CYCLES ${CMAKE_BINARY_DIR}/m68k_cycles.inc)
add_custom_command(OUTPUT ${NGL_CYCLES}
  COMMAND ${Python3_EXECUTABLE} -IB ${CMAKE_SOURCE_DIR}/tools/m68k_cycles.py
          ${CMAKE_BINARY_DIR}/musashi/m68kops.c ${NGL_CYCLES}
  DEPENDS ${CMAKE_SOURCE_DIR}/tools/m68k_cycles.py ${CMAKE_BINARY_DIR}/musashi/m68kops.c
  VERBATIM)
add_executable(m68krecomp
  ${NGR}/tools/m68krecomp/main.c ${NGR}/tools/m68krecomp/decode.c
  ${NGR}/tools/m68krecomp/emit.c ${NGR}/tools/m68krecomp/recomp.c
  ${NGR}/src/romload.c ${NGL_CYCLES})
target_include_directories(m68krecomp PRIVATE ${MUSASHI} ${CMAKE_BINARY_DIR} ${NGR}/include ${NGR}/src ${NGR}/tools/m68krecomp
                           ${CMAKE_SOURCE_DIR}/src)
target_link_libraries(m68krecomp PRIVATE m)
if(WIN32)
  target_link_options(m68krecomp PRIVATE -static)
endif()
target_compile_options(m68krecomp PRIVATE -w)

# --- Install (also the layout of an AppImage's usr/) -------------------------
# The background translation needs, besides python3 and a C compiler on the system: m68krecomp, the
# script and the runtime headers that generated code includes.
install(TARGETS neogeo-launcher m68krecomp RUNTIME DESTINATION bin)
set(NGL_SHARE share/neogeo-launcher)
install(DIRECTORY third_party/shaders/ DESTINATION ${NGL_SHARE}/shaders)
install(FILES third_party/fonts/PressStart2P-Regular.ttf third_party/fonts/OFL.txt DESTINATION ${NGL_SHARE}/fonts)
install(PROGRAMS tools/recomp_ngcd.py tools/recomp_z80.py tools/update_launcher.py DESTINATION ${NGL_SHARE}/tools)
install(FILES src/recomp_rt.h src/z80_game.h DESTINATION ${NGL_SHARE}/src)
install(DIRECTORY src/rt/ DESTINATION ${NGL_SHARE}/src/rt)
install(DIRECTORY third_party/neogeorecomp/include/ DESTINATION ${NGL_SHARE}/third_party/neogeorecomp/include)
if(EXISTS ${CMAKE_SOURCE_DIR}/build/deps/librashader/librashader.so)
  install(FILES build/deps/librashader/librashader.so DESTINATION lib/neogeo-launcher)
endif()
