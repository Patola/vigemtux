#!/bin/sh
# Builds, and packs dist/ the way it is released: build/vigemtux-VERSION.tar.gz
set -eu
cd "$(dirname "$(realpath "$0")")"

./build.sh
name=vigemtux-$(setup/vigemtux --version)
tar --create --transform "s,^dist,$name," --sort=name --owner=0 --group=0 --numeric-owner --mode=u=rwX,go=rX \
    --mtime="@$(git log -1 --format=%ct)" dist | gzip -n9 > "build/$name.tar.gz"
echo "packed: build/$name.tar.gz"
