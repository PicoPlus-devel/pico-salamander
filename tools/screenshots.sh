#!/usr/bin/env bash
# Makes the screenshots of the README (docs/screenshots/*.png) from your own
# ROM sets with the host harness:
#
#   hosttest/build.sh
#   tools/screenshots.sh <romroot>      # the folder with SALAMAND, LIFEFRCE, NEMESIS, ...
#
# Each game is run with scripted input: in Salamander and Lifeforce a coin at
# frame 600, the start button at 700 and a scripted player from frame 760
# (Salamander) or 860 (Lifeforce), who lives long enough to reach the organic
# walls of the first stage. The title is taken at frame 560, before the coin.
# Salamander's tutorial is taken from a second run without input, in which the
# attract mode shows it after the high score table. The other games are run
# the same way, with the coin and start later in the games that begin with a
# countdown, and their titles come from a run without input.
set -euo pipefail
cd "$(dirname "$0")/.."
ROMROOT=${1:?usage: tools/screenshots.sh <romroot>}
OUT=$(mktemp -d)
trap 'rm -rf "$OUT"' EXIT
mkdir -p docs/screenshots
run() { # <set> <frames> <dir> [options]
  local set=$1 frames=$2 dir=$3
  shift 3
  ./hosttest/sal_host "$ROMROOT" "$set" "$frames" 20 "$OUT/$dir" "$@" > /dev/null 2>&1
}
shot() { # <dir> <frame> <name>
  local f
  f=$(printf '%s/%s/frame_%05d' "$OUT" "$1" "$2")
  python3 hosttest/ppm2png.py "$f.ppm" > /dev/null
  mv "$f.png" "docs/screenshots/$3.png"
}
if run salamand 1761 sal --coin 600 --start 700 --play 760; then
  shot sal 560 salamand-title
  shot sal 1760 salamand-stage1
  run salamand 2101 sal-attract
  shot sal-attract 2100 salamand-tutorial
  echo "docs/screenshots/salamand-*.png written"
else
  echo "salamand: no complete set under $ROMROOT, skipped"
fi
if run lifefrce 1761 lf --variant 1 --coin 600 --start 700 --play 860; then # Japan
  shot lf 560 lifefrce-title
  shot lf 1460 lifefrce-stage1
  shot lf 1760 lifefrce-stage1b
  echo "docs/screenshots/lifefrce-*.png written"
else
  echo "lifefrce: no complete set under $ROMROOT, skipped"
fi
# The other games: the title from a run without input, the stage from one with
# a scripted player. <set> <title frame> <stage frame> <stage options...>
other() {
  local set=$1 title=$2 stage=$3 opts=()
  shift 3
  [ "$set" = twinbee ] && opts=(--upright) # made for a monitor on its side
  if run "$set" "$((title + 1))" "$set-t" ${opts[@]+"${opts[@]}"}; then
    shot "$set-t" "$title" "$set-title"
    run "$set" "$((stage + 1))" "$set-s" ${opts[@]+"${opts[@]}"} "$@"
    shot "$set-s" "$stage" "$set-stage1"
    echo "docs/screenshots/$set-*.png written"
  else
    echo "$set: no complete set under $ROMROOT, skipped"
  fi
}
other nemesis 960 4160 --coin 700 --start 800 --play 1000 --dsw1 0x58
other gradius 1560 4300 --coin 1500 --start 1600 --play 1800 --dsw1 0x50
other twinbee 1920 3300 --coin 1500 --start 1600 --play 1750
# Galactic Warriors first asks for a robot and the initials: button 1
other gwarrior 2040 3160 --coin 1500 --start 1600 --keys 1700:10 --keys 2000:10 --keys 2040:10 \
  --keys 2080:10 --keys 2120:10 --keys 2160:10 --keys 2200:10 --play 3000
