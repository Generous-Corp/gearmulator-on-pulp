#!/usr/bin/env python3
"""Inspect a REAPER AU render as signed, little-endian 24-bit PCM."""

from __future__ import annotations

import argparse
import hashlib
import io
import json
import math
from pathlib import Path
import wave


def decode_pcm24(data: bytes) -> list[float]:
    if len(data) % 3:
        raise ValueError("24-bit PCM data is not sample-aligned")
    return [int.from_bytes(data[i:i + 3], "little", signed=True) / 8388608.0
            for i in range(0, len(data), 3)]


def measure(samples: list[float], channels: int, rate: int,
            start: float, end: float) -> dict[str, float]:
    values = samples[int(start * rate) * channels:int(end * rate) * channels]
    if not values:
        raise ValueError(f"empty analysis window {start}..{end}")
    return {"rms": math.sqrt(sum(value * value for value in values) / len(values)),
            "peak": max(abs(value) for value in values)}


def analyze(path: Path) -> dict:
    with wave.open(str(path), "rb") as source:
        channels = source.getnchannels()
        rate = source.getframerate()
        width = source.getsampwidth()
        frames = source.getnframes()
        if width != 3 or channels != 2:
            raise ValueError(f"expected stereo 24-bit PCM; got {channels} channels, {width} bytes/sample")
        raw = source.readframes(frames)
    if len(raw) != frames * channels * width:
        raise ValueError("truncated PCM data")
    if frames < int(1.9 * rate):
        raise ValueError("render is too short for the defined windows")
    samples = decode_pcm24(raw)
    return {
        "name": path.name,
        "sha256": hashlib.sha256(path.read_bytes()).hexdigest(),
        "frames": frames,
        "sample_rate": rate,
        "channels": channels,
        "sample_width_bytes": width,
        "windows": {
            "pre_0_0.08": measure(samples, channels, rate, 0.0, 0.08),
            "note_0.2_1.0": measure(samples, channels, rate, 0.2, 1.0),
            "tail_1.5_1.9": measure(samples, channels, rate, 1.5, 1.9),
        },
    }


def self_test() -> None:
    # The negative extremes catch accidental unsigned or 16-bit decoding.
    values = [-8388608, -1, 0, 1, 8388607]
    data = b"".join(value.to_bytes(3, "little", signed=True) for value in values)
    assert [round(sample * 8388608) for sample in decode_pcm24(data)] == values
    try:
        decode_pcm24(data + b"\0")
    except ValueError:
        pass
    else:
        raise AssertionError("misaligned PCM must fail")
    buffer = io.BytesIO()
    with wave.open(buffer, "wb") as output:
        output.setnchannels(2)
        output.setsampwidth(3)
        output.setframerate(48000)
        output.writeframes(data + data)
    with wave.open(io.BytesIO(buffer.getvalue()), "rb") as source:
        assert source.getsampwidth() == 3
        assert decode_pcm24(source.readframes(source.getnframes()))[:5] == decode_pcm24(data)


def main() -> None:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("wavs", nargs="*", type=Path)
    parser.add_argument("--self-test", action="store_true")
    args = parser.parse_args()
    if args.self_test:
        self_test()
        print("24-bit PCM self-test: PASS")
    if not args.wavs and not args.self_test:
        parser.error("provide one or more WAV paths or --self-test")
    if args.wavs:
        print(json.dumps([analyze(path) for path in args.wavs], indent=2))


if __name__ == "__main__":
    main()
