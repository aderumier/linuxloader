#!/usr/bin/env python3
"""Recover the IGS A36 FPGA cipher (bit runs and mask) from encrypted text.

Only the game's own files are used: Speed Driver 3's game/enc_script/*.enc
(Lua source, encrypted by the FPGA) and, as a generic byte model for code
text, any C sources (this repository's src/ will do).

  igs-a36-cipher.py <game dir> <C source dir>

Steps:
  1. Every 16-byte block (the files' last two, the trailer, left out) is a
     128-bit value. For each start bit s, the 8-bit window s..s+7, wrapping
     inside the 64-bit half s is in, is counted over the blocks: the 16
     windows that are whole plaintext bytes have the lowest entropy (the XOR
     mask does not change it).
  2. Each window's mask is the XOR making its values most likely as code
     text.
  3. The bytes' order: each window's best successor by text bigrams.
  4. The check is the game's (FpgaBufferDecode, sd3 0x08c8cda0): the decoded
     file ends in [sum][length], length + 16 <= size < length + 32, and sum
     is the bytes' sum along the chain p += byte + 1 below the length.
"""
import glob
import math
import os
import random
import struct
import sys


def window(s):
    return [(s & 64) | ((s + k) & 63) for k in range(8)]


def value(v, bits):
    x = 0
    for k, b in enumerate(bits):
        x |= ((v >> b) & 1) << k
    return x


def entropy(h):
    n = sum(h)
    return -sum(c / n * math.log2(c / n) for c in h if c)


def main():
    root, srcdir = sys.argv[1], sys.argv[2]
    files = sorted(os.path.join(d, f) for d, _, fs in os.walk(root) for f in fs if f.endswith(".enc"))
    blocks = []
    for f in files:
        b = open(f, "rb").read()
        blocks += [int.from_bytes(b[o:o + 16], "little") for o in range(0, len(b) - 32, 16)]
    random.seed(1)
    sample = random.sample(blocks, min(60000, len(blocks)))
    print(f"{len(files)} files, {len(blocks)} text blocks")

    freq = [1] * 256
    bigram = {}
    for p in sorted(glob.glob(srcdir + "/**/*.c", recursive=True))[:400]:
        t = open(p, "rb").read()
        for c in t:
            freq[c] += 1
        for a, b in zip(t, t[1:]):
            bigram[a, b] = bigram.get((a, b), 0) + 1
    total = sum(freq)
    logp = [math.log(x / total) for x in freq]

    # 1. the windows
    hist = {}
    for s in range(128):
        h = [0] * 256
        bits = window(s)
        for v in sample:
            h[value(v, bits)] += 1
        hist[s] = h
    chosen, used = [], set()
    for s in sorted(range(128), key=lambda s: entropy(hist[s])):
        if used.isdisjoint(window(s)):
            chosen.append(s)
            used |= set(window(s))
    assert len(chosen) == 16, chosen

    # 2. the masks
    mask = {s: max(range(256), key=lambda m: sum(c * logp[x ^ m] for x, c in enumerate(hist[s]) if c)) for s in chosen}

    # 3. the order
    def lb(a, b):
        return math.log((bigram.get((a, b), 0) + 0.1) / (freq[a] + 25.6))

    plain = {s: [value(v, window(s)) ^ mask[s] for v in sample[:8000]] for s in chosen}
    succ = {x: max((y for y in chosen if y != x), key=lambda y: sum(map(lb, plain[x], plain[y]))) for x in chosen}
    first = [s for s in chosen if s not in succ.values()]
    runs = [first[0] if first else chosen[0]]
    while len(runs) < 16:
        runs.append(succ[runs[-1]])
    assert sorted(runs) == sorted(chosen), "the successors do not chain"
    key = bytes(mask[s] for s in runs)

    # 4. the game's check
    src = [b for s in runs for b in window(s)]

    def decode(data):
        out = bytearray()
        for o in range(0, len(data), 16):
            v = int.from_bytes(data[o:o + 16], "little")
            out += bytes(x ^ m for x, m in zip(value(v, src).to_bytes(16, "little"), key))
        return bytes(out)

    ok = 0
    for f in files:
        p = decode(open(f, "rb").read())
        n = len(p)
        length, = struct.unpack_from("<I", p, n - 4)
        check, = struct.unpack_from("<I", p, n - 8)
        good = length + 16 <= n < length + 32
        if good:
            s = i = 0
            while i <= length - 1:
                s += p[i]
                i += p[i] + 1
            good = s == check
        ok += good
    print("runs:", ", ".join(map(str, runs)))
    print("mask:", key.hex())
    print(f"the game's check: {ok}/{len(files)} files")
    sys.exit(0 if ok == len(files) else 1)


if __name__ == "__main__":
    main()
