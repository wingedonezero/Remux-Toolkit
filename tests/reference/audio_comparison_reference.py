"""Runs the Python Audio Comparison Analysis tool's own code and prints what it finds as JSON.

Run with the interpreter of the Python app's own environment:

    <app venv>/bin/python audio_comparison_reference.py <python dir> <temp folder> <reference or ""> <file> ...

Our ffmpeg and ffprobe must be first on PATH, so both sides ask the same programs. RTK_AC_SETTINGS may hold settings to
use instead of the defaults, as a JSON object.

Every file is decoded by ffmpeg to 32-bit floats, as the tool does with a large file. A small one it reads with
soundfile or librosa, which hands a lossy file on as 16-bit samples: the native tool has the one way for all.
"""

import json
import os
import sys

sys.path.insert(0, sys.argv[1])

from remux_toolkit.tools.audio_comparison_analysis import audio_comparison_analysis_core as core  # noqa: E402
from remux_toolkit.tools.audio_comparison_analysis.audio_comparison_analysis_config import DEFAULTS  # noqa: E402

core._LARGE_DECODE_BYTES = 0
settings = core.AnalysisSettings(**{**DEFAULTS, **json.loads(os.environ.get("RTK_AC_SETTINGS", "{}"))})
temp, reference, files = sys.argv[2], sys.argv[3] or None, sys.argv[4:]
os.makedirs(temp, exist_ok=True)
results = core.analyze_files(files, settings, temp, reference)
json.dump([r.to_dict() for r in results], sys.stdout, default=lambda v: v.item())
