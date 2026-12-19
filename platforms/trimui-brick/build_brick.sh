#!/bin/sh
# Cross-builds neogeo-launcher for the Trimui Brick (NextUI, tg5040): aarch64, glibc 2.33, Cortex-A53,
# with the OpenGL ES 3.0 backend and the Brick performance changes (-DNGL_GLES3=ON).
#
# Needs the patched SDL3 and sdl2-compat from setup_libs.sh in BRICK_PREFIX (default: platforms/trimui-brick/prefix).
# Environment: BRICK_PREFIX, WORK (default: platforms/trimui-brick/build), ZIG (default: zig),
#              HOST_BUILD (a host build dir with m68kmake; default: built here with the host compiler),
#              STRIP (llvm-strip, aarch64-linux-gnu-strip, or none)
set -e
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
R=$(CDPATH= cd -- "$HERE/../.." && pwd)
PREFIX=${BRICK_PREFIX:-$HERE/prefix}
WORK=${WORK:-$HERE/build}
export ZIG=${ZIG:-zig}
OUT=$WORK/launcher
PAK=$HERE/NEOGEOR.pak

# m68kmake must run on the build machine (it generates the Musashi opcode tables)
if [ -z "${HOST_BUILD:-}" ]; then
  HOST_BUILD=$WORK/host
  cmake -S "$R" -B "$HOST_BUILD" -DCMAKE_BUILD_TYPE=Release > /dev/null && cmake --build "$HOST_BUILD" --target m68kmake > /dev/null
fi
[ -x "$HOST_BUILD/m68kmake" ] || { echo "host m68kmake missing in $HOST_BUILD" >&2; exit 1; }
[ -f "$PREFIX/lib/libSDL2-2.0.so.0" ] && [ -f "$PREFIX/lib/libSDL3.so.0" ] || { echo "Brick SDL libraries missing in $PREFIX (run platforms/trimui-brick/setup_libs.sh first)" >&2; exit 1; }

# link-time stand-in for the Brick's libGLESv2.so.2 (not shipped; the Brick has the real one)
mkdir -p "$WORK/gles-stub"
"$HERE/toolchain/cc" -shared -fPIC -Wl,-soname,libGLESv2.so.2 -o "$WORK/gles-stub/libGLESv2.so" "$HERE/gles-stub/glesv2_stub.c"

PKG_CONFIG_LIBDIR="$PREFIX/lib/pkgconfig" PKG_CONFIG_PATH="$PREFIX/lib/pkgconfig" \
cmake -S "$R" -B "$OUT" -G Ninja -DCMAKE_TOOLCHAIN_FILE="$HERE/brick.cmake" -DCMAKE_BUILD_TYPE=Release \
  -DNGL_GLES3=ON -DNGL_HOST_M68KMAKE="$HOST_BUILD/m68kmake" -DOPENGL_INCLUDE_DIR="$HERE/gles-inc" -DCMAKE_C_FLAGS="-I$HERE/gles-inc" -DCMAKE_CXX_FLAGS="-I$HERE/gles-inc" -DOPENGL_gl_LIBRARY="$WORK/gles-stub/libGLESv2.so" \
  -DCMAKE_BUILD_RPATH= -DCMAKE_SKIP_RPATH=ON -DCMAKE_EXE_LINKER_FLAGS="-L$PREFIX/lib"
cmake --build "$OUT" --target neogeo-launcher

mkdir -p "$PAK/bin" "$PAK/lib"
if [ -z "${STRIP:-}" ]; then
  for s in llvm-strip aarch64-linux-gnu-strip; do command -v "$s" >/dev/null 2>&1 && { STRIP=$s; break; }; done
fi
SDL2=$(readlink -f "$PREFIX/lib/libSDL2-2.0.so.0"); SDL3=$(readlink -f "$PREFIX/lib/libSDL3.so.0")
if [ -n "${STRIP:-}" ]; then
  "$STRIP" -o "$PAK/bin/neogeo-launcher" "$OUT/neogeo-launcher"; "$STRIP" -o "$PAK/lib/libSDL2-2.0.so.0" "$SDL2"; "$STRIP" -o "$PAK/lib/libSDL3.so.0" "$SDL3"
else
  cp "$OUT/neogeo-launcher" "$PAK/bin/neogeo-launcher"; cp "$SDL2" "$PAK/lib/libSDL2-2.0.so.0"; cp "$SDL3" "$PAK/lib/libSDL3.so.0"
fi
chmod +x "$PAK/bin/neogeo-launcher" "$PAK/launch.sh"
mkdir -p "$PAK/bin/fonts" && cp "$R/third_party/fonts/PressStart2P-Regular.ttf" "$PAK/bin/fonts/"
echo "built: $PAK/bin/neogeo-launcher, $PAK/lib/libSDL2-2.0.so.0, $PAK/lib/libSDL3.so.0"
RE=$(command -v llvm-readelf || command -v readelf || true)
if [ -n "$RE" ]; then
  for f in bin/neogeo-launcher lib/libSDL2-2.0.so.0 lib/libSDL3.so.0; do echo "$f:"; "$RE" -d "$PAK/$f" | grep -E 'NEEDED|RPATH|RUNPATH' || true; "$RE" -V "$PAK/$f" | grep -oE 'GLIBC_[0-9.]+' | sort -uV | tail -1 || true; done
fi
