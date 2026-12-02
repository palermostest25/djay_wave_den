"""Two test tracks for djay: 3-minute click tracks at 124 and 128 BPM, with a title and artist in the WAV.

Usage: python make_tracks.py FOLDER
"""
import math
import os
import struct
import sys


def info_chunk(title, artist):
    def sub(tag, text):
        data = text.encode() + b"\0"
        if len(data) % 2:
            data += b"\0"
        return tag + struct.pack("<I", len(data)) + data
    body = b"INFO" + sub(b"INAM", title) + sub(b"IART", artist) + sub(b"IGNR", "Test")
    return b"LIST" + struct.pack("<I", len(body)) + body


def track(path, bpm, seconds=180, rate=44100):
    beat = 60.0 / bpm
    frames = bytearray()
    for n in range(int(seconds * rate)):
        t = n / rate
        phase = t % beat
        bar_start = (t % (beat * 4)) < beat
        kick = math.sin(2 * math.pi * (55 + 90 * math.exp(-phase * 30)) * phase) * math.exp(-phase * 9)
        hat = (((n * 1103515245 + 12345) >> 16) % 2000 / 1000 - 1) * math.exp(-((phase - beat / 2) % beat) * 60) * 0.15
        tone = math.sin(2 * math.pi * (440 if bar_start else 330) * t) * 0.08
        v = int(max(-1, min(1, 0.7 * kick + hat + tone)) * 30000)
        frames += struct.pack("<hh", v, v)
    title = f"Wave Probe {bpm}"
    fmt = struct.pack("<HHIIHH", 1, 2, rate, rate * 4, 4, 16)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + info_chunk(title, "djay Wave") \
        + b"data" + struct.pack("<I", len(frames)) + frames
    with open(path, "wb") as f:
        f.write(b"RIFF" + struct.pack("<I", len(body)) + body)
    return title


def main():
    folder = sys.argv[1]
    os.makedirs(folder, exist_ok=True)
    for bpm in (124, 128):
        path = os.path.join(folder, f"Wave Probe {bpm}.wav")
        print(track(path, bpm), "->", path, os.path.getsize(path), "bytes")


if __name__ == "__main__":
    main()
