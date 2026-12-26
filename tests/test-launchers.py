#!/usr/bin/env python3
"""Tests how the installer finds games, with a made-up home directory that has
every launcher in it. Needs neither Wine nor a launcher.

SPDX-License-Identifier: BSD-3-Clause
"""
import contextlib
import importlib.machinery
import importlib.util
import io
import json
import os
import shutil
import sqlite3
import struct
import subprocess
import sys
import tempfile
import unittest
from pathlib import Path
from unittest import mock

SETUP = Path(__file__).resolve().parent.parent / "setup"
sys.dont_write_bytecode = True
sys.path.insert(0, str(SETUP))
loader = importlib.machinery.SourceFileLoader("vigemtux", str(SETUP / "vigemtux"))
vigemtux = importlib.util.module_from_spec(importlib.util.spec_from_loader("vigemtux", loader))
loader.exec_module(vigemtux)
launchers = vigemtux.launchers


class Launchers(unittest.TestCase):
    def setUp(self):
        self.home = Path(tempfile.mkdtemp(prefix="vigemtux-test.")).resolve()
        self.addCleanup(shutil.rmtree, self.home)
        for patch in (mock.patch.dict(os.environ, HOME=str(self.home)),
                      mock.patch.object(launchers, "system_wine", lambda: self.home / "usr/bin/wine")):
            patch.start()
            self.addCleanup(patch.stop)
        self.system = self.build("usr", 1000)

    def write(self, name, text=""):
        path = self.home / name
        path.parent.mkdir(parents=True, exist_ok=True)
        path.write_text(text if isinstance(text, str) else json.dumps(text), encoding="utf-8")
        return path

    def build(self, name, date, proton=False):
        """A build of Wine or Proton. Returns its wine program."""
        files = f"{name}/files" if proton else name
        if proton:
            self.write(f"{name}/proton")
        os.utime(self.write(f"{files}/share/wine/wine.inf"), (date, date))
        return self.write(f"{files}/bin/wine")

    def prefix(self, name, date=0, proton=None, umu=False):
        """A prefix, as Wine, Proton, or Proton started by umu leaves it. Returns the launcher's directory."""
        path = f"{name}/pfx" if proton and not umu else name
        self.write(f"{path}/system.reg", "WINE REGISTRY Version 2\n#arch=win64\n")
        self.write(f"{path}/.update-timestamp", f"{date}\n")
        (self.home / path / "drive_c/Game").mkdir(parents=True, exist_ok=True)
        if proton:
            self.write(f"{name}/config_info", f"11.0-100\n{proton.parent.parent}/share/fonts/\n")
        if umu:
            (self.home / name / "pfx").symlink_to(self.home / name)
        return self.home / name

    def heroic(self, appid, title, directory, program, base=".config/heroic"):
        self.write(f"{base}/GamesConfig/{appid}.json",
                   {appid: {"winePrefix": str(directory), "wineVersion": {"bin": str(program)}}, "version": "v0"})
        library = self.home / base / "store_cache/legendary_library.json"
        games = json.loads(library.read_text())["library"] if library.exists() else []
        self.write(f"{base}/store_cache/legendary_library.json",
                   {"library": [*games, {"app_name": appid, "title": title}], "__timestamp": {}})

    def check(self, text, path, wine, name=None):
        prefix = vigemtux.Prefix.find(str(text))
        self.assertEqual(prefix.path, Path(path).resolve())
        self.assertEqual(prefix.wine(), wine)
        if name:
            self.assertEqual(prefix.name, name)
        return prefix

    def refuse(self, text, *words, wine=None):
        with self.assertRaises(vigemtux.Problem) as caught:
            vigemtux.Prefix.find(str(text), wine).wine()
        for word in words:
            self.assertIn(str(word), str(caught.exception))

    # ---- launchers ----

    def test_steam(self):
        proton = self.build(".local/share/Steam/steamapps/common/Proton 11.0", 11, proton=True)
        self.write(".local/share/Steam/steamapps/libraryfolders.vdf", f'"path"\t\t"{self.home}/games"')
        self.write("games/steamapps/appmanifest_2416450.acf", '"name"\t\t"MOUSE: P.I. For Hire"')
        self.write("games/steamapps/appmanifest_12.acf", '"name"\t\t"Never Started"')
        mouse = self.prefix("games/steamapps/compatdata/2416450", proton=proton)
        added = self.prefix(".local/share/Steam/steamapps/compatdata/4071930997", proton=proton)
        gone = self.prefix("games/steamapps/compatdata/77", proton=proton)
        shortcuts = self.write(".local/share/Steam/userdata/1/config/shortcuts.vdf")
        shortcuts.write_bytes(b"\0shortcuts\0\0000\0\x02appid\0" + struct.pack("<I", 4071930997)
                              + b"\x01AppName\0Some Epic Game\0\x01Exe\0x\0\x08\x08")
        self.assertEqual(self.check("2416450", mouse / "pfx", proton, "MOUSE: P.I. For Hire").appid, "2416450")
        self.assertEqual(self.check("mouse", mouse / "pfx", proton, "MOUSE: P.I. For Hire").appid, "2416450")
        self.check("some epic", added / "pfx", proton, "Some Epic Game")
        self.check("77", gone / "pfx", proton, "app 77")
        self.refuse("12", "Never Started", "Start it once")

    def test_heroic(self):
        proton = self.build("tools/GE-Proton", 11, proton=True)
        wine = self.build("tools/wine-ge", 12)
        self.heroic("abc", "Epic™ Game: Déjà Vu", self.prefix("p/umu", 11, proton, umu=True),
                    proton.parents[2] / "proton")
        self.heroic("1207659162", "GOG Game", self.prefix("p/gog", 11, proton), proton.parents[2] / "proton")
        self.heroic("def", "Wine Game", self.prefix("p/wine", 5), f"'{wine}'")
        self.heroic("new", "Not Started", self.home / "p/new", wine)
        self.check("epic game deja vu", self.home / "p/umu", proton, "Epic™ Game: Déjà Vu")
        self.check("1207659162", self.home / "p/gog/pfx", proton, "GOG Game")
        self.check("wine game", self.home / "p/wine", wine)
        self.refuse("not started", "start it once")
        self.refuse("game", "Several games", "GOG Game", self.home / "p/umu")

    def test_heroic_flatpak(self):
        wine = self.build("wine-ge", 12)
        self.heroic("abc", "Epic Game", self.prefix("p/wine"), wine,
                    ".var/app/com.heroicgameslauncher.hgl/config/heroic")
        self.check("epic", self.home / "p/wine", wine)

    def test_two_prefixes_in_one_directory(self):
        proton = self.build("tools/GE-Proton", 11, proton=True)
        self.prefix("p/shared", 1000)
        shared = self.prefix("p/shared", 11, proton)
        self.heroic("a", "Alpha", shared, proton.parents[2] / "proton")
        self.heroic("b", "Beta", shared, self.system)
        self.heroic("c", "Gamma", shared, self.system)
        self.heroic("d", "Delta", shared, self.home / "tools/deleted/proton")
        self.assertEqual(self.check("alpha", shared / "pfx", proton).neighbours(), ["Delta"])
        self.assertEqual(self.check("beta", shared, self.system).neighbours(), ["Gamma"])
        self.check("delta", shared / "pfx", proton)
        self.refuse(shared, "two prefixes", shared / "pfx")
        self.check(shared / "pfx", shared / "pfx", proton)
        self.check(shared / "pfx/drive_c/Game", shared / "pfx", proton)
        self.check(shared / "drive_c/Game", shared, self.system)
        self.assertEqual(vigemtux.Prefix.find(str(shared), self.system).path, shared)
        self.assertEqual(vigemtux.Prefix.find(str(shared), proton).path, shared / "pfx")

    def test_legendary(self):
        wine = self.build("wine-ge", 12)
        proton = self.build("GE-Proton", 11, proton=True)
        self.write(".config/legendary/installed.json", {"aaa": {"title": "First"}, "bbb": {"title": "Second"}})
        self.write(".config/legendary/config.ini",
                   "[Legendary]\nx = %y\n"
                   f"[default]\nwine_prefix = {self.prefix('p/default')}\nwine_executable = {wine}\n"
                   f"[bbb.env]\nSTEAM_COMPAT_DATA_PATH = {self.prefix('p/rare', 11, proton)}\n")
        self.check("first", self.home / "p/default", wine)
        self.check("second", self.home / "p/rare/pfx", proton)

    def test_lutris(self):
        own = self.build(".local/share/lutris/runners/wine/wine-ge-8-26-x86_64", 12)
        other = self.build(".local/share/lutris/runners/wine/lutris-7.2", 13)
        proton = self.build("GE-Proton", 11, proton=True)
        database = sqlite3.connect(self.write(".local/share/lutris/pga.db"))
        database.execute("CREATE TABLE games (name TEXT, runner TEXT, configpath TEXT)")
        self.write(".config/lutris/runners/wine.yml", "wine:\n  version: lutris-7.2\n")
        for name, version, directory in (("Own", "wine-ge-8-26-x86_64", self.prefix("l/own")),
                                         ("Default", None, self.prefix("l/default")),
                                         ("System", "system", self.prefix("l/system")),
                                         ("Umu", "ge-proton", self.prefix("l/umu", 11, proton, umu=True))):
            database.execute("INSERT INTO games VALUES (?, 'wine', ?)", (f"{name} Game", name.lower()))
            self.write(f".config/lutris/games/{name.lower()}.yml",
                       f"game:\n  exe: a.exe\n  prefix: '{directory}'\nscript:\n  game:\n    prefix: $GAMEDIR\n"
                       + (f"wine:\n  version: {version}\n" if version else "wine: {}\n"))
        database.commit()
        database.close()
        self.check("own game", self.home / "l/own", own)
        self.check("default game", self.home / "l/default", other)
        self.check("system game", self.home / "l/system", self.system)
        self.check("umu game", self.home / "l/umu", proton)

    def test_bottles(self):
        data = ".var/app/com.usebottles.bottles/data/bottles"
        wine = self.build(f"{data}/runners/soda-9", 12)
        self.prefix(f"{data}/bottles/My-Games")
        self.write(f"{data}/bottles/My-Games/bottle.yml",
                   "Arch: win64\nExternal_Programs:\n  1-2:\n    executable: a.exe\n    name: Some Game\n"
                   "Name: My Games\nParameters:\n  dxvk: true\nRunner: soda-9\n")
        self.check("my games", self.home / data / "bottles/My-Games", wine)
        self.check("some game", self.home / data / "bottles/My-Games", wine, "Some Game")

    def test_faugus_and_umu(self):
        proton = self.build("GE-Proton", 11, proton=True)
        self.write(".config/faugus-launcher/games.json", [
            {"gameid": "one", "title": "One", "prefix": str(self.prefix("faugus/one", 11, proton, umu=True))}])
        self.check("one", self.home / "faugus/one", proton)
        self.check("umu-123", self.prefix("Games/umu/umu-123", 11, proton, umu=True), proton)

    def test_broken_files(self):
        self.write(".config/heroic/GamesConfig/a.json", "{")
        self.write(".config/heroic/GamesConfig/b.json", {"b": ["?"]})
        self.write(".config/heroic/store_cache/gog_library.json", "[1]")
        self.write(".config/legendary/config.ini", "no section")
        self.write(".config/legendary/installed.json", "[]")
        self.write(".local/share/lutris/pga.db", "not a database, but long enough to look at")
        self.write(".local/share/bottles/data.yml", ":\n - :")
        self.write(".config/faugus-launcher/games.json", '{"a": 1}')
        self.write(".config/lutris/games/x.yml", "game: [\n")
        self.assertEqual(launchers.games(), [])

    # ---- paths ----

    def test_paths(self):
        proton = self.build("GE-Proton", 11, proton=True)
        self.check(self.prefix("umu", 11, proton, umu=True), self.home / "umu", proton)
        self.check(self.home / "umu/pfx/drive_c", self.home / "umu", proton)
        self.check(self.prefix("steam", 11, proton), self.home / "steam/pfx", proton)
        self.check(self.prefix("plain", 1000), self.home / "plain", self.system)
        self.check("~/plain", self.home / "plain", self.system)
        self.refuse(self.prefix("unknown", 5), "--wine")
        self.refuse(self.home / "nothing", "There is no")
        self.refuse(self.home / "usr", "no Wine prefix")
        shutil.rmtree(self.home / "GE-Proton")
        self.refuse(self.home / "steam", "is gone")

    def test_directory_with_a_prefix_in_it(self):
        proton = self.build("GE-Proton", 11, proton=True)
        self.write("disk/GOG Games/One/game.exe")
        self.prefix("disk/GOG Games/One/my prefix", 11, proton)
        self.check(self.home / "disk/GOG Games/One", self.home / "disk/GOG Games/One/my prefix/pfx", proton)
        self.check(self.home / "disk", self.home / "disk/GOG Games/One/my prefix/pfx", proton)
        self.prefix("disk/GOG Games/Two/wine", 1000)
        self.check(self.home / "disk/GOG Games/Two", self.home / "disk/GOG Games/Two/wine", self.system)
        self.refuse(self.home / "disk", "several prefixes", self.home / "disk/GOG Games/One/my prefix",
                    self.home / "disk/GOG Games/Two/wine")
        self.write("disk/Three/game.exe")
        self.refuse(self.home / "disk/Three", "no Wine prefix", "start it once")
        # What a launcher knows about it still counts.
        wine = self.build("tools/wine-ge", 12)
        self.heroic("abc", "Epic Game", self.prefix("disk/Four/deeper/pfx", 5), wine)
        self.check(self.home / "disk/Four", self.home / "disk/Four/deeper/pfx", wine)

    def test_manual(self):
        """The name of a directory, even if a game is called that too."""
        self.heroic("abc", "Fallout", self.prefix("p/launcher", 1000), self.system)
        there = self.prefix("Fallout/prefix with spaces", 1000)
        before = os.getcwd()
        os.chdir(self.home)
        self.addCleanup(os.chdir, before)
        for line, path in (("Fallout", self.home / "p/launcher"), ("--manual Fallout", there),
                           ("Fallout --manual", there), ("--manual ~/Fallout", there),
                           ("--manual Fallout/prefix with spaces", there),
                           (f"--wine {self.system} --manual Fallout", there),
                           (f"--manual Fallout --wine {self.system}", there)):
            with mock.patch.object(sys, "argv", ["vigemtux", "status", *line.split()]), \
                    contextlib.redirect_stdout(io.StringIO()) as output:
                self.assertEqual(vigemtux.main(), 0)
            self.assertIn(f"prefix: {path}\n", output.getvalue(), line)
            self.assertIn(f"wine:   {self.system}\n", output.getvalue(), line)
        for line in ("install --manual", "list --manual Fallout"):
            with mock.patch.object(sys, "argv", ["vigemtux", *line.split()]), \
                    self.assertRaisesRegex(vigemtux.Problem, "Which folder"):
                vigemtux.main()

    def test_wine_program(self):
        proton = self.build("GE-Proton", 11, proton=True)
        for text in (proton, proton.parents[2], proton.parents[2] / "proton", "~/GE-Proton", f"'{proton}'"):
            self.assertEqual(launchers.wine_program(str(text)), proton)
        for text in ("", None, "/nowhere/wine", str(self.home)):
            self.assertIsNone(launchers.wine_program(text))

    def test_game_that_runs_out_of_sight(self):
        prefix = vigemtux.Prefix.find(str(self.prefix("plain", 1000)))
        self.assertEqual(prefix.users(), [])
        program = self.home / "wine64-preloader"
        # Not "sleep", which is only a script in some containers.
        shutil.copy2(os.path.realpath(sys.executable), program)
        for directory, expected in ((prefix.path, 1), (self.home / "usr", 0)):
            process = subprocess.Popen([program, "-c", "import time; time.sleep(60)"],
                                       env={"WINEPREFIX": f"{directory}/", "PYTHONHOME": sys.base_prefix})
            try:
                self.assertEqual(len(prefix.users()), expected)
            finally:
                process.kill()
                process.wait()


if __name__ == "__main__":
    unittest.main()
