"""Finds the games that Steam and other launchers have, and their Wine prefixes.

This only reads the launchers' files, and never those with logins in them. What
can't be read, or looks different than expected, is left out: there is always
the path of the prefix as another way to name a game.

SPDX-License-Identifier: BSD-3-Clause
"""
from __future__ import annotations

import configparser
import json
import re
import shutil
import sqlite3
import struct
import unicodedata
from dataclasses import dataclass
from pathlib import Path


@dataclass
class Game:
    launcher: str
    id: str
    name: str
    directory: Path         # what the launcher calls the prefix; for Proton, drive_c may be in pfx/
    wine: Path | None       # the wine program the launcher would use, if it says and has it
    proton: bool | None = None  # whether that is Proton's

    def __post_init__(self):
        if self.proton is None and self.wine:
            self.proton = is_proton(self.wine)


# ---- reading files ----

def read(path):
    try:
        return path.read_text(encoding="utf-8", errors="replace")
    except OSError:
        return ""


def read_json(path):
    try:
        return json.loads(read(path))
    except ValueError:
        return None


def read_yaml(path):
    """The values of the first two levels, as {"key": ..., "section.key": ...}.
    Python has no YAML of its own, and this is all that is needed here."""
    values, section, level = {}, "", 0
    for line in read(path).splitlines():
        match = re.match(r"( *)([^\s:#-][^:]*):(?:\s+(.*?))?\s*$", line)
        if not match:
            continue
        indent, key, value = len(match[1]), match[2], match[3] or ""
        if len(value) > 1 and value[0] == value[-1] and value[0] in "'\"":
            value = value[1:-1].replace("''", "'") if value[0] == "'" else value[1:-1]
        if not indent:
            section, level = key, 0
            values[key] = value
        else:
            level = level or indent
            if indent == level:
                values[f"{section}.{key}"] = value
    return values


def directories(*names, flatpak=None):
    """Those that exist: names below the home directory, or below a Flatpak's own."""
    home = Path.home()
    found = [home / name for name in names]
    if flatpak:
        for name in names:
            name = re.sub(r"^\.config/", "config/", re.sub(r"^\.local/share/", "data/", name))
            found.append(home / ".var/app" / flatpak / name)
    return [path for path in found if path.is_dir()]


def wine_in(directory):
    """The wine program in the directory of a Wine or Proton build."""
    for name in ("files/bin/wine", "dist/bin/wine", "bin/wine"):
        if (directory / name).is_file():
            return directory / name
    return None


def wine_program(text):
    """The wine program for what a launcher has noted down: that program, or Proton's script."""
    text = (text or "").strip().strip("'\"")
    if not text:
        return None
    path = Path(text).expanduser()
    if path.name == "proton":
        return wine_in(path.parent)
    if path.is_dir():
        return wine_in(path)
    return path if path.is_file() else None


def is_proton(wine):
    return (wine.parent.parent.parent / "proton").is_file()


def system_wine():
    found = shutil.which("wine")
    return Path(found) if found else None


# ---- Steam ----

def steam_libraries():
    libraries = []
    for root in directories(".local/share/Steam", ".steam/steam", ".steam/root",
                            ".var/app/com.valvesoftware.Steam/.local/share/Steam",
                            "snap/steam/common/.local/share/Steam"):
        found = [root]
        for name in ("steamapps/libraryfolders.vdf", "config/libraryfolders.vdf"):
            found += [Path(path.replace("\\\\", "\\")) for path in re.findall(r'"path"\s+"([^"]+)"', read(root / name))]
        for library in found:
            if (library / "steamapps").is_dir() and library.resolve() not in libraries:
                libraries.append(library.resolve())
    return libraries


def steam_name(library, appid):
    match = re.search(r'"name"\s+"([^"]*)"', read(library / f"steamapps/appmanifest_{appid}.acf"))
    return match[1] if match else None


def steam_shortcuts(libraries):
    """Names of the programs that were added to Steam by hand."""
    names = {}
    for library in libraries:
        for path in library.glob("userdata/*/config/shortcuts.vdf"):
            try:
                data = path.read_bytes()
            except OSError:
                continue
            for match in re.finditer(rb"(?is)\x02appid\0(.{4})\x01appname\0([^\0]*)\0", data):
                names[str(struct.unpack("<I", match[1])[0])] = match[2].decode(errors="replace")
    return names


def steam():
    libraries = steam_libraries()
    shortcuts = steam_shortcuts(libraries)
    for library in libraries:
        for path in (library / "steamapps/compatdata").glob("*/pfx/system.reg"):
            directory = path.parent.parent
            name = steam_name(library, directory.name) or shortcuts.get(directory.name)
            yield Game("Steam", directory.name, name or "", directory, None, True)


# ---- others ----

def heroic():
    """Epic, GOG, Amazon, and games added by hand."""
    for config in directories(".config/heroic", flatpak="com.heroicgameslauncher.hgl"):
        names = {}
        for library in (*config.glob("store_cache/*_library.json"), config / "gog_store/library.json",
                        config / "sideload_apps/library.json"):
            content = read_json(library)
            if not isinstance(content, dict):
                continue
            for entry in content.get("library") or content.get("games") or []:
                if isinstance(entry, dict) and entry.get("title"):
                    names[entry.get("app_name")] = entry["title"]
        for path in sorted(config.glob("GamesConfig/*.json")):
            content = read_json(path)
            settings = content.get(path.stem) if isinstance(content, dict) else None
            if not isinstance(settings, dict) or not settings.get("winePrefix"):
                continue
            directory = Path(settings["winePrefix"]).expanduser()
            version = settings.get("wineVersion")
            program = version.get("bin") if isinstance(version, dict) else None
            yield Game("Heroic", path.stem, names.get(path.stem) or directory.name, directory,
                       wine_program(program), program.strip("'\"").endswith("/proton") if program else None)


def legendary():
    """Legendary, and Rare, which shares its settings."""
    for config in directories(".config/legendary"):
        settings = configparser.ConfigParser(strict=False, interpolation=None)
        settings.optionxform = str
        try:
            settings.read_string(read(config / "config.ini"))
        except configparser.Error:
            continue
        installed = read_json(config / "installed.json")
        for appid, entry in installed.items() if isinstance(installed, dict) else ():
            def setting(*names):
                for section, name in ((section, name) for section in (appid, "default") for name in names):
                    group, _, key = name.rpartition(".")
                    if value := settings.get(f"{section}.{group}" if group else section, key, fallback=""):
                        return value
                return ""
            if directory := setting("env.STEAM_COMPAT_DATA_PATH", "wine_prefix", "env.WINEPREFIX"):
                yield Game("Legendary", appid, entry.get("title") or appid, Path(directory).expanduser(),
                           wine_program(setting("wine_executable")))


def lutris():
    data = directories(".local/share/lutris", flatpak="net.lutris.Lutris")
    configs = directories(".config/lutris", flatpak="net.lutris.Lutris") + data
    names = {}
    for directory in data:
        try:
            database = sqlite3.connect(f"{(directory / 'pga.db').as_uri()}?mode=ro", uri=True)
            try:
                names |= dict(database.execute("SELECT configpath, name FROM games WHERE runner = 'wine'"))
            finally:
                database.close()
        except sqlite3.Error:
            continue

    def wine(settings, defaults):
        version = settings.get("wine.version") or defaults.get("wine.version")
        if version == "custom":
            return wine_program(settings.get("wine.custom_wine_path") or defaults.get("wine.custom_wine_path"))
        if version == "system":
            return system_wine()
        for directory in data if version else ():
            for runner in (directory / "runners/wine" / version, directory / "runners/proton" / version):
                if found := wine_in(runner):
                    return found
        return None

    for config in configs:
        defaults = {}
        for path in (config / "runners/wine.yml", *(directory / "runners/wine.yml" for directory in data)):
            defaults = defaults or read_yaml(path)
        for path in sorted(config.glob("games/*.yml")):
            settings = read_yaml(path)
            if path.stem in names and settings.get("game.prefix"):
                yield Game("Lutris", path.stem, names[path.stem], Path(settings["game.prefix"]).expanduser(),
                           wine(settings, defaults))


def bottles():
    for data in directories(".local/share/bottles", flatpak="com.usebottles.bottles"):
        places = [data / "bottles"]
        if custom := read_yaml(data / "data.yml").get("custom_bottles_path"):
            places.append(Path(custom).expanduser())
        for path in (path for place in places for path in sorted(place.glob("*/bottle.yml"))):
            settings = read_yaml(path)
            runner = settings.get("Runner", "")
            wine = system_wine() if runner.startswith("sys-") else wine_in(data / "runners" / (runner or "?"))
            bottle = settings.get("Name") or path.parent.name
            yield Game("Bottles", path.parent.name, bottle, path.parent, wine)
            programs = re.search(r"^External_Programs:\n((?: .*\n)*)", read(path), re.MULTILINE)
            for program in re.findall(r"^ +name: +['\"]?(.*?)['\"]?$", programs[1] if programs else "", re.MULTILINE):
                yield Game("Bottles", path.parent.name, program, path.parent, wine)


def faugus():
    for config in directories(".config/faugus-launcher", flatpak="io.github.Faugus.faugus-launcher"):
        games = read_json(config / "games.json")
        for entry in games if isinstance(games, list) else ():
            if isinstance(entry, dict) and entry.get("prefix") and entry.get("title"):
                yield Game("Faugus", str(entry.get("gameid") or entry["title"]), entry["title"],
                           Path(entry["prefix"]).expanduser(), None)


def umu():
    """Prefixes that umu-run made without being told where."""
    for place in directories("Games/umu"):
        for path in sorted(place.glob("*/system.reg")):
            yield Game("umu", path.parent.name, path.parent.name, path.parent, None)


# ---- all of them ----

def games(with_steam=True):
    """Every game that has a prefix by now. The name is empty if Steam doesn't know it anymore."""
    found = []
    for launcher in (*([steam] if with_steam else []), heroic, legendary, lutris, bottles, faugus, umu):
        try:
            found += [game for game in launcher() if any(
                (game.directory / name).is_file() for name in ("system.reg", "pfx/system.reg"))]
        except (OSError, TypeError, AttributeError, ValueError, KeyError):
            continue    # a file that isn't what it was when this was written
    return sorted(found, key=lambda game: (game.name.casefold(), game.launcher))


def simple(name):
    """For comparing: without case, spaces, accents, punctuation and trade marks."""
    text = unicodedata.normalize("NFKD", re.sub("[™®©℠]", "", name))
    return "".join(character for character in text.casefold() if character.isalnum())


def matching(text, among):
    """The games with this ID or name. If there are none, those with it somewhere in the name."""
    wanted = simple(text)
    exact = [game for game in among if game.id == text or wanted and simple(game.name) == wanted]
    return exact or [game for game in among if wanted and wanted in simple(game.name)]
