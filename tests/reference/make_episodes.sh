#!/bin/sh
# Makes a small "season" for the renamer's tests with our ffmpeg:
#
#   <out>/ref/     four episodes, correctly named (S01E01 .. S01E04)
#   <out>/remux/   the same four from another "release" (another audio codec,
#                  another picture size, the sound a little late), under
#                  disc-style names in another order, and one file that is
#                  none of them
#
# Each episode has its own sound (noise of its own seed, a tone of its own)
# and its own pictures, with cuts at its own places.
#
#   make_episodes.sh <ffmpeg> <out folder> [seconds an episode]
set -e
ffmpeg=$1
out=$2
seconds=${3:-70}
mkdir -p "$out/ref" "$out/remux"

episode() { # number  -> the filter graph inputs of that episode's sound and pictures
    n=$1
    a=$((seconds * (n % 4 + 1) / 7))
    b=$((seconds * (n % 4 + 3) / 8))
    sound="anoisesrc=d=$seconds:c=pink:seed=$((n * 7919)):r=48000:a=0.4[n];sine=f=$((180 + n * 97)):d=$seconds:r=48000[s];[n][s]amix=inputs=2:normalize=0,tremolo=f=0.$((n + 2))[a]"
    # three pictures in turn, the cuts at this episode's own places
    pictures="testsrc2=d=$a:s=320x240:r=24[v0];mandelbrot=s=320x240:r=24:start_scale=$n.5,trim=duration=$((b - a))[v1];life=s=320x240:r=24:seed=$n:mold=10:ratio=0.3,trim=duration=$((seconds - b))[v2];[v0][v1][v2]concat=n=3:v=1:a=0,format=yuv420p[v]"
    echo "$sound;$pictures"
}

for n in 1 2 3 4; do
    "$ffmpeg" -v error -y -filter_complex "$(episode $n)" -map "[v]" -map "[a]" -t "$seconds" \
        -c:v mpeg4 -q:v 4 -g 24 -c:a ac3 -b:a 192k -metadata:s:a:0 language=jpn "$out/ref/Show - S01E0$n - Title $n.mkv"
done

# the other release: disc order 3, 1, 4, 2
t=0
for n in 3 1 4 2; do
    t=$((t + 1))
    "$ffmpeg" -v error -y -i "$out/ref/Show - S01E0$n - Title $n.mkv" -af "adelay=180:all=1" -vf scale=256:192 \
        -c:v mpeg4 -q:v 6 -g 48 -c:a flac -metadata:s:a:0 language=jpn "$out/remux/DISC1_t0$t.mkv"
done
"$ffmpeg" -v error -y -filter_complex "$(episode 9)" -map "[v]" -map "[a]" -t "$seconds" \
    -c:v mpeg4 -q:v 4 -c:a flac -metadata:s:a:0 language=jpn "$out/remux/DISC1_t05.mkv"
