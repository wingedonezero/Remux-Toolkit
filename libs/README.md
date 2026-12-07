# libs: our libraries

These are **our copies** of the libraries the native app is built on. Each is
pinned to one release and built by `./build.sh` (rules in `mk/`); nothing here
is taken from the host. Where a library needs different behaviour it is edited
directly, not kept as a patch series.

`ffmpeg/`, `zlib/`, `tomlc17/`, `json/` and `expat/` were copied from the
maintainer's Video-Sync-GUI (`libs/<name>/`, on 2026-12-06), which records how
each release was checked; their rows below are its own. `soxr/` came from there
as well, later; `chromaprint/` and `discparse/` came in here.

Not here, on purpose:

- **Qt 6**: the host's (the window only).
- **MKVToolNix** (`mkvmerge`, `mkvextract`, `mkvpropedit`): run as installed
  programs.
- **torch**: PyTorch's own prebuilt C++ package, pinned (2.14.1+rocm7.2, the
  one Video-Sync-GUI pins) and unpacked once in `/opt/libtorch`
  (`mk/torch.mk`; `make torch` fetches it). Only the GPU worker (`rtk-gpu`,
  `src/gpu`) is built against it, and only when it is there.

## What is changed today

| Library | Changed from upstream | What our changes are |
|---|---|---|
| `ffmpeg/` | **yes**: it is the maintainer's fork, taken whole | the fork's changes; none of ours on top |
| `zlib/`, `tomlc17/`, `json/`, `expat/`, `chromaprint/`, `soxr/` | no | none |
| `discparse/` | no: the maintainer's own code, as it is in Disc-Remuxer | none |

## The releases

| Folder | Release | Source | Check |
|---|---|---|---|
| `ffmpeg/` | the fork https://github.com/wingedonezero/FFmpeg at `cfc00ad114d` (`n9.0.2-9-gcfc00ad114d`: FFmpeg 9.0.2 + 9 commits) | copied from Disc-Remuxer's `libs/ffmpeg` (`git archive`), which is that commit without its `.gitignore` / `.gitattributes` | `VERSION` reads `n9.0.2-9-gcfc00ad114d`; the built `ffmpeg -version` prints the same |
| `zlib/` | zlib 1.4 (2026-11-05) | https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.xz | tarball sha256 `4f11c512053d7bab8d9e9b89bde3575add3e4c50a383b42ef6cb837035fc5a7c` (= the hash published on https://zlib.net/) |
| `tomlc17/` | tomlc17 R261109 (2026-11-10; tag commit `aa4ca1bc5fe6382ac631a8d1428077a9a084a64d`) | `src/tomlc17.c`, `src/tomlc17.h`, `LICENSE` from https://github.com/cktan/tomlc17 at that tag | `tomlc17.c` sha256 `7476923b6c9b8f0858b82b63ed6107f57448882983390e70c31327f7d3e2a362`, `tomlc17.h` sha256 `29c0909092f4b23c7edce705167064f4a90548db5334b4aa2cd95d7ad801adb9` |
| `json/` | nlohmann/json 3.12.0 (2025-04-11), the single header | https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp | `json.hpp` sha256 `aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63` (= the hash in the release notes) |
| `expat/` | expat 2.11.0 (2026-11-23) | https://github.com/libexpat/libexpat/releases/download/R_2_11_0/expat-2.11.0.tar.xz | tarball sha256 `61e7614b602201c28a189dafee78f5bceaee192bbde46a930752ff09cf5542fa` (= the hash GitHub lists for the release file) |
| `chromaprint/` | Chromaprint 1.6.2 (the newest on 2026-12-06) | https://github.com/acoustid/chromaprint/releases/download/v1.6.2/chromaprint-1.6.2.tar.gz | tarball sha256 `d54ada62c16b2db396d3251ec54fc7a58909c163131a1cfcf7fa6407dbc14360` (= the digest GitHub lists for the release file) |
| `discparse/` | Disc-Remuxer at `98819b5b`: its `src/parse` and the files of its `src/base` those include (err, mem, vlog, buf, crc16, `bytes.h`, `macros.h`) | copied from the maintainer's Disc-Remuxer checkout, unchanged | the files are that commit's |
| `soxr/` | SoXR 0.1.3 (2018-02-24) | https://sourceforge.net/projects/soxr/files/soxr-0.1.3-Source.tar.xz | tarball sha256 `b111c15fdc8c029989330ff559184198c161100a59312f5dc19ddeb9b5a15889` (= the SHA-1 and MD5 SourceForge shows for the file, and the hash Homebrew's formula records) |

## How each is built and used

| Library | Built by | Used by |
|---|---|---|
| `zlib/` | `mk/zlib.mk`: its `.c` files compiled directly into `libz.a` | FFmpeg (compressed Matroska tracks, PNG); our programs link it (CRC-32, for the CRC tool) |
| `ffmpeg/` | `mk/ffmpeg.mk`: its own configure + make, static, autodetection off, zlib ours, no other outside library yet | the `ffmpeg` and `ffprobe` programs are shipped next to the app; `src/media` links libavutil (its FFT, for Chromaprint and the renamer) |
| `chromaprint/` | `mk/chromaprint.mk`: its library sources compiled directly into the media library, with its own resampler and libavutil's FFT (what the packaged `fpcalc` is built with) | `src/media/chromaprint`: the renamer's Chromaprint mode, in place of an installed `fpcalc` |
| `soxr/` | `mk/soxr.mk`: its CMake build, static, the library alone | `src/media/resample`: Audio Comparison Analysis brings every track to one sample rate with it |
| `discparse/` | `mk/discparse.mk`: compiled as it is there (C) into `libdiscparse.a` | `src/tools/segment_replacer`: cutting an H.264 stream into frames |
| `tomlc17/` | `mk/modules.mk`: one `.c` file into `librtk-base.a` | `src/base/tool_settings.cpp` reads a tool's settings file with it |
| `json/` | header only | `src/cli` (the `--json` answers) |
| `expat/` | `mk/expat.mk`: its four library sources and the two that fetch random bytes on Linux compiled directly into `librtk-base.a` | `src/base/xml`: chapter files (the splitter, the Segment Replacer) |

## Tools of the host the build needs

A C and C++ compiler, `make`, `nasm` (FFmpeg), `pkg-config`, `cmake` (the
window), and `python3` for the tests. `./build.sh` says which is missing.

## Adding or updating a library

1. Check the newest release upstream.
2. Put the unmodified release in `libs/<name>/` and commit it alone.
3. Record it in the tables above: release, source, checksum, and how the
   checksum was verified.
4. Add or adjust its rule in `mk/`.
5. Any change we make to it is a commit of its own, described in "What is
   changed today".
