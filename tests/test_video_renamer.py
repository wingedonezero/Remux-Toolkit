"""Video Episode Renamer, held against the Python tool.

The whole matching run of every mode is done by both apps over a small made
season (tests/reference/make_episodes.sh), and the parts by themselves. The
Python side needs numpy, scipy, librosa and the rest: it is run with the
Python app's own environment (RTK_PYTHON_APP_ENV, or where the maintainer has
it), and those tests are skipped where there is none.
"""

import json
import os
import random
import subprocess
from pathlib import Path

import pytest

from helpers import DIST, FFMPEG, ROOT, RTK_GUI, rtk_tool

REFERENCE = ROOT / "tests" / "reference"
APP_PYTHON = Path(
    os.environ.get(
        "RTK_PYTHON_APP_ENV", "/home/chaoz/Applications/Media Tools/My Programs/Remux-Toolkit-python/.venv/bin/python"
    )
)
needs_python_app = pytest.mark.skipif(not APP_PYTHON.exists(), reason="the Python app's environment is not here")
needs_gpu = pytest.mark.skipif(not (DIST / "rtk-gpu").exists(), reason="the GPU worker is not built (no torch)")

MODES = ["chromaprint", "peak_matcher", "invariant_matcher", "mfcc", "phash"]
# how far a score may be from the Python app's. Chromaprint's fingerprint is made of the same sound by the same
# library, but the resampling before it is not fpcalc's to the last bit (docs/TOOLS.md).
TOLERANCE = {"correlation": 1e-5, "chromaprint": 2e-3, "mfcc": 1e-5}


def reference(script: str, *args) -> object:
    """What a script of tests/reference prints, run in the Python app's environment with our ffmpeg first on PATH."""
    scratch = ROOT / "build" / "reference-tmp"
    env = {**os.environ, "PATH": f"{DIST}:{os.environ['PATH']}", "TMPDIR": str(scratch)}
    done = subprocess.run(
        [str(APP_PYTHON), str(REFERENCE / script), *map(str, args)], capture_output=True, text=True, env=env
    )
    assert done.returncode == 0, done.stderr
    return json.loads(done.stdout)


@pytest.fixture(scope="module")
def season(tmp_path_factory) -> Path:
    """Four episodes, the same from another release in the order 3, 1, 4, 2, and one that is none of them."""
    folder = tmp_path_factory.mktemp("season")
    # over a minute: Chromaprint compares pieces of 60 seconds, and a shorter file scores 0 against everything
    subprocess.run(["sh", str(REFERENCE / "make_episodes.sh"), str(FFMPEG), str(folder), "70"], check=True)
    return folder


@pytest.fixture(scope="module")
def our_run(season, tmp_path_factory):
    """A whole run of a mode by the native tool (each done once)."""
    home, done = tmp_path_factory.mktemp("home"), {}

    def run(mode: str) -> list:
        if mode not in done:
            done[mode] = rtk_tool("video_renamer", "match", "--mode", mode, "--language", "jpn", "--workers", "4",
                                  str(season / "ref"), str(season / "remux"), home=home)  # fmt: skip
        return done[mode]

    return run


def read(events: list) -> tuple[dict, dict, list]:
    """(each remux file's matches, its best reference, the unused references), by file name."""
    matches = {
        Path(e["remux"]).name: {Path(m["ref"]).name: (m["score"], m["info"]) for m in e["matches"]}
        for e in events
        if e["type"] == "match_list"
    }
    best = {Path(e["remux"]).name: Path(e["matches"][0]["ref"]).name for e in events if e["type"] == "match_list" and e["matches"]}
    unused = sorted(Path(e["ref"]).name for e in events if e["type"] == "unused_ref")
    return matches, best, unused


@needs_python_app
@pytest.mark.parametrize("mode", [pytest.param("correlation", marks=needs_gpu), *MODES])
def test_a_whole_run_is_the_python_tools(mode, season, our_run):
    ours = our_run(mode)
    theirs = reference("renamer_reference.py", ROOT / "python", "match", mode, "jpn", "0.75", "15", "2",
                       season / "ref", season / "remux")  # fmt: skip
    (matches, best, unused), (their_matches, their_best, their_unused) = read(ours), read(theirs)
    assert matches.keys() == their_matches.keys()
    assert best == their_best
    assert unused == their_unused
    for remux, held in matches.items():
        assert held.keys() == their_matches[remux].keys(), remux
        for ref, (score, info) in held.items():
            their_score, their_info = their_matches[remux][ref]
            assert score == pytest.approx(their_score, abs=TOLERANCE.get(mode, 1e-12)), (remux, ref)
            assert info == their_info, (remux, ref)
    assert ours[-1] == {"type": "progress", "message": "Matching complete", "value": 100}


RIGHT = {
    "DISC1_t01.mkv": "Show - S01E03 - Title 3.mkv",
    "DISC1_t02.mkv": "Show - S01E01 - Title 1.mkv",
    "DISC1_t03.mkv": "Show - S01E04 - Title 4.mkv",
    "DISC1_t04.mkv": "Show - S01E02 - Title 2.mkv",
}


@pytest.mark.parametrize("mode", [pytest.param("correlation", marks=needs_gpu), *MODES])
def test_the_right_episode_comes_first(mode, our_run):
    _, best, _ = read(our_run(mode))
    assert {remux: best.get(remux) for remux in RIGHT} == RIGHT


@needs_gpu
def test_correlation_leaves_a_stranger_unmatched(our_run):
    matches, _, unused = read(our_run("correlation"))
    assert matches["DISC1_t05.mkv"] == {}
    assert unused == []


@pytest.mark.parametrize("mode", [pytest.param("correlation", marks=needs_gpu), *MODES])
def test_an_episode_claimed_twice_is_said(mode, our_run):
    """Every reference that two files were matched to, with those files, and no other."""
    events = our_run(mode)
    claims: dict[str, list[str]] = {}
    for e in events:
        if e["type"] == "match_list" and e["matches"] and e["matches"][0]["score"] >= 0.75:
            claims.setdefault(e["matches"][0]["ref"], []).append(e["remux"])
    said = {e["ref"]: e["remuxes"] for e in events if e["type"] == "contested_ref"}
    assert said == {ref: files for ref, files in claims.items() if len(files) > 1}
    if mode == "mfcc":  # the file that is none of the episodes is taken for one of them
        assert any(Path(f).name == "DISC1_t05.mkv" for files in said.values() for f in files)
    if mode == "correlation":
        assert not said


def test_a_gpu_worker_that_fails_is_said(season, home, tmp_path):
    """The run ends with the error: it is not followed by "Matching complete"."""
    # the programs without the GPU worker next to them
    for name in ("rtk", "ffmpeg", "ffprobe"):
        (tmp_path / name).write_bytes((DIST / name).read_bytes())
        (tmp_path / name).chmod(0o755)
    done = subprocess.run(
        [str(tmp_path / "rtk"), "video_renamer", "match", str(season / "ref"), str(season / "remux")],
        capture_output=True, text=True, env={**os.environ, "RTK_HOME": str(home)},
    )  # fmt: skip
    events = json.loads(done.stdout)
    assert done.returncode == 1
    assert events[-1]["message"].startswith("Error: ")
    assert not [e for e in events if e["type"] == "match_list"]


# ---- the parts ----


@needs_python_app
def test_fingerprints_are_the_libraries(tmp_path, home):
    """Peaks, MFCCs and picture hashes of made sound and pictures, as librosa, scipy, Pillow and imagehash make them."""
    sound = tmp_path / "sound.f32"
    subprocess.run([str(FFMPEG), "-v", "error", "-f", "lavfi", "-i",
                    "anoisesrc=d=40:c=pink:seed=5:r=22050:a=0.4,tremolo=f=0.7", "-f", "f32le", str(sound)], check=True)  # fmt: skip
    for what in ("peak", "invariant"):
        assert rtk_tool("video_renamer", what, str(sound), home=home) == reference("renamer_features.py", what, sound)
    assert rtk_tool("video_renamer", "mfcc", str(sound), home=home) == pytest.approx(
        reference("renamer_features.py", "mfcc", sound), rel=1e-4
    )
    for size in ("320x240", "853x480", "1920x1080", "97x61"):
        picture = tmp_path / f"{size}.rgb"
        subprocess.run([str(FFMPEG), "-v", "error", "-f", "lavfi", "-i", f"testsrc=s={size}", "-frames:v", "1",
                        "-pix_fmt", "rgb24", "-f", "rawvideo", str(picture)], check=True)  # fmt: skip
        args = ("picture", str(picture), *size.split("x"))
        assert rtk_tool("video_renamer", *args, home=home) == reference("renamer_features.py", *args), size


def test_the_files_taken(tmp_path, home):
    """Each once, sub-folders too, in the order a list of paths sorts; other files are left alone."""
    for name in ("b.mkv", "a.m2ts", "sub/c.ts", "sub/deep/d.mp4", "sub-2/e.avi", "f.mov", "notes.txt", "cuts", "g.MKV"):
        (tmp_path / name).parent.mkdir(parents=True, exist_ok=True)
        (tmp_path / name).touch()
    taken = [str(Path(p).relative_to(tmp_path)) for p in rtk_tool("video_renamer", "files", str(tmp_path), home=home)]
    extensions = {".mkv", ".mp4", ".avi", ".mov", ".ts", ".m2ts"}
    assert taken == [str(p.relative_to(tmp_path)) for p in sorted(tmp_path.glob("**/*")) if p.suffix in extensions]
    assert taken.count("a.m2ts") == 1


def test_chunk_times_are_numpys(home):
    durations = [0.0, 10.0, 16.6, 16.7, 70.0, 1420.5, 1422.088, 7200.0]
    for duration, times in zip(durations, rtk_tool("video_renamer", "chunk-times", stdin=durations, home=home)):
        start, room = duration * 0.05, duration * 0.95 - duration * 0.05 - 15.0
        assert times == ([] if room < 0 else pytest.approx([start + room * i / 19 for i in range(20)], abs=1e-9))


def test_chromaprint_comparison(home):
    """compare_fingerprints of the Python matcher, written out, on made fingerprints."""
    rng = random.Random(4)

    def python(a, b):
        (da, va), (db, vb) = a, b
        if not va or not vb or da <= 0 or db <= 0:
            return 0.0
        rate = len(va) / da
        length, step = int(60 * rate), max(int(15 * rate), 1)
        chunks = lambda v: [v[i : i + length] for i in range(0, len(v) - length + 1, step)]  # noqa: E731
        scores = [
            sum(32 - (x ^ y).bit_count() for x, y in zip(p, q)) / (length * 32) if length else 0.0
            for p, q in zip(chunks(va), chunks(vb))
        ]
        return sum(scores) / len(scores) if scores else 0.0

    def made(seconds, n, like=None):
        values = [rng.getrandbits(32) for _ in range(n)]
        if like:
            values = [like[i] ^ (1 << rng.randrange(32)) if i < len(like) else v for i, v in enumerate(values)]
        return [seconds, values]

    a = made(120.0, 948)
    cases = [(a, a), (a, made(120.0, 948, a[1])), (a, made(119.0, 900)), (a, made(50.0, 400)), (a, [0.0, []])]
    assert rtk_tool("video_renamer", "compare-chromaprint", stdin=cases, home=home) == pytest.approx([python(*c) for c in cases])


def test_new_names_and_renaming(tmp_path, home):
    """The reference's name with the file's own extension; never onto a file that is there."""
    cases = [("/x/t00.mkv", "/ref/Show - 01.mp4"), ("/x/a.b/t01.ts", "/ref/Show. 02 v1.5.mkv"), ("t.mkv", "/ref/noext")]
    names = rtk_tool("video_renamer", "new-names", stdin=cases, home=home)
    assert names == [str(Path(a).parent / (Path(b).stem + Path(a).suffix)) for a, b in cases]

    for name in ("one.mkv", "two.mkv", "three.mkv", "taken.mkv"):
        (tmp_path / name).write_text(name)
    (tmp_path / "dangling.mkv").symlink_to(tmp_path / "nowhere")
    pairs = [("one.mkv", "E01.mkv"), ("two.mkv", "taken.mkv"), ("three.mkv", "dangling.mkv"), ("gone.mkv", "E04.mkv")]
    outcome = rtk_tool("video_renamer", "rename", stdin=[[str(tmp_path / a), str(tmp_path / b)] for a, b in pairs], home=home)
    assert outcome["renamed"] == 1 and len(outcome["errors"]) == 3
    assert outcome["errors"][0] == "taken.mkv already exists"
    assert (tmp_path / "E01.mkv").read_text() == "one.mkv"
    assert (tmp_path / "taken.mkv").read_text() == "taken.mkv" and (tmp_path / "two.mkv").exists()


def test_the_page_matches_and_closes(season, home):
    """The page runs a whole match, and closing its tab in the middle of one stops it."""
    (home / "config").mkdir(parents=True)
    (home / "config" / "video_renamer.toml").write_text(
        f'ref_folder = "{season}/ref"\nremux_folder = "{season}/remux"\nmode = "phash"\n'
    )
    env = {**os.environ, "RTK_HOME": str(home), "QT_QPA_PLATFORM": "offscreen"}
    done = subprocess.run([str(RTK_GUI), "--open", "video_renamer", "--click", "Start Matching", "--wait", "400", "--smoke-test"],
                          env=env, capture_output=True, text=True, timeout=60)  # fmt: skip
    assert done.returncode == 0, done.stderr
    assert 'mode = "phash"' in (home / "config" / "video_renamer.toml").read_text()
    assert subprocess.run(["pgrep", "-f", str(season)], capture_output=True).returncode == 1  # no ffmpeg left behind
    assert len(list((season / "remux").iterdir())) == 5
