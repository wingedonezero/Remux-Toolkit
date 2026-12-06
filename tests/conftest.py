"""Fixtures for the native app's tests (run by ./build.sh test)."""

import sys
from pathlib import Path

import pytest

sys.path.insert(0, str(Path(__file__).resolve().parent))

# The Python tools are run as the reference, and one of them writes a work
# file to the system's temp folder: for the tests that folder is under build/,
# on disk.
import tempfile  # noqa: E402

_scratch = Path(__file__).resolve().parent.parent / "build" / "reference-tmp"
_scratch.mkdir(parents=True, exist_ok=True)
tempfile.tempdir = str(_scratch)

from helpers import RTK  # noqa: E402


def pytest_sessionstart(session: pytest.Session) -> None:
    if not RTK.exists():
        pytest.exit(f"{RTK} is not built: run ./build.sh test", returncode=2)


@pytest.fixture
def home(tmp_path: Path) -> Path:
    """A folder of this test's own for the app's config/ and temp/."""
    return tmp_path / "home"
