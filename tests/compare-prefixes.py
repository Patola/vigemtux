#!/usr/bin/env python3
"""Shows what differs between two Wine prefixes: files and registry entries.

compare-prefixes.py BEFORE AFTER [--only TEXT]

Used to see whether uninstalling leaves anything behind. Times are ignored.

SPDX-License-Identifier: BSD-3-Clause
"""
import hashlib
import os
import re
import sys


def files(prefix):
    result = {}
    for root, directories, names in os.walk(prefix):
        for name in names + directories:
            path = os.path.join(root, name)
            relative = os.path.relpath(path, prefix)
            if os.path.islink(path):
                result[relative] = "link to " + os.readlink(path)
            elif os.path.isdir(path):
                result[relative] = "directory"
            elif not name.endswith(".reg"):
                with open(path, "rb") as file:
                    result[relative] = hashlib.sha256(file.read()).hexdigest()
    return result


def registry(prefix):
    result = {}
    for hive in ("system.reg", "user.reg", "userdef.reg"):
        with open(os.path.join(prefix, hive), encoding="utf-8", errors="surrogateescape") as file:
            text = file.read().replace("\\\n", "")
        key = None
        for line in text.splitlines():
            if match := re.match(r"\[(.*)\] \d+$", line):
                key = hive + " " + match[1].replace("\\\\", "\\")
                result[key] = "key"
            elif key and re.match(r'(@|".*")=', line):
                name, _, value = line.partition("=")
                result[key + " " + name] = value
    return result


def main():
    before, after = sys.argv[1:3]
    only = sys.argv[4].lower() if sys.argv[3:4] == ["--only"] else ""
    differences = 0
    for read in (files, registry):
        old, new = read(before), read(after)
        for name in sorted(old.keys() | new.keys()):
            if old.get(name) == new.get(name) or only not in name.lower() + str(new.get(name)).lower():
                continue
            sign = "+" if name not in old else "-" if name not in new else "~"
            print(sign, name, "" if sign == "-" else "= " + new[name][:100])
            differences += 1
    return differences != 0


sys.exit(main())
