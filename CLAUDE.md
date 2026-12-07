# CLAUDE.md

Guidance for Claude Code (and any AI agent) working in this repo. Keep it
accurate and tight: if the code contradicts a claim here, fix the file as
part of your change.

## What this is

**Remux-Toolkit**: one window holding many small media tools, each in a tab of
its own. A tool is opened from the Tools menu; closing its tab ends the tool
and gives back everything it held.

The app is the **native one at the repo root: C++23 and Qt 6** (`src/`,
`libs/`, `mk/`, `build.sh`, `tests/`). It is being ported tool by tool from
a PyQt6 Python app, which is kept in `python/` as the reference. A few
tools are native only (`segment_replacer`); `docs/TOOLS.md` says which. The build
and the layout follow the maintainer's Video-Sync-GUI and Disc-Remuxer.

**`docs/TOOLS.md` is the list to work from**: which tools are ported, which
are not, what was decided for each, and what is left to come back to. Keep it
in step with `src/app/catalog.cpp` (a test checks).

## The Python tree (`python/`)

- `python/` is the old app, **frozen**: no feature work, no fixes. It stays so
  that a native tool can be held against it.
- Open it when a tool is being ported or native behaviour is compared with
  the Python app's; not by default.
- A ported tool must give what the Python tool gives. Where the Python tool is
  wrong or broken, **ask the maintainer** before the native one differs, and
  record the decision in `docs/TOOLS.md`.

## Commands

- **Build:** `./build.sh` (debug → `dist/debug/`), `./build.sh release`.
- **Tests:** `./build.sh test` (debug build, then pytest over `tests/`);
  arguments go to pytest: `./build.sh test -k settings`.
- **Which tests, when** (maintainer): a tool's tests run when the tool is
  added or its code changes, and only that tool's (`-k <tool id>`, with
  `-k app` when the list of tools or the window changed). Shared code
  (`src/base`, `src/media`, `libs/`): the tools that use what changed. Not the
  whole suite as a matter of course. Say what a long or heavy run is before
  starting it, and keep it off most of the machine (`nice`, `taskset`).
- **Format / lint:** `./build.sh format`, `./build.sh lint`.
- **Run:** `dist/debug/remux-toolkit` (the window), `dist/debug/rtk tools`.
- **Look at a page without a screen:** `QT_QPA_PLATFORM=offscreen
  dist/debug/remux-toolkit --open <tool id> --screenshot <folder>
  --smoke-test` saves the page as a PNG (`--click <button text>` and
  `--wait <ms>` first, to see it after an analysis). Look at every new or
  changed page this way, beside the Python one, before calling it done.

## Layout (dependencies point down only)

```
src/gui/            the window (Qt 6 Widgets): the Tools menu, the tabs
  tools/<id>/       a tool's page (a ToolPage), one folder a tool
src/cli/            rtk, the command line: what a tool works out, without
                    the window (how tests compare with the Python app)
src/tools/<id>/     a tool's own code: no Qt, no other tool's headers
src/app/            the list of tools (catalog)
src/gpu/            rtk-gpu, the GPU worker: the only program that links
                    torch (/opt/libtorch); started for one task, then gone
src/media/          the programs tools run (our ffmpeg / ffprobe, the
                    installed MKVToolNix), Chromaprint, the GPU worker's
                    launcher; the one module with FFmpeg's include path
src/base/           errors as values, the log, running programs, the folders,
                    a tool's settings file, XML
libs/               every library, built by us (libs/README.md)
mk/                 the build rules
tests/              pytest over the built programs; tests/unit/ is rtk-unit
python/             the Python app, frozen
```

## Rules a tool follows

- **One tool, one page, one module.** The page is made when the tab opens and
  deleted when it closes (`MainWindow::closeTab`): `saveSettings()`, then
  `shutdown()` (stop and join whatever runs), then the page is deleted. Nothing
  of a tool lives outside its page. Heavy work (torch) goes in a worker
  program the tool starts, so its memory is gone when the worker exits.
- **Settings:** one TOML file per tool, `config/<id>.toml`
  (`base/tool_settings.h`). No tool reads another's.
- **Temp files:** only under `temp/<id>/` (`Folders::tool_temp`), never the
  system's temp folder (`/tmp` is kept in memory on the maintainer's machine
  and has not been cleaned up reliably). The folder is emptied when the tab
  opens and when it closes; a tool still removes a work file as soon as it is
  done with it.
- **Programs:** `ffmpeg` and `ffprobe` are ours (`media::our_program`), never
  the machine's. MKVToolNix is the installed one (`media::installed_program`).
  Run them with `base/process.h`.
- **Errors are values** (`Result<T>`, `base/error.h`); every warning and
  error carries a message number (`base/msg.h`).

- **Every option says what it does on hover.** Each checkbox, box, list
  (and each entry of a list of modes), button and table of a page has a
  tooltip in plain words: what it does, what its values mean, and what it
  changes on disk. A page is not done without them.

## Adding a tool

1. Its code in `src/tools/<id>/`, as a module in `mk/modules.mk`.
2. Its command in `src/cli/main.cpp` (`rtk <id> ...`).
3. Its page in `src/gui/tools/<id>/`: listed in `src/gui/CMakeLists.txt`, one
   line in `src/gui/ToolPages.cpp`.
4. Tests that hold it against the Python tool (a native-only tool: against
   the files it makes, and its id in `NATIVE_ONLY` in `tests/test_app.py`).
5. `ported = true` in `src/app/catalog.cpp`, and its row in `docs/TOOLS.md`.

## Libraries

Everything is in `libs/` and built by `./build.sh`, but Qt 6 (the host's).
See `libs/README.md` before adding or updating one: the unmodified release is
committed alone first, and recorded there.
