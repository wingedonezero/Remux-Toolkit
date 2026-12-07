"""Audio Comparison Analysis, held against the Python tool.

Small tracks are made with our ffmpeg (a copy that is late, one that is dull, clipped, spliced, at another rate, real and
fake 5.1, a damaged one) and analysed by both. The Python side needs librosa, scipy and the rest: it is run with the
Python app's own environment (RTK_PYTHON_APP_ENV, or where the maintainer has it), and those tests are skipped where
there is none.
"""

import json
import os
import re
import subprocess
from pathlib import Path

import pytest

from helpers import DIST, FFMPEG, ROOT, RTK_GUI, rtk_tool

APP_PYTHON = Path(
    os.environ.get(
        "RTK_PYTHON_APP_ENV", "/home/chaoz/Applications/Media Tools/My Programs/Remux-Toolkit-python/.venv/bin/python"
    )
)
needs_python_app = pytest.mark.skipif(not APP_PYTHON.exists(), reason="the Python app's environment is not here")

SOUND = (
    "anoisesrc=d=40:c=pink:seed={0}:r=48000:a=0.35,tremolo=f=0.9:d=0.8[l];"
    "anoisesrc=d=40:c=pink:seed={1}:r=48000:a=0.35,tremolo=f=1.3:d=0.7[r];"
    "aevalsrc='0.15*sin(2*PI*({2}+60*sin(2*PI*t/{3}))*t)':d=40:s=48000,asplit[va][vb];"
    "[l][va]amix=2:normalize=0[left];[r][vb]amix=2:normalize=0[right];[left][right]join=2:stereo[a]"
)


def ffmpeg(*args) -> None:
    subprocess.run([str(FFMPEG), "-nostdin", "-v", "error", "-y", *map(str, args)], check=True)


@pytest.fixture(scope="module")
def sounds(tmp_path_factory) -> Path:
    folder = tmp_path_factory.mktemp("sounds")
    ref = folder / "ref.flac"
    ffmpeg("-filter_complex", SOUND.format(11, 12, 180, 7), "-map", "[a]", "-sample_fmt", "s16", ref)
    ffmpeg("-filter_complex", SOUND.format(91, 92, 310, 5), "-map", "[a]", "-sample_fmt", "s16", folder / "other.flac")
    ffmpeg("-i", ref, "-af", "adelay=130:all=1", "-sample_fmt", "s16", folder / "late.flac")
    ffmpeg("-i", ref, "-af", "volume=-4dB,treble=g=-9:f=4000,adelay=45:all=1", "-c:a", "aac", "-b:a", "96k", folder / "dull.m4a")
    ffmpeg("-i", ref, "-af", "volume=11dB", "-sample_fmt", "s16", folder / "hot.wav")
    ffmpeg("-i", ref, "-ar", "44100", "-sample_fmt", "s16", folder / "cd.flac")
    # 40 ms more in the middle
    ffmpeg("-i", ref, "-filter_complex",
           "[0]asplit[x][y];[x]atrim=0:21,asetpts=PTS-STARTPTS[a];[y]atrim=20.96,asetpts=PTS-STARTPTS[b];[a][b]concat=v=0:a=1",
           "-sample_fmt", "s16", folder / "splice.flac")  # fmt: skip
    # 5.1: six channels of their own; one made of a mono one; the first with two channels changed over
    noise = ";".join(f"anoisesrc=d=40:c=pink:seed={50 + i}:r=48000:a=0.3[n{i}]" for i in range(6))
    ffmpeg("-filter_complex", noise + ";[n3]lowpass=90,volume=3[lfe];[n0][n1][n2][lfe][n4][n5]join=6:5.1[a]", "-map", "[a]",
           "-sample_fmt", "s16", folder / "real51.flac")  # fmt: skip
    ffmpeg("-i", ref, "-af", "pan=5.1|FL=0.5*FL+0.5*FR|FR=0.5*FL+0.5*FR|FC=0.5*FL+0.5*FR|LFE=0*FL|BL=0.3*FL+0.3*FR|BR=0.3*FL+0.3*FR",
           "-sample_fmt", "s16", folder / "fake51.flac")  # fmt: skip
    ffmpeg("-i", folder / "real51.flac", "-af", "pan=5.1|FL=FL|FR=FR|FC=BL|LFE=LFE|BL=FC|BR=BR", "-sample_fmt", "s16",
           folder / "swapped51.flac")  # fmt: skip
    ffmpeg("-i", ref, "-c:a", "ac3", "-b:a", "192k", folder / "whole.ac3")
    data = bytearray((folder / "whole.ac3").read_bytes())
    data[len(data) // 2 : len(data) // 2 + len(data) // 10] = os.urandom(1) * (len(data) // 10)
    (folder / "damaged.ac3").write_bytes(data)
    # an MKV of two audio tracks, the second late in its file
    ffmpeg("-i", folder / "other.flac", "-itsoffset", "0.25", "-i", ref, "-map", "0:a", "-map", "1:a", "-c", "copy",
           "-metadata:s:a:0", "language=jpn", "-metadata:s:a:1", "language=eng", "-metadata:s:a:1", "title=Main", folder / "two.mkv")  # fmt: skip
    return folder


def native(sounds: Path, home: Path, files: list[str], reference: int | None = 1, *more: str) -> dict:
    args = ["--reference", str(reference)] if reference else []
    return rtk_tool("audio_comparison_analysis", "run", *args, *more, *(str(sounds / f) for f in files), home=home)


def python(sounds: Path, files: list[str], reference: str = "") -> list:
    scratch = ROOT / "build" / "reference-tmp"
    env = {**os.environ, "PATH": f"{DIST}:{os.environ['PATH']}", "TMPDIR": str(scratch), "OMP_NUM_THREADS": "4"}
    done = subprocess.run(
        [str(APP_PYTHON), str(ROOT / "tests" / "reference" / "audio_comparison_reference.py"), str(ROOT / "python"),
         str(scratch / "audio_comparison"), str(sounds / reference) if reference else "", *(str(sounds / f) for f in files)],
        capture_output=True, text=True, env=env)  # fmt: skip
    assert done.returncode == 0, done.stderr
    return json.loads(done.stdout)


def same(a, b, where: str, rel: float) -> None:
    if isinstance(a, dict):
        assert a.keys() == b.keys(), where
        for key in a:
            same(a[key], b[key], f"{where}.{key}", rel)
    elif isinstance(a, list):
        assert len(a) == len(b), where
        for x, y in zip(a, b):
            same(x, y, where, rel)
    elif isinstance(a, (int, float)) and not isinstance(a, bool) and b is not None:
        assert b == pytest.approx(a, rel=rel, abs=rel), where
    elif where.endswith("summary"):
        # the Python tool writes it before it knows how loud the others are
        assert re.sub(r"Loudness offset [+-][\d.]+ dB; ", "", b) == a, where
    else:
        assert (a or None) == (b or None), where


@needs_python_app
@pytest.mark.parametrize(
    "files, reference",
    [
        (["ref.flac", "late.flac", "dull.m4a", "hot.wav", "splice.flac"], 1),
        (["real51.flac", "swapped51.flac"], 1),
        (["fake51.flac", "real51.flac"], None),
        (["cd.flac", "ref.flac"], 2),
        (["damaged.ac3", "whole.ac3"], None),
    ],
    ids=["stereo", "5.1 swapped", "5.1 fake", "another rate", "damaged"],
)
def test_the_numbers_are_the_python_tools(files, reference, sounds, home):
    ours = {Path(r["path"]).name: r for r in native(sounds, home, files, reference)["results"]}
    theirs = {Path(r["path"]).name: r for r in python(sounds, files, files[reference - 1] if reference else "")}
    assert list(ours) == list(theirs)  # the ranking
    for file, expected in theirs.items():
        for key, value in expected.items():
            if key in ours[file] and key != "path":
                # (the pitch of noise is anyone's guess: a hair's difference picks another)
                same(value, ours[file][key], f"{file}: {key}", 2e-2 if key == "pitch_ratio" else 1e-3)


def test_the_same_sound_is_said_to_be(sounds, home):
    files = ["ref.flac", "two.mkv@1", "late.flac", "dull.m4a"]
    found = native(sounds, home, files)
    by_name = {r["name"]: r for r in found["results"]}
    assert by_name["two.mkv"]["same_sound"] == "identical" and by_name["two.mkv"]["track"].startswith("#1 eng, flac 2.0")
    assert by_name["late.flac"]["same_sound"] == "shifted"
    assert by_name["late.flac"]["same_sound_shift_s"] == pytest.approx(0.130)
    assert by_name["dull.m4a"]["same_sound"] == ""
    assert found["same_sound"].count("SAME AUDIO") == 2
    assert "130.0 ms later" in found["same_sound"] and "starts 250 ms later" in found["same_sound"]


def test_volume_tags_are_read_and_told(sounds, home, tmp_path):
    """One E-AC-3 encode, and the same with only its volume tag changed."""
    ffmpeg("-i", sounds / "ref.flac", "-c:a", "eac3", "-b:a", "192k", "-dialnorm", "-23", tmp_path / "a.eac3")
    ffmpeg("-i", sounds / "ref.flac", "-c:a", "eac3", "-b:a", "192k", "-dialnorm", "-31", tmp_path / "b.eac3")
    ffmpeg("-i", sounds / "ref.flac", "-c:a", "ac3", "-b:a", "192k", "-dialnorm", "-27", tmp_path / "c.ac3")
    found = native(tmp_path, home, ["a.eac3", "b.eac3", "c.ac3"])
    assert {r["name"]: r["dialnorm"] for r in found["results"]} == {"a.eac3": -23, "b.eac3": -31, "c.ac3": -27}
    assert "8 dB louder" in found["same_sound"]


def test_what_has_nothing_to_do_with_it_does_not_match(sounds, home):
    found = {r["name"]: r for r in native(sounds, home, ["ref.flac", "other.flac", "splice.flac"])["results"]}
    assert found["other.flac"]["alignment_failed"] and "Not the same audio" in found["other.flac"]["alignment_warning"]
    assert not found["splice.flac"]["alignment_failed"]  # a splice is the same audio, with a step in it
    assert found["splice.flac"]["sync_step_detected"]
    assert found["splice.flac"]["sync_step_delta_ms"] == pytest.approx(40, abs=1)


def test_tracks_and_names(sounds, home, tmp_path):
    tracks = rtk_tool("audio_comparison_analysis", "tracks", str(sounds / "two.mkv"), home=home)
    assert [(t["index"], t["language"], t["channels"]) for t in tracks] == [(0, "jpn", 2), (1, "eng", 2)]
    assert tracks[1]["start_s"] == pytest.approx(0.25)
    # two files called the same are told apart by their folders
    for folder in ("one", "two"):
        (tmp_path / folder).mkdir()
        (tmp_path / folder / "1.flac").write_bytes((sounds / "ref.flac").read_bytes())
    found = native(tmp_path, home, ["one/1.flac", "two/1.flac"])
    assert {r["name"] for r in found["results"]} == {"one/1.flac", "two/1.flac"}
    # nothing is left in the temp folder
    assert not [p for p in (home / "temp").rglob("*") if p.is_file()]


def test_a_file_that_cannot_be_read_is_said(sounds, home, tmp_path):
    (tmp_path / "text.flac").write_text("not a sound")
    answer = rtk_tool("audio_comparison_analysis", "run", str(tmp_path / "text.flac"), home=home)
    assert "text.flac" in answer["error"]


def test_the_page_runs_an_analysis(sounds, home):
    env = {**os.environ, "RTK_HOME": str(home), "QT_QPA_PLATFORM": "offscreen"}
    done = subprocess.run([str(RTK_GUI), "--open", "audio_comparison_analysis", "--drop", str(sounds / "ref.flac"), "--drop",
                           str(sounds / "two.mkv"), "--click", "Run Analysis", "--wait", "1500", "--smoke-test"],
                          env=env, capture_output=True, text=True, timeout=120)  # fmt: skip
    assert done.returncode == 0, done.stderr
    settings = (home / "config" / "audio_comparison_analysis.toml").read_text()
    # as they were meant, not cut to two decimals as the Python window has them
    for line in ("clip_threshold = 0.985", "clip_ratio_warn = 0.001", "limiting_ratio = 0.005", "pal_speed_ratio = 1.0416667"):
        assert line in settings, line
