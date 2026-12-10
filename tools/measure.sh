#!/bin/bash
# usage: tools/measure.sh [terminal]     (terminal: a command that opens one window; default foot)
# Drives the supersize layout in the nested Hyprland started by tools/nested.sh: opens labelled
# terminals, resizes, splits and moves them, and prints every window's geometry after each step
# (* = focused). Read the output against docs/spec.md.
D=$(cd "$(dirname "$0")/.." && pwd)
export HYPRLAND_INSTANCE_SIGNATURE=$("$D/tools/nested.sh" sig) || exit 1
TERMINAL=${1:-foot}
d() { hyprctl dispatch "$1" 2>&1 | head -1; }
declare -A NAME; ORDER=""
open() { local before=$(hyprctl clients -j | jq -r '.[].address' | sort); d "hl.dsp.exec_cmd(\"$TERMINAL\")" >/dev/null; sleep 0.8; local n=$(comm -13 <(echo "$before") <(hyprctl clients -j | jq -r '.[].address' | sort) | head -1); NAME[$n]=$1; ORDER="$ORDER $n"; }
geo() { local a=$(hyprctl activewindow -j | jq -r .address); for n in $ORDER; do hyprctl clients -j | jq -r --arg n "$n" --arg a "$a" --arg l "${NAME[$n]}" '.[] | select(.address==$n) | "\(if .address==$a then "*" else "" end)\($l)[x\(.at[0]) y\(.at[1]) \(.size[0])x\(.size[1])]"'; done | tr '\n' ' '; echo; }
foc() { for n in $ORDER; do [ "${NAME[$n]}" = "$1" ] && d "hl.dsp.focus({window=\"address:$n\"})" >/dev/null; done; sleep 0.2; }
rs() { hyprctl eval "hl.plugin.supersize.resize($1, $2)" >/dev/null; sleep 0.2; }  # percent of the container
px() { d "hl.dsp.window.resize({x=$1,y=$2,relative=true})" >/dev/null; sleep 0.2; } # pixels
msg() { hyprctl eval "hl.plugin.supersize.msg(\"$1\")" >/dev/null; sleep 0.25; }
step() { printf '%-24s %s\n' "$1:" "$(geo)"; }

for i in 1 2 3 4 5 6 7 8; do [ "$(hyprctl clients -j | jq length)" = 0 ] && break; d 'hl.dsp.window.close()' >/dev/null; sleep 0.3; done
hyprctl monitors -j | jq -r '.[] | "monitor \(.width)x\(.height) scale \(.scale)"'
open A; open B; open C;        step "3 opened (row)"
foc B; rs 3 0;                 step "B +3 %"
px 100 0;                      step "B +100 px"
for i in $(seq 40); do rs 8 0; done; step "B to the maximum"
for i in $(seq 40); do rs -8 0; done; step "B to the minimum"
foc C; msg "split v"; open D;  step "C split v, open D"
rs 0 3;                        step "D +3 % high"
rs 3 0;                        step "D +3 % wide (column)"
msg "move left";               step "D move left"
msg "move up";                 step "D move up"
msg "move down";               step "D move down"
msg "layout toggle";           step "layout toggle"
msg "layout toggle";           step "layout toggle"
d 'hl.dsp.window.close()' >/dev/null; sleep 0.4; step "D closed"
