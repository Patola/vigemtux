#!/bin/sh
# Wine 10 and 11.0 delete the records of devices that are gone when a program
# looks for pads, and might hit the driver's, too. So no records of pads may be
# there after the end, unless this Wine leaves them alone: then they are still
# there after a program has looked for pads.
#
#   check-records.sh WINE DIST     needs WINEPREFIX
records() { grep -i "DeviceClasses.*\(vigem\|&IG_\|&XI_\)" "$WINEPREFIX/system.reg" | sed 's/\].*//' | sort; }

before=$(records)
[ -n "$before" ] || exit 0
"$1" "$2/vigemtux-setup.exe" test || exit 1
"$(dirname "$1")/wineserver" -w
after=$(records)
echo "$before" | while read -r record; do
    echo "$after" | grep -qF "$record" || { echo "deleted: $record"; exit 1; }
done
