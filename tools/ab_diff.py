#!/usr/bin/env python3
"""ab_diff.py a.wav b.wav [...pairs]: how far apart two renders are.

  wave:     level of the sample-by-sample difference, relative to the signal.
            Strict: a tiny shift in phase already shows up here.
  spectrum: mean difference of the short-time spectra (46 ms frames, third-octave
            bands above -60 dB of the loudest), in dB. Closer to what the ear hears.
  level:    difference of the overall loudness, in dB."""
import sys, wave
import numpy as np

def load(p):
    with wave.open(p) as w:
        x = np.frombuffer(w.readframes(w.getnframes()), dtype='<i2').astype(np.float64)
        if w.getnchannels() == 2: x = x.reshape(-1, 2).mean(axis=1)
    return x / 32768.0

def spec(x, n=2048, hop=512):
    win = np.hanning(n)
    frames = [x[i:i + n] * win for i in range(0, len(x) - n, hop)]
    return np.abs(np.fft.rfft(np.array(frames), axis=1))

def bands(P):
    """Power in third-octave bands from 40 Hz (noise is random, so single
    bins of two renders differ even when they sound the same)."""
    hz = np.fft.rfftfreq(2048, 1 / 44100)
    edges = 40 * 2 ** (np.arange(0, 30) / 3)
    out = [P[:, (hz >= lo) & (hz < hi)].sum(axis=1) for lo, hi in zip(edges, edges[1:]) if hi < 22050]
    return np.array(out).T

def compare(pa, pb):
    a, b = load(pa), load(pb)
    m = min(len(a), len(b)); a, b = a[:m], b[:m]
    db = lambda v: 10 * np.log10(max(v, 1e-30))
    wave_db = db(np.mean((a - b) ** 2)) - db(np.mean(a ** 2))
    A, B = bands(spec(a) ** 2), bands(spec(b) ** 2)
    floor = A.max() * 1e-6
    mask = (A > floor) | (B > floor)
    sd = np.mean(np.abs(10 * np.log10(np.maximum(A[mask], floor) / np.maximum(B[mask], floor))))
    lvl = db(np.mean(b ** 2)) - db(np.mean(a ** 2))
    return wave_db, sd, lvl

if __name__ == "__main__":
    args = sys.argv[1:]
    print(f"{'file':32s} {'wave':>8s} {'spectrum':>9s} {'level':>7s}")
    for i in range(0, len(args), 2):
        w, s, l = compare(args[i], args[i + 1])
        print(f"{args[i + 1].split('/')[-1]:32s} {w:6.1f}dB {s:7.2f}dB {l:+6.2f}dB")
