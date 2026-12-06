"""Runs the Python renamer's own pipeline and prints what it reports as JSON.

Run with the interpreter of the Python app's own environment (it needs numpy,
scipy, librosa and the rest), not with the test tools' one:

    <app venv>/bin/python renamer_reference.py <python dir> match <mode> <language> <threshold> \
        <start percent> <algorithm> <reference folder> <remux folder>

Our ffmpeg and ffprobe must be first on PATH, so both sides ask the same
programs. The files are listed as the native tool lists them (the Python
window's own listing takes .m2ts files twice).
"""

import json
import sys
from pathlib import Path

sys.path.insert(0, sys.argv[1])

from remux_toolkit.tools.video_renamer.core.cache import MediaCache  # noqa: E402
from remux_toolkit.tools.video_renamer.core.pipeline import MatchingPipeline  # noqa: E402


class Config:
    def __init__(self, data):
        self._data = data

    def get(self, key, default=None):
        return self._data.get(key, default)


def files(folder):
    extensions = {".mkv", ".mp4", ".avi", ".mov", ".ts", ".m2ts"}
    return sorted(p for p in Path(folder).glob("**/*") if p.suffix in extensions and p.is_file())


def main():
    what = sys.argv[2]
    if what == "match":
        mode, language, threshold, start, algorithm, refs, remuxes = sys.argv[3:10]
        pipeline = MatchingPipeline(MediaCache(), Config({"analysis_start_percent": int(start), "chromaprint_algorithm": int(algorithm)}),
                                    Path(refs))
        pipeline.set_mode(mode)
        pipeline.set_language(language or None)
        pipeline.set_threshold(float(threshold))
        pipeline.set_num_workers(4)
        events = []
        for event in pipeline.match(files(refs), files(remuxes)):
            if event["type"] == "progress":
                events.append({"type": "progress", "message": event["message"], "value": event["value"]})
            elif event["type"] == "match_list":
                events.append({"type": "match_list", "remux": event["data"]["remux_path"],
                               "matches": [{"ref": str(m["ref"]), "score": float(m["score"]), "info": m.get("info", "")}
                                           for m in event["data"]["matches"]]})
            else:
                events.append({"type": "unused_ref", "ref": event["data"]["reference_path"]})
        json.dump(events, sys.stdout)


main()
