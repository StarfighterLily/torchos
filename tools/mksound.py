#!/usr/bin/env python3
"""mksound.py: the sounds in /lib/sound, made rather than recorded (no licence to carry).

    python tools/mksound.py build/x86_64/root/lib/sound

bell.wav: half a second of a struck bell, 44,100 Hz, 16-bit stereo, a little louder
on the left than the right, so a channel swapped shows. The audio cases play it and
compare what QEMU recorded with it (torchrun.py, "sound:").
"""

import math
import os
import struct
import sys

RATE = 44100


def wav(samples):
    """A WAV file of (left, right) 16-bit samples."""
    data = b"".join(struct.pack("<hh", l, r) for l, r in samples)
    fmt = struct.pack("<HHIIHH", 1, 2, RATE, RATE * 4, 4, 16)
    body = b"WAVE" + b"fmt " + struct.pack("<I", len(fmt)) + fmt + b"data" + struct.pack("<I", len(data)) + data
    return b"RIFF" + struct.pack("<I", len(body)) + body


def bell(seconds=0.5, f=880.0):
    """Partials of a bell (1, 2.76, 5.4 times the note), each dying away, with a quick start."""
    out = []
    partials = [(1.0, 0.6, 3.0), (2.76, 0.25, 6.0), (5.4, 0.15, 10.0)]
    for i in range(int(seconds * RATE)):
        t = i / RATE
        v = sum(a * math.exp(-d * t) * math.sin(2 * math.pi * f * m * t) for m, a, d in partials)
        v *= min(1.0, t * 400)              # 2.5 ms of attack, no click
        out.append((round(v * 0.5 * 32767), round(v * 0.35 * 32767)))
    return out


def main():
    if len(sys.argv) != 2:
        sys.exit("usage: mksound.py dir")
    os.makedirs(sys.argv[1], exist_ok=True)
    with open(os.path.join(sys.argv[1], "bell.wav"), "wb") as f:
        f.write(wav(bell()))


if __name__ == "__main__":
    main()
