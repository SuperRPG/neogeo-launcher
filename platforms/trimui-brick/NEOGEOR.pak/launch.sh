#!/bin/sh
# NEOGEOR.pak: Neo Geo static recomps (vornoff/neogeo-launcher v0.20.1) on Trimui Brick (NextUI, tg5040).
# Roms/Neo Geo Recomp (NEOGEOR)/<Game Name>.ngl contains "<rom.zip> <game-id>".
# Precompiled game.so libraries live in recomp/<game-id>/game.so; saves & settings go to Saves/NEOGEOR/.
# In-game menu (Save/Load/Settings/Quit): Menu button or Select+Start.

PAK_DIR="$(dirname "$0")"
PAK_NAME="$(basename "$PAK_DIR" .pak)"

mkdir -p "$LOGS_PATH"
exec >"$LOGS_PATH/$PAK_NAME.txt" 2>&1
echo "$0" "$*"

say() {
    echo "$1"
    if command -v minui-presenter >/dev/null 2>&1; then
        minui-presenter --message "$1" --timeout 5
    fi
}

ENTRY="$1"
[ -f "$ENTRY" ] || { say "NEOGEOR: no game file given"; exit 1; }
read -r ROM GAME_ID < "$ENTRY"
ROM="$(printf '%s' "$ROM" | tr -d '\r\n')"
GAME_ID="$(printf '%s' "$GAME_ID" | tr -d '\r\n')"
BIN="$PAK_DIR/bin/neogeo-launcher"
ROM_PATH="$PAK_DIR/roms/$ROM"
LIB_PATH="$PAK_DIR/recomp/$GAME_ID/game.so"

[ -f "$BIN" ] || { say "NEOGEOR: neogeo-launcher missing in $PAK_DIR/bin"; exit 1; }
[ -f "$ROM_PATH" ] || { say "NEOGEOR: ROM missing: $ROM"; exit 1; }
[ -f "$LIB_PATH" ] || { say "NEOGEOR: game.so missing for $GAME_ID"; exit 1; }
chmod +x "$BIN" 2>/dev/null

SAVE_DIR="$SAVES_PATH/$PAK_NAME"
mkdir -p "$SAVE_DIR" "$SAVE_DIR/.config/neogeo-launcher" "$SAVE_DIR/.local/share/neogeo-launcher"
export HOME="$SAVE_DIR"
export XDG_CONFIG_HOME="$SAVE_DIR/.config"
export XDG_DATA_HOME="$SAVE_DIR/.local/share"
export XDG_CACHE_HOME="$PAK_DIR/cache"
[ -f "$USERDATA_PATH/.asoundrc" ] && cp -f "$USERDATA_PATH/.asoundrc" "$HOME/.asoundrc"

# Default settings on first run: MVS arcade mode, sharp nearest pixels, 4:3 fit, no rewind
CFG="$XDG_CONFIG_HOME/neogeo-launcher/launcher.ini"
if [ ! -f "$CFG" ]; then
    cat > "$CFG" <<'CFG_EOF'
fullscreen=1
mvs=1
free_play=1
smooth=0
aspect=0
scale_mode=0
frame_rate=1
rewind=0
run_ahead=0
menu_combo=0
CFG_EOF
fi

# Lock CPU to 2.0 GHz performance mode during gameplay, restore auto on exit
GOV="/mnt/SDCARD/.system/tg5040/bin/governor.sh"
if [ -x "$GOV" ]; then
    "$GOV" performance
fi

export LD_LIBRARY_PATH="$PAK_DIR/lib:/usr/trimui/lib:/usr/lib:$LD_LIBRARY_PATH"
export SDL_VIDEO_DRIVER=offscreen
export SDL_OFFSCREEN_FBDEV=/dev/fb0
export SDL_AUDIO_DRIVER=alsa

cd "$PAK_DIR" || exit 1
"$BIN" "$ROM_PATH" --recomp "$LIB_PATH" --no-auto-recomp --fullscreen --save-dir "$SAVE_DIR"
RC=$?

if [ -x "$GOV" ]; then
    "$GOV" auto
fi

echo "$ROM exited with $RC"
# Exit code 10 = NGL_EXIT_QUIT_ALL (clean quit from in-game menu)
if [ "$RC" -ne 0 ] && [ "$RC" -ne 10 ]; then
    say "NEOGEOR: $ROM stopped ($RC), see Logs/$PAK_NAME.txt"
fi
exit 0
