"""The CRC/MD5 tool held against the Python tool's own code
(python/remux_toolkit/tools/crc_tool/crc_tool_core.py)."""

import random
from pathlib import Path

import pytest

from helpers import fresh_signals, python_module, rtk_tool

core = python_module("crc_tool", "crc_tool_core")

MB = 1024 * 1024


def make(path: Path, size: int, seed: int = 0) -> Path:
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_bytes(random.Random(seed * 7919 + size).randbytes(size))
    return path


@pytest.mark.parametrize("size", [0, 1, 55, 56, 57, 63, 64, 65, 119, 120, 121, 4096, MB - 1, MB, MB + 1, 3 * MB + 5])
def test_hashes(tmp_path: Path, size: int):
    f = make(tmp_path / "data.bin", size)
    assert rtk_tool("crc_tool", "crc32", str(f)) == {"hash": core.compute_crc32(str(f))}
    assert rtk_tool("crc_tool", "md5", str(f)) == {"hash": core.compute_md5(str(f))}


def test_missing_file_reads_as_pythons_error(tmp_path: Path):
    missing = str(tmp_path / "it's not here.mkv")
    with pytest.raises(OSError) as raised:
        core.compute_crc32(missing)
    assert rtk_tool("crc_tool", "crc32", missing)["error"] == str(raised.value)


NAMES = [
    "File.mkv", "File (ABCD1234).mkv", "File (abcd1234).mkv", "File(ABCD1234).mkv", "File   (ABCD1234)  .mkv",
    "File (ABCD123).mkv", "File (ABCD12345).mkv", "File (ABCD123G).mkv", "File (ABCD1234)", "File (ABCD1234) ",
    "File (11111111) (22222222).mkv", "File (11111111).(22222222)", "A (12345678) B.mkv", "Movie (20240101).mkv",
    ".hidden", ".hidden (ABCD1234)", "..dots", "...", "a.tar.gz", "a (ABCD1234).tar.gz", "a.tar (ABCD1234).gz",
    "noext", "trailing.", "trailing (ABCD1234).", "(ABCD1234)", "(ABCD1234).mkv", " (ABCD1234).mkv", "",
    "x (ABCD1234)\n", "x (ABCD1234).mkv\n", "x (ABCD1234).\n", "x\n(ABCD1234).mkv", "x (ABCD1234).m\nkv",
    "tab\t(ABCD1234).mkv", "nbsp (ABCD1234).mkv", "wide　(ABCD1234)　.mkv", "thin (ABCD1234).mkv",
    "zwsp​(ABCD1234).mkv", "日本語 (DEADBEEF).mkv", "é (ABCD1234) .mkv", "name (ABCD1234).mkv (CAFEBABE)",
    "x (ABCD1234).mkv.bak", "x.(ABCD1234)", "x .mkv", "x  ", "sep\x1f(ABCD1234).mkv", "nel\x85(ABCD1234).mkv",
    "Show - 01 [1080p] (ABCD1234).mkv", "Show (2020) (ABCD1234).mkv", "Show (2020).mkv",
]


def test_names():
    crc = "0A1B2C3D"
    answers = rtk_tool("crc_tool", "names", stdin=[[name, crc] for name in NAMES])
    for name, got in zip(NAMES, answers):
        found = core.CRC32_PATTERN.search(name)
        want = {
            "strip": core.strip_crc_from_name(name),
            "append": core.append_crc_to_name(name, crc),
            "crc": found.group(1) if found else None,
        }
        assert got == want, repr(name)


@pytest.mark.parametrize(
    "size", [0, 1, 1023, 1024, 1025, 1536, MB - 1, MB, 5 * MB + 12345, 1024**3, 1024**4 - 1, 1024**5, 1024**6, 2**63]
)
def test_format_size(size: int):
    assert rtk_tool("crc_tool", "size", str(size))["text"] == core.format_size(size)


LINES = [
    "d41d8cd98f00b204e9800998ecf8427e *file.mkv", "d41d8cd98f00b204e9800998ecf8427e  file.mkv",
    "D41D8CD98F00B204E9800998ECF8427E *Sub/Dir/file name.mkv", "d41d8cd98f00b204e9800998ecf8427e\t*x",
    "d41d8cd98f00b204e9800998ecf8427e *", "d41d8cd98f00b204e9800998ecf8427e **", "d41d8cd98f00b204e9800998ecf8427e x",
    "d41d8cd98f00b204e9800998ecf8427e", "d41d8cd98f00b204e9800998ecf8427e*file", "d41d8cd98f00b204e9800998ecf8427 *short",
    "d41d8cd98f00b204e9800998ecf8427ef *long", "g41d8cd98f00b204e9800998ecf8427e *nothex", "; a comment", "",
    "d41d8cd98f00b204e9800998ecf8427e  　*wide spaces", "d41d8cd98f00b204e9800998ecf8427e *日本語.mkv",
    "d41d8cd98f00b204e9800998ecf8427e * leading space", "d41d8cd98f00b204e9800998ecf8427e\x0b*vt",
]


def test_manifest_lines():
    answers = rtk_tool("crc_tool", "lines", stdin=LINES)
    for line, got in zip(LINES, answers):
        m = core.MD5_LINE_PATTERN.match(line.strip())
        assert got == ([m.group(1), m.group(2)] if m else None), repr(line)


def tree(root: Path) -> Path:
    """A folder as the tool meets them: sub-folders, names that sort apart
    from how a listing gives them, an old manifest, an empty file."""
    make(root / "b.mkv", 70000, 1)
    make(root / "a.mkv", 123, 2)
    make(root / "B upper.txt", 5, 3)
    make(root / "empty.bin", 0)
    make(root / "Season 02" / "ep 02.mkv", 4096, 4)
    make(root / "Season 02" / "ep 01.mkv", 4097, 5)
    make(root / "Season 01" / "Extras" / "日本語.mkv", 999, 6)
    make(root / "Season 01" / "ep.mkv", MB + 3, 7)
    make(root / "old.MD5", 10, 8)
    make(root / "Season 01" / "notes.md5", 10, 9)
    (root / "empty dir").mkdir()
    return root


def run_python_manifest(folder: Path):
    worker = core.MD5Worker(str(folder))
    fresh_signals(worker)
    worker.run()
    return worker


def test_manifest(tmp_path: Path):
    ours, theirs = tree(tmp_path / "ours" / "Show"), tree(tmp_path / "theirs" / "Show")
    worker = run_python_manifest(theirs)
    assert not worker.error.calls
    (their_manifest, their_files, their_bytes), = worker.all_done.calls

    got = rtk_tool("crc_tool", "manifest", str(ours))
    assert got == {"manifest": str(ours / "Show.md5"), "files": their_files, "bytes": their_bytes}
    assert Path(their_manifest).name == "Show.md5"
    assert (ours / "Show.md5").read_bytes() == Path(their_manifest).read_bytes()
    assert rtk_tool("crc_tool", "count", str(ours))["files"] == sum(1 for p in ours.rglob("*") if p.is_file())


def test_manifest_of_an_empty_folder_and_a_trailing_slash(tmp_path: Path):
    ours, theirs = tmp_path / "ours" / "Empty", tmp_path / "theirs" / "Empty"
    ours.mkdir(parents=True)
    theirs.mkdir(parents=True)
    worker = run_python_manifest(Path(str(theirs) + "/"))
    got = rtk_tool("crc_tool", "manifest", str(ours) + "/")
    assert Path(got["manifest"]).name == Path(worker.all_done.calls[0][0]).name == "Empty.md5"
    assert (ours / "Empty.md5").read_bytes() == (theirs / "Empty.md5").read_bytes() == b"\n"


def test_manifest_stops_at_a_file_it_cannot_read(tmp_path: Path):
    ours, theirs = tree(tmp_path / "ours" / "Show"), tree(tmp_path / "theirs" / "Show")
    for root in (ours, theirs):
        (root / "broken link").symlink_to(root / "not there")
    worker = run_python_manifest(theirs)
    (their_error,), = worker.error.calls
    got = rtk_tool("crc_tool", "manifest", str(ours))
    assert got["error"] == their_error.replace(str(theirs), str(ours))
    assert not (ours / "Show.md5").exists() and not (theirs / "Show.md5").exists()


def test_append_renames_as_python_does(tmp_path: Path):
    def files(root: Path) -> list[Path]:
        root.mkdir(parents=True)
        return [
            make(root / "Episode 01.mkv", 5000, 1),
            make(root / "Episode 02 (00000000).mkv", 5001, 2),  # a wrong CRC is replaced
            make(root / "noext", 17, 3),
            make(root / "empty.bin", 0),
            root / "missing.mkv",
        ]

    ours, theirs = files(tmp_path / "ours"), files(tmp_path / "theirs")
    # a file already named with its own CRC stays as it is
    for group in (ours, theirs):
        right = make(group[0].parent / "right.mkv", 321, 9)
        named = right.with_name(f"right ({core.compute_crc32(str(right))}).mkv")
        right.rename(named)
        group.append(named)

    worker = core.CRCWorker(list(enumerate(map(str, theirs))), True)
    fresh_signals(worker)
    worker.run()
    got = rtk_tool("crc_tool", "append", *map(str, ours))

    done = {row: (old, new) for row, old, new in worker.row_done.calls}
    errors = {row: text.replace(str(tmp_path / "theirs"), str(tmp_path / "ours")) for row, text in worker.row_error.calls}
    assert {g["row"]: (g["old"], g["new"]) for g in got if "new" in g} == done
    assert {g["row"]: g["error"] for g in got if "error" in g} == errors
    assert sorted(p.name for p in (tmp_path / "ours").iterdir()) == sorted(p.name for p in (tmp_path / "theirs").iterdir())
    for g in got:
        if "new" in g:
            assert f"({g['crc']})" in g["new"]

    # --no-rename: the names are worked out, the files left alone
    before = sorted(p.name for p in (tmp_path / "ours").iterdir())
    again = rtk_tool("crc_tool", "append", "--no-rename", str(make(tmp_path / "ours" / "plain.mkv", 10)))
    assert again[0]["old"] == "plain.mkv" and again[0]["new"] != "plain.mkv"
    assert sorted(p.name for p in (tmp_path / "ours").iterdir()) == sorted(before + ["plain.mkv"])


def test_verify(tmp_path: Path):
    root = tree(tmp_path / "Show")
    rtk_tool("crc_tool", "manifest", str(root))
    good = make(root / "good.mkv", 2222, 11)
    good = good.rename(root / f"good ({core.compute_crc32(str(good))}).mkv")
    bad = make(root / "Season 01" / "bad (00000000).mkv", 3333, 12)
    lower = make(root / "lower.mkv", 444, 13)
    lower = lower.rename(root / f"lower ({core.compute_crc32(str(lower)).lower()}).mkv")
    plain = make(tmp_path / "plain.mkv", 10, 14)
    # the manifest goes stale: one file changed, one gone, two added since
    (root / "a.mkv").write_bytes(b"changed")
    (root / "b.mkv").unlink()
    second = tmp_path / "second.md5"
    second.write_text(
        f"{core.compute_md5(str(plain))} *plain.mkv\r\nnot a line\n\n{'0' * 32}  plain.mkv\r{'F' * 32} *nowhere.mkv\n"
    )
    missing_manifest = tmp_path / "gone.md5"
    not_utf8 = tmp_path / "latin.md5"
    not_utf8.write_bytes(b"d41d8cd98f00b204e9800998ecf8427e *caf\xe9.mkv\n")

    got = rtk_tool("crc_tool", "verify", str(root), str(plain), str(second), str(missing_manifest), str(not_utf8))
    tasks = got["tasks"]

    # what a dropped folder becomes: its manifests, then its files with a CRC, folder by folder
    in_root = [t for t in tasks if t["path"].startswith(str(root))]
    assert {(t["type"], t["path"]) for t in in_root} == {
        ("md5", str(root / "Show.md5")), ("md5", str(root / "old.MD5")), ("md5", str(root / "Season 01" / "notes.md5")),
        ("crc", str(good)), ("crc", str(bad)), ("crc", str(lower)),
    }
    assert [t for t in tasks if t["path"] == str(root / "Show.md5")][0]["base_dir"] == str(root)
    assert tasks[len(in_root):] == [
        {"type": "crc", "path": str(plain), "base_dir": ""},
        {"type": "md5", "path": str(second), "base_dir": str(tmp_path)},
        {"type": "md5", "path": str(missing_manifest), "base_dir": str(tmp_path)},
        {"type": "md5", "path": str(not_utf8), "base_dir": str(tmp_path)},
    ]

    # the Python worker, given the same tasks
    worker = core.VerifyWorker(
        [
            {"type": "crc", "path": t["path"]} if t["type"] == "crc"
            else {"type": "md5", "manifest": t["path"], "base_dir": t["base_dir"]}
            for t in tasks
        ]
    )
    fresh_signals(worker)
    worker.run()
    theirs = [(path, ok, detail) for path, ok, detail in worker.item_result.calls]
    ours = [(r["path"], r["ok"], r["detail"]) for r in got["results"]]
    # a manifest that cannot be read: the reason is Python's own wording there
    def same(a, b):
        return a == b or (a[:2] == b[:2] and a[2].startswith("Manifest error:") and b[2].startswith("Manifest error:"))
    assert len(ours) == len(theirs)
    for a, b in zip(ours, theirs):
        assert same(a, b), (a, b)
    assert (got["passed"], got["failed"]) == worker.all_done.calls[0]
    assert got["total"] == worker.progress.calls[-1][1]

    # every result names the task it belongs to
    by_task = {}
    for r in got["results"]:
        by_task.setdefault(r["task"], []).append(r)
    show = next(i for i, t in enumerate(tasks) if t["path"] == str(root / "Show.md5"))
    assert sum(1 for r in by_task[show] if not r["ok"]) == 2  # a.mkv changed, b.mkv missing
    assert any(r["detail"] == "File missing" for r in by_task[show])
    assert [r["ok"] for r in by_task[next(i for i, t in enumerate(tasks) if t["path"] == str(lower))]] == [True]
    assert by_task[next(i for i, t in enumerate(tasks) if t["path"] == str(plain))][0]["detail"] == "No CRC in filename"
