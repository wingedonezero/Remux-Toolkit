# Tools: what is ported, what is not

Every tool of the Python app (`python/remux_toolkit/tools/`), in its menu's
order. The list the programs use is `src/app/catalog.cpp`; a test holds this
file against it (`tests/test_app.py`). A tool is **ported** when its code is
in `src/tools/<id>/`, its page in `src/gui/tools/<id>/`, and its results are
checked against the Python app's.

| Tool | Menu title | Batch | State |
|---|---|---|---|
| `silence_checker` | Leading Silence Checker | later | not ported |
| `media_comparator` | Media Comparator | first | ported |
| `video_renamer` | Video Episode Renamer | first | not ported |
| `mkv_splitter` | MKV Episode Splitter | first | ported |
| `makemkvcon_gui` | MakeMKVCon GUI | later | not ported |
| `ifo_reader` | IFO Reader | later | not ported |
| `video_ab_comparator` | Video A/B Comparator | later | not ported |
| `delay_inspector` | Delay Inspector | later | not ported |
| `contact_sheet_maker` | Contact Sheet Maker | later | not ported |
| `telecine_detector` | Telecine Detector | later | not ported |
| `media_info` | Media Info | later | not ported |
| `mkv_combiner` | MKV Combiner | later | not ported |
| `video_sync` | Video Sync (Audio Alignment) | later | not ported |
| `audio_comparison_analysis` | Audio Comparison Analysis | later | not ported |
| `audio_authenticity` | Audio Authenticity & Provenance | later | not ported |
| `ffmpeg_dvd_gui` | FFmpeg DVD Remuxer | later | not ported |
| `video_source_analyzer` | Video Source Analyzer | later | not ported |
| `crc_tool` | CRC/MD5 Integrity Tool | first | ported |
| `tmm_cleaner` | TMM Cleaner | first | ported |
| `mkv_lossless_keeper` | MKV Lossless Keeper | first | ported |

## The first batch, in order

1. `crc_tool`, `tmm_cleaner` (no outside program; they prove the tabs)
2. `mkv_lossless_keeper` (mkvmerge)
3. `mkv_splitter` (mkvmerge, mkvextract)
4. `media_comparator` (our ffmpeg and ffprobe)
5. `video_renamer` (the GPU worker comes in with it)

## Decided for the first batch

- **Settings**: one TOML file per tool, `config/<id>.toml`. The Python app's
  JSON settings are not read.
- **Temp files**: only under the app's `temp/<id>/`, never the system's temp
  folder; a tool's folder is emptied when its tab opens and when it closes.
- **MKVToolNix** is run as the installed programs. **ffmpeg / ffprobe** are
  ours, built from `libs/ffmpeg`.
- **`media_comparator`**: "Compare Streams" with its four hash methods is
  ported. "Aligned Audio Comparison" is ported from the first commit's code
  (`114a22f`; the methods are empty in the Python tree as it stands). "Raw
  In-Memory Hash" hashes the stream as it arrives instead of holding it whole.
- **`video_renamer`**: the correlation mode runs in a GPU worker, as
  Video-Sync-GUI's does. Panako is not ported.

## Where a ported tool is not the Python tool

Each was found while porting; the maintainer has been told. Everything else
is held against the Python code by `tests/test_crc_tool.py`,
`tests/test_tmm_cleaner.py`, `tests/test_mkv_lossless_keeper.py`,
`tests/test_mkv_splitter.py` and `tests/test_media_comparator.py`.

- **`crc_tool`, "Strip existing CRC first"**: the box did nothing in the
  Python tool (an existing CRC is always replaced). It is not in the native
  page: a CRC already in a name is always replaced, never added to
  (maintainer, 2026-12-06).
- **`crc_tool`, Verify, whose row a result goes to**: the Python window puts
  every result on the first manifest's row once a manifest is in the list (a
  second manifest's, and a CRC file's after it, never get their own), and
  marks a manifest by the whole run's counts. Here a result goes to its own
  row, and a manifest fails when one of its own lines fails. What is checked
  and the pass / fail totals are the Python tool's.
- **`crc_tool`, CRC Append, the CRC32 column**: the Python window reads it
  back out of the new name and takes the first "(8 hex digits)" it meets, so
  "A (12345678) B.mkv" shows 12345678. Here it shows the CRC.
- **`crc_tool`, the order of a dropped folder's rows in Verify**: by name
  here; as the disk lists them in the Python tool.
- **`crc_tool`, Cancel** stops in the middle of a file here; the Python tool
  finishes the file it is on.
- **`crc_tool`, a manifest that is not UTF-8**: no line of it is checked
  here; the Python tool checks the lines before the bad byte's block first.
  Both report the manifest as an error.

- **`mkv_lossless_keeper`, a file mkvmerge cannot read**: it is reported as
  "analyze failed" in both, but the reason after it is each language's own
  wording.
- **`mkv_lossless_keeper`, the two-minute limit on reading a file's tracks**
  is not here: mkvmerge -J is waited for, and stopped when the tab closes.
- **`mkv_lossless_keeper`, a dropped folder's files** are listed folder by
  folder by name here; the Python tool takes the folders as the disk lists
  them.
- **`mkv_lossless_keeper`, the hint above the list** reads "Drag & drop";
  the Python label shows the doubled "&&" it was written with.

- **`mkv_splitter`, reading a file's chapters**: the Python tool has
  mkvextract write them to a file in the system's temp folder and reads that.
  Here they are read from mkvextract's standard output: nothing is written.
  The chapters read are the same (`tests/test_mkv_splitter.py`).
- **`mkv_splitter`, a chapter time that cannot be read, or digits that are not
  0-9 in a typed timestamp**: both stop; the words of the message differ.

- **`media_comparator`, the list of actions** has two entries here: "Analyze
  Container Delay" is left out until it is decided (see below).
- **`media_comparator`, "Aligned Audio Comparison"** works here. In the
  Python tree as it stands it does nothing: its method is empty, and the
  window reads a setting by a name that does not exist. It is ported from the
  tool's first version (commit `114a22f`) and held against that
  (`tests/test_media_comparator.py`).
- **`media_comparator`, ffmpeg and ffprobe** are ours here; the Python tool
  runs whichever the machine has. A hash is the same when the two FFmpegs
  agree, which the tests make sure of by pointing the Python code at ours.
- **`media_comparator`, "Raw In-Memory Hash"** hashes the stream as ffmpeg
  writes it; the Python tool holds the whole stream in memory first. The
  hash is the same.
- **`media_comparator`, Stop** (closing the tab) ends the ffmpeg that is
  running; the Python tool waits for the stream it is on.

## Come back to later

- **`media_comparator`, "Analyze Container Delay"**: left out of the first
  port. It needs a track written out by mkvextract to hash it (the one place
  in the first batch that writes a work file); whether to keep it, and how,
  is the maintainer's to decide.
- **`video_renamer`, which modes**: correlation is in. Of Chromaprint, Peak
  Matcher, Invariant Matcher, MFCC, Perceptual Hash, Scene Detection and
  VideoHash, which are ported is not decided. Whether the renamer's score is
  the same number as Video-Sync-GUI's worker gives has not been compared.
