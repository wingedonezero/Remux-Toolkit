"""Segment Replacer: a tool the Python app never had, so nothing to hold it
against but the files themselves. A small episode and its "creditless" scene
are made (H.264, by the machine's ffmpeg: ours has no H.264 encoder), and the
new file is compared, frame by decoded frame, with what it should be made of.
"""

import shutil
import subprocess
from pathlib import Path

import pytest

from helpers import FFMPEG, FFPROBE, rtk_tool

HOST_FFMPEG = shutil.which("ffmpeg")
MKVMERGE = shutil.which("mkvmerge")

pytestmark = pytest.mark.skipif(
    not HOST_FFMPEG
    or not MKVMERGE
    or "libx264" not in subprocess.run([HOST_FFMPEG, "-hide_banner", "-encoders"], capture_output=True, text=True).stdout,
    reason="needs an ffmpeg with libx264 and mkvmerge on the machine",
)

RATE = 24
SIZE = "320x180"
# a picture that moves across the frame, so that every frame is unlike its neighbours
PICTURE = f"testsrc2=size={SIZE}:rate={RATE},scroll=horizontal=0.02:vertical=0.013"
X264 = ["-c:v", "libx264", "-preset", "veryfast", "-pix_fmt", "yuv420p", "-x264-params", "keyint=24:min-keyint=24:scenecut=0:open-gop=0"]
# the episode: 240 frames, chapters at frames 0, 96 and 168; chapter 2 is the 72 frames to replace
FIRST, END, TOTAL = 96, 168, 240
BLACK = 4  # the chapter opens on this many black frames, then the picture


def sh(*args: str) -> str:
    done = subprocess.run([str(a) for a in args], capture_output=True, text=True)
    assert done.returncode in (0, 1) if Path(args[0]).name == "mkvmerge" else done.returncode == 0, done.stderr + done.stdout
    return done.stdout


def with_chapters(video: Path, out: Path, marks: list[str]) -> None:
    chapters = out.with_suffix(".chapters.txt")
    chapters.write_text("".join(f"CHAPTER{i:02}={mark}\nCHAPTER{i:02}NAME=Part {i}\n" for i, mark in enumerate(marks, 1)))
    sh(MKVMERGE, "-o", out, "--chapters", chapters, video)


def scene(folder: Path, name: str, first: int, frames: int, marks: list[str], black: int = 24, lead: int = 0) -> Path:
    """The clean scene: `frames` frames of the picture from frame `first` (its first `lead` frames blacked out), then
    black; chapters at `marks`."""
    raw = folder / f"{name}.raw.mkv"
    blank = f",drawbox=enable='lt(n,{lead})':color=black:t=fill" if lead else ""
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-i", PICTURE,
       "-f", "lavfi", "-i", f"color=black:size={SIZE}:rate={RATE}:d={black / RATE}",
       "-filter_complex",
       f"[0:v]trim=start_frame={first}:end_frame={first + frames},setpts=PTS-STARTPTS{blank}[a];[a][1:v]concat=n=2:v=1[v]",
       "-map", "[v]", *X264, raw)  # fmt: skip
    out = folder / f"{name}.mkv"
    with_chapters(raw, out, marks)
    return out


@pytest.fixture(scope="module")
def files(tmp_path_factory) -> dict[str, Path]:
    folder = tmp_path_factory.mktemp("segment_replacer")
    raw = folder / "episode.raw.mkv"
    # the picture, with "credits" (a white box) over part of chapter 2, and a sound track
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-t", str(TOTAL / RATE), "-i", PICTURE,
       "-f", "lavfi", "-i", f"sine=frequency=440:duration={TOTAL / RATE}",
       "-vf", "drawbox=enable='between(n,108,155)':x=110:y=70:w=100:h=30:color=white:t=fill,"
              f"drawbox=enable='between(n,{FIRST},{FIRST + BLACK - 1})':color=black:t=fill",
       *X264, "-c:a", "flac", raw)  # fmt: skip
    episode = folder / "episode.mkv"
    with_chapters(raw, episode, ["00:00:00.000", "00:00:04.000", "00:00:07.000"])
    return {
        "folder": folder,
        "episode": episode,
        "clean": scene(folder, "clean", FIRST, END - FIRST, ["00:00:00.000", "00:00:03.000"], lead=BLACK),
        # the picture is in step, but one black frame fewer / more at the start
        "black3": scene(folder, "black3", FIRST, END - FIRST, ["00:00:00.000", "00:00:03.000"], lead=BLACK - 1),
        "black5": scene(folder, "black5", FIRST, END - FIRST, ["00:00:00.000", "00:00:03.000"], lead=BLACK + 1),
        # one frame late: every frame is its neighbour's picture
        "late": scene(folder, "late", FIRST + 1, END - FIRST, ["00:00:00.000", "00:00:03.000"], lead=BLACK),
        # twelve frames short
        "short": scene(folder, "short", FIRST, END - FIRST - 12, ["00:00:00.000", "00:00:02.500"], lead=BLACK),
    }


def verdicts(answer: dict) -> dict[str, str]:
    return {f["name"]: f["verdict"] for f in answer["findings"]}


def frame_hashes(file: Path) -> list[str]:
    """Each decoded picture's MD5, in the order shown."""
    out = sh(FFMPEG, "-v", "error", "-i", file, "-map", "0:v:0", "-f", "framemd5", "-")
    return [line.rsplit(",", 1)[1].strip() for line in out.splitlines() if line and not line.startswith("#")]


def frame_times(file: Path) -> list[str]:
    out = sh(FFPROBE, "-v", "error", "-select_streams", "v:0", "-show_entries", "packet=pts", "-of", "csv=p=0", file)
    return sorted(out.split(), key=int)


def test_check_passes_a_scene_that_fits(files, home):
    answer = rtk_tool("segment_replacer", "check", "--chapter", "2", files["episode"], files["clean"], home=home)
    found = verdicts(answer)
    assert answer["ready"], answer["findings"]
    assert "fail" not in found.values()
    for name in ("Frame count", "Cut points", "Frame for frame", "Black frames", "Start of the piece", "End of the piece"):
        assert found[name] == "pass", name
    assert f"frames {FIRST} to {END - 1}" in answer["findings"][0]["text"]
    assert found["Left out"] == "note"  # the black second after the scene
    assert not list(files["folder"].glob("episode (*"))  # a check writes nothing


def test_check_refuses_a_scene_one_frame_off(files, home):
    answer = rtk_tool("segment_replacer", "check", "--chapter", "2", files["episode"], files["late"], home=home)
    found = verdicts(answer)
    assert not answer["ready"]
    assert "fail" in (found["Frame for frame"], found["Start of the piece"], found["End of the piece"])


def test_check_refuses_a_black_run_of_another_length(files, home):
    """Four black frames, then the picture: three or five in the replacement is not the same piece."""
    for name in ("black3", "black5"):
        answer = rtk_tool("segment_replacer", "check", "--chapter", "2", files["episode"], files[name], home=home)
        found = verdicts(answer)
        assert not answer["ready"], name
        assert found["Black frames"] == "fail", name


def test_check_refuses_a_scene_of_another_length(files, home):
    answer = rtk_tool("segment_replacer", "check", "--chapter", "2", files["episode"], files["short"], home=home)
    assert not answer["ready"]
    assert verdicts(answer)["Frame count"] == "fail"


def test_run_refuses_what_check_refuses(files, home):
    answer = rtk_tool("segment_replacer", "run", "--chapter", "2", "--suffix", " (late)", files["episode"], files["late"], home=home)
    assert not answer["ready"]
    assert not (files["folder"] / "episode (late).mkv").exists()


def test_run_makes_the_file_and_it_is_what_it_should_be(files, home):
    answer = rtk_tool("segment_replacer", "run", "--chapter", "2", "--suffix", " (clean)", files["episode"], files["clean"], home=home)
    assert answer["ready"], answer["findings"]
    made = files["folder"] / "episode (clean).mkv"
    assert answer["run"]["ok"], answer["run"]
    assert Path(answer["run"]["output"]) == made and made.exists()
    assert "fail" not in {f["verdict"] for f in answer["run"]["findings"]}

    # looked at here apart from the tool's own checks: every picture, every time
    episode, clean, new = frame_hashes(files["episode"]), frame_hashes(files["clean"]), frame_hashes(made)
    assert len(new) == TOTAL
    assert new == episode[:FIRST] + clean[: END - FIRST] + episode[END:]
    assert new[FIRST + 20] != episode[FIRST + 20]  # the credits are gone
    assert frame_times(made) == frame_times(files["episode"])

    # the sound and the chapters are the episode's
    def sound(file: Path) -> str:
        return sh(FFMPEG, "-v", "error", "-i", file, "-map", "0:a", "-c", "copy", "-f", "md5", "-")

    def chapters(file: Path) -> str:
        return sh(FFPROBE, "-v", "error", "-show_entries", "chapter=start_time,end_time:chapter_tags=title", "-of", "csv", file)

    assert sound(made) == sound(files["episode"])
    assert chapters(made) == chapters(files["episode"])

    # the work file is gone, and nothing is written over
    assert not [p for p in (home / "temp" / "segment_replacer").rglob("*") if p.is_file()]
    again = rtk_tool("segment_replacer", "run", "--chapter", "2", "--suffix", " (clean)", files["episode"], files["clean"], home=home)
    assert not again.get("run", {}).get("ok", False)
