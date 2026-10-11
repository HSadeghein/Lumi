"""Writes a TestSDL input recording from a short script, for --replay.

A scripted recording drives the game with no keyboard at all, which is how an
automated check (or an AI agent) exercises gameplay end to end:

    python scripts/make_input_recording.py out.lumiinput "right:60 jump right:30 none:60"
    TestSDL --replay out.lumiinput --frames 150 --fixed-frame --hidden --screenshot out.png

Each token is `action[+action...][:steps]` (steps defaults to 1). Actions are
input_state fields without the prefix: left, right, jump (a press, seen on
the first step of its token only), hold (jump held), none.

The byte layout must match `input_state` in src/input/input.hpp and the header
in src/input/input_recording.cpp; keep FIELDS in input_state's order.
"""

import struct
import sys

# input_state's fields, in declaration order: 12 bools, 2 floats (mouse
# delta), 3 bools (mouse_look_held, fly_fast, pause_toggled), 1 byte of tail
# padding.
FIELDS = [
    "quit_requested", "move_left", "move_right", "jump_pressed", "jump_held",
    "escape_pressed", "reload_shaders_pressed", "free_camera_toggled",
    "fly_forward", "fly_backward", "fly_up", "fly_down",
]
STEP_FORMAT = "<" + "?" * len(FIELDS) + "ff???x"
STEP_SIZE = struct.calcsize(STEP_FORMAT)  # 24, matching sizeof(input_state)

ACTIONS = {
    "left": "move_left",
    "right": "move_right",
    "hold": "jump_held",
    "none": None,
    "jump": "jump_pressed",
}


def parse(script):
    steps = []
    for token in script.split():
        actions, _, count = token.partition(":")
        count = int(count) if count else 1
        for i in range(count):
            state = dict.fromkeys(FIELDS, False)
            for action in actions.split("+"):
                field = ACTIONS[action]
                if field == "jump_pressed":
                    if i == 0:
                        state[field] = True
                        state["jump_held"] = True
                elif field:
                    state[field] = True
            steps.append(state)
    return steps


def main():
    if len(sys.argv) != 3:
        print(__doc__)
        return 64
    steps = parse(sys.argv[2])
    with open(sys.argv[1], "wb") as out:
        out.write(b"LUMIINPT")
        out.write(struct.pack("<III", 1, STEP_SIZE, len(steps)))
        for state in steps:
            out.write(struct.pack(STEP_FORMAT, *(state[f] for f in FIELDS),
                                  0.0, 0.0, False, False, False))
    print(f"wrote {len(steps)} steps to {sys.argv[1]}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
