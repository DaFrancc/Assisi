"""rename: give the game its official name, which players see, and its technical
name, which its executables have."""

from __future__ import annotations

import json
import re
import unicodedata

from assisi.options import Kind, Option
from assisi.project import EDITOR_SUFFIX, EXECUTABLE_NAME_PATTERN, Project, UsageError

NAME = "rename"
HELP = "Name your game: its official name, which players see, and its technical name, which its executables have"
OPTIONS = (
    Option("official", Kind.TEXT, 'the name players see, in quotes if it has spaces: "My Game: The Sequel"',
           required=True),
    Option("technical", Kind.TEXT, "the executable's name (default: the official name without spaces or symbols, "
                                   "MyGameTheSequel)"),
)
RECORDED = False

# The bytes AppConfig's title holds. The game cuts a longer one short without a word.
TITLE_LIMIT_BYTES = 64

# The title's value in game.json, found in the text so that setting it leaves
# the rest of the file as its author laid it out.
TITLE_VALUE = re.compile(r'("title"\s*:\s*)"(?:[^"\\]|\\.)*"')


def technical_from(official: str) -> str:
    """@p official as a file name: accents dropped, and everything else that is not
    a letter, digit, - or _ left out."""
    plain = unicodedata.normalize("NFKD", official)
    return re.sub(r"[^A-Za-z0-9_-]", "", plain).lstrip("-_")


def technical_name(request) -> str:
    given = request.get("technical")
    return given if given is not None else technical_from(request.get("official"))


def validate(request, project) -> None:
    official = request.get("official")
    if not official.strip():
        raise UsageError("the official name is empty.")
    size = len(official.encode("utf-8"))
    if size > TITLE_LIMIT_BYTES:
        raise UsageError(f"'{official}' is {size} bytes long, and a window title holds {TITLE_LIMIT_BYTES}.")
    technical = technical_name(request)
    if not technical:
        raise UsageError(f"'{official}' has no letters an executable can be named with; "
                         "give a technical name after it.")
    if not EXECUTABLE_NAME_PATTERN.fullmatch(technical):
        raise UsageError(f"'{technical}' is not a technical name: use letters, digits, - and _, without .exe.")


def config_with_title(project: Project, title: str) -> str:
    """game.json's text with its title set to @p title."""
    path = project.game_config_path()
    try:
        text = path.read_text(encoding="utf-8")
    except OSError as error:
        raise UsageError(f"cannot read {path}: {error.strerror}.")
    value = json.dumps(title, ensure_ascii=False)
    changed, count = TITLE_VALUE.subn(lambda match: match.group(1) + value, text)
    if count != 1:
        raise UsageError(f'{path} needs exactly one "title" to set, and has {count}.')
    return changed


def execute(request, context) -> int:
    project = context.project
    official, technical = request.get("official"), technical_name(request)
    # Everything that can be refused comes before the first write, so a refusal
    # never leaves the game half renamed.
    config = config_with_title(project, official)
    project.game_config_path().write_text(config, encoding="utf-8")
    project.executable_name_path().write_text(technical + "\n", encoding="utf-8")
    print(f"official name:   {official}")
    print(f"technical name:  {technical}  (the editor is {technical}{EDITOR_SUFFIX})")
    print("The next build makes them. If the game is on Steam, change its launch option there to match.")
    return 0
