#!/usr/bin/env python3
"""Writes GLSL files into a C++ header as text, ready for an OpenGL driver.

A game ships its shaders compiled for Vulkan and never their source. What draws
before Vulkan is up needs the source, so this puts it in the program: each
`#include` is replaced by the file it names, and the `#version` line by the one
OpenGL is given, with a define that lets the file declare its inputs OpenGL's way.
"""

import argparse
import re
import sys
from pathlib import Path

INCLUDE = re.compile(r'^\s*#include\s+"([^"]+)"')
VULKAN_ONLY = re.compile(r"^\s*#(version|extension\s+GL_GOOGLE_include_directive)\b")

# Ends a raw string in the header. No shader has a reason to hold it.
DELIMITER = "GLSL"

# MSVC refuses a string literal over 16380 bytes, but joins shorter ones that
# follow each other. This many lines of a shader stay well under it.
LINES_PER_LITERAL = 100


def flatten(path: Path, include_dir: Path, read: list[Path]) -> list[str]:
    """The lines of `path` with its includes in place, and in `read` every file used."""
    read.append(path)
    lines = []
    for line in path.read_text(encoding="utf-8").splitlines():
        include = INCLUDE.match(line)
        if include:
            lines += flatten(include_dir / include.group(1), include_dir, read)
        elif not VULKAN_ONLY.match(line):
            lines.append(line)
    return lines


def main() -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--out", type=Path, required=True)
    parser.add_argument("--depfile", type=Path, required=True)
    parser.add_argument("--include-dir", type=Path, required=True)
    parser.add_argument("--namespace", required=True)
    parser.add_argument("--version", required=True, help='such as "430 core"')
    parser.add_argument("--define", required=True)
    parser.add_argument("shaders", nargs="+", help="NAME=FILE, the constant each file's text is called")
    args = parser.parse_args()

    read: list[Path] = []
    header = ["#pragma once", "", f"namespace {args.namespace}", "{", ""]
    for shader in args.shaders:
        name, _, file = shader.partition("=")
        text = [f"#version {args.version}", f"#define {args.define} 1"]
        text += flatten(Path(file), args.include_dir, read)
        if any(f"){DELIMITER}\"" in line for line in text):
            print(f"embedshader: {file} holds the text that would end it early", file=sys.stderr)
            return 1
        header.append(f"inline constexpr const char *{name} =")
        for start in range(0, len(text), LINES_PER_LITERAL):
            chunk = "\n".join(text[start : start + LINES_PER_LITERAL])
            header.append(f'R"{DELIMITER}({chunk}\n){DELIMITER}"')
        header += [";", ""]
    header += [f"}} // namespace {args.namespace}", ""]

    args.out.parent.mkdir(parents=True, exist_ok=True)
    args.out.write_text("\n".join(header), encoding="utf-8")
    dependencies = " ".join(str(path).replace(" ", "\\ ") for path in dict.fromkeys(read))
    args.depfile.write_text(f"{args.out}: {dependencies}\n", encoding="utf-8")
    return 0


if __name__ == "__main__":
    sys.exit(main())
