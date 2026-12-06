# libs: our libraries

These are **our copies** of the libraries the native app is built on. Each is
pinned to one release and built by `./build.sh` (rules in `mk/`); nothing here
is taken from the host. Where a library needs different behaviour it is edited
directly, not kept as a patch series.

Every library here was copied from the maintainer's Video-Sync-GUI
(`libs/<name>/`, on 2026-12-06), which records how each release was checked;
the rows below are its own.

Not here, on purpose:

- **Qt 6**: the host's (the window only).
- **MKVToolNix** (`mkvmerge`, `mkvextract`, `mkvpropedit`): run as installed
  programs.
- **torch**: not used yet. When the GPU worker comes in it is the pinned
  package in `/opt/libtorch`, as in Video-Sync-GUI (`mk/torch.mk` there).

## What is changed today

| Library | Changed from upstream | What our changes are |
|---|---|---|
| `ffmpeg/` | **yes**: it is the maintainer's fork, taken whole | the fork's changes; none of ours on top |
| `zlib/`, `tomlc17/`, `json/`, `expat/` | no | none |

## The releases

| Folder | Release | Source | Check |
|---|---|---|---|
| `ffmpeg/` | the fork https://github.com/wingedonezero/FFmpeg at `cfc00ad114d` (`n9.0.2-9-gcfc00ad114d`: FFmpeg 9.0.2 + 9 commits) | copied from Disc-Remuxer's `libs/ffmpeg` (`git archive`), which is that commit without its `.gitignore` / `.gitattributes` | `VERSION` reads `n9.0.2-9-gcfc00ad114d`; the built `ffmpeg -version` prints the same |
| `zlib/` | zlib 1.4 (2026-11-05) | https://github.com/madler/zlib/releases/download/v1.4/zlib-1.4.tar.xz | tarball sha256 `4f11c512053d7bab8d9e9b89bde3575add3e4c50a383b42ef6cb837035fc5a7c` (= the hash published on https://zlib.net/) |
| `tomlc17/` | tomlc17 R261109 (2026-11-10; tag commit `aa4ca1bc5fe6382ac631a8d1428077a9a084a64d`) | `src/tomlc17.c`, `src/tomlc17.h`, `LICENSE` from https://github.com/cktan/tomlc17 at that tag | `tomlc17.c` sha256 `7476923b6c9b8f0858b82b63ed6107f57448882983390e70c31327f7d3e2a362`, `tomlc17.h` sha256 `29c0909092f4b23c7edce705167064f4a90548db5334b4aa2cd95d7ad801adb9` |
| `json/` | nlohmann/json 3.12.0 (2025-04-11), the single header | https://github.com/nlohmann/json/releases/download/v3.12.0/json.hpp | `json.hpp` sha256 `aaf127c04cb31c406e5b04a63f1ae89369fccde6d8fa7cdda1ed4f32dfc5de63` (= the hash in the release notes) |
| `expat/` | expat 2.11.0 (2026-11-23) | https://github.com/libexpat/libexpat/releases/download/R_2_11_0/expat-2.11.0.tar.xz | tarball sha256 `61e7614b602201c28a189dafee78f5bceaee192bbde46a930752ff09cf5542fa` (= the hash GitHub lists for the release file) |

## How each is built and used

| Library | Built by | Used by |
|---|---|---|
| `zlib/` | `mk/zlib.mk`: its `.c` files compiled directly into `libz.a` | FFmpeg (compressed Matroska tracks, PNG); our programs link it (CRC-32, for the CRC tool) |
| `ffmpeg/` | `mk/ffmpeg.mk`: its own configure + make, static, autodetection off, zlib ours, no other outside library yet | the `ffmpeg` and `ffprobe` programs are shipped next to the app; no module links its libraries yet |
| `tomlc17/` | `mk/modules.mk`: one `.c` file into `librtk-base.a` | `src/base/tool_settings.cpp` reads a tool's settings file with it |
| `json/` | header only | `src/cli` (the `--json` answers) |
| `expat/` | `mk/expat.mk`: its four library sources and the two that fetch random bytes on Linux compiled directly into `librtk-base.a` | `src/base/xml`: chapter files (the splitter, when it is ported) |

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
