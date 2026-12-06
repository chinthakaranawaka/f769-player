#!/bin/sh
# Host-side checks (Linux/WSL): unit tests for the DSP and parsers, and UI screenshots.
# usage: host/build.sh [path-to-deps]     (default ../deps)
set -e
cd "$(dirname "$0")"
DEPS=${1:-../deps}
mkdir -p out
cc -O2 -Wall -I../App -o out/tests tests.c ../App/dsp.c ../App/at_parser.c ../App/icy.c ../App/ts_demux.c -lm
./out/tests
cc -O1 -Wall -o out/text_tests text_tests.c ../App/textutil.c && ./out/text_tests
if [ ! -f out/liblvgl.a ]; then
  mkdir -p out/lv
  find "$DEPS/lvgl/src" -name '*.c' | xargs -P 4 -I{} sh -c \
    'cc -O1 -w -DHOST_SIM -DLV_CONF_INCLUDE_SIMPLE -I../Core -I"$0/lvgl" -c "$1" -o out/lv/$(echo "$1" | md5sum | cut -c1-12).o' "$DEPS" {}
  ar rcs out/liblvgl.a out/lv/*.o
fi
cc -O1 -Wall -DHOST_SIM -DLV_CONF_INCLUDE_SIMPLE -I../Core -I../App -I"$DEPS/lvgl" -I"$DEPS/lvgl/src/libs/tjpgd" \
   -o out/sim sim.c ../App/ui.c ../App/tags.c out/liblvgl.a -lm
(cd out && ./sim "$2")
echo "screenshots: host/out/shot_*.ppm"
# HLS end-to-end tests (needs ffmpeg to make the test streams)
if command -v ffmpeg >/dev/null; then
  A="$DEPS/arduino-libhelix/src"
  if [ ! -f out/libhelixaac.a ]; then
    mkdir -p out/aacobj
    for f in "$A"/libhelix-aac/*.c; do cc -O2 -w -DUSE_DEFAULT_STDLIB -I"$A" -I"$A/libhelix-aac" -c "$f" -o out/aacobj/$(basename "$f" .c).o; done
    ar rcs out/libhelixaac.a out/aacobj/*.o
  fi
  cc -O1 -Wall -Wno-unused-result -I../App -I"$A/libhelix-aac" -DUSE_DEFAULT_STDLIB -o out/hls_tests hls_tests.c ../App/hls.c ../App/ts_demux.c ../App/icy.c out/libhelixaac.a -lm
  S="aevalsrc='0.3*sin(2*PI*(220+400*t)*t)|0.25*sin(2*PI*660*t)':d=40"
  for v in "lc44|-c:a aac -b:a 128k|44100|2" "lc24|-c:a aac -b:a 48k -ac 1|24000|2" "mp3ts|-c:a libmp3lame -b:a 128k|44100|1"; do
    name=$(echo "$v" | cut -d'|' -f1); enc=$(echo "$v" | cut -d'|' -f2); rate=$(echo "$v" | cut -d'|' -f3); codec=$(echo "$v" | cut -d'|' -f4)
    if [ ! -f out/$name/playlist.m3u8 ]; then
      mkdir -p out/$name
      ffmpeg -v error -y -f lavfi -i "$S:s=$rate" $enc -f hls -hls_time 4 -hls_list_size 0 \
        -hls_segment_filename "out/$name/media_w123_%d.ts" -master_pl_name playlist.m3u8 out/$name/chunklist_w123.m3u8
    fi
    printf "%s: " "$name"; ./out/hls_tests out/$name $codec out/$name.es | tail -1
  done
fi
