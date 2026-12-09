#!/usr/bin/env python3
"""A/B audio metrics for the resampler slice: original vs port renders.

Run with the audio-quality-lab interpreter (it provides numpy and quality_lab):
  ~/.pulp/tools/python-envs/audio-quality-lab/.venv/bin/python3 ab_resampler_compare.py \
      --ref orig-44100.wav --cand after-mode1-44100.wav [--cand ...] [--json out.json]

For each candidate against the reference it reports
  ltas_lsd_db   long-term-average-spectrum log-spectral distance (quality_lab.dsp,
                phase-blind, RMS-normalised, 0 = identical spectral shape)
  null_db       null residual relative to the reference after a constant-lag
                alignment (full-band cross-correlation over +-50 ms), phase-sensitive
  lag           the samples trimmed from the candidate for that alignment
  hf_db         energy at or above 8 kHz relative to the whole signal, per file
  top_db        energy at or above 16 kHz (resampler images and aliasing), per file
Only the stereo mid of the held-note region (from 0.6 s) is measured.
A second render of the reference itself is the run-to-run floor: the emulator is
not sample-deterministic across process launches, so any candidate is judged
against what the original differs from itself by.
"""
from __future__ import annotations

import argparse
import json
import sys

import numpy as np
from quality_lab import dsp
from quality_lab.audio_io import load_wav_multichannel


def load_mid(path: str) -> tuple[np.ndarray, int]:
    y, sr, channels = load_wav_multichannel(path)
    y = np.asarray(y, dtype=np.float64)
    if y.ndim == 2:
        mid = y.mean(axis=0 if y.shape[0] == channels else 1)
    else:
        mid = y
    start = int(0.6 * sr)
    return mid[start:], sr


def band_db(y: np.ndarray, sr: int, low_hz: float) -> float:
    spectrum = np.abs(np.fft.rfft(y * np.hanning(y.size))) ** 2
    freqs = np.fft.rfftfreq(y.size, 1.0 / sr)
    total = spectrum.sum()
    band = spectrum[freqs >= low_hz].sum()
    return float(10 * np.log10(max(band, 1e-30) / max(total, 1e-30)))


def aligned_null(ref: np.ndarray, cand: np.ndarray, sr: int, max_lag_s: float = 0.05):
    n = min(ref.size, cand.size)
    r, c = ref[:n], cand[:n]
    m = 1 << int(np.ceil(np.log2(2 * n)))
    xcorr = np.fft.irfft(np.fft.rfft(c, m) * np.conj(np.fft.rfft(r, m)), m)
    max_lag = int(max_lag_s * sr)
    window = np.concatenate([xcorr[m - max_lag:], xcorr[: max_lag + 1]])
    lag = int(np.argmax(window)) - max_lag
    if lag >= 0:
        r2, c2 = r[: n - lag], c[lag:]
    else:
        r2, c2 = r[-lag:], c[: n + lag]
    return dsp.null_residual_db(r2, c2).residual_db, lag


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__, formatter_class=argparse.RawDescriptionHelpFormatter)
    parser.add_argument("--ref", required=True)
    parser.add_argument("--cand", action="append", required=True)
    parser.add_argument("--json")
    args = parser.parse_args()
    ref, sr = load_mid(args.ref)
    rows = []
    for path in args.cand:
        cand, csr = load_mid(path)
        if csr != sr:
            print(f"{path}: sample rate {csr} != {sr}", file=sys.stderr)
            return 2
        null_db, lag = aligned_null(ref, cand, sr)
        rows.append({
            "candidate": path,
            "ltas_lsd_db": round(dsp.ltas_log_spectral_distance_db(ref, cand, sr), 3),
            "null_db": round(null_db, 2),
            "lag": lag,
            "hf_db": round(band_db(cand, sr, 8000), 2),
            "top_db": round(band_db(cand, sr, 16000), 2),
        })
    reference = {"reference": args.ref, "sr": sr, "hf_db": round(band_db(ref, sr, 8000), 2),
                 "top_db": round(band_db(ref, sr, 16000), 2)}
    print(f"REF {args.ref} sr={sr} hf_db={reference['hf_db']} top_db={reference['top_db']}")
    for row in rows:
        print(f"  {row['candidate']}: ltas_lsd_db={row['ltas_lsd_db']} null_db={row['null_db']} "
              f"lag={row['lag']} hf_db={row['hf_db']} top_db={row['top_db']}")
    if args.json:
        with open(args.json, "w", encoding="utf-8") as stream:
            json.dump({"reference": reference, "candidates": rows}, stream, indent=2)
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
