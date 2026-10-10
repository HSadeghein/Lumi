"""Fails if a source file #includes a layer it is not allowed to depend on.

The CMake targets already stop most violations at link time, but every target
shares the src/ include root, so a header-only dependency (render including a
sim header, say) would otherwise compile. This script closes that gap. It runs
as the `layer_check` ctest and from scripts/check.ps1.

To change what a layer may use, edit ALLOWED below and the matching
target_link_libraries in CMakeLists.txt together.
"""

import pathlib
import re
import sys

ROOT = pathlib.Path(__file__).resolve().parent.parent
SRC = ROOT / "src"

# directory -> directories its files may #include (its own is always allowed).
ALLOWED = {
    "core": {"core"},
    "shared": {"core", "shared"},
    "input": {"core"},
    "assets": {"core"},
    "sim": {"core", "input"},
    "platform": {"core", "input"},
    "render": {"core", "shared", "input", "assets", "platform"},
    "editor": {"core", "shared", "input", "assets", "sim", "render"},
    "app": {"core", "shared", "input", "assets", "sim", "render", "editor",
            "platform", "app"},
}

# Single headers a layer may use from a layer it otherwise may not. The render
# list is the one type simulation and renderer share: pure data, no GPU.
ALLOWED_HEADERS = {
    "sim": {"render/render_list.hpp"},
}

# Third-party headers each layer must not touch, matched as include prefixes.
FORBIDDEN_EXTERNAL = {
    "core": ("SDL3/", "entt/", "imgui"),
    "shared": ("SDL3/", "entt/", "imgui"),
    "input": ("SDL3/", "entt/", "imgui"),
    "assets": ("SDL3/", "entt/", "imgui"),
    "sim": ("SDL3/", "imgui", "ImGuizmo"),
    "render": ("entt/",),
}

INCLUDE = re.compile(r'^\s*#\s*include\s*([<"])([^>"]+)[>"]')


def main():
    errors = []
    for path in sorted(SRC.rglob("*")):
        if path.suffix not in {".h", ".hpp", ".cpp"}:
            continue
        rel = path.relative_to(SRC)
        layer = rel.parts[0] if len(rel.parts) > 1 else "app"  # main.cpp
        allowed = ALLOWED.get(layer)
        if allowed is None:
            errors.append(f"{rel}: directory '{layer}' is not in ALLOWED")
            continue

        for number, line in enumerate(path.read_text(errors="replace").splitlines(), 1):
            match = INCLUDE.match(line)
            if not match:
                continue
            bracket, target = match.groups()

            if bracket == "<":
                for prefix in FORBIDDEN_EXTERNAL.get(layer, ()):
                    if target.startswith(prefix):
                        errors.append(f"{rel}:{number}: layer '{layer}' must not include <{target}>")
                continue

            if "/" not in target:
                continue  # same-directory include, e.g. shared headers
            target_layer = target.split("/")[0]
            if target_layer == layer or target_layer in allowed:
                continue
            if target in ALLOWED_HEADERS.get(layer, set()):
                continue
            errors.append(f"{rel}:{number}: layer '{layer}' must not include \"{target}\"")

    for error in errors:
        print(error)
    if errors:
        print(f"\nlayer check FAILED: {len(errors)} violation(s); see scripts/check_layers.py")
        return 1
    print("layer check passed")
    return 0


if __name__ == "__main__":
    sys.exit(main())
