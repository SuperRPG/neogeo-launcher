#!/bin/sh
# Precompiles one Neo Geo cartridge game for the Trimui Brick and adds it to NEOGEOR.pak.
#
# tools/recomp_ngcd.py translates the game's 68000 program to C (with the host tools m68krecomp and
# neogeo-launcher) and compiles that C with "cc". Here "cc" is the zig cross compiler for the Brick, so the
# result is an ARM64 game.so. The generated C and game.so are game code made from YOUR ROM: keep them local,
# never commit them.
#
# Usage: platforms/trimui-brick/recomp_game.sh <host build dir> <your game>.zip ["Menu name"]
#   <host build dir>: a normal (x86_64 Linux) build of this project containing neogeo-launcher and m68krecomp
#   "Menu name": name of the NextUI menu entry (default: the zip's file name)
# Output: NEOGEOR.pak/roms/<game>.zip, NEOGEOR.pak/recomp/<game-id>/game.so,
#         "Roms/Neo Geo Recomp (NEOGEOR)/<Menu name>.ngl"
# Environment: WORK (default: platforms/trimui-brick/build), JOBS (parallel compiler jobs, default 4), ZIG
set -e
HERE=$(CDPATH= cd -- "$(dirname -- "$0")" && pwd)
R=$(CDPATH= cd -- "$HERE/../.." && pwd)
HOST=${1:?host build dir (with neogeo-launcher and m68krecomp)}
ROM=${2:?your game zip (MAME/FBNeo set)}
HOST=$(CDPATH= cd -- "$HOST" && pwd)
ROM=$(CDPATH= cd -- "$(dirname -- "$ROM")" && pwd)/$(basename -- "$ROM")
BASE=$(basename -- "$ROM"); BASE=${BASE%.*}
NAME=${3:-$BASE}
WORK=${WORK:-$HERE/build}
JOBS=${JOBS:-4}
PAK=$HERE/NEOGEOR.pak
[ -x "$HOST/neogeo-launcher" ] && [ -x "$HOST/m68krecomp" ] || { echo "neogeo-launcher or m68krecomp missing in $HOST" >&2; exit 1; }

ID=$("$HOST/neogeo-launcher" "$ROM" --print-id | tr -d '\r\n')
[ -n "$ID" ] || { echo "could not read the game id of $ROM" >&2; exit 1; }
echo "game id: $ID"

mkdir -p "$WORK/recomp"
PATH="$HERE/toolchain:$PATH" NGL_BIN_DIR="$HOST" \
  python3 "$R/tools/recomp_ngcd.py" --media-only --jobs "$JOBS" --work "$WORK/recomp/$BASE" "$ROM"

SO="$WORK/recomp/$BASE/game.so"
[ -s "$SO" ] || { echo "no $SO" >&2; exit 1; }
readelf -h "$SO" 2>/dev/null | grep -q AArch64 || { echo "$SO is not an ARM64 library (is the zig toolchain first on PATH?)" >&2; exit 1; }
rm -rf "$WORK/recomp/$BASE/gen" "$WORK/recomp/$BASE/prg"

mkdir -p "$PAK/roms" "$PAK/recomp/$ID" "$HERE/Roms/Neo Geo Recomp (NEOGEOR)"
cp "$ROM" "$PAK/roms/$(basename -- "$ROM")"
cp "$SO" "$PAK/recomp/$ID/game.so"
printf '%s %s\n' "$(basename -- "$ROM")" "$ID" > "$HERE/Roms/Neo Geo Recomp (NEOGEOR)/$NAME.ngl"
echo "added: $PAK/roms/$(basename -- "$ROM"), $PAK/recomp/$ID/game.so, Roms/Neo Geo Recomp (NEOGEOR)/$NAME.ngl"
