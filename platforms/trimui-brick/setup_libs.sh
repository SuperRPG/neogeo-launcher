#!/bin/sh
# Builds the Trimui Brick libraries for neogeo-launcher: patched SDL3 3.4.16 (shared, installed in NEOGEOR.pak/lib)
# and sdl2-compat (shared libSDL2-2.0.so.0, also in the pak), cross-compiled with zig. neogeo-launcher uses the SDL2
# API; sdl2-compat maps SDL2 calls to SDL3 and loads libSDL3.so.0 at run time.
#
# Usage: platforms/trimui-brick/setup_libs.sh <SDL3-3.4.16 source dir>
#   The SDL3 source is copied and patched with sdl3-offscreen-fbdev.txt; the original is not changed.
# Environment:
#   ZIG           zig binary (default: zig on PATH; 0.17 tested)
#   BRICK_PREFIX  where the libraries are installed (default: platforms/trimui-brick/prefix)
#   WORK          build folder (default: platforms/trimui-brick/build)
#   SDL2_COMPAT_REV  sdl2-compat commit (default: 866484e4663eac0cff1936abf050deb0b84d6d31)
set -e
SDL_SRC=${1:?SDL3-3.4.16 source directory}
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
export ZIG=${ZIG:-zig}
PREFIX=${BRICK_PREFIX:-$HERE/prefix}
WORK=${WORK:-$HERE/build}
REV=${SDL2_COMPAT_REV:-866484e4663eac0cff1936abf050deb0b84d6d31}
command -v "$ZIG" >/dev/null 2>&1 || [ -x "$ZIG" ] || { echo "zig not found (set ZIG=/path/to/zig)" >&2; exit 1; }
mkdir -p "$PREFIX" "$WORK" "$PREFIX/lib/pkgconfig"

# 1. SDL3 3.4.16 + the offscreen/fbdev EGL patch, as a shared library
rm -rf "$WORK/sdl3src" && cp -R "$SDL_SRC" "$WORK/sdl3src" && (cd "$WORK/sdl3src" && patch -p1 < "$HERE/sdl3-offscreen-fbdev.txt")
cmake -S "$WORK/sdl3src" -B "$WORK/sdl3-shared-build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$HERE/brick.cmake" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" \
  -DSDL_SHARED=ON -DSDL_STATIC=OFF -DSDL_UNIX_CONSOLE_BUILD=ON -DSDL_ALSA=ON -DSDL_ALSA_SHARED=ON -DSDL_OPENGLES=ON -DSDL_OFFSCREEN=ON \
  -DSDL_X11=OFF -DSDL_WAYLAND=OFF -DSDL_KMSDRM=OFF -DSDL_VULKAN=OFF -DSDL_OPENGL=OFF -DSDL_LIBUDEV=OFF \
  -DSDL_PULSEAUDIO=OFF -DSDL_PIPEWIRE=OFF -DSDL_JACK=OFF -DSDL_SNDIO=OFF -DSDL_TESTS=OFF -DSDL_EXAMPLES=OFF
cmake --build "$WORK/sdl3-shared-build" && cmake --install "$WORK/sdl3-shared-build"

# 2. sdl2-compat, shared libSDL2-2.0.so.0
if [ ! -d "$WORK/deps/sdl2-compat" ]; then
  mkdir -p "$WORK/deps" && git clone -q https://github.com/libsdl-org/sdl2-compat "$WORK/deps/sdl2-compat"
fi
git -C "$WORK/deps/sdl2-compat" checkout -q "$REV"
export BRICK_SYSROOT="$PREFIX"   # (so sdl2-compat finds the SDL3 headers installed above)
cmake -S "$WORK/deps/sdl2-compat" -B "$WORK/sdl2c-build" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$HERE/brick.cmake" -DCMAKE_BUILD_TYPE=Release -DCMAKE_INSTALL_PREFIX="$PREFIX" \
  -DCMAKE_PREFIX_PATH="$PREFIX" -DCMAKE_C_FLAGS=-Wno-date-time -DSDL2COMPAT_STATIC=OFF -DSDL2COMPAT_X11=OFF -DSDL2COMPAT_TESTS=OFF
cmake --build "$WORK/sdl2c-build" && cmake --install "$WORK/sdl2c-build"

# 3. pkg-config file "sdl2" for the launcher's CMake (pkg_check_modules(SDL2 sdl2))
SDL2VER=$(sed -n 's/^Version: //p' "$PREFIX/lib/pkgconfig/sdl2-compat.pc" 2>/dev/null)
{
  echo "prefix=$PREFIX"
  echo 'libdir=${prefix}/lib'
  echo 'includedir=${prefix}/include'
  echo
  echo 'Name: sdl2'
  echo 'Description: sdl2-compat (SDL2 API on top of SDL3) for the Trimui Brick'
  echo "Version: ${SDL2VER:-2.32.0}"
  echo 'Libs: -L${libdir} -lSDL2'
  echo 'Cflags: -I${includedir} -I${includedir}/SDL2 -D_GNU_SOURCE=1 -D_REENTRANT'
} > "$PREFIX/lib/pkgconfig/sdl2.pc"
ls -l "$PREFIX/lib"
