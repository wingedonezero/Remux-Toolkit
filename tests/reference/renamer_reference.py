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




def extract_audio_fixed(file_path, stream_index, sample_rate, start_time=0, duration_limit=None, num_channels=None):
    """extract_audio_segment as it was meant: one channel, and no more than the limit. The Python tool puts -t after
    the output's name, where ffmpeg ignores it, and reads a stereo track as if it were one channel (docs/TOOLS.md:
    the native tool does not; the maintainer's decision). What is made of the sound is the Python tool's own code."""
    import subprocess

    import numpy as np

    limit = ["-t", str(duration_limit)] if duration_limit else []
    done = subprocess.run(["ffmpeg", "-nostdin", "-v", "error", "-ss", str(start_time), "-i", str(file_path), "-map",
                           f"0:{stream_index}", "-ac", "1", "-ar", str(sample_rate), *limit, "-f", "f32le", "-"],
                          capture_output=True)  # fmt: skip
    return np.frombuffer(done.stdout, dtype=np.float32) if done.returncode == 0 and done.stdout else None


def fix_audio_reads():
    from remux_toolkit.tools.video_renamer.matchers.audio import invariant_matcher, mfcc, peak_matcher

    for module in (peak_matcher, invariant_matcher, mfcc):
        module.extract_audio_segment = extract_audio_fixed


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
    fix_audio_reads()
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
