"""Writes a TestSDL input recording from a short script, for --replay.

A scripted recording drives the game with no keyboard at all, which is how an
automated check (or an AI agent) exercises gameplay end to end:

    python scripts/make_input_recording.py out.lumiinput "right:60 jump right:30 none:60"
    TestSDL --replay out.lumiinput --frames 150 --fixed-frame --hidden --screenshot out.png

Each token is `word[+word...][:steps]` (steps defaults to 1). Words: left,
right (move_x at -1 / +1), jump (a press, seen on the first step of its token
only), hold (jump held), in, out (lane_in / lane_out pressed, like jump),
none.

The file stores action and axis names (src/input/input_recording.hpp), and
the game maps them by name, so this script does not have to track the order
of the enums in src/input/action.hpp - only the names it uses.
"""

import struct
import sys

ACTIONS = ["jump", "lane_in", "lane_out"]
AXES = ["move_x"]
AXIS_UNIT = 32767

# word -> (action pressed on the token's first step, action held, move_x)
WORDS = {
    "left": (None, None, -AXIS_UNIT),
    "right": (None, None, AXIS_UNIT),
    "jump": ("jump", None, 0),
    "hold": (None, "jump", 0),
    "in": ("lane_in", None, 0),
    "out": ("lane_out", None, 0),
    "none": (None, None, 0),
}


def bit(name):
    return 1 << ACTIONS.index(name)


def parse(script):
    steps = []  # (held, pressed, move_x)
    for token in script.split():
        words, _, count = token.partition(":")
        count = int(count) if count else 1
        for i in range(count):
            held = pressed = 0
            move_x = 0
            for word in words.split("+"):
                press, hold, axis = WORDS[word]
                if press and i == 0:
                    pressed |= bit(press)
                    held |= bit(press)
                if hold:
                    held |= bit(hold)
                move_x = max(-AXIS_UNIT, min(AXIS_UNIT, move_x + axis))
            steps.append((held, pressed, move_x))
    return steps


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 64
    steps = parse(sys.argv[2])
    with open(sys.argv[1], "wb") as out:
        out.write(b"LUMIACTN")
        out.write(struct.pack("<III", 1, len(ACTIONS), len(AXES)))
        for name in ACTIONS + AXES:
            out.write(name.encode() + b"\0")
        out.write(struct.pack("<I", len(steps)))
        previous_held = 0
        for held, pressed, move_x in steps:
            released = previous_held & ~held
            out.write(struct.pack("<IIIh", held, pressed, released, move_x))
            previous_held = held
    print(f"wrote {len(steps)} steps to {sys.argv[1]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
