"""The MKV splitter held against the Python tool's own code
(python/remux_toolkit/tools/mkv_splitter/): the analysis on generated chapter
layouts, every small rule on lists of inputs, and real files cut by mkvmerge."""

import os
import random
import shlex
import shutil
import subprocess
from pathlib import Path

import pytest

from helpers import FFMPEG, python_module, rtk_tool

core = python_module("mkv_splitter", "mkv_splitter_core")
gui = python_module("mkv_splitter", "mkv_splitter_gui")

MODES = ["Time-based Grouping", "Pattern Recognition", "Statistical Gap Analysis", "Shortest Chapter Analysis",
         "Manual Episode Count", "Remove Chapters from End", core.MANUAL_CHAPTERS_MODE, core.MANUAL_TIMESTAMPS_MODE]


def stamp(ns: int) -> str:
    s, frac = divmod(ns, 10**9)
    return f"{s // 3600:02d}:{s % 3600 // 60:02d}:{s % 60:02d}.{frac:09d}"


def layouts(rng: random.Random):
    """Chapter lists as discs have them, and the odd ones."""
    minute = 60 * 10**9
    titles = ["", "", "Opening", "Part A", "Part B", "Ending", "Preview", "Chapter 01", "次回予告", "OP", "credits"]

    def disc(episodes, parts, jitter, equal, tail):
        starts, at = [], 0
        for _ in range(episodes):
            for length in parts:
                starts.append(at)
                at += int(max(0.05, length + (0 if equal else rng.uniform(-jitter, jitter))) * minute)
        for length in tail:
            starts.append(at)
            at += int(length * minute)
        return starts, at

    shapes = [
        [1.5, 10.2, 10.4, 1.5, 0.5], [1.5, 21.0, 1.2], [23.7], [0.3, 1.5, 9.0, 12.0, 1.5], [11.8, 11.9], [1.5, 6.0, 6.0, 6.0, 4.0, 1.0],
        [2.7, 18.0, 3.0], [0.4, 22.0, 0.4, 0.9],
    ]
    for _ in range(140):
        parts = rng.choice(shapes)
        starts, end = disc(rng.randint(1, 13), parts, rng.choice([0.0, 0.2, 1.5]), rng.random() < 0.35,
                           rng.choice([[], [], [1.5], [0.5, 0.5], [1.4, 1.5, 0.3]]))
        if rng.random() < 0.15:
            starts = [s + rng.randint(1, 999_999_999) for s in starts]
        chapters = [[stamp(s), rng.choice(titles)] for s in starts]
        if rng.random() < 0.08:  # a chapter that names no start
            chapters[rng.randrange(len(chapters))][0] = ""
        if rng.random() < 0.05:  # a time cut short, as a hand-made chapter file has them
            chapters[rng.randrange(len(chapters))][0] = "00:12:30"
        yield {"duration": end + rng.choice([0, 0, 1, 500_000_000, 41_708_333]), "chapters": chapters}
    yield {"duration": 0, "chapters": [[stamp(0), ""]]}
    yield {"duration": 90 * minute, "chapters": []}
    yield {"duration": 90 * minute, "chapters": [[stamp(0), "only"]]}
    yield {"duration": 90 * minute, "chapters": [["", ""], ["", ""]]}
    yield {"duration": 45 * minute, "chapters": [[stamp(0), ""], [stamp(40 * minute), ""], [stamp(20 * minute), "out of order"]]}
    yield {"duration": 1, "chapters": [[stamp(0), ""], [stamp(5 * minute), "past the end"]]}
    yield {"duration": 30 * minute, "chapters": [["bad", ""]]}
    yield {"duration": 30 * minute, "chapters": [["00:00:00.000000000", ""], ["0:10:xx", ""]]}


def cases():
    rng = random.Random(20261206)
    stamps = ["", "21:30", "21:30, 44:10.500", "44:10, 21:30, 21:30", "0:00, 95:00", "90", "1:02:03.123456789; 600s\n1500ms",
              "23:60", "abc", "999:00"]
    out = []
    for info in layouts(rng):
        n = len(info["chapters"])
        for mode in MODES:
            out.append({
                "info": info, "mode": mode,
                "min": rng.choice([15.0, 15.0, 8.0, 5.5, 20.0, 0.1]),
                "episodes": rng.choice([2, 3, 4, 6, 12, 1, n, n + 1]) if mode != "Remove Chapters from End" else rng.choice([1, 1, 2, 3, n, n + 2]),
                "target": rng.choice([23.0, 23.0, 23 + 40 / 60, 24.0, 11.5, 45.0, 22.5, 0.5]),
                "chapters": sorted(rng.sample(range(0, n + 3), k=min(n + 3, rng.randint(0, 4)))) if n else [7],
                "timestamps": rng.choice(stamps),
            })
    return out


def python_answer(case):
    info = {"container": {"properties": {"duration": case["info"]["duration"]}},
            "chapters": [{"properties": {"time_start": t or None, "title": title}} for t, title in case["info"]["chapters"]]}
    answer = {}
    try:
        answer["rows"] = [{k: r[k] for k in ("num", "start_min", "duration_min", "title", "start_str")} for r in core.build_chapter_rows(info)]
    except Exception as e:  # noqa: BLE001 - whatever the Python tool would show
        answer["rows_error"] = str(e)
    try:
        log, points = core.analyze_chapters(info, case["min"], case["episodes"], case["mode"], case["target"],
                                            manual_chapters=case["chapters"], manual_timestamps=case["timestamps"])
        answer["log"], answer["split_points"] = log, [str(p) for p in points]
    except Exception as e:  # noqa: BLE001
        answer["error"] = str(e)
    return answer


def test_analysis_on_generated_discs():
    all_cases = cases()
    got = rtk_tool("mkv_splitter", "cases", stdin=all_cases)
    assert len(got) == len(all_cases) > 1000
    reached = set()
    for case, g in zip(all_cases, got):
        want = python_answer(case)
        label = (case["mode"], case["info"]["duration"], len(case["info"]["chapters"]))
        # a chapter time that cannot be read stops both; the wording of why is each language's own
        if "rows_error" in want or ("error" in want and "min()" not in want["error"]):
            assert ("rows_error" in g) == ("rows_error" in want) and ("error" in g) == ("error" in want), label
            continue
        assert g == want, label
        for mark in ("Disc divides evenly", "Near-tie", "snapped to Chapter", "Found repeating pattern", "Fuzzy match", "Gap stats",
                     "Shortest chapter in gap", "Splitting before chapter", "cannot be a split point", "Resulting part durations",
                     "Duplicate timestamp", "not in ascending order", "Only one gap", "Warning: Found", "keeping it with the last"):
            if mark in g.get("log", ""):
                reached.add(mark)
    assert len(reached) == 15, reached  # the generated discs reach every branch worth the name


TOKENS = ["21:30", "1:02:03", "01:02:03.5", "0:00", "95:00", "99:59.999999999", "100:00", "5:60", "1:60:00", "1:5:7", "12:34:56.1234567891",
          ":30", "30:", "1::2", "a:b", "90", "90s", "90S", "1500ms", "1500MS", "250us", "1.5s", ".5s", "1.s", "0s", "3599.9999999999s",
          "86400s", "1e3s", "90 s", " 44:10.500 ", "", "   ", "12.5", "1:2:3:4", "-1:00", "+1:00", "１２:００", "0.0000004s", "59.9999999996s",
          "7199.5s", "123456789:00:00", "99999999999999999999:00:00", "0:0", "00:00:00.000000000"]


def test_timestamps():
    got = rtk_tool("mkv_splitter", "timestamps", stdin=TOKENS)
    for token, g in zip(TOKENS, got):
        try:
            want = list(core.normalize_timestamp(token))
        except ValueError as e:
            want = {"error": str(e)}
        if token in ("１２:００", "99999999999999999999:00:00"):  # full-width digits and a number past 64 bits: refused here
            assert "error" in g
            continue
        assert g == want, repr(token)


LISTS = ["21:30", "21:30, 44:10.500", "44:10, 21:30", "21:30; 21:30\n00:21:30", "0:00, 10:00", ",;\n", "", "10:00, nope", "600s, 10:00, 5:00",
         "1:00:00\n\n2:00:00;;3:00:00,", " 5:00 ,  6:00 ", "90"]


def test_timestamp_lists():
    got = rtk_tool("mkv_splitter", "lists", stdin=LISTS)
    for text, g in zip(LISTS, got):
        try:
            want = [list(part) for part in core.parse_timestamp_list(text)]
        except ValueError as e:
            want = {"error": str(e)}
        assert g == want, repr(text)


TARGETS = ["23:40", "23", "23.5", "0", "0:00", "", "  ", "23:", ":40", "abc", "23:4", "23:400", "999", "1:02:03", " 24:00 ", "23.", ".5",
           "-5", "+5", "1e1", "0:30"]


def test_target_duration():
    got = rtk_tool("mkv_splitter", "targets", stdin=TARGETS)
    for text, g in zip(TARGETS, got):
        try:
            want = {"minutes": gui.parse_target_duration(text)}
        except ValueError as e:
            want = {"error": str(e)}
        assert g == want, repr(text)
    minutes = [23.0, 23 + 40 / 60, 23.6667, 23.999, 23.9917, 0.0, 0.5, 59.99999, 120.25, 22.5083, 1 / 3]
    assert rtk_tool("mkv_splitter", "minutes", stdin=minutes) == [gui.format_target_duration(m) for m in minutes]


def test_commands():
    items = [
        {"path": "/media/Disc 1/Show t00.mkv", "points": ["6", "11"], "mods": [], "kind": "chapters"},
        {"path": "/media/Show.v2.final.mkv", "points": ["00:21:30.000000000", "00:44:10.500000000"], "mods": [[1, "jpn"], [2, ""]], "kind": "timestamps"},
        {"path": "relative.mkv", "points": [], "mods": [[0, "eng"]], "kind": "chapters"},
        {"path": "", "points": ["2"], "mods": [], "kind": "chapters"},
        {"path": "/a/b/noext", "points": ["2"], "mods": [], "kind": "other"},
    ]
    got = rtk_tool("mkv_splitter", "commands", stdin=items)
    for item, g in zip(items, got):
        mods = [{"tid": tid, "language": lang} for tid, lang in item["mods"]]
        assert g == core.generate_mkvmerge_command(item["path"], item["points"], mods, item["kind"])


COMMAND_LINES = ['mkvmerge -o "/a b/out.mkv" --split chapters:3,5 "/a b/in.mkv"', "", "   ", "a  b\tc\nd", "'single quoted' x", 'a"b c"d',
                 '"say \\"hi\\" \\\\ \\n"', "a\\ b c", '""', "'' x", '"unclosed', "'unclosed", "trailing\\", '--language 1:"jpn" x',
                 "a'b\"c'd", 'é "日本語 ファイル.mkv"', '"a\\']


def test_shlex():
    got = rtk_tool("mkv_splitter", "shlex", stdin=COMMAND_LINES)
    for text, g in zip(COMMAND_LINES, got):
        try:
            want = {"words": shlex.split(text)}
        except ValueError as e:
            want = {"error": str(e)}
        assert g == want, repr(text)


def test_drop_notes(tmp_path: Path):
    folder, mkv, other = tmp_path / "Season 1", tmp_path / "Disc.MKV", tmp_path / "clip.mp4"
    folder.mkdir()
    mkv.write_bytes(b"")
    other.write_bytes(b"")
    items = [
        ({"paths": [str(mkv)], "mode": "Time-based Grouping"}, "Loaded file: Disc.MKV"),
        ({"paths": [str(other)], "mode": "Time-based Grouping"}, "'clip.mp4' is not an .mkv - analysis will probably fail."),
        ({"paths": [str(folder)], "mode": "Time-based Grouping"}, "This is a folder. Folder input only works in 'Remove Chapters from End' mode."),
        ({"paths": [str(folder)], "mode": "Remove Chapters from End"}, "Loaded folder: Season 1"),
        ({"paths": [str(mkv), str(other)], "mode": "Pattern Recognition"}, "2 items dropped - using the first: Disc.MKV"),
        ({"paths": [str(other), str(mkv)], "mode": "Pattern Recognition"},
         "2 items dropped - using the first: clip.mp4\n'clip.mp4' is not an .mkv - analysis will probably fail."),
    ]
    assert rtk_tool("mkv_splitter", "notes", stdin=[i for i, _ in items]) == [want for _, want in items]


# ---- real files ----

pytestmark_files = pytest.mark.skipif(shutil.which("mkvmerge") is None, reason="MKVToolNix is not installed")


def make_mkv(path: Path, seconds: int, chapter_starts: list[float], titles: bool = True, extra: list[str] = ()) -> Path:
    meta = path.with_suffix(".ffmeta")
    lines = [";FFMETADATA1"]
    for i, start in enumerate(chapter_starts):
        end = chapter_starts[i + 1] if i + 1 < len(chapter_starts) else seconds
        lines += ["[CHAPTER]", "TIMEBASE=1/1000", f"START={int(start * 1000)}", f"END={int(end * 1000)}"]
        if titles:
            lines.append(f"title=Chapter {i + 1:02d}")
    meta.write_text("\n".join(lines) + "\n")
    subprocess.run(
        [str(FFMPEG), "-v", "error", "-y", "-f", "lavfi", "-i", f"testsrc=d={seconds}:s=160x120:r=10", "-f", "lavfi", "-i",
         f"sine=d={seconds}:r=48000", "-i", str(meta), "-map", "0:v", "-map", "1:a", "-map_metadata", "2", "-map_chapters", "2",
         "-c:v", "mpeg4", "-g", "10", "-c:a", "ac3", "-metadata:s:a:0", "language=jpn", *extra, str(path)],
        check=True,
    )
    meta.unlink()
    return path


@pytest.fixture(scope="module")
def disc(tmp_path_factory: pytest.TempPathFactory) -> Path:
    """Four 'episodes' of 30 s, each an opening, two parts and an ending."""
    root = tmp_path_factory.mktemp("splitter")
    starts = [e * 30 + offset for e in range(4) for offset in (0, 3, 14, 27)]
    make_mkv(root / "Show Disc 1.mkv", 120, starts)
    return root


@pytestmark_files
def test_info_is_pythons(disc: Path, tmp_path: Path):
    plain = make_mkv(tmp_path / "no chapters.mkv", 3, [])
    untitled = make_mkv(tmp_path / "untitled.mkv", 6, [0, 2, 4], titles=False)
    for path in (disc / "Show Disc 1.mkv", plain, untitled):
        want, error = core.get_mkv_info(str(path))
        assert error is None
        got = rtk_tool("mkv_splitter", "info", str(path))
        assert got["duration"] == want["container"]["properties"]["duration"]
        assert got["chapters"] == [[c["properties"]["time_start"] or "", c["properties"]["title"] or ""] for c in want["chapters"]]
        assert got["tracks"] == [
            {"id": t["id"], "type": t["type"], "codec": t["codec"], "language": t["properties"].get("language", "und")}
            for t in want["tracks"]
        ]
    assert len(rtk_tool("mkv_splitter", "info", str(disc / "Show Disc 1.mkv"))["chapters"]) == 16
    assert rtk_tool("mkv_splitter", "info", str(plain))["chapters"] == []
    # nothing was left behind by reading the chapters
    assert sorted(p.name for p in tmp_path.iterdir()) == ["no chapters.mkv", "untitled.mkv"]


@pytestmark_files
def test_info_errors_are_pythons(tmp_path: Path):
    missing = str(tmp_path / "gone.mkv")
    _info, error = core.get_mkv_info(missing)
    assert rtk_tool("mkv_splitter", "info", missing)["error"] == error
    junk = tmp_path / "junk.mkv"
    junk.write_text("not a matroska file")
    _info, error = core.get_mkv_info(str(junk))
    assert rtk_tool("mkv_splitter", "info", str(junk)).get("error") == error


@pytestmark_files
@pytest.mark.parametrize("mode,flags", [
    ("Time-based Grouping", ["--target", "0.5"]),
    ("Pattern Recognition", ["--min", "0.15"]),
    ("Statistical Gap Analysis", ["--min", "0.15"]),
    ("Shortest Chapter Analysis", ["--min", "0.15"]),
    ("Manual Episode Count", ["--min", "0.15", "--episodes", "4"]),
    ("Remove Chapters from End", ["--episodes", "3"]),
    (core.MANUAL_CHAPTERS_MODE, ["--chapters", "5,9,1,40"]),
    (core.MANUAL_TIMESTAMPS_MODE, ["--timestamps", "0:30, 1:00.5, 90s"]),
])
def test_analyze_a_file(disc: Path, mode: str, flags: list[str]):
    path = str(disc / "Show Disc 1.mkv")
    got = rtk_tool("mkv_splitter", "analyze", path, "--mode", mode, *flags)
    opt = dict(zip(flags[::2], flags[1::2]))
    info, _ = core.get_mkv_info(path)
    log, points = core.analyze_chapters(
        info, float(opt.get("--min", 15.0)), int(opt.get("--episodes", 2)), mode, float(opt.get("--target", 23.0)),
        manual_chapters=[int(n) for n in opt.get("--chapters", "").split(",") if n], manual_timestamps=opt.get("--timestamps", ""))
    assert got["log"] == log and got["split_points"] == [str(p) for p in points]
    assert points or mode == "Statistical Gap Analysis", mode  # that mode finds no gap that stands out on an even disc


def parts_of(folder: Path) -> list[tuple[str, int, int]]:
    """The split files: name, chapters, and length to the tenth of a second."""
    out = []
    for part in sorted(folder.glob("*-split-*.mkv")):
        info, error = core.get_mkv_info(str(part))
        assert error is None
        out.append((part.name, len(info["chapters"]), round(info["container"]["properties"]["duration"] / 1e8)))
    return out


@pytestmark_files
@pytest.mark.parametrize("mode,flags,parts", [
    ("Time-based Grouping", ["--target", "0.5"], 4),
    (core.MANUAL_CHAPTERS_MODE, ["--chapters", "5,13"], 3),
    (core.MANUAL_TIMESTAMPS_MODE, ["--timestamps", "0:45"], 2),
])
def test_split_a_file(disc: Path, tmp_path: Path, mode: str, flags: list[str], parts: int):
    ours, theirs = tmp_path / "ours", tmp_path / "theirs"
    shutil.copytree(disc, ours)
    shutil.copytree(disc, theirs)
    kind = core.split_kind_for_mode(mode)

    analysis = rtk_tool("mkv_splitter", "analyze", str(ours / "Show Disc 1.mkv"), "--mode", mode, *flags)
    command = core.generate_mkvmerge_command(str(ours / "Show Disc 1.mkv"), analysis["split_points"], [{"tid": 1, "language": "eng"}], kind)
    assert rtk_tool("mkv_splitter", "commands", stdin=[
        {"path": str(ours / "Show Disc 1.mkv"), "points": analysis["split_points"], "mods": [[1, "eng"]], "kind": kind}]) == [command]
    ran = rtk_tool("mkv_splitter", "run", command)

    their_command = command.replace(str(ours), str(theirs))
    done = subprocess.run(shlex.split(their_command), capture_output=True, text=True)
    assert ran["code"] == done.returncode == 0
    # what mkvmerge said, line for line, as the Python tool's reader hands it on
    want_lines = [line.strip() for line in done.stdout.replace("\r\n", "\n").replace("\r", "\n").split("\n")]
    if want_lines and want_lines[-1] == "":
        want_lines.pop()
    def steady(lines):  # the percent lines depend on mkvmerge's own timing
        return [line.replace(str(theirs), str(ours)) for line in lines if not line.startswith("Progress:")]
    assert steady(ran["lines"]) == steady(want_lines)
    assert any(line.startswith("Progress: 100%") for line in ran["lines"])

    assert parts_of(ours) == parts_of(theirs)
    assert len(parts_of(ours)) == parts
    # the language change reached every part
    first, _ = core.get_mkv_info(str(ours / "Show Disc 1-split-001.mkv"))
    assert [t["properties"]["language"] for t in first["tracks"] if t["type"] == "audio"] == ["eng"]


@pytestmark_files
def test_run_reports_a_failure(tmp_path: Path):
    ran = rtk_tool("mkv_splitter", "run", f'mkvmerge -o "{tmp_path}/out.mkv" "{tmp_path}/missing.mkv"')
    assert ran["code"] == 2 and any("missing.mkv" in line for line in ran["lines"])
    assert rtk_tool("mkv_splitter", "run", '"unclosed')["error"] == "No closing quotation"
    assert "No such file" in rtk_tool("mkv_splitter", "run", "no-such-program-here x")["error"]


@pytestmark_files
def test_batch_over_a_folder(disc: Path, tmp_path: Path):
    folder = tmp_path / "Season"
    folder.mkdir()
    shutil.copy(disc / "Show Disc 1.mkv", folder / "b episode.mkv")
    make_mkv(folder / "a episode.MKV", 9, [0, 3, 6])
    make_mkv(folder / "c short.mkv", 4, [0])           # one chapter: nothing can be removed
    (folder / "d broken.mkv").write_text("junk")
    (folder / "notes.txt").write_text("x")
    (folder / "sub").mkdir()
    shutil.copy(disc / "Show Disc 1.mkv", folder / "sub" / "not looked at.mkv")

    files = sorted(os.path.join(folder, f) for f in os.listdir(folder) if f.lower().endswith(".mkv"))
    got = rtk_tool("mkv_splitter", "batch", str(folder), "--remove", "1", "--execute")
    assert got["files"] == files and len(files) == 4

    assert got["code"] == 0
    for made in folder.glob("*-split-*.mkv"):  # the Python tool is asked about the folder as it was
        made.rename(tmp_path / made.name)
    worker = gui.BatchAnalysisWorker(files, 1)
    worker.result.calls.clear()
    worker.run()
    (their_log, their_commands), = worker.result.calls
    assert got["log"] == their_log
    assert got["commands"] == [list(c) for c in their_commands] and len(their_commands) == 2
    for made in tmp_path.glob("*-split-*.mkv"):
        made.rename(folder / made.name)
    said = "\n".join(got["lines"])
    assert "--- [1/2] Processing: a episode.MKV ---" in said and "--- BATCH COMPLETE: 2/2 succeeded ---" in said
    assert got["lines"].count("  ✅ Done") == 2
    # each file became the part kept and the part cut off
    assert [n for n, _c, _d in parts_of(folder)] == ["a episode-split-001.mkv", "a episode-split-002.mkv",
                                                    "b episode-split-001.mkv", "b episode-split-002.mkv"]
    assert [c for _n, c, _d in parts_of(folder)] == [2, 1, 15, 1]
