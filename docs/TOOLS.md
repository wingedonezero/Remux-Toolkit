# Tools: what is ported, what is not

Every tool of the Python app (`python/remux_toolkit/tools/`), in its menu's
order, then the tools the Python app never had ("new" under Batch). The list the programs use is `src/app/catalog.cpp`; a test holds this
file against it (`tests/test_app.py`). A tool is **ported** when its code is
in `src/tools/<id>/`, its page in `src/gui/tools/<id>/`, and its results are
checked against the Python app's.

| Tool | Menu title | Batch | State |
|---|---|---|---|
| `silence_checker` | Leading Silence Checker | later | not ported |
| `media_comparator` | Media Comparator | first | ported |
| `video_renamer` | Video Episode Renamer | first | ported |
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
| `audio_comparison_analysis` | Audio Comparison Analysis | second | ported |
| `audio_authenticity` | Audio Authenticity & Provenance | later | not ported |
| `ffmpeg_dvd_gui` | FFmpeg DVD Remuxer | later | not ported |
| `video_source_analyzer` | Video Source Analyzer | later | not ported |
| `crc_tool` | CRC/MD5 Integrity Tool | first | ported |
| `tmm_cleaner` | TMM Cleaner | first | ported |
| `mkv_lossless_keeper` | MKV Lossless Keeper | first | ported |
| `segment_replacer` | Segment Replacer | new | ported |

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
- **`video_renamer`**: every mode but three. The correlation mode runs in a GPU
  worker (`rtk-gpu`), as Video-Sync-GUI's does; Chromaprint is built in
  (`libs/chromaprint`), in place of the installed `fpcalc`. Not ported:
  **Panako**, and **VideoHash** (in the Python app as installed it fails on
  every file, and leaves a copy of the video in the system's temp folder each
  time). Taken out for now: **Scene Detection** (maintainer, 2026-12-06: not
  used, and it decodes every frame of every file). It was written and gave the
  Python tool's scores on made videos; its code is in the history (commit
  `487c7f9`, `src/tools/video_renamer/scenes.{h,cpp}`).

## Tools the Python app never had

### `segment_replacer`: creditless scenes put into an episode, frame for frame

For a creditless opening or ending that a disc carries as a file of its own:
it takes the place of the same scene in the episode. Several scenes go in in
one run. Decided with the maintainer (2026-12-06 and 07):

- **Only video frames are swapped.** The main file's audio, subtitles and
  chapters are kept whole, so nothing after a piece moves; the scene's audio is
  not used. As many frames are put in as are taken out.
- **The main file is the timeline, and the pictures say where a scene sits on
  it** (`find_place` in `check.cpp`). Chapter marks are not needed: a scene may
  start minutes before the chapter its credits are in. The episode is looked
  through once as tiny pictures, the scene's frames are laid over it at every
  place, and the best is then judged by every check below. A chapter can be
  named to look in and around only, which is quicker; the scene then has to
  cover everything the chapter shows.
- **The whole scene goes in, from its first picture to its last.** Black that
  its file has before and after it is left out (the discs have a second of it
  at either end), and the episode keeps its own frames there; but where the
  episode has credits over black, the scene's black replaces them. A cut that
  has to move to reach a key frame of both files goes out into the scene's
  black, never in over frames that look alike: a credit can be small.
- **What differs is shown, not judged**: a title or a sign is as different from
  the creditless picture as a credit is (DanMachi S5E15 has its title over the
  last seconds of the ending, and the creditless ending does not). Every
  stretch is listed with its clearest frame beside the scene's, measured by the
  patch that differs most so that small text counts, and the episode can keep
  its own frames from or up to one of them.
- **Check before anything is written** (`check.cpp`), each scene: the same kind of video;
  where it fits; all four cuts on key frames with nothing leaning
  across a cut; every frame of the piece, counted from its first frame, most
  like the frame at the same place in the replacement (±3 frames tried);
  every picture change of the replacement, black to picture and back included,
  on the very same frame in the main file, so that the frames between two
  changes are as many in both, still or black or not (maintainer, 2026-12-07:
  a still cannot say where it belongs, the frame it changes on can; one change
  out of place fails. On the two real pairs at hand all 1,487 and all 2,322
  are in place, and a pair moved by a frame has next to none); the
  first and the last second each fitting best unmoved (±12 frames tried);
  black frames place by place over the whole piece (black in one file and
  a picture in the other fails either way round, so a run of black before a
  picture must be as long in both; only black where the main file is black
  with a little over it, credits over black, is let through as a note); what
  of the replacement is left out. One failure and nothing is made.
- **Our own cut** (`replace.cpp`): the video comes out of each file as an
  H.264 stream (our ffmpeg, copied, not re-encoded), is cut into frames by
  Disc-Remuxer's cutter (`libs/discparse`), and the frames are joined:
  main's before, the replacement's piece, main's after.
- **The new file is built from files only** (maintainer, 2026-12-06: "my
  other tools build fresh MKVs, they don't trust the old ones"). Every other
  track is taken out of the main file with mkvextract, as are the chapters
  (XML) and the attachments; mkvmerge builds the new file from the joined
  video and those files, nothing passed through from the main file's
  container. Each track is given what the main file states of it (language,
  name, flags, colour and display figures, compression), the video each
  frame's time from the main file, and a sound track that starts late there
  the same delay (`--sync`, from its first packet's time). mkvpropedit then
  sets the video track's frame duration to the main file's own figure
  (mkvmerge rounds it otherwise). mkvmerge gets its options as a file
  (`temp/segment_replacer/mux_options.json`, as Video-Sync-GUI gives them),
  and they are written to the log.
- **Made and checked in the temp folder, then moved** (maintainer,
  2026-12-06): the new file is written in `temp/segment_replacer/`, checked
  there, and only a file that passed everything is moved beside the main
  file (a rename; on another disk a copy whose size is checked).
- **Checked after** against both sources: frame count and every frame's
  time; every frame's stored picture data (MD5) against the source frame it
  should be; every track's description, property by property, against the
  main file's; every other track's data, bit for bit; every packet of every
  other track at the very time it has in the main file (so a delay is
  proven kept, and nothing drifts); the attachments; the chapters; and,
  when asked (on by default), every frame of all three files decoded and the
  pictures compared. A new file that fails is removed.
- Tags of the main file are not carried (a note in the check says so when
  it has any). A track mkvextract cannot write as a file mkvmerge reads back
  (A_MS/ACM, an unknown codec) fails the check.
- The originals are only read. The new file goes next to the main file and
  never over an existing one. The work files (the joined video, each track taken out, the
  chapters, the attachments) are in `temp/segment_replacer/` and removed
  when done.
- A replacement whose track does not state its frame duration is judged by
  its frames' own times; a main file that does not is refused.

**Real pairs kept for it** (maintainer's machine,
`~/Desktop/Makemkv/Segment Test files/<show>/<episode>/`, each file's CRC-32
in its name, and a `How to replace` text beside them). Run `rtk segment_replacer check <episode> <scene> ...` over them when this tool's code
changes; it only reads. What each must give:

| Pair | Chapter | Main file's frames | Replacement's | What it is a case of |
|---|---|---|---|---|
| DanMachi S1E6 | 5 | 27872 to 33637 | 0 to 5765 | the chapters fit whole; a junk chapter after |
| DanMachi S4E20 | 3 | 29302 to 33923 | 24 to 4645 | black before the scene; both joins on a picture, the preview right after |
| DanMachi S4E22 | 5 | 30586 to 34045 | 24 to 3483 | black before the scene, the episode's closing black kept, the file's last chapter |
| DanMachi S5E15, opening | 1 | 0 to 4004 | 24 to 4028 | from the episode's very first frame |
| DanMachi S5E15, ending | 3 to 4 | 26956 to 34045 | 24 to 7113 | starts between two chapter marks, 2:48 before the credits; a title at its end. With `--to 1415800` (the title kept): 26956 to 33868 |

Left for later: H.264 only (HEVC and MPEG-2 need their cutters wired in and
their own checks); progressive video only. Held by
`tests/test_segment_replacer.py` (a made episode and scene; skipped when the
machine has no ffmpeg with libx264 to make them).

## Where a ported tool is not the Python tool

Each was found while porting; the maintainer has been told. Everything else
is held against the Python code by `tests/test_crc_tool.py`,
`tests/test_tmm_cleaner.py`, `tests/test_mkv_lossless_keeper.py`,
`tests/test_mkv_splitter.py`, `tests/test_media_comparator.py`, `tests/test_video_renamer.py` and
`tests/test_audio_comparison_analysis.py`.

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

- **`video_renamer`, the sound the Peak, Invariant and MFCC modes hear**: two
  minutes of one channel, as meant (maintainer, 2026-12-06). The Python tool
  puts ffmpeg's `-t` after the output's name, where it is ignored, so it reads
  to the end of the file, and it takes a stereo track's samples for one
  channel's. What is made of the sound is the same: the tests give the Python
  code the sound read rightly, and the scores agree.
- **`video_renamer`, Chromaprint's scores** are within 0.002 of the Python
  tool's: the library is the same, the resampling before it is not `fpcalc`'s
  to the last bit.
- **`video_renamer`, `.m2ts` files** are listed once, and a name that merely
  ends in "ts" is not taken for a video (the Python list has `ts` without its
  dot).
- **`video_renamer`, the cache** keeps a fingerprint with what it was made
  with (the sound track, the start offset, the algorithm), so a changed
  setting is heeded at once; the Python tool gives the old one until the cache
  is cleared. It is also emptied after a rename (it goes by file name).
- **`video_renamer`, files whose lengths differ by more than 5 seconds** are
  compared like any other. The Python tool's MFCC and Perceptual Hash
  modes leave such a pair out, but only when an earlier run in the same window
  happened to keep both lengths.
- **`video_renamer`, two files matched to one episode** are both marked
  Conflict and neither is renamed (maintainer, 2026-12-06). The Python tool
  shows both as Matched and renames both, which gives one a wrong name when
  they are in different folders. It cannot happen in the correlation mode,
  where a reference is taken once.
- **`video_renamer`, the page**: the language box is there for the sound modes
  only (the Python window has the code for it, not connected); files can be
  renamed once the run has ended, not in the middle of it; a run that was
  stopped or failed says so (the Python window always ends on "Matching
  complete"); the list starts sorted A to Z; hovering a file shows every
  reference's score; a folder can be dropped on its box.

- **`audio_comparison_analysis`, which track**: any audio track of a file can
  be taken, by the list or by its language, and one file can be listed once
  for each of its tracks. The Python tool only ever reads a file's first.
  Of a track in a file with others, the length, size and bitrate are the
  track's own (the Python tool takes the whole file's, and calls a track
  damaged when the film's picture is half a second longer).
- **`audio_comparison_analysis`, the same audio** (maintainer, 2026-12-07): a
  track that is the reference's very samples, at the same time or shifted, is
  said to be, above any score, with what differs all the same: the volume tag
  of AC-3 and E-AC-3 (dialnorm) and the start in the file. (Two releases of
  one episode turned out to be one encode with that tag changed.)
- **`audio_comparison_analysis`, not the same audio** (maintainer,
  2026-12-07): when no one delay fits (the pieces' delays are all over the
  place), the track does not match, and is not compared moment by moment. The
  Python tool's test cannot fail: it asks for a confidence of 0.7, and noise
  has 7. A clean step in the delay (a splice) is still a match.
- **`audio_comparison_analysis`, the settings are what they were meant to be**
  (maintainer, 2026-12-07). The Python window's boxes keep two decimals, so it
  works with a clip warning of 0.00 instead of 0.001 (every file is marked as
  clipping), a limiting ratio of 0.01 instead of 0.005, and others. The
  settings that nothing reads are not in the page (crest reference, the
  loudness range's three, NR cutoff and drop, SCC confidence).
- **`audio_comparison_analysis`, a small lossy file** is decoded to 32-bit
  floats like a large one; the Python tool gets 16-bit samples of it.
- **`audio_comparison_analysis`, the sentence about a file** tells of a
  loudness offset; the Python tool writes it before it knows of one.
- **`audio_comparison_analysis`, the pictures** are drawn by the page at the
  size they are shown, not saved as PNG files, and the spectrogram's pitches
  are where its scale says (the Python picture has an even scale beside a mel
  one). The first file added is the reference until another is chosen.

## Come back to later

- **`media_comparator`, "Analyze Container Delay"**: left out of the first
  port. It needs a track written out by mkvextract to hash it (the one place
  in the first batch that writes a work file); whether to keep it, and how,
  is the maintainer's to decide.
- **`audio_comparison_analysis`, further checks** the maintainer has in mind
  from before the port: what was added or taken out at which moment (the
  difference of two aligned tracks, second by second), every measurement per
  channel, fake 24-bit and fake high-rate tracks.
