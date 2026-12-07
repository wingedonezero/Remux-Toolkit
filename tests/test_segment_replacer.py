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
# (good enough that two encodes of one picture are as alike as two of a Blu-ray's, 55 dB or so)
X264 = ["-c:v", "libx264", "-crf", "8", "-preset", "veryfast", "-pix_fmt", "yuv420p", "-x264-params", "keyint=24:min-keyint=24:scenecut=0:open-gop=0"]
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


def scene(folder: Path, name: str, first: int, frames: int, marks: list[str], black: int = 24, lead: int = 0,
          before: int = 0, dark_from: int | None = None,
          order: list[int] | None = None) -> Path:
    """The clean scene: `frames` frames of the picture from frame `first` (its first `lead` frames blacked out), then
    black; chapters at `marks`. before: that many black frames in front of it all; dark_from: the scene is black from
    that frame of it on; order: which of its frames is shown at each place."""
    raw = folder / f"{name}.raw.mkv"
    blank = f",drawbox=enable='lt(n,{lead})':color=black:t=fill" if lead else ""
    if dark_from is not None:
        blank += f",drawbox=enable='gte(n,{dark_from})':color=black:t=fill"
    if order is not None:
        blank = f",shuffleframes={' '.join(map(str, order))}" + blank
    front = f"color=black:size={SIZE}:rate={RATE}:d={before / RATE}[f];" if before else ""
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-i", PICTURE,
       "-f", "lavfi", "-i", f"color=black:size={SIZE}:rate={RATE}:d={black / RATE}",
       "-filter_complex",
       f"[0:v]trim=start_frame={first}:end_frame={first + frames},setpts=PTS-STARTPTS{blank}[a];"
       + (f"{front}[f][a][1:v]concat=n=3:v=1[v]" if before else "[a][1:v]concat=n=2:v=1[v]"),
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
    # the same episode as a fuller file: its sound 120 ms late, named and not the default; subtitles; a font; a title
    words = folder / "words.srt"
    words.write_text("1\n00:00:01,000 --> 00:00:02,500\nBefore\n\n2\n00:00:05,000 --> 00:00:06,000\nIn the piece\n\n"
                     "3\n00:00:08,250 --> 00:00:09,000\nAfter\n")
    font = folder / "font.ttf"
    font.write_bytes(bytes(range(256)) * 8)
    chapters = folder / "full.chapters.txt"
    chapters.write_text((folder / "episode.chapters.txt").read_text())
    full = folder / "full.mkv"
    sh(MKVMERGE, "-o", full, "--title", "Episode 6", "--chapters", chapters,
       "--language", "0:ja", "--track-name", "0:Picture",
       "--language", "1:ja", "--track-name", "1:Stereo", "--default-track-flag", "1:no", "--commentary-flag", "1:yes",
       "--sync", "1:120", raw,
       "--language", "0:en", "--track-name", "0:Signs", "--forced-display-flag", "0:yes", words,
       "--attachment-name", "font.ttf", "--attachment-mime-type", "font/ttf", "--attach-file", font)  # fmt: skip
    # an episode whose last chapter (168 to 239) has its last credits over black (204 to 215) and ends in black (216 on)
    last_raw = folder / "last.raw.mkv"
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-t", str(TOTAL / RATE), "-i", PICTURE,
       "-f", "lavfi", "-i", f"sine=frequency=330:duration={TOTAL / RATE}",
       "-vf", "drawbox=enable='gte(n,204)':color=black:t=fill,"
              "drawbox=enable='between(n,180,215)':x=110:y=70:w=100:h=30:color=white:t=fill",
       *X264, "-c:a", "flac", last_raw)  # fmt: skip
    last = folder / "last.mkv"
    with_chapters(last_raw, last, ["00:00:00.000", "00:00:04.000", "00:00:07.000"])
    # an episode of still pictures, each held for 12 frames, with its credits over chapter 2
    still_raw = folder / "still.raw.mkv"
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-t", str(TOTAL / RATE), "-i", PICTURE,
       "-vf", f"shuffleframes={' '.join(['0'] * 12 + ['12'] * 12)},"
              "drawbox=enable='between(n,108,155)':x=110:y=70:w=100:h=30:color=white:t=fill",
       *X264, still_raw)  # fmt: skip
    still = folder / "still.mkv"
    with_chapters(still_raw, still, ["00:00:00.000", "00:00:04.000", "00:00:07.000"])
    # an episode whose credits (130 to 160) start well into chapter 2 (96 to 167); a scene is made that starts 48 frames
    # before the chapter does
    inner_raw = folder / "inner.raw.mkv"
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-t", str(TOTAL / RATE), "-i", PICTURE,
       "-vf", "drawbox=enable='between(n,130,160)':x=110:y=70:w=100:h=30:color=white:t=fill", *X264, inner_raw)  # fmt: skip
    inner = folder / "inner.mkv"
    with_chapters(inner_raw, inner, ["00:00:00.000", "00:00:04.000", "00:00:07.000"])
    small_raw = folder / "small.raw.mkv"
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-t", str(TOTAL / RATE), "-i", PICTURE,
       "-vf", "drawbox=enable='between(n,100,119)':x=200:y=40:w=24:h=3:color=white:t=fill", *X264, small_raw)  # fmt: skip
    small_text = folder / "small_text.mkv"
    with_chapters(small_raw, small_text, ["00:00:00.000", "00:00:04.000", "00:00:07.000"])
    stranger = folder / "stranger.mkv"
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-t", "3", "-i", f"mandelbrot=size={SIZE}:rate={RATE}", *X264, stranger)
    # an episode with a dark shot right before chapter 2 (72 to 95), where the scene's file has its second of black
    dim_raw = folder / "dim.raw.mkv"
    sh(HOST_FFMPEG, "-v", "error", "-y", "-f", "lavfi", "-t", str(TOTAL / RATE), "-i", PICTURE,
       "-vf", "lutyuv=y='16+(val-16)*0.09':u=128:v=128:enable='between(n,72,95)',"
              "drawbox=enable='between(n,108,155)':x=110:y=70:w=100:h=30:color=white:t=fill", *X264, dim_raw)  # fmt: skip
    dim = folder / "dim.mkv"
    with_chapters(dim_raw, dim, ["00:00:00.000", "00:00:04.000", "00:00:07.000"])
    held = [k // 12 * 12 for k in range(END - FIRST)]
    marks = ["00:00:00.000", "00:00:03.000"]
    return {
        "folder": folder,
        "still": still,
        "dim": dim,
        "after_dim": scene(folder, "after_dim", FIRST, END - FIRST, ["00:00:00.000", "00:00:04.000"], before=24),
        "inner": inner,
        "early": scene(folder, "early", 48, END - 48, ["00:00:00.000", "00:00:06.000"], before=24),
        "opening": scene(folder, "opening", 0, 72, marks, before=24),
        "small_text": small_text,
        "stranger": stranger,
        "held": scene(folder, "held", FIRST, END - FIRST, marks, order=held),
        # one of its stills comes a frame late; every other change is where it should be
        "held_late": scene(folder, "held_late", FIRST, END - FIRST, marks, order=[*held[:36], held[35], *held[37:]]),
        # as many frames, but one left out at 30 and one doubled at 51
        "skipped": scene(folder, "skipped", FIRST, END - FIRST, marks, lead=BLACK,
                         order=[*range(30), *range(31, 52), *range(51, 72)]),  # fmt: skip
        "last": last,
        # its scene, a second of black before it, and the junk chapter after: 72 frames to the mark, as the chapter is
        "fronted": scene(folder, "fronted", END, 48, ["00:00:00.000", "00:00:03.000"], before=24, dark_from=36),
        # the same without the scene's last second
        "fronted_short": scene(folder, "fronted_short", END, 24, ["00:00:00.000", "00:00:02.000"], before=24),
        "episode": episode,
        "full": full,
        "clean": scene(folder, "clean", FIRST, END - FIRST, ["00:00:00.000", "00:00:03.000"], lead=BLACK),
        # the picture is in step, but one black frame fewer / more at the start
        "black3": scene(folder, "black3", FIRST, END - FIRST, ["00:00:00.000", "00:00:03.000"], lead=BLACK - 1),
        "black5": scene(folder, "black5", FIRST, END - FIRST, ["00:00:00.000", "00:00:03.000"], lead=BLACK + 1),
        # one frame late: every frame is its neighbour's picture
        "late": scene(folder, "late", FIRST + 1, END - FIRST, ["00:00:00.000", "00:00:03.000"], lead=BLACK),
        # twelve frames short
        "short": scene(folder, "short", FIRST, END - FIRST - 12, ["00:00:00.000", "00:00:02.500"], lead=BLACK),
    }


def ask(what: str, main: Path, *parts, home: Path, suffix: str | None = None, more: list[str] | None = None) -> dict:
    """`rtk segment_replacer check|run`: each part a scene, or (its options, scene). Of a single part, where it goes and
    its findings are in the answer itself too."""
    args = [*(["--suffix", suffix] if suffix else []), *(more or []), str(main)]
    for part in parts:
        args += [*map(str, part[0]), str(part[1])] if isinstance(part, tuple) else [str(part)]
    answer = rtk_tool("segment_replacer", what, *args, home=home)
    if len(answer.get("parts", [])) == 1:
        part = answer["parts"][0]
        answer = {**answer, "main": part["main"], "replacement": part["replacement"], "differing": part["differing"],
                  "findings": part["findings"] + answer["findings"]}  # fmt: skip
    return answer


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
    answer = ask("check", files["episode"], (["--chapter", "2"], files["clean"]), home=home)
    found = verdicts(answer)
    assert answer["ready"], answer["findings"]
    assert "fail" not in found.values()
    for name in ("Frame count", "Cut points", "Frame for frame", "Black frames", "Start of the piece", "End of the piece"):
        assert found[name] == "pass", name
    assert answer["main"] == [FIRST, END]
    assert found["Left out"] == "note"  # the black second after the scene
    assert not list(files["folder"].glob("episode (*"))  # a check writes nothing


def test_check_refuses_a_scene_one_frame_off(files, home):
    answer = ask("check", files["episode"], (["--chapter", "2"], files["late"]), home=home)
    found = verdicts(answer)
    assert not answer["ready"]
    assert found["Chapter"] == "fail"  # it fits a frame on, and the chapter's first picture has no partner
    # and without a chapter to cover: neither file can be cut there
    assert verdicts(ask("check", files["episode"], files["late"], home=home))["Cut points"] == "fail"


def test_check_refuses_a_black_run_of_another_length(files, home):
    """Four black frames, then the picture: three or five in the replacement is not the same piece."""
    for name in ("black3", "black5"):
        answer = ask("check", files["episode"], (["--chapter", "2"], files[name]), home=home)
        found = verdicts(answer)
        assert not answer["ready"], name
        assert found["Black frames"] == "fail", name


def test_check_refuses_a_scene_of_another_length(files, home):
    answer = ask("check", files["episode"], (["--chapter", "2"], files["short"]), home=home)
    assert not answer["ready"]
    assert verdicts(answer)["End of the piece"] == "fail"


def test_the_scene_is_found_where_it_is(files, home):
    """A second of black in front and none of the chapter's closing black: as many frames, all a second out of step."""
    answer = ask("check", files["last"], (["--chapter", "3"], files["fronted"]), home=home)
    assert answer["ready"], answer["findings"]
    assert answer["main"] == [168, 216] and answer["replacement"] == [24, 72]
    text = {f["name"]: f["text"] for f in answer["findings"]}
    assert "in chapter 3" in text["Where it fits"]
    assert "24 frame(s) before the piece (all black)" in text["Left out"]
    assert verdicts(answer)["Frame for frame"] == "pass"

    made = files["folder"] / "last (clean).mkv"
    answer = ask("run", files["last"], (["--chapter", "3"], files["fronted"]), home=home, suffix=" (clean)")
    assert answer["run"]["ok"], answer["run"]
    old, scene_frames, new = frame_hashes(files["last"]), frame_hashes(files["fronted"]), frame_hashes(made)
    assert new == old[:168] + scene_frames[24:72] + old[216:]
    assert frame_times(made) == frame_times(files["last"])


def test_a_scene_is_found_wherever_it_is(files, home):
    """No chapter given: a scene that starts and ends between the marks goes where its first picture is."""
    answer = ask("run", files["inner"], files["early"], home=home, suffix=" (clean)")
    assert answer["ready"], answer["findings"]
    assert answer["main"] == [48, 168] and answer["replacement"] == [24, 144]
    assert "chapters 1 to 2" in {f["name"]: f["text"] for f in answer["findings"]}["Where it fits"]
    assert answer["run"]["ok"], answer["run"]
    old, new = frame_hashes(files["inner"]), frame_hashes(files["folder"] / "inner (clean).mkv")
    assert new == old[:48] + frame_hashes(files["early"])[24:144] + old[168:]


def test_a_dark_shot_is_not_black(files, home):
    """The scene's leading black does not replace the dark picture the episode has before the scene."""
    answer = ask("check", files["dim"], files["after_dim"], home=home)
    assert answer["ready"], answer["findings"]
    assert answer["main"] == [FIRST, END] and answer["replacement"] == [24, 96]


def test_the_episode_can_keep_its_own_end_or_start(files, home):
    """Up to a time, or from one on: cut at the last or first place within it where both files can be cut."""
    ms = lambda frame: frame * 1000 // RATE  # noqa: E731
    answer = ask("check", files["inner"], (["--to", ms(150)], files["early"]), home=home)
    assert answer["ready"] and answer["main"] == [48, 144] and answer["replacement"] == [24, 120]
    answer = ask("check", files["inner"], (["--from", ms(100)], files["early"]), home=home)
    assert answer["ready"] and answer["main"] == [120, 168] and answer["replacement"] == [96, 144]
    assert "as asked" in {f["name"]: f["text"] for f in answer["findings"]}["Where it fits"]


def test_several_scenes_in_one_run(files, home):
    """The opening and the ending of one episode, told in the wrong order."""
    answer = ask("run", files["last"], files["fronted"], files["opening"], home=home, suffix=" (both)")
    assert answer["ready"], answer
    assert [p["main"] for p in answer["parts"]] == [[168, 216], [0, 72]]
    assert answer["run"]["ok"], answer["run"]
    old, new = frame_hashes(files["last"]), frame_hashes(files["folder"] / "last (both).mkv")
    assert new == frame_hashes(files["opening"])[24:96] + old[72:168] + frame_hashes(files["fronted"])[24:72] + old[216:]
    assert frame_times(files["folder"] / "last (both).mkv") == frame_times(files["last"])
    assert not [p for p in (home / "temp" / "segment_replacer").rglob("*") if p.is_file()]


def test_two_scenes_for_one_place_are_refused(files, home):
    answer = ask("check", files["last"], files["fronted"], files["fronted_short"], home=home)
    assert not answer["ready"]
    assert verdicts(answer)["The parts together"] == "fail"


def test_the_episode_is_not_a_scene_of_itself(files, home):
    assert "is the episode itself" in ask("check", files["last"], files["last"], home=home)["error"]


def test_a_scene_of_another_episode_is_refused(files, home):
    answer = ask("check", files["last"], files["stranger"], home=home)
    assert not answer["ready"] and verdicts(answer)["Where it fits"] == "fail"


def test_small_text_is_among_what_differs(files, home):
    """A line of text a sixtieth of the picture high: each stretch is listed, with a frame of it to look at."""
    answer = ask("check", files["small_text"], files["early"], home=home)
    assert answer["ready"], answer["findings"]
    stretches = [(first + 48, last + 48, clearest + 48) for first, last, clearest in answer["differing"]]
    assert len(stretches) == 1 and stretches[0][0] == 100 and stretches[0][1] == 119
    assert 100 <= stretches[0][2] <= 119


def test_a_picture_the_replacement_lacks_is_never_left_in(files, home):
    """The chapter's frames that stay the main file's own may only be black ones."""
    answer = ask("check", files["last"], (["--chapter", "3"], files["fronted_short"]), home=home)
    assert not answer["ready"]
    assert verdicts(answer)["Chapter"] == "fail"


def test_stills_are_placed_by_the_frames_they_change_on(files, home):
    """Still pictures say nothing by themselves: each change is on the same frame, so the frames between are as many."""
    answer = ask("check", files["still"], (["--chapter", "2"], files["held"]), home=home)
    assert answer["ready"], answer["findings"]
    found = verdicts(answer)
    assert found["Changes in order"] == found["Start of the piece"] == found["End of the piece"] == "pass"
    text = {f["name"]: f["text"] for f in answer["findings"]}
    assert "5 picture changes" in text["Changes in order"] and "without a change is 12 frame(s)" in text["Changes in order"]

    answer = ask("check", files["still"], (["--chapter", "2"], files["held_late"]), home=home)
    assert not answer["ready"]
    assert verdicts(answer)["Changes in order"] == "fail"


def test_a_frame_left_out_and_one_doubled_is_refused(files, home):
    answer = ask("check", files["episode"], (["--chapter", "2"], files["skipped"]), home=home)
    assert not answer["ready"]
    assert verdicts(answer)["Changes in order"] == "fail"


def test_run_refuses_what_check_refuses(files, home):
    answer = ask("run", files["episode"], (["--chapter", "2"], files["late"]), home=home, suffix=" (late)")
    assert not answer["ready"]
    assert not (files["folder"] / "episode (late).mkv").exists()


def test_run_makes_the_file_and_it_is_what_it_should_be(files, home):
    answer = ask("run", files["episode"], (["--chapter", "2"], files["clean"]), home=home, suffix=" (clean)")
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
    again = ask("run", files["episode"], (["--chapter", "2"], files["clean"]), home=home, suffix=" (clean)")
    assert not again.get("run", {}).get("ok", False)


def test_run_builds_every_track_anew_and_each_is_where_it_was(files, home):
    """A sound track that starts late, subtitles, a font and a title: all in the new file as in the main file."""
    answer = ask("run", files["full"], (["--chapter", "2"], files["clean"]), home=home, suffix=" (clean)", more=["--no-decode-check"])  # fmt: skip
    assert answer["ready"], answer["findings"]
    assert "a delay is kept" in next(f["text"] for f in answer["findings"] if f["name"] == "Other tracks")
    made = files["folder"] / "full (clean).mkv"
    assert answer["run"]["ok"], answer["run"]
    found = {f["name"]: f["verdict"] for f in answer["run"]["findings"]}
    for name in ("Track details", "Other tracks", "Other tracks' times", "Attachments", "Chapters"):
        assert found[name] == "pass", name

    # looked at here apart from the tool: each track's packets (time, length, data) and how the file describes itself
    def packets(file: Path, stream: str) -> str:
        return sh(FFPROBE, "-v", "error", "-select_streams", stream, "-show_entries", "packet=pts,duration,size",
                  "-show_data_hash", "md5", "-of", "csv", file)  # fmt: skip

    for stream in ("a:0", "s:0"):
        assert packets(made, stream) == packets(files["full"], stream), stream
    assert packets(made, "a:0").splitlines()[0].split(",")[1] == "120"  # the delay

    def described(file: Path) -> dict:
        import json

        data = json.loads(sh(MKVMERGE, "-J", file))
        keep = ("codec_id", "language", "language_ietf", "track_name", "default_track", "forced_track", "flag_commentary",
                "minimum_timestamp", "default_duration", "audio_channels", "audio_sampling_frequency", "pixel_dimensions")  # fmt: skip
        return {
            "title": data["container"]["properties"].get("title"),
            "tracks": [(t["type"], {k: t["properties"].get(k) for k in keep}) for t in data["tracks"]],
            "attachments": [(a["file_name"], a["content_type"], a["size"]) for a in data["attachments"]],
            "chapters": data["chapters"],
        }

    assert described(made) == described(files["full"])
    episode, clean, new = frame_hashes(files["full"]), frame_hashes(files["clean"]), frame_hashes(made)
    assert new == episode[:FIRST] + clean[: END - FIRST] + episode[END:]
    assert not [p for p in (home / "temp" / "segment_replacer").rglob("*") if p.is_file()]
