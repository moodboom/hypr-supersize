#!/bin/bash
# Build hypr-supersize for the installed Hyprland and make it the default tiling layout.
# Run it on the machine itself, as the user, from a copy or clone of this project that stays in
# place (the automatic rebuild after a Hyprland update uses it):
#     ./install.sh            build, install, switch the running session over
#     ./install.sh --no-keys  the same, without the key bindings (config/keys.lua)
#     ./install.sh --off      remove it from the config (the session goes back to its layout)
# Needs: Hyprland with a Lua config (~/.config/hypr/hyprland.lua) and its headers
# (pkg-config hyprland), cmake, ninja, g++. No root. Safe to run again at any time.
set -euo pipefail
SRC=$(cd "$(dirname "$0")" && pwd)
L=~/.local/lib/hypr-supersize
H=~/.config/hypr
MAIN=$H/hyprland.lua
LINE='dofile(os.getenv("HOME") .. "/.config/hypr/supersize.lua") -- supersize layout (hypr-supersize project)'

# hyprctl for the running session, also from ssh or a script with no Hyprland environment
hc() {
  export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
  local s
  for s in ${HYPRLAND_INSTANCE_SIGNATURE:-} $(ls -t "$XDG_RUNTIME_DIR/hypr" 2>/dev/null); do
    if timeout 2 hyprctl -i "$s" version >/dev/null 2>&1; then timeout 5 hyprctl -i "$s" "$@"; return; fi
  done
  return 1
}

[ -f "$MAIN" ] || { echo "no $MAIN: this needs Hyprland with a Lua config"; exit 1; }

if [ "${1:-}" = --off ]; then
  grep -vF "$LINE" "$MAIN" > "$MAIN.tmp" && mv "$MAIN.tmp" "$MAIN"
  rm -f "$H/supersize.lua" "$H/supersize-keys.lua"
  hc reload >/dev/null 2>&1 || true
  echo "supersize removed from the config (files stay in $L)"
  exit 0
fi

for c in Hyprland cmake ninja g++ pkg-config; do command -v $c >/dev/null || { echo "missing: $c"; exit 1; }; done
pkg-config --exists hyprland || { echo "Hyprland headers missing (pkg-config hyprland)"; exit 1; }

cmake -S "$SRC" -B "$SRC/build" -G Ninja >/dev/null
ninja -C "$SRC/build" | grep -v '^\[' || true
[ -f "$SRC/build/hypr-supersize.so" ] || { echo "build failed"; exit 1; }
"$SRC/build/tree_test"

mkdir -p $L
# Every build gets its own file name (by content). Hyprland loads a config plugin only when
# the path changes, so a new build is picked up by a reload (and the old one unloaded), the
# same build is left alone, and a library the running session has mapped is never written to.
NAME=hypr-supersize-$(sha256sum "$SRC/build/hypr-supersize.so" | cut -c1-12).so
[ -f $L/$NAME ] || install -m 755 "$SRC/build/hypr-supersize.so" $L/$NAME
install -m 755 "$SRC/tools/rebuild" $L/rebuild
install -m 755 "$SRC/tools/hypr_session.py" $L/hypr_session.py # session save/restore, optional (README)
echo "$SRC" > $L/source
echo "$NAME" > $L/current.tmp && mv $L/current.tmp $L/current
find $L -maxdepth 1 -name 'hypr-supersize*.so' ! -name "$NAME" -delete

# a new build starts with every workspace in one equal row: carry the arrangements over
KEEP=${XDG_RUNTIME_DIR:-/tmp}/supersize-keep.$$
"$SRC/tools/keep-arrangement" save "$KEEP" || true
hc plugin unload $L/hypr-supersize.so >/dev/null 2>&1 || true # a build loaded by hand (hyprctl plugin load)
if [ "${1:-}" = --no-keys ]; then rm -f "$H/supersize-keys.lua"; else install -m 644 "$SRC/config/keys.lua" "$H/supersize-keys.lua"; fi
install -m 644 "$SRC/config/supersize.lua" "$H/supersize.lua"
grep -qF "$LINE" "$MAIN" || echo "$LINE" >> "$MAIN"

if hc reload >/dev/null 2>&1; then
  sleep 2 # Hyprland loads the plugin after the reload, then reloads once more
  if hc plugin list | grep -q '^Plugin supersize'; then "$SRC/tools/keep-arrangement" restore "$KEEP" || true; echo "installed and loaded; default layout: $(hc getoption general:layout | head -1)"
  else echo "installed, but the running session did not load it: see 'hyprctl configerrors'"; exit 1; fi
else
  echo "installed; Hyprland is not running, it loads at the next start"
fi
