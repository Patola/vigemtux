#!/bin/sh
# Builds everything with mingw-w64: the installable files into dist/, the test
# programs into build/. Works from any directory.
set -eu
cd "$(dirname "$(realpath "$0")")"

CC64=${CC64:-x86_64-w64-mingw32-gcc}
CC32=${CC32:-i686-w64-mingw32-gcc}
WINDRES=${WINDRES:-x86_64-w64-mingw32-windres}
for tool in "$CC64" "$CC32" "$WINDRES"; do
    command -v "$tool" >/dev/null || { echo "build.sh: $tool not found, install mingw-w64's gcc" >&2; exit 1; }
done
DDK=${DDK:-$(dirname "$(echo '#include <windows.h>' | "$CC64" -E - | sed -n 's/^# 1 "\(.*\/windows\.h\)".*/\1/p' | head -n1)")/ddk}

# Without a timestamp, the same source and compiler always give the same files.
CFLAGS="-O2 -Wall -Wextra -Wno-unused-parameter -Wno-missing-field-initializers -Wl,--no-insert-timestamp"
mkdir -p build dist

"$WINDRES" driver/version.rc build/version.o
"$CC64" $CFLAGS -isystem "$DDK" -nostdlib -shared -s \
    -Wl,--subsystem,native -Wl,--entry,DriverEntry \
    -o dist/ViGEmBus.sys driver/*.c build/version.o -lntoskrnl -lgcc
cp driver/ViGEmBus.inf dist/

"$CC64" $CFLAGS -static -s -o dist/vigemtux-setup.exe setup/setup.c -lsetupapi -lnewdev -ladvapi32

cp setup/vigemtux setup/launchers.py dist/
cp LICENSE README.md dist/

for test in tests/*.c; do
    [ -e "$test" ] || continue
    name=build/$(basename "$test" .c)
    "$CC64" $CFLAGS -static -o "$name-64.exe" "$test" -lsetupapi -lhid -lgdi32 -lxinput1_4
    "$CC32" $CFLAGS -static -o "$name-32.exe" "$test" -lsetupapi -lhid -lgdi32 -lxinput1_4
done
echo "built: $(ls dist | tr '\n' ' ')"
