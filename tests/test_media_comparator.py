"""The media comparator held against the Python tool's own code. "Compare
Streams" against python/remux_toolkit/tools/media_comparator/ as it stands;
"Aligned Audio Comparison" against the tool's first version (commit 114a22f),
where that method still has its body. The Python code is pointed at our
ffmpeg and ffprobe (first on PATH), so both sides ask the same programs."""

import importlib.util
import os
import re
import subprocess
import sys
from pathlib import Path

import pytest

from helpers import DIST, FFMPEG, ROOT, fresh_signals, python_module, rtk_tool

core = python_module("media_comparator", "media_comparator_core")

METHODS = {"Stream Copy": core.get_stream_hash_copied, "Full Decode": core.get_stream_hash_decoded,
           "Streamhash Muxer": core.get_stream_hash_streamhash, "Raw In-Memory Hash": None}


def steady(value):
    """ffmpeg names its own objects by their address in memory ("@ 0x55d0..."),
    which is another number every run."""
    if isinstance(value, str):
        return re.sub(r"@ 0x[0-9a-f]+", "@ 0x", value)
    if isinstance(value, dict):
        return {k: steady(v) for k, v in value.items()}
    return [steady(v) for v in value] if isinstance(value, list) else value


@pytest.fixture(autouse=True)
def our_programs_first(monkeypatch: pytest.MonkeyPatch):
    monkeypatch.setenv("PATH", f"{DIST}{os.pathsep}{os.environ['PATH']}")


@pytest.fixture(scope="module")
def first_version(tmp_path_factory: pytest.TempPathFactory):
    """The Python core of commit 114a22f, the last with the aligned compare written out."""
    source = subprocess.run(
        ["git", "-C", str(ROOT), "show", "114a22f:remux_toolkit/tools/media_comparator/media_comparator_core.py"],
        capture_output=True, text=True,
    )
    if source.returncode != 0:
        pytest.skip("commit 114a22f is not in this checkout's history")
    path = tmp_path_factory.mktemp("first") / "media_comparator_first.py"
    path.write_text(source.stdout)
    spec = importlib.util.spec_from_file_location("media_comparator_first", path)
    module = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(module)
    return module


def ffmpeg(*args: str) -> None:
    subprocess.run([str(FFMPEG), "-v", "error", "-y", *args], check=True)


@pytest.fixture(scope="module")
def media(tmp_path_factory: pytest.TempPathFactory) -> dict[str, Path]:
    root = tmp_path_factory.mktemp("comparator")
    video = ["-f", "lavfi", "-i", "testsrc=d=2:s=160x120:r=24"]
    tone = ["-f", "lavfi", "-i", "sine=d=2:r=48000:f=440"]
    other_tone = ["-f", "lavfi", "-i", "sine=d=2:r=48000:f=880"]
    srt = root / "lines.srt"
    srt.write_text("1\n00:00:00,100 --> 00:00:01,900\nHello\n")
    files = {}
    # the source: video, AC-3, FLAC, a subtitle
    files["a"] = root / "a.mkv"
    ffmpeg(*video, *tone, *other_tone, "-i", str(srt), "-map", "0:v", "-map", "1:a", "-map", "2:a", "-map", "3:s",
           "-c:v", "mpeg4", "-c:a:0", "ac3", "-c:a:1", "flac", "-c:s", "srt", str(files["a"]))
    # the same streams remuxed in another order, and one more audio track
    files["b"] = root / "b.mkv"
    ffmpeg("-i", str(files["a"]), *tone, "-map", "0:2", "-map", "0:0", "-map", "1:a", "-map", "0:1", "-map", "0:3",
           "-c", "copy", "-c:a:1", "aac", str(files["b"]))
    # the FLAC track as WAV in a file of its own: the same sound, other packets
    files["wav"] = root / "second.mka"
    ffmpeg("-i", str(files["a"]), "-map", "0:2", "-c:a", "pcm_s16le", str(files["wav"]))
    files["video_only"] = root / "video only.mkv"
    ffmpeg("-i", str(files["a"]), "-map", "0:0", "-c", "copy", str(files["video_only"]))
    files["text"] = root / "not media.mkv"
    files["text"].write_text("this is not a media file")
    # for the aligned compare: the tone, and the tone after 0.5 s of silence, both lossless
    files["tone"] = root / "tone.mka"
    ffmpeg("-f", "lavfi", "-i", "sine=d=2:r=48000:f=440", "-c:a", "flac", str(files["tone"]))
    files["late"] = root / "late.mka"
    ffmpeg("-f", "lavfi", "-i", "sine=d=2:r=48000:f=440,adelay=500", "-c:a", "flac", str(files["late"]))
    files["late2"] = root / "late two tracks.mka"
    ffmpeg("-i", str(files["late"]), *other_tone, "-map", "1:a", "-map", "0:a", "-c:a", "flac", str(files["late2"]))
    srt.unlink()
    return files


def test_streams(media):
    for key in ("a", "b", "wav"):
        want, error = core.get_stream_info(str(media[key]))
        assert error is None
        got = rtk_tool("media_comparator", "streams", str(media[key]))
        assert got == [{"index": s["index"], "codec_type": s.get("codec_type", ""), "codec_name": s.get("codec_name", "")} for s in want]
    assert len(rtk_tool("media_comparator", "streams", str(media["a"]))) == 4
    missing = str(media["a"].with_name("gone.mkv"))
    assert rtk_tool("media_comparator", "streams", missing)["error"] == core.get_stream_info(missing)[1]
    assert rtk_tool("media_comparator", "streams", str(media["text"]))["error"] == core.get_stream_info(str(media["text"]))[1]


@pytest.mark.parametrize("method", list(METHODS))
def test_hash_of_every_stream(media, method: str):
    for key in ("a", "b", "wav"):
        streams, _ = core.get_stream_info(str(media[key]))
        for s in streams:
            index, codec = s["index"], s.get("codec_name", "N/A")
            if METHODS[method]:
                want, error = METHODS[method](str(media[key]), index)
            else:
                want, error = core.get_raw_stream_hash_in_memory(str(media[key]), index, codec)
            got = rtk_tool("media_comparator", "hash", method, str(media[key]), str(index), codec)
            assert steady(got) == steady({"error": error} if error else {"hash": want}), (key, index, codec)


def test_hash_errors_are_pythons(media):
    path = str(media["a"])
    for method, function in METHODS.items():
        if function:
            want, error = function(path, 9)  # no such stream
            assert want is None
            assert steady(rtk_tool("media_comparator", "hash", method, path, "9")) == steady({"error": error})
    want, error = core.get_raw_stream_hash_in_memory(path, 0, "mpeg4")
    assert rtk_tool("media_comparator", "hash", "Raw In-Memory Hash", path, "0", "mpeg4") == {"error": error}
    assert "Unsupported codec 'mpeg4'" in error


def python_report(params: dict):
    worker = core.Worker()
    fresh_signals(worker)
    worker.run_full_comparison(params)
    report = worker.report_ready.calls[-1][0] if worker.report_ready.calls else None
    return report, [p for (p,) in worker.progress_updated.calls]


@pytest.mark.parametrize("method", list(METHODS))
@pytest.mark.parametrize("stream_type", [None, "video", "audio", "subtitle"])
@pytest.mark.parametrize("pair", [("a", "b"), ("b", "a"), ("a", "wav"), ("a", "a"), ("a", "video_only"), ("video_only", "wav")])
def test_compare(media, method: str, stream_type, pair):
    file1, file2 = str(media[pair[0]]), str(media[pair[1]])
    want, want_progress = python_report({"file1_path": file1, "file2_path": file2, "method_name": method,
                                         "hash_function": METHODS[method], "stream_type_filter": stream_type})
    flags = ["--method", method] + (["--type", stream_type] if stream_type else [])
    got = rtk_tool("media_comparator", "compare", *flags, file1, file2)
    assert steady(got["report"]) == steady(want)
    assert got["progress"] == want_progress


def test_compare_says_what_matched(media):
    got = rtk_tool("media_comparator", "compare", str(media["a"]), str(media["b"]))["report"]
    text = "\n".join(got)
    # the remux moved the streams about; each is still found
    assert "[File 1] Stream #0 (VIDEO, mpeg4)" in text and "MATCH: Identical to File 2, Stream #1 (VIDEO, mpeg4)" in text
    assert "[File 1] All 'streams' streams matched." in text
    assert "[File 2] Unmatched: Stream #2 (AUDIO, aac)" in text
    # the same sound in other packets: only the decoded hash says so
    copy = "\n".join(rtk_tool("media_comparator", "compare", "--type", "audio", str(media["a"]), str(media["wav"]))["report"])
    decoded = "\n".join(rtk_tool("media_comparator", "compare", "--type", "audio", "--method", "Full Decode", str(media["a"]), str(media["wav"]))["report"])
    assert "- MATCH:" not in copy and "MATCH: Identical to File 2, Stream #0 (AUDIO, pcm_s16le)" in decoded


def test_compare_errors_are_pythons(media):
    for pair in [("gone", "a"), ("a", "gone"), ("text", "a")]:
        files = [str(media["a"].with_name("gone.mkv")) if k == "gone" else str(media[k]) for k in pair]
        want, _ = python_report({"file1_path": files[0], "file2_path": files[1], "method_name": "Stream Copy",
                                 "hash_function": core.get_stream_hash_copied, "stream_type_filter": None})
        assert rtk_tool("media_comparator", "compare", *files)["report"] == want


@pytest.mark.parametrize("key,index,opts", [("tone", 0, {}), ("late", 0, {}), ("late", 0, {"win": 300}), ("late", 0, {"noise": -90, "gap": 0}),
                                            ("late2", 1, {}), ("late2", 0, {}), ("a", 1, {"win": 1000})])
def test_leading_silence(media, first_version, key, index, opts):
    want, _ = first_version.measure_leading_silence_ms(str(media[key]), index, opts.get("win", 3000), opts.get("noise", -50), opts.get("gap", 50))
    flags = [a for k, v in opts.items() for a in (f"--{k}", str(v))]
    assert rtk_tool("media_comparator", "silence", str(media[key]), str(index), *flags)["ms"] == want
    if key == "late" and not opts:
        assert want == 500


def python_aligned(first_version, file1, file2, **settings):
    worker = first_version.Worker()
    fresh_signals(worker)
    worker.file1_path, worker.file2_path = file1, file2
    for name, value in settings.items():
        setattr(worker, name, value)
    worker._run_aligned_audio_compare()
    return worker.report_ready.calls[-1][0]


ALIGNED = [
    # file 1, file 2, the Python worker's settings, our flags
    ("tone", "late", {}, []),
    ("late", "tone", {}, []),
    ("tone", "tone", {}, []),
    ("tone", "late", {"align_auto": False}, ["--manual"]),
    ("tone", "late", {"align_auto": False, "align_offset_ms": 500, "align_apply_to": "file2"}, ["--manual", "--offset", "500", "--trim", "file2"]),
    ("late", "tone", {"align_auto": False, "align_offset_ms": 500, "align_apply_to": "file1"}, ["--manual", "--offset", "500"]),
    ("tone", "late2", {"align_idx2": 1}, ["--idx2", "1"]),
    ("tone", "late2", {"align_idx2": 7}, ["--idx2", "7"]),
    ("tone", "late", {"align_norm_sr": 44100, "align_norm_ch": 2}, ["--sr", "44100", "--ch", "2"]),
    ("tone", "late", {"align_norm_sr": 0}, ["--sr", "0"]),
    ("tone", "late", {"align_win_ms": 300}, ["--win", "300"]),
    ("a", "wav", {}, []),
    ("tone", "video_only", {}, []),
]


@pytest.mark.parametrize("case", ALIGNED, ids=range(len(ALIGNED)))
def test_aligned_audio(media, first_version, case):
    key1, key2, settings, flags = case
    file1, file2 = str(media[key1]), str(media[key2])
    want = python_aligned(first_version, file1, file2, **settings)
    assert steady(rtk_tool("media_comparator", "align", *flags, file1, file2)["report"]) == steady(want)


def test_aligned_audio_finds_the_late_copy(media):
    text = "\n".join(rtk_tool("media_comparator", "align", str(media["tone"]), str(media["late"]))["report"])
    assert "F1(idx 0)=0 ms,  F2(idx 0)=500 ms" in text and "Auto chose: trim 0.500s from File 2." in text
    assert "MATCH: File 2 stream #0 (flac)" in text and "[File 1] All audio streams matched after alignment." in text
    # without the trim they are not the same
    plain = "\n".join(rtk_tool("media_comparator", "align", "--manual", str(media["tone"]), str(media["late"]))["report"])
    assert "- MATCH:" not in plain and "NO MATCH" in plain
