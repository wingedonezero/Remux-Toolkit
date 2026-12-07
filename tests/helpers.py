"""What the tests share: where the built programs are, and running one."""

import json
import os
import subprocess
from pathlib import Path

ROOT = Path(__file__).resolve().parent.parent
MODE = os.environ.get("RTK_MODE", "debug")
DIST = ROOT / "dist" / MODE
BIN = ROOT / "build" / MODE / "bin"

RTK = DIST / "rtk"
RTK_GUI = DIST / "remux-toolkit"
RTK_UNIT = BIN / "rtk-unit"
FFMPEG = DIST / "ffmpeg"
FFPROBE = DIST / "ffprobe"


def run(program: Path, *args: str, home: Path | None = None, **kwargs) -> subprocess.CompletedProcess:
    """Runs a program of ours. `home` is its RTK_HOME: the folder its config/
    and temp/ are in, so a test never touches the real ones."""
    env = dict(os.environ)
    if home is not None:
        env["RTK_HOME"] = str(home)
    return subprocess.run([str(program), *args], capture_output=True, text=True, env=env, **kwargs)


def rtk_json(*args: str, home: Path | None = None):
    done = run(RTK, *args, "--json", home=home)
    assert done.returncode == 0, done.stderr
    return json.loads(done.stdout)


def rtk_tool(*args: str, stdin=None, home: Path | None = None):
    """A tool's command (`rtk <tool id> ...`): its JSON answer."""
    env = dict(os.environ)
    if home is not None:
        env["RTK_HOME"] = str(home)
    done = subprocess.run(
        [str(RTK), *args], capture_output=True, text=True, env=env, input=None if stdin is None else json.dumps(stdin)
    )
    assert done.stdout, f"rtk {' '.join(args)}: exit {done.returncode}: {done.stderr}"
    return json.loads(done.stdout)


class _Signal:
    """Stands in for a pyqtSignal: remembers what was emitted."""

    def __init__(self, *_types):
        self.calls = []

    def emit(self, *args):
        self.calls.append(args)

    def connect(self, _slot):
        pass


def python_module(tool: str, module: str):
    """A module of the Python app's tool, loaded from python/ as the
    reference. PyQt6 is not installed for the tests: the few names the core
    modules take from it are stood in for (a signal remembers its emits; a
    worker's run() is called directly)."""
    import importlib
    import sys
    import types

    if "PyQt6" not in sys.modules:
        class _Qt(types.ModuleType):
            """Any name asked of it is a class that can be subclassed and called."""

            def __getattr__(self, name):
                if name.startswith("__"):
                    raise AttributeError(name)
                made = type(name, (), {"__init__": lambda self, *a, **k: None, "__getattr__": lambda self, n: _Qt(n)})
                setattr(self, name, made)
                return made

        pyqt = _Qt("PyQt6")
        for part in ("QtCore", "QtWidgets", "QtGui"):
            stand_in = _Qt(f"PyQt6.{part}")
            setattr(pyqt, part, stand_in)
            sys.modules[f"PyQt6.{part}"] = stand_in
        pyqt.QtCore.pyqtSignal = _Signal
        pyqt.QtCore.pyqtSlot = lambda *a, **k: (lambda f: f)
        sys.modules["PyQt6"] = pyqt
    package = f"remux_toolkit.tools.{tool}"
    if package not in sys.modules:  # a tool's window module imports its core module from its own package
        root = ROOT / "python" / "remux_toolkit"
        for name, folder in (("remux_toolkit", root), ("remux_toolkit.tools", root / "tools"), (package, root / "tools" / tool)):
            if name not in sys.modules:
                made = types.ModuleType(name)
                made.__path__ = [str(folder)]
                sys.modules[name] = made
    return importlib.import_module(f"{package}.{module}")


def fresh_signals(worker) -> None:
    """A worker's signals are its class's: emptied before a run is read."""
    for name in dir(type(worker)):
        value = getattr(type(worker), name)
        if isinstance(value, _Signal):
            value.calls.clear()
