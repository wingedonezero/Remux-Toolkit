"""MKV Lossless Keeper held against the Python tool's own code
(python/remux_toolkit/tools/mkv_lossless_keeper/mkv_lossless_keeper_core.py),
on files made by our ffmpeg and muxed by the installed mkvmerge."""

import dataclasses
import itertools
import shutil
import subprocess
from pathlib import Path

import pytest

from helpers import FFMPEG, fresh_signals, python_module, rtk_tool

core = python_module("mkv_lossless_keeper", "mkv_lossless_keeper_core")

pytestmark = pytest.mark.skipif(shutil.which("mkvmerge") is None, reason="MKVToolNix is not installed")

CODECS = [
    ("DTS", "A_DTS"), ("DTS-HD Master Audio", "A_DTS"), ("DTS-HD High Resolution Audio", "A_DTS"), ("DTS Express", "A_DTS"),
    ("DTS-ES", "A_DTS"), ("TrueHD Atmos", "A_TRUEHD"), ("TrueHD", ""), ("AC-3", "A_AC3"), ("AC-3 Dolby Surround EX", "A_AC3"),
    ("E-AC-3", "A_EAC3"), ("E-AC-3 Atmos", "A_EAC3"), ("eac3", ""), ("AAC", "A_AAC"), ("AAC", "A_AAC/MPEG4/LC"),
    ("MP3", "A_MPEG/L3"), ("MP2", "A_MPEG/L2"), ("MPEG-1 Audio", ""), ("Opus", "A_OPUS"), ("Vorbis", "A_VORBIS"),
    ("FLAC", "A_FLAC"), ("ALAC", "A_ALAC"), ("PCM", "A_PCM/INT/LIT"), ("pcm", ""), ("WavPack", "A_WAVPACK4"),
    ("?", ""), ("", ""), ("Something New", "A_NEW"), ("x", "a_ac3"), ("x", "a_dtſ"), ("x", "s_aß"),
    ("wavpacK", ""), ("SubRip/SRT", "S_TEXT/UTF8"), ("SubStationAlpha", "S_TEXT/ASS"), ("HDMV PGS", "S_HDMV/PGS"),
    ("VobSub", "S_VOBSUB"), ("HDMV TextST", "S_HDMV/TEXTST"), ("x", "S_SSA"), ("DVB subtitles", "S_DVBSUB"),
]


def test_classify():
    got = rtk_tool("mkv_lossless_keeper", "classify", stdin=[list(c) for c in CODECS])
    assert got == [[core.classify_audio(*c), core.classify_subtitle(*c)] for c in CODECS]


LANG_TEXTS = ["", "eng", "eng, jpn", " ENG;Jpn  spa,,", "en\tja\nes", ",;", "English, 日本語", "eng jpn　kor", "pt-BR, zh-Hans"]


def test_lang_lists():
    assert rtk_tool("mkv_lossless_keeper", "langs", stdin=LANG_TEXTS) == [core.parse_lang_list(t) for t in LANG_TEXTS]


def ffmpeg(*args: str) -> None:
    # -strict -2 (experimental encoders: DTS, TrueHD, Opus, Vorbis) is an option of the output
    subprocess.run([str(FFMPEG), "-v", "error", "-y", *args[:-1], "-strict", "-2", args[-1]], check=True)


@pytest.fixture(scope="module")
def media(tmp_path_factory: pytest.TempPathFactory) -> Path:
    """One folder of files that between them reach every branch of the plan."""
    root = tmp_path_factory.mktemp("keeper")
    video = ["-f", "lavfi", "-i", "testsrc=d=1:s=160x120:r=24"]
    tone = ["-f", "lavfi", "-i", "sine=d=1:r=48000"]
    srt = root / "lines.srt"
    srt.write_text("1\n00:00:00,100 --> 00:00:00,900\nHello\n")

    tracks = [  # codec, language, title
        ("ac3", "eng", "Surround"), ("eac3", "jpn", ""), ("aac", None, ""), ("flac", "eng", "Lossless"), ("mp2", "spa", ""),
        ("truehd", "eng", ""), ("dca", "fre", ""), ("pcm_s16le", "jpn", ""), ("libopus", "ger", ""), ("opus", "ger", ""),
        ("vorbis", "eng", ""),
    ]
    have = subprocess.run([str(FFMPEG), "-v", "error", "-encoders"], capture_output=True, text=True).stdout
    tracks = [t for t in tracks if f" {t[0]} " in have]
    args = [*video]
    for _ in tracks:
        args += tone
    args += ["-i", str(srt), "-i", str(srt), "-i", str(srt), "-map", "0:v"]
    for i, (codec, lang, title) in enumerate(tracks):
        args += ["-map", f"{i + 1}:a", f"-c:a:{i}", codec, f"-ac:a:{i}", "2"]
        if lang:
            args += [f"-metadata:s:a:{i}", f"language={lang}"]
        if title:
            args += [f"-metadata:s:a:{i}", f"title={title}"]
    n = len(tracks)
    args += ["-map", f"{n + 1}:s", "-map", f"{n + 2}:s", "-map", f"{n + 3}:s", "-c:s:0", "srt", "-c:s:1", "ass", "-c:s:2", "srt",
             "-metadata:s:s:0", "language=eng", "-metadata:s:s:1", "language=jpn", "-metadata:s:s:1", "title=Signs",
             "-c:v", "mpeg4", "-metadata", "title=Disc 1 Title 3"]
    ffmpeg(*args, str(root / "Full Disc.mkv"))
    ffmpeg(*video, *tone, "-map", "0:v", "-map", "1:a", "-c:v", "mpeg4", "-c:a", "ac3", "-metadata", "title=Only Lossy",
           str(root / "only lossy.mkv"))
    ffmpeg(*video, *tone, "-map", "0:v", "-map", "1:a", "-c:v", "mpeg4", "-c:a", "flac", str(root / "clean.mkv"))
    ffmpeg(*tone, *tone, "-map", "0:a", "-map", "1:a", "-c:a:0", "flac", "-c:a:1", "aac", "-metadata:s:a:1", "language=pt-BR",
           str(root / "audio only.MKV"))
    (root / "not an mkv.mkv").write_text("this is text")
    srt.unlink()
    return root


def files_of(root: Path) -> list[str]:
    return [str(root / n) for n in ("Full Disc.mkv", "only lossy.mkv", "clean.mkv", "audio only.MKV", "not an mkv.mkv", "gone.mkv")]


def as_dict(value):
    return dataclasses.asdict(value)


def test_analyze(media: Path):
    got = rtk_tool("mkv_lossless_keeper", "analyze", *files_of(media))
    want = [as_dict(core.analyze_file(f)) for f in files_of(media)]
    assert len(got[0]["audio"]) >= 8 and len(got[0]["subs"]) == 3 and got[0]["title"] == "Disc 1 Title 3"
    assert {t["category"] for t in got[0]["audio"]} >= {"ac3", "eac3", "aac", "mp3", "dts_core", None}
    for g, w in zip(got, want):
        if w["error"].startswith("analyze failed"):  # the reason is Python's own wording
            assert g["error"].startswith("analyze failed") and g["audio"] == []
        else:
            assert g == w


FILTERS = [
    # audio cats, audio langs, sub cats, sub langs, keep_und, clear_title
    ({"dts_core", "dts_hra", "ac3", "eac3", "aac", "mp3"}, "", set(), "", True, True),   # the defaults
    ({"dts_core", "dts_hra", "ac3", "eac3", "aac", "mp3"}, "", set(), "", True, False),
    (set(), "", set(), "", True, False),                                                # nothing asked
    (set(), "", set(), "", True, True),                                                 # only the title
    (set(), "eng", set(), "", True, False),
    (set(), "en, ja", set(), "", False, False),
    (set(), "english", set(), "eng", False, False),
    (set(), "ger", set(), "", True, False),
    (set(), "xxx", set(), "", False, False),                                            # would leave no audio
    (set(), "", {"srt"}, "", True, False),
    (set(), "", {"srt", "ass"}, "", True, False),                                       # no subtitles left
    (set(), "", {"pgs", "vobsub"}, "jpn", False, False),
    ({"opus", "vorbis", "mp3"}, "eng jpn", {"ass"}, "eng", True, True),
    ({"aac"}, "por", set(), "", True, False),
    ({"ac3"}, "", set(), "", True, False),
]


def flags(f) -> list[str]:
    cats, langs, sub_cats, sub_langs, keep_und, clear_title = f
    out = ["--remove", ",".join(sorted(cats)), "--audio-langs", langs, "--sub-remove", ",".join(sorted(sub_cats)),
           "--sub-langs", sub_langs]
    return out + ([] if keep_und else ["--no-keep-und"]) + (["--clear-title"] if clear_title else [])


def settings(f):
    cats, langs, sub_cats, sub_langs, keep_und, clear_title = f
    return core.FilterSettings(audio_remove_cats=set(cats), audio_keep_langs=core.parse_lang_list(langs),
                               sub_remove_cats=set(sub_cats), sub_keep_langs=core.parse_lang_list(sub_langs),
                               keep_und=keep_und, clear_title=clear_title)


@pytest.mark.parametrize("f", FILTERS, ids=range(len(FILTERS)))
def test_plan(media: Path, f):
    files = files_of(media)[:5]
    got = rtk_tool("mkv_lossless_keeper", "plan", *flags(f), *files)
    for path, g in zip(files, got):
        fa = core.analyze_file(path)
        plan = core.plan_for_file(fa, settings(f))
        out_path = core.next_output_path(path)
        want = as_dict(plan) | {"out_path": out_path, "command": core.build_command(fa, plan, out_path), "noop": settings(f).is_noop()}
        if want["skip"] and want["skip"].startswith("error: analyze failed"):
            assert g["skip"].startswith("error: analyze failed")
        else:
            assert g == want, path


def test_output_name_counts_up(tmp_path: Path):
    src = tmp_path / "Name.v2.mkv"
    for taken in ("Name.v2.mkv", "Name.v2 (1).mkv", "Name.v2 (2).mkv"):
        (tmp_path / taken).write_bytes(b"")
    (tmp_path / "Name.v2 (3).mkv").symlink_to(tmp_path / "nowhere")  # a broken link is not in the way, as os.path.exists has it
    got = rtk_tool("mkv_lossless_keeper", "plan", "--clear-title", str(src))[0]["out_path"]
    assert got == core.next_output_path(str(src)) == str(tmp_path / "Name.v2 (3).mkv")


def test_expand(media: Path, tmp_path: Path):
    (tmp_path / "Season 2").mkdir()
    (tmp_path / "Season 1" / "Extras").mkdir(parents=True)
    for rel in ("b.mkv", "A.MKV", "notes.txt", "Season 2/x.mkv", "Season 1/y.mkv", "Season 1/Extras/z.Mkv", "mkv"):
        (tmp_path / rel).write_bytes(b"")
    got = rtk_tool("mkv_lossless_keeper", "expand", str(tmp_path), str(media / "clean.mkv"), str(tmp_path / "notes.txt"))
    assert got == [str(tmp_path / r) for r in ("A.MKV", "b.mkv", "Season 1/y.mkv", "Season 1/Extras/z.Mkv", "Season 2/x.mkv")] + [
        str(media / "clean.mkv")
    ]


def python_process(files: list[str], f):
    worker = core.ProcessWorker([core.analyze_file(p) for p in files], settings(f))
    fresh_signals(worker)
    worker.run()
    return {
        "log": [line for (line,) in worker.log.calls],
        "progress": [list(c) for c in worker.progress.calls],
        "file_progress": [list(c) for c in worker.file_progress.calls],
        "results": [list(r) for r in worker.finished_all.calls[0][0]],
    }


@pytest.mark.parametrize("f", [FILTERS[0], FILTERS[5], FILTERS[10], FILTERS[12], FILTERS[8]], ids=["defaults", "langs", "no-subs", "mixed", "no-audio-left"])
def test_process(media: Path, tmp_path: Path, f):
    ours, theirs = tmp_path / "ours", tmp_path / "theirs"
    shutil.copytree(media, ours)
    shutil.copytree(media, theirs)
    # a name already taken: the output counts on
    for root in (ours, theirs):
        (root / "Full Disc (1).mkv").write_bytes(b"taken")

    want = python_process(files_of(theirs), f)
    got = rtk_tool("mkv_lossless_keeper", "process", *flags(f), *files_of(ours))

    def there(value):
        if isinstance(value, str):
            return value.replace(str(theirs), str(ours))
        if isinstance(value, dict):
            return {k: there(v) for k, v in value.items()}
        return [there(v) for v in value] if isinstance(value, list) else value

    want = there(want)
    for key in ("progress", "results"):
        got_rows, want_rows = got[key], want[key]
        assert len(got_rows) == len(want_rows)
        for g, w in zip(got_rows, want_rows):
            if key == "results" and "analyze failed" in w[2]:
                assert g[:2] == w[:2] and "analyze failed" in g[2]
            else:
                assert g == w
    assert [l for l in got["log"] if "analyze failed" not in l] == [l for l in want["log"] if "analyze failed" not in l]
    # mkvmerge says its percent as it goes: the first and last are certain, and none goes backwards
    for name in {n for _p, n in want["file_progress"]}:
        mine = [p for p, n in got["file_progress"] if n == name]
        assert mine[0] == 0 and mine[-1] == 100 and mine == sorted(mine)

    # the files written are the same files: same names, same tracks
    assert sorted(p.name for p in ours.iterdir()) == sorted(p.name for p in theirs.iterdir())
    for out in sorted(ours.glob("* (*).mkv")):
        if out.read_bytes() == b"taken":
            continue
        mine, other = as_dict(core.analyze_file(str(out))), as_dict(core.analyze_file(str(theirs / out.name)))
        mine["path"] = other["path"] = ""
        assert mine == other and not mine["error"]


def test_process_reports_what_it_did(media: Path, tmp_path: Path):
    work = tmp_path / "work"
    shutil.copytree(media, work)
    got = rtk_tool("mkv_lossless_keeper", "process", *flags(FILTERS[0]), *files_of(work))
    by_name = {Path(path).name: (status, detail) for path, status, detail in got["results"]}
    assert by_name["Full Disc.mkv"][0] == "success" and "verified OK" in by_name["Full Disc.mkv"][1]
    assert by_name["only lossy.mkv"] == ("skipped", "would remove ALL audio tracks — skipped for safety")
    assert by_name["clean.mkv"] == ("skipped", "nothing matches the filters — nothing to change")
    assert by_name["not an mkv.mkv"][0] == "skipped" and by_name["gone.mkv"][0] == "skipped"
    out = core.analyze_file(str(work / "Full Disc (1).mkv"))
    assert out.title == "" and out.n_video == 1 and len(out.subs) == 3
    assert all(t.category is None or t.category in ("opus", "vorbis") for t in out.audio) and out.audio
    # the sources are as they were
    assert (work / "Full Disc.mkv").read_bytes() == (media / "Full Disc.mkv").read_bytes()
    assert not (work / "only lossy (1).mkv").exists() and not (work / "clean (1).mkv").exists()
