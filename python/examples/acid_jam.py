"""
Example live-coding jam script for OpenLoops Studio.

Run while OpenLoops Studio is open:
    python3 python/examples/acid_jam.py
"""

import os
import sys

sys.path.insert(0, os.path.join(os.path.dirname(__file__), ".."))
from openloops import Studio, chord, euclid, scale


def main() -> None:
    with Studio() as s:
        print("Connected:", s.ping())
        s.bpm = 130

        kick = s.track("Kick", "kicker")
        kick.loop("C3", steps="X...x...X...x...", volume=120)

        bass = s.track("Acid Bass", "lb302")
        bass.loop(scale("F2", "minor")[:5], steps=euclid(7, 16), gate=0.6)
        bass.set(cutoff=0.35, res=0.72)

        pad = s.track("Pad", "tripleoscillator")
        pad.loop(
            [chord("F3", "min7"), chord("Db3", "maj7")],
            steps="x.......x.......",
            bars=2,
            gate=0.95,
            volume=75,
        )

        s.play()
        print("Pattern loaded into OpenLoops Piano Roll & Song Editor!")


if __name__ == "__main__":
    main()
