#!/bin/bash
# usage: tools/nested.sh start | stop | sig
# Runs a nested Hyprland (a window in your running Wayland session) that loads the freshly built
# plugin (build/hypr-supersize.so) through config/supersize.lua, with the default keys. A plugin
# crash in there does not touch the real session: try every new build here first.
#   NOPLUGIN=1 tools/nested.sh start   without the plugin (plain dwindle)
#   BROKEN=1   tools/nested.sh start   with a file that is not a plugin: must fall back to dwindle
# State: build/nested/ (hyprland.lua, log, pid, sig). "sig" prints the instance signature, for
#   HYPRLAND_INSTANCE_SIGNATURE=$(tools/nested.sh sig) hyprctl ...
D=$(cd "$(dirname "$0")/.." && pwd); N=$D/build/nested
export XDG_RUNTIME_DIR=${XDG_RUNTIME_DIR:-/run/user/$(id -u)}
running() { [ -f $N/pid ] && kill -0 "$(cat $N/pid)" 2>/dev/null; }

case "${1:-}" in
sig)
  running || { echo "nested Hyprland is not running" >&2; exit 1; }
  cat $N/sig ;;
stop)
  if running; then kill "$(cat $N/pid)"; sleep 0.5; running && kill -9 "$(cat $N/pid)"; echo stopped; else echo "not running"; fi
  # A killed Hyprland leaves its runtime directory behind, and tools that pick the newest
  # instance would pick the dead one. Remove the nested one's.
  [ -f $N/sig ] && rm -rf "$XDG_RUNTIME_DIR/hypr/$(cat $N/sig)"
  rm -f $N/pid $N/sig ;;
start)
  if running; then echo "nested already running, sig=$(cat $N/sig)"; exit 0; fi
  [ -f $D/build/hypr-supersize.so ] || { echo "no build: cmake -S . -B build -G Ninja && ninja -C build"; exit 1; }
  mkdir -p $N
  export SUPERSIZE_PLUGIN=$D/build/hypr-supersize.so SUPERSIZE_KEYS=$D/config/keys.lua
  LINE="dofile(\"$D/config/supersize.lua\")"
  [ -n "${NOPLUGIN:-}" ] && LINE=""
  [ -n "${BROKEN:-}" ] && { echo garbage > $N/broken.so; export SUPERSIZE_PLUGIN=$N/broken.so; }
  cat > $N/hyprland.lua <<EOF
hl.monitor({ output = "", mode = "preferred", position = "auto", scale = 1 })
hl.config({
  general = { layout = "dwindle", gaps_in = 6, gaps_out = 0, border_size = 4 },
  animations = { enabled = false },
})
$LINE
EOF
  before=$(ls $XDG_RUNTIME_DIR/hypr 2>/dev/null | sort)
  WAYLAND_DISPLAY=${WAYLAND_DISPLAY:-$(ls $XDG_RUNTIME_DIR | grep -m1 '^wayland-[0-9]*$')} setsid nohup Hyprland -c $N/hyprland.lua > $N/log 2>&1 < /dev/null &
  echo $! > $N/pid
  sig=""
  for i in 1 2 3 4 5 6 7 8 9 10; do
    sleep 0.5
    sig=$(comm -13 <(echo "$before") <(ls $XDG_RUNTIME_DIR/hypr | sort) | head -1)
    [ -n "$sig" ] && hyprctl -i "$sig" version >/dev/null 2>&1 && break
  done
  [ -z "$sig" ] && { echo "nested did not start"; tail -5 $N/log; exit 1; }
  echo "$sig" > $N/sig
  sleep 1 # the plugin loads after the config is read, then the config is read again
  echo "nested started, sig=$sig"
  hyprctl -i "$sig" plugin list 2>&1 | grep '^Plugin' || echo "no plugin loaded"
  echo "layout: $(hyprctl -i "$sig" getoption general:layout 2>&1 | head -1)" ;;
*) sed -n '2,10p' "$0"; exit 1 ;;
esac
