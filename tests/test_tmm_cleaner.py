"""TMM Cleaner held against the Python tool's own code
(python/remux_toolkit/tools/tmm_cleaner/tmm_cleaner_core.py)."""

import itertools
import os
from pathlib import Path

import pytest

from helpers import python_module, rtk_tool

core = python_module("tmm_cleaner", "tmm_cleaner_core")

NAMES = [
    "poster.jpg", "fanart.JPG", "banner.Jpeg", "thumb.png", "x.tbn", "x.webp", "x.gif", "x.bmp", "movie.nfo", "MOVIE.NFO",
    "subs.srt", "subs.sub", "subs.ass", "subs.ssa", "subs.idx", "subs.vtt", "subs.smi", "movie.mkv", "movie.mp4",
    "notes.txt", "NOTES.TXT", "discinfo", ".hidden", ".nfo", ".jpg", "a.b.jpg", "jpg", "x.jpg.txt", "x.txt.jpg", "x.jpg ",
    "x.jpgx", "x.", "x..nfo", "ünï.PNG", "x.Kfo", "x.nİo", "x.JPG\n", "dir.jpg/inner", "x.jpɡ",
]


@pytest.mark.parametrize("images,nfo,subs", list(itertools.product([True, False], repeat=3)))
def test_classify(images: bool, nfo: bool, subs: bool):
    flags = [f for f, on in (("--no-images", not images), ("--no-nfo", not nfo), ("--subs", subs)) if on]
    got = rtk_tool("tmm_cleaner", "classify", *flags, stdin=NAMES)
    assert got == [core.classify(name, images, nfo, subs) for name in NAMES]


@pytest.mark.parametrize(
    "size", [0, 1, 1023, 1024, 1025, 1536, 1024**2 - 1, 1024**2, 5 * 1024**2 + 99, 1024**3, 1024**4, 1024**5, 2**63]
)
def test_human_size(size: int):
    assert rtk_tool("tmm_cleaner", "size", str(size))["text"] == core.human_size(size)


def tree(root: Path) -> Path:
    def put(rel: str, size: int = 10):
        path = root / rel
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_bytes(b"x" * size)

    put("Movie (2020).mkv", 5000)
    put("Movie (2020).nfo", 300)
    put("poster.jpg", 2048)
    put("Fanart.JPG", 4096)
    put("banner.png", 0)
    put("disc notes.txt")
    put("discinfo")
    put("Movie (2020).en.srt", 77)
    put("Season 01/S01E01.mkv", 9000)
    put("Season 01/S01E01-thumb.jpg", 1500)
    put("Season 01/S01E01.nfo", 123)
    put("Season 01/season01-poster.png", 321)
    put("season 02/Zeta.tbn", 5)
    put("season 02/älpha.nfo", 6)
    put("season 02/Ärger.nfo", 7)
    put("Extras/only art/a.jpg", 1)
    put("Extras/only art/deeper/b.gif", 2)
    put("Extras/keep/readme.txt", 3)
    (root / "empty").mkdir()
    (root / "nested empty" / "inner" / "innermost").mkdir(parents=True)
    # links: never listed, never followed
    outside = root.parent / (root.name + " outside")
    outside.mkdir()
    (outside / "linked.jpg").write_bytes(b"keep me")
    (outside / "sub").mkdir()
    (outside / "sub" / "deep.nfo").write_bytes(b"keep me")
    (root / "link to file.jpg").symlink_to(outside / "linked.jpg")
    (root / "link to dir").symlink_to(outside, target_is_directory=True)
    (root / "broken.nfo").symlink_to(outside / "not there")
    return root


def flags_of(recurse, images, nfo, subs):
    return [f for f, on in (("--no-recurse", not recurse), ("--no-images", not images), ("--no-nfo", not nfo), ("--subs", subs)) if on]


@pytest.mark.parametrize("recurse,images,nfo,subs", list(itertools.product([True, False], repeat=4)))
def test_scan(tmp_path: Path, recurse: bool, images: bool, nfo: bool, subs: bool):
    root = tree(tmp_path / "Show")
    want = core.scan_folder(os.path.realpath(root), recurse, images, nfo, subs)
    got = rtk_tool("tmm_cleaner", "scan", str(root), *flags_of(recurse, images, nfo, subs))
    assert [(g["path"], g["rel"], g["size"], g["reason"]) for g in got] == [
        (w["path"], w["rel"], w["size"], w["reason"]) for w in want
    ]
    assert [g["label"] for g in got] == [core.REASON_LABELS.get(w["reason"], w["reason"]) for w in want]


def listing(root: Path) -> list[str]:
    return sorted(str(p.relative_to(root)) + ("/" if p.is_dir() and not p.is_symlink() else "") for p in root.rglob("*"))


@pytest.mark.parametrize("recurse,subs,remove_empty", list(itertools.product([True, False], repeat=3)))
def test_clean(tmp_path: Path, recurse: bool, subs: bool, remove_empty: bool):
    ours, theirs = tree(tmp_path / "ours" / "Show"), tree(tmp_path / "theirs" / "Show")

    # the Python tool: what its window does with the scan (tmm_cleaner_gui.py, do_delete)
    their_freed = their_deleted = 0
    for entry in core.scan_folder(os.path.realpath(theirs), recurse, True, True, subs):
        os.remove(entry["path"])
        their_deleted += 1
        their_freed += entry["size"]
    their_dirs = core.remove_empty_dirs(os.path.realpath(theirs)) if remove_empty else 0

    flags = flags_of(recurse, True, True, subs) + (["--remove-empty"] if remove_empty else [])
    got = rtk_tool("tmm_cleaner", "clean", str(ours), *flags)
    assert got == {"deleted": their_deleted, "freed": their_freed, "failed": [], "removed_dirs": their_dirs}
    assert listing(ours) == listing(theirs)
    # what must never go
    for keep in ("Movie (2020).mkv", "disc notes.txt", "discinfo", "Season 01/S01E01.mkv", "Extras/keep/readme.txt"):
        assert (ours / keep).exists()
    outside = ours.parent / "Show outside"
    assert (outside / "linked.jpg").exists() and (outside / "sub" / "deep.nfo").exists()
    assert (ours / "link to file.jpg").is_symlink() and (ours / "broken.nfo").is_symlink()


def test_prune_alone(tmp_path: Path):
    ours, theirs = tree(tmp_path / "ours" / "Show"), tree(tmp_path / "theirs" / "Show")
    assert rtk_tool("tmm_cleaner", "prune", str(ours))["removed_dirs"] == core.remove_empty_dirs(os.path.realpath(theirs))
    assert listing(ours) == listing(theirs)
    assert ours.is_dir()


def test_a_file_that_will_not_go_is_reported(tmp_path: Path):
    root = tmp_path / "Show"
    (root / "locked").mkdir(parents=True)
    (root / "locked" / "poster.jpg").write_bytes(b"x")
    (root / "free.nfo").write_bytes(b"xy")
    os.chmod(root / "locked", 0o555)
    try:
        if os.access(root / "locked", os.W_OK):
            pytest.skip("running as a user no folder is closed to")
        with pytest.raises(OSError) as raised:
            os.remove(root / "locked" / "poster.jpg")
        got = rtk_tool("tmm_cleaner", "clean", str(root), "--remove-empty")
        assert got["deleted"] == 1 and got["freed"] == 2
        assert got["failed"] == [{"path": str(root / "locked" / "poster.jpg"), "error": str(raised.value)}]
    finally:
        os.chmod(root / "locked", 0o755)
