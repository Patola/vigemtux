#!/bin/bash
# Installs the driver into a new scratch prefix, tests it there, uninstalls it
# and compares the prefix with one it was never in. Nothing appears on the
# screen: it runs under xvfb.
#
#   tests/run.sh [PROTON]     a Proton folder, or a wine program
#
# VIGEMCLIENT=/path/ViGEmClient.dll   also test with the real client library
# TEST_DIR=/path                      where to put the scratch prefixes
set -u
here=$(dirname "$(dirname "$(realpath "$0")")")
proton=${1:-$HOME/.local/share/Steam/steamapps/common/Proton 11.0}
work=$(mktemp -d "${TEST_DIR:-${TMPDIR:-/tmp}}/vigemtux-test.XXXXXX")
unset WAYLAND_DISPLAY DISPLAY
export WINEDEBUG=${WINEDEBUG:--all} WINEDLLOVERRIDES="mscoree,mshtml,winemenubuilder.exe="
failures=0

if [ -f "$proton" ]; then wine=$proton
elif [ -x "$proton/files/bin/wine" ]; then wine=$proton/files/bin/wine
else wine=$proton/dist/bin/wine; fi
[ -x "$wine" ] && [ -x "$here/dist/vigemtux" ] || { echo "no wine at $wine, or run build.sh first" >&2; exit 1; }
command -v xvfb-run >/dev/null || { echo "needs xvfb-run" >&2; exit 1; }

export SERVER=$(dirname "$wine")/wineserver PREFIX=$work/a/pfx
server() { WINEPREFIX=$1/pfx "$SERVER" "$2"; }
trap 'server "$work/a" -k 2>/dev/null; server "$work/b" -k 2>/dev/null; rm -rf "$work"' EXIT

# Waits for Wine to end while its screen is still there. Otherwise Wine's
# explorer.exe sometimes hangs, and keeps the session and its dead screen alive.
run() # NAME COMMAND...
{
    local name=$1 output code
    shift
    output=$(timeout 170 xvfb-run -a sh -c '"$@"; code=$?; WINEPREFIX=$PREFIX "$SERVER" -w; exit $code' - "$@" 2>&1)
    code=$?
    if [ $code = 0 ]; then echo "ok    $name$(echo "$output" | sed -n 's/^\(.*-bit, .*failed\)\r*$/: \1/p')"
    else echo "FAIL  $name (code $code)"; echo "$output" | sed 's/^/      /'; failures=$((failures + 1)); fi
}
in_prefix() { WINEPREFIX=$work/a/pfx run "$@"; }

echo "$wine"
mkdir -p "$work/a"
if [ -x "$proton/proton" ]; then
    # Proton makes its prefixes itself, and notes down there who it is.
    run "new prefix" env STEAM_COMPAT_DATA_PATH="$work/a" \
        STEAM_COMPAT_CLIENT_INSTALL_PATH="$HOME/.local/share/Steam" "$proton/proton" run cmd /c exit
    installer() { run "$1" "$here/dist/vigemtux" "$2" "$work/a"; }
else
    in_prefix "new prefix" "$wine" wineboot -u
    installer() { run "$1" "$here/dist/vigemtux" "$2" "$work/a" --wine "$wine"; }
fi
cp -a "$work/a" "$work/b"

installer "install" install
# On its own and right after the start, when real devices have low numbers too.
in_prefix "Raw Input next to real devices" "$wine" "$here/build/driver-test-64.exe" raw-input
for bits in 64 32; do
    # Games use 1_4 since Windows 8, 1_3 before that, and 9_1_0 for simple cases.
    for xinput in xinput1_4 xinput1_3 xinput9_1_0; do
        in_prefix "driver" "$wine" "$here/build/driver-test-$bits.exe" all $xinput.dll
        [ $bits = 64 ] || break
    done
done
if [ -n "${VIGEMCLIENT:-}" ]; then
    in_prefix "real ViGEmClient.dll" "$wine" "$here/build/client-test-64.exe" "Z:${VIGEMCLIENT//\//\\}"
fi
# If Wine remembered these after the end, it might delete the driver's record.
run "nothing for Wine to clean up" sh -c '! grep -i "DeviceClasses.*\(vigem\|&IG_\|&XI_\)" "$1"' - "$work/a/pfx/system.reg"
installer "install over an old one" install
installer "uninstall" uninstall

# Start Wine as often in the other prefix, so that only our own traces differ.
PREFIX=$work/b/pfx WINEPREFIX=$work/b/pfx run "the same prefix without the driver" "$wine" cmd /c exit
left=$(python3 "$here/tests/compare-prefixes.py" "$work/b/pfx" "$work/a/pfx" | grep -v '"ContainerId"')
# DirectInput notes down every model of controller it sees, real ones too.
ours=$(echo "$left" | grep -v 'PrivateProperties\\DirectInput' | grep -i "vigem\|045E\|054C\|28DE&PID_11FF")
if [ -z "$ours" ]; then echo "ok    nothing of the driver is left in the prefix"
else echo "FAIL  left in the prefix:"; echo "$ours" | sed 's/^/      /'; failures=$((failures + 1)); fi
echo "      other differences: $(echo "$left" | sed '/^$/d' | wc -l)"
if [ -n "${VERBOSE:-}" ]; then echo "$left" | sed 's/^/      /'; fi

echo "$failures failed"
[ $failures = 0 ]
