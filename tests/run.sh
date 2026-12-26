#!/bin/bash
# Installs the driver into a new scratch prefix, tests it there, uninstalls it
# and compares the prefix with one it was never in. Nothing appears on the
# screen: it runs under xvfb.
#
#   tests/run.sh [PROTON]     a Proton folder, or a wine program
#
# UMU=1                               lay the prefix out like umu does
# VIGEMCLIENT=/path/ViGEmClient.dll   also test with the real client library
# VIGEMTUX=/usr/bin/vigemtux          use the installer of a package, not dist/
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
    [ -z "${UMU:-}" ] || ln -s . "$work/a/pfx"
    # Proton makes its prefixes itself, and notes down there who it is.
    run "new prefix" env STEAM_COMPAT_DATA_PATH="$work/a" \
        STEAM_COMPAT_CLIENT_INSTALL_PATH="$HOME/.local/share/Steam" "$proton/proton" run cmd /c exit
    directory=$work/a program=$proton/proton
else
    in_prefix "new prefix" "$wine" wineboot -u
    directory=$work/a/pfx program=$wine
fi
# The installer finds it like a game from Epic or GOG, by the settings of Heroic.
mkdir -p "$work/home/.config/heroic/GamesConfig" "$work/home/.config/heroic/store_cache"
echo "{\"abc\": {\"winePrefix\": \"$directory\", \"wineVersion\": {\"bin\": \"$program\"}}}" \
    > "$work/home/.config/heroic/GamesConfig/abc.json"
echo '{"library": [{"app_name": "abc", "title": "The Test Game"}]}' \
    > "$work/home/.config/heroic/store_cache/legendary_library.json"
installer() { run "$1" env HOME="$work/home" "${VIGEMTUX:-$here/dist/vigemtux}" "${@:2}"; }
cp -a "$work/a" "$work/b"

installer "install" install test game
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
in_prefix "nothing for Wine to clean up" "$here/tests/check-records.sh" "$wine" "$here/dist"
# Like for a game that no launcher knows.
installer "install over an old one, by the folder" install --manual "$work/a" --wine "$program"
installer "uninstall" uninstall test game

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
