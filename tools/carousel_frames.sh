#!/usr/bin/env bash
# Makes carousel_art.c and carousel_art.h, the pictures of the set menu (the
# game carousel), from your own ROM sets (the sets are not part of this
# project, so neither are pictures of the games):
#
#   tools/carousel_frames.sh <romroot> <outdir>
#
# <romroot> holds the folders of the games as on the SD card. The
# host harness runs each game to its title screen, the frame
# tools/carousel.txt names, into <outdir>/<game>/; then
# pico_shared/tools/mkcarousel.py scales them to the carousel's pictures.
set -euo pipefail
cd "$(dirname "$0")/.."

[ $# -eq 2 ] || { sed -n 2,11p "$0"; exit 1; }
roms=$1
out=$2

[ -x hosttest/sal_host ] || hosttest/build.sh

# shot <set> <dir> <frame> [harness options]: that frame into $out/<dir>
shot() {
    local set=$1 dir=$2 frame=$3
    shift 3
    mkdir -p "$out/$dir"
    ./hosttest/sal_host "$roms" "$set" "$((frame + 1))" "$frame" "$out/$dir" "$@" > /dev/null 2>&1
    echo "$set frame $frame"
}
shot salamand salamand 560
shot lifefrce lifefrce 560 --variant 1 # Japan
shot nemesis nemesis 960
shot gradius gradius 1560
shot twinbee twinbee 1920 --upright
shot gwarrior gwarrior 2040

# Black Panther's picture is the one SolverTwins made: kept from carousel_art.c
mkdir -p "$out/blkpnthr"
python3 - "$out/blkpnthr/kept.ppm" << 'EOF'
import re, sys
art = re.search(r"carousel_blkpnthr_555\[\d+\] = \{(.*?)\};", open("carousel_art.c").read(), re.S)
w, h, *px = (int(v, 0) for v in re.findall(r"\w+", art.group(1)))
with open(sys.argv[1], "wb") as f:
    f.write(b"P6\n%d %d\n255\n" % (w, h))
    f.write(bytes((c >> s & 31) * 255 // 31 for c in px[: w * h] for s in (10, 5, 0)))
EOF

python3 pico_shared/tools/mkcarousel.py tools/carousel.txt "$out" .
