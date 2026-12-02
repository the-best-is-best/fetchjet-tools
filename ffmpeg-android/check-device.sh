#!/bin/bash
# Runs the ffmpeg / ffprobe of an ffmpeg-android zip on a phone over adb, with every kind of command
# FetchJet and yt-dlp give it (merge, HLS join, clip, audio convert / compress / extract, subtitles, cover art,
# concat, ffprobe JSON, https). The test media is made on this computer by a full ffmpeg.
#   check-device.sh <ffmpeg-android zip> [abi]
# env: HOST_FFMPEG (a full ffmpeg with libx264, libvpx-vp9, libopus, libmp3lame), ANDROID_SERIAL
set -uo pipefail
export MSYS_NO_PATHCONV=1
ZIP=${1:?zip}
ABI=${2:-$(adb shell getprop ro.product.cpu.abi | tr -d '\r')}
HF=${HOST_FFMPEG:-ffmpeg}
W=$(mktemp -d)
command -v cygpath >/dev/null && W=$(cygpath -m "$W")
D=/data/local/tmp/fjff
trap 'rm -rf "$W"' EXIT
mkdir -p "$W/lib" "$W/m/hls"
unzip -q -o "$ZIP" "$ABI/*" -d "$W/z" || unzip -q -o "$ZIP" "./$ABI/*" -d "$W/z" || { echo "no $ABI in $ZIP"; exit 1; }
cp "$W"/z/*/"$ABI"/*.so "$W/lib/" 2>/dev/null || cp "$W"/z/"$ABI"/*.so "$W/lib/"
ls -l "$W/lib"
echo "total $(cat "$W"/lib/*.so | wc -c) bytes"

M="$W/m"
q() { "$HF" -hide_banner -loglevel error -y "$@" || { echo "host ffmpeg failed: $*"; exit 1; }; }
q -f lavfi -i testsrc2=size=320x240:rate=25 -t 3 -c:v libx264 -pix_fmt yuv420p "$M/v.mp4"
q -f lavfi -i sine=frequency=440:sample_rate=44100 -t 3 -c:a aac "$M/a.m4a"
q -f lavfi -i testsrc2=size=320x240:rate=25 -t 3 -c:v libvpx-vp9 -deadline realtime "$M/v.webm"
q -f lavfi -i sine=frequency=660:sample_rate=48000 -t 3 -c:a libopus "$M/a.webm"
q -f lavfi -i sine=frequency=550 -t 3 -c:a libmp3lame "$M/a.mp3"
q -f lavfi -i testsrc2=size=320x240:rate=25 -f lavfi -i sine=frequency=440 -t 4 -c:v libx264 -g 25 -pix_fmt yuv420p -c:a aac -shortest "$M/av.mp4"
q -i "$M/av.mp4" -c copy -f hls -hls_time 1 -hls_list_size 0 -hls_segment_filename "$M/hls/seg%d.ts" "$M/hls/index.m3u8"
q -f lavfi -i sine=frequency=500:sample_rate=48000 -t 3 -c:a eac3 "$M/a.eac3"
q -i "$M/v.mp4" -i "$M/a.eac3" -map 0:v -map 1:a -c copy "$M/ve.mkv"
q -f lavfi -i testsrc2=size=640x360 -frames:v 1 "$M/c.jpg"
q -f lavfi -i testsrc2=size=640x360 -frames:v 1 "$M/c.png"
q -f lavfi -i testsrc2=size=640x360 -frames:v 1 -c:v libwebp "$M/c.webp" 2>/dev/null || cp "$M/c.png" "$M/c.webp"
printf '1\n00:00:00,000 --> 00:00:01,500\nHello\n\n2\n00:00:01,500 --> 00:00:03,000\nمرحبا\n' > "$M/s.srt"
printf 'WEBVTT\n\n00:00:00.000 --> 00:00:01.500\nHello\n\n00:00:01.500 --> 00:00:03.000\nمرحبا\n' > "$M/s.vtt"
printf "file 'v.mp4'\nfile 'v.mp4'\n" > "$M/list.txt"

adb shell "rm -rf $D && mkdir -p $D/lib $D/m $D/o" >/dev/null
adb push -q "$W/lib/." "$D/lib/" >/dev/null && adb push -q "$M/." "$D/m/" >/dev/null || { echo "adb push failed"; exit 1; }
adb shell "chmod 755 $D/lib/libffmpeg.so $D/lib/libffprobe.so" >/dev/null

PASS=0; FAIL=0; FAILED=""
# check <name> <output file or -> <ffmpeg|ffprobe> <args...>: passes when it exits 0 and, for a file,
# the file is not empty and ffprobe reads it
check() {
  local name=$1 out=$2 tool=$3; shift 3
  local cmd="cd $D/m && LD_LIBRARY_PATH=$D/lib $D/lib/lib$tool.so -hide_banner -loglevel error $*"
  [ "$tool" = ffmpeg ] && cmd="$cmd -y"
  [ "$out" != - ] && cmd="$cmd $D/o/$out && test -s $D/o/$out && LD_LIBRARY_PATH=$D/lib $D/lib/libffprobe.so -v error -show_entries stream=codec_name -of csv=p=0 $D/o/$out"
  local res
  res=$(adb shell "$cmd; echo rc=\$?" 2>&1 | tr -d '\r')
  if printf '%s' "$res" | tail -1 | grep -q '^rc=0$'; then
    PASS=$((PASS + 1)); echo "ok    $name  $(printf '%s' "$res" | head -n -1 | tr '\n' ' ' | cut -c1-80)"
  else
    FAIL=$((FAIL + 1)); FAILED="$FAILED $name"; echo "FAIL  $name"; printf '%s\n' "$res" | head -6 | sed 's/^/      /'
  fi
}

check version - ffmpeg -version
check probe-version - ffprobe -version
check merge-mp4 m1.mp4 ffmpeg -i v.mp4 -i a.m4a -map 0:v:0 -map 1:a:0 -c copy -movflags +faststart
check merge-webm m2.webm ffmpeg -i v.webm -i a.webm -map 0:v:0 -map 1:a:0 -c copy
check merge-mkv m3.mkv ffmpeg -i v.webm -i a.m4a -map 0:v:0 -map 1:a:0 -c copy
check merge-reencode-audio m4.mp4 ffmpeg -i v.mp4 -i a.webm -map 0:v:0 -map 1:a:0 -c:v copy -c:a aac -b:a 160k
check hls-join h1.mp4 ffmpeg -i hls/index.m3u8 -c copy -bsf:a aac_adtstoasc
check ts-concat h2.mp4 ffmpeg -i "'concat:hls/seg0.ts|hls/seg1.ts|hls/seg2.ts'" -c copy -bsf:a aac_adtstoasc
check clip-copy c1.mp4 ffmpeg -ss 0.5 -to 2.5 -i av.mp4 -map 0:v:0 -map 0:a:0? -c copy -avoid_negative_ts make_zero
check clip-audio-only c2.m4a ffmpeg -i av.mp4 -ss 1 -to 2 -vn -c:a copy -f ipod
check to-mp3 t1.mp3 ffmpeg -i a.webm -vn -map_metadata 0 -c:a libmp3lame -q:a 2
check to-m4a t2.m4a ffmpeg -i a.webm -vn -map_metadata 0 -c:a aac -b:a 192k
check to-opus t3.opus ffmpeg -i a.m4a -vn -c:a libopus -b:a 160k
check to-ogg-vorbis t4.ogg ffmpeg -i a.m4a -vn -c:a vorbis -strict -2 -ac 2 -q:a 5
check to-flac t5.flac ffmpeg -i a.m4a -vn -c:a flac
check to-wav t6.wav ffmpeg -i a.m4a -vn -c:a pcm_s16le
check to-mka t7.mka ffmpeg -i a.webm -vn -c:a copy
check compress-audio t8.m4a ffmpeg -i a.mp3 -vn -c:a aac -b:a 64k -ac 1 -ar 44100
check audio-filters t9.m4a ffmpeg -i a.mp3 -af "volume=0.8,loudnorm,atempo=1.25,asetpts=PTS-STARTPTS" -c:a aac
check sub-into-mp4 s1.mp4 ffmpeg -i av.mp4 -i s.srt -map 0 -map 1 -c copy -c:s mov_text -metadata:s:s:0 language=ara
check sub-into-webm s2.webm ffmpeg -i ../o/m2.webm -i s.vtt -map 0 -map 1 -c copy -c:s webvtt
check srt-to-vtt s3.vtt ffmpeg -i s.srt
check vtt-to-srt s4.srt ffmpeg -i s.vtt
check srt-to-ass s5.ass ffmpeg -i s.srt
check thumb-webp-to-jpg i1.jpg ffmpeg -i c.webp -vf scale=320:-1 -frames:v 1
check thumb-jpg-to-png i2.png ffmpeg -i c.jpg -frames:v 1
check cover-into-mp3 i3.mp3 ffmpeg -i a.mp3 -i c.jpg -map 0 -map 1 -c copy -id3v2_version 3 -metadata:s:v title=Cover -disposition:v attached_pic
check cover-into-m4a i4.m4a ffmpeg -i ../o/t2.m4a -i c.png -map 0 -map 1 -c copy -disposition:v:0 attached_pic
check concat-list k1.mp4 ffmpeg -f concat -safe 0 -i list.txt -c copy
check metadata k2.mp4 ffmpeg -i av.mp4 -map 0 -c copy -metadata title=test -map_chapters -1
check null-progress - ffmpeg -i av.mp4 -map 0:a:0 -c copy -progress pipe:1 -f null -
check probe-json - ffprobe -show_format -show_streams -of json ../o/m1.mp4
check https-probe - ffprobe -show_entries stream=codec_name -of csv=p=0 https://raw.githubusercontent.com/the-best-is-best/FetchJet/master/extension/test/files/loop.webm
check https-range-clip n1.webm ffmpeg -ss 0.2 -i https://raw.githubusercontent.com/the-best-is-best/FetchJet/master/extension/test/files/loop.webm -t 0.5 -c copy

check duration-framemd5 - ffmpeg -sseof -2 -copyts -i a.mp3 -map 0:a:0 -c copy -f framemd5 ../o/d.framemd5
check extract-eac3 e1.eac3 ffmpeg -i ve.mkv -vn -sn -dn -map 0:a:0 -c:a copy -f eac3
check extract-eac3-in-mka e2.mka ffmpeg -i ve.mkv -vn -map 0:a:0 -c:a copy -f matroska
check cut-ogg-reencode e3.ogg ffmpeg -i a.mp3 -ss 1 -t 1 -map 0:a:0 -vn -c:a vorbis -strict -2 -ac 2 -q:a 6
check waveform e4.wav ffmpeg -i av.mp4 -map 0:a:0 -vn -ac 1 -ar 8000 -c:a pcm_s16le -f wav
check compress-ogg e5.ogg ffmpeg -i a.mp3 -vn -map 0:a:0 -c:a libopus -b:a 64k -vbr constrained -ac 1

adb shell "rm -rf $D" >/dev/null
echo "passed $PASS, failed $FAIL${FAILED:+:$FAILED}"
[ "$FAIL" = 0 ]
