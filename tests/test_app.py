"""The app's shell: the command line's answers, the unit checks, the window
starting, and our own ffmpeg being the one that is shipped."""

import os
import re
import subprocess
from pathlib import Path

from helpers import DIST, FFMPEG, FFPROBE, ROOT, RTK, RTK_GUI, RTK_UNIT, rtk_json, run


def test_version():
    done = run(RTK, "--version")
    assert done.returncode == 0
    assert re.fullmatch(r"rtk \d+\.\d+\.\d+\n", done.stdout)


def test_unknown_command_is_usage():
    done = run(RTK, "nonsense")
    assert done.returncode == 2
    assert "usage" in done.stderr


# tools the Python app never had
NATIVE_ONLY = {"segment_replacer"}


def test_tools_are_the_python_apps():
    """Every tool folder of the Python app is in the list, once, and nothing else but the native-only tools."""
    listed = [t["id"] for t in rtk_json("tools")]
    folders = sorted(
        p.name for p in (ROOT / "python" / "remux_toolkit" / "tools").iterdir() if p.is_dir() and p.name != "__pycache__"
    )
    assert sorted(set(listed) - NATIVE_ONLY) == folders
    assert NATIVE_ONLY <= set(listed)
    assert len(set(listed)) == len(listed)


def test_tools_doc_agrees_with_the_list():
    """docs/TOOLS.md says of each tool what `rtk tools` says."""
    doc = (ROOT / "docs" / "TOOLS.md").read_text()
    for tool in rtk_json("tools"):
        row = re.search(rf"^\| `{re.escape(tool['id'])}` \|.*\| (ported|not ported) \|", doc, re.M)
        assert row, f"{tool['id']} has no row in docs/TOOLS.md"
        assert (row.group(1) == "ported") == tool["ported"], tool["id"]


def test_folders_follow_home(home: Path):
    folders = rtk_json("folders", home=home)
    assert folders["home"] == str(home)
    assert folders["config"] == str(home / "config")
    assert folders["temp"] == str(home / "temp")
    # our own ffmpeg and ffprobe, next to the app
    assert folders["programs"]["ffmpeg"] == str(DIST / "ffmpeg")
    assert folders["programs"]["ffprobe"] == str(DIST / "ffprobe")


def test_our_ffmpeg_is_the_fork():
    version = (ROOT / "libs" / "ffmpeg" / "VERSION").read_text().strip()
    for program in (FFMPEG, FFPROBE):
        done = run(program, "-version")
        assert done.returncode == 0
        assert version in done.stdout.splitlines()[0]


def test_unit_checks():
    done = run(RTK_UNIT)
    assert done.returncode == 0, done.stdout + done.stderr


def test_window_starts(home: Path):
    env = dict(os.environ, RTK_HOME=str(home), QT_QPA_PLATFORM="offscreen")
    done = subprocess.run([str(RTK_GUI), "--smoke-test"], capture_output=True, text=True, env=env, timeout=60)
    assert done.returncode == 0, done.stderr
    logs = list((home / "config" / "logs").glob("remux-toolkit_*.log"))
    assert len(logs) == 1
    text = logs[0].read_text()
    assert "started" in text and "ended (0)" in text


def test_tool_tabs_open_and_close(home: Path):
    """Each ported tool's tab opens; closing writes its own settings file and
    leaves its temp folder empty."""
    ported = [t["id"] for t in rtk_json("tools") if t["ported"]]
    assert ported
    args = [a for tool in ported for a in ("--open", tool)]
    for tool in ported:  # something an earlier run left behind
        (home / "temp" / tool).mkdir(parents=True)
        (home / "temp" / tool / "left over.bin").write_bytes(b"x")
    env = dict(os.environ, RTK_HOME=str(home), QT_QPA_PLATFORM="offscreen")
    done = subprocess.run([str(RTK_GUI), *args, "--smoke-test"], capture_output=True, text=True, env=env, timeout=60)
    assert done.returncode == 0, done.stderr
    log = next((home / "config" / "logs").glob("remux-toolkit_*.log")).read_text()
    for tool in ported:
        assert f"tool opened: {tool}" in log and f"tool closed: {tool}" in log
        assert (home / "config" / f"{tool}.toml").is_file()
        assert list((home / "temp" / tool).iterdir()) == []
    assert "rename_files = true" in (home / "config" / "crc_tool.toml").read_text()
    assert "del_subs = false" in (home / "config" / "tmm_cleaner.toml").read_text()


def test_every_control_has_a_tooltip(home: Path):
    """No option of a ported tool's page is silent on hover."""
    ported = [t["id"] for t in rtk_json("tools") if t["ported"]]
    args = [a for tool in ported for a in ("--open", tool)]
    env = dict(os.environ, RTK_HOME=str(home), QT_QPA_PLATFORM="offscreen")
    done = subprocess.run([str(RTK_GUI), *args, "--check-tooltips", "--smoke-test"], capture_output=True, text=True, env=env, timeout=60)
    assert done.stdout == "" and done.returncode == 0, "controls without a tooltip:\n" + done.stdout
