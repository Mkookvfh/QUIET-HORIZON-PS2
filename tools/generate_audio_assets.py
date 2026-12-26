#!/usr/bin/env python3
"""Generate original looping 8-bit mono PCM zone themes for QUIET HORIZON."""
import math
import os
import sys

RATE = 11025
SECONDS = 18
TRACKS = {
    "FOREST.PCM":     [196.00, 246.94, 293.66, 246.94, 220.00, 261.63, 329.63, 261.63, 196.00, 246.94, 293.66, 220.00],
    "WATERFALL.PCM":  [164.81, 196.00, 246.94, 293.66, 246.94, 196.00, 174.61, 220.00, 261.63, 220.00, 196.00, 164.81],
    "MOUNTAIN.PCM":   [146.83, 174.61, 220.00, 261.63, 220.00, 174.61, 155.56, 196.00, 233.08, 196.00, 174.61, 146.83],
    "VILLAGE.PCM":    [174.61, 220.00, 261.63, 293.66, 261.63, 220.00, 196.00, 246.94, 293.66, 246.94, 220.00, 174.61],
    "SUMMIT.PCM":     [130.81, 164.81, 196.00, 246.94, 196.00, 164.81, 146.83, 174.61, 220.00, 174.61, 164.81, 130.81],
}

def render(notes):
    total = RATE * SECONDS
    note_len = RATE * 1.5
    phase = 0.0
    data = bytearray(total)
    for i in range(total):
        note_index = int(i // note_len) % len(notes)
        local = (i % note_len) / note_len
        freq = notes[note_index]
        attack = min(1.0, local / 0.12)
        release = min(1.0, (1.0 - local) / 0.18)
        envelope = max(0.0, min(attack, release))
        phase += 2.0 * math.pi * freq / RATE
        lead = math.sin(phase) * 22.0
        pad = math.sin(phase * 0.5) * 8.0
        shimmer = math.sin(phase * 2.0) * 3.0
        value = int(128 + (lead + pad + shimmer) * envelope)
        data[i] = max(0, min(255, value))
    return data

def main():
    out = sys.argv[1] if len(sys.argv) > 1 else "disc/AUDIO"
    os.makedirs(out, exist_ok=True)
    for name, notes in TRACKS.items():
        path = os.path.join(out, name)
        with open(path, "wb") as stream:
            stream.write(render(notes))
        print(f"Generated {path} ({RATE} Hz, 8-bit mono, {SECONDS}s loop)")

if __name__ == "__main__":
    main()
