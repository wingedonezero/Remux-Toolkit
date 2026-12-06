"""What the Python renamer's matchers make of a stretch of sound or a picture,
by the libraries they call (librosa, scipy, Pillow, imagehash), as JSON.

Run with the interpreter of the Python app's own environment:

    <app venv>/bin/python renamer_features.py peak|invariant|mfcc <file of float32 samples>
    <app venv>/bin/python renamer_features.py picture <file of RGB> <width> <height>
    <app venv>/bin/python renamer_features.py grey <file of RGB> <width> <height> <out width> <out height>

The code is the matchers' own, from python/remux_toolkit/tools/video_renamer/
matchers/, with the sound or picture handed in instead of read from a file
(so that what is compared is the fingerprint, whatever was read).
"""

import json
import sys
from hashlib import sha1

import numpy as np

what = sys.argv[1]

if what in ("peak", "invariant"):
    import librosa
    from scipy.ndimage import maximum_filter

    audio = np.fromfile(sys.argv[2], dtype=np.float32)
    zone_freq, zone_time, fewest = (200, 60, 10) if what == "peak" else (100, 90, 20)
    spectrogram = np.abs(librosa.stft(audio, n_fft=4096, hop_length=2048, win_length=4096))
    local_max = maximum_filter(spectrogram, size=20, mode="constant")
    peaks = (spectrogram == local_max) & (spectrogram > np.median(spectrogram) * 1.5)
    peak_coords = np.argwhere(peaks)
    if len(peak_coords) < fewest:
        print("null")
        sys.exit(0)
    fingerprint = {}
    for freq1, time1 in peak_coords:
        start = time1 + 10
        end = start + zone_time
        targets = peak_coords[(peak_coords[:, 1] >= start) & (peak_coords[:, 1] < end) & (np.abs(peak_coords[:, 0] - freq1) < zone_freq)]
        for freq2, time2 in targets:
            delta = time2 - time1
            text = f"{freq1}|{freq2}|{delta}" if what == "peak" else f"{freq1}|{freq2 - freq1}|{delta}"
            fingerprint[sha1(text.encode("utf-8")).hexdigest()[0:20]] = int(time1)
    json.dump(fingerprint, sys.stdout)

elif what == "mfcc":
    import librosa

    audio = np.fromfile(sys.argv[2], dtype=np.float32)
    mfccs = librosa.feature.mfcc(y=audio, sr=22050, n_mfcc=13)
    json.dump([float(x) for x in np.mean(mfccs, axis=1)], sys.stdout)

elif what in ("picture", "grey"):
    import imagehash
    from PIL import Image

    width, height = int(sys.argv[3]), int(sys.argv[4])
    frame = np.fromfile(sys.argv[2], dtype=np.uint8).reshape((height, width, 3))
    img = Image.fromarray(frame)
    if what == "picture":
        json.dump({"phash": str(imagehash.phash(img, hash_size=16)), "dhash": str(imagehash.dhash(img, hash_size=16))}, sys.stdout)
    else:
        small = img.convert("L").resize((int(sys.argv[5]), int(sys.argv[6])), Image.Resampling.LANCZOS)
        json.dump(np.asarray(small).flatten().tolist(), sys.stdout)
