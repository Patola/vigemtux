#!/usr/bin/env python3
"""Checks a package of vigemtux that is installed on this system.

    tests/test-package.py vigemtux-VERSION.tar.gz

The archive is the one that the package was made from. This needs no Wine, so it
also runs in a container.
"""
import json
import os
import shutil
import stat
import subprocess
import sys
import tarfile
import tempfile
from pathlib import Path

INSTALLED = Path("/usr/lib/vigemtux")
failures = 0


def check(name, passed, details=""):
    global failures
    print("ok   " if passed else "FAIL ", name, "" if passed else details)
    failures += not passed


def run(*arguments, home):
    result = subprocess.run(["vigemtux", *arguments], env={"PATH": os.environ["PATH"], "HOME": home},
                            stdout=subprocess.PIPE, stderr=subprocess.STDOUT, universal_newlines=True)
    return result.stdout.strip()


wanted = {}
with tarfile.open(sys.argv[1]) as archive:
    for member in archive:
        folder, _, name = member.name.partition("/")
        if member.isfile() and name not in ("README.md", "LICENSE"):
            wanted[name] = archive.extractfile(member).read()
version = folder[len("vigemtux-"):]
# Packages name the Python of the distribution, and not whichever comes first.
wanted["vigemtux"] = b"#!/usr/bin/python3\n" + wanted["vigemtux"].split(b"\n", 1)[1]

# Not the path itself: some distributions have /usr/sbin as another name of /usr/bin.
check("the command is there", os.path.realpath(shutil.which("vigemtux") or "") == str(INSTALLED / "vigemtux"),
      shutil.which("vigemtux"))
with tempfile.TemporaryDirectory() as home:
    output = run("--version", home=home)
    check("version", output == version, output)

    heroic = Path(home, ".config/heroic")
    prefix = Path(home, "prefix")
    for directory in (heroic / "GamesConfig", heroic / "store_cache", prefix / "drive_c"):
        directory.mkdir(parents=True)
    (prefix / "system.reg").write_text("WINE REGISTRY Version 2\n#arch=win64\n")
    (heroic / "GamesConfig/abc.json").write_text(json.dumps(
        {"abc": {"winePrefix": str(prefix), "wineVersion": {"bin": "/usr/bin/wine"}}}))
    (heroic / "store_cache/legendary_library.json").write_text(json.dumps(
        {"library": [{"app_name": "abc", "title": "The Test Game"}]}))
    output = run("list", home=home)
    check("finds a game", "The Test Game" in output, output)
try:
    import sqlite3  # noqa: F401, for the games of Lutris
    check("Python has SQLite", True)
except ImportError as error:
    check("Python has SQLite", False, error)

# After the runs above, to see whether they left anything behind.
files = {path.name: path for path in INSTALLED.iterdir()}
check("no other files", files.keys() == wanted.keys(), sorted(files.keys() ^ wanted.keys()))
for name in sorted(files.keys() & wanted.keys()):
    info = files[name].stat()
    check(f"{name} is the one from the archive", files[name].read_bytes() == wanted[name])
    check(f"{name} has the right owner and mode",
          (info.st_uid, info.st_gid, stat.S_IMODE(info.st_mode)) == (0, 0, 0o755 if name == "vigemtux" else 0o644),
          (info.st_uid, info.st_gid, oct(info.st_mode)))
print(failures, "failed")
sys.exit(failures != 0)
