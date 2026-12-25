#!/bin/bash
# Makes packages for distributions out of a finished vigemtux-VERSION.tar.gz, so
# that they have the very same files in them. The results go next to it.
#
#   packaging/build.sh TAR.GZ arch|rpm|deb...
#
# Needs makepkg (not as root), rpmbuild, or dpkg-deb.
set -euo pipefail
here=$(dirname "$(realpath "$0")")
archive=$(realpath "$1")
shift
name=$(basename "$archive" .tar.gz)
version=${name#vigemtux-}
out=$(dirname "$archive")
work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# The files in the packages get the date of those in the archive.
SOURCE_DATE_EPOCH=$(tar --list --verbose --full-time --utc --file "$archive" | awk 'NR == 1 {print $4 "T" $5 "Z"}' | date --file=- +%s)
export SOURCE_DATE_EPOCH TZ=UTC LC_ALL=C

arch()
{
    sed "s/@VERSION@/$version/; s/@SHA256@/$(sha256sum "$archive" | cut -d' ' -f1)/" "$here/PKGBUILD" > "$work/PKGBUILD"
    cp "$archive" "$work"
    # Independent of the settings of whoever runs this. "nodeps" is about running
    # vigemtux; nothing is needed to pack it.
    (cd "$work" && PKGDEST=$work SRCDEST=$work BUILDDIR=$work/build PKGEXT=.pkg.tar.zst \
        PACKAGER="Patola <Patola@users.noreply.github.com>" makepkg --nodeps)
    cp "$work/PKGBUILD" "$work"/*.pkg.tar.zst "$out"
}

rpm()
{
    mkdir -p "$work/rpm/SOURCES"
    cp "$archive" "$work/rpm/SOURCES"
    sed "s/@VERSION@/$version/" "$here/vigemtux.spec" > "$work/rpm/vigemtux.spec"
    # rpm 6 would make a new kind of package, which older versions can't read.
    rpmbuild -bb --define "_topdir $work/rpm" --define "_rpmformat 4" --define "_build_name_fmt %%{NAME}-%%{VERSION}-%%{RELEASE}.%%{ARCH}.rpm" \
        --define "_buildhost localhost" --define "use_source_date_epoch_as_buildtime 1" \
        --define "clamp_mtime_to_source_date_epoch 1" "$work/rpm/vigemtux.spec"
    cp "$work"/rpm/RPMS/*.rpm "$out"
}

deb()
{
    local root=$work/deb files=$work/$name
    tar --extract --file "$archive" --directory "$work"
    sed -i '1s|.*|#!/usr/bin/python3|' "$files/vigemtux"
    install -d "$root/DEBIAN" "$root/usr/bin" "$root/usr/lib/vigemtux" "$root/usr/share/doc/vigemtux"
    install -m755 "$files/vigemtux" "$root/usr/lib/vigemtux"
    install -m644 "$files"/{launchers.py,ViGEmBus.sys,ViGEmBus.inf,vigemtux-setup.exe} "$root/usr/lib/vigemtux"
    ln -s ../lib/vigemtux/vigemtux "$root/usr/bin/vigemtux"
    install -m644 "$files/README.md" "$root/usr/share/doc/vigemtux"
    install -m644 "$files/LICENSE" "$root/usr/share/doc/vigemtux/copyright"
    gzip -n9 > "$root/usr/share/doc/vigemtux/changelog.Debian.gz" <<END
vigemtux ($version-1) unstable; urgency=medium

  * See https://github.com/Patola/vigemtux/releases/tag/v$version

 -- Patola <Patola@users.noreply.github.com>  $(date --date="@$SOURCE_DATE_EPOCH" --rfc-email)
END
    (cd "$root" && find usr -type f -exec md5sum {} + | sort -k2 > DEBIAN/md5sums)
    sed "s/@VERSION@/$version/; s/@SIZE@/$(du -sk --apparent-size "$root/usr" | cut -f1)/" "$here/control" \
        > "$root/DEBIAN/control"
    chmod -R u=rwX,go=rX "$root"
    dpkg-deb --root-owner-group -Zxz --build "$root" "$out"
}

for format in "$@"; do
    case $format in
        arch|rpm|deb) "$format" ;;
        *) echo "unknown format: $format" >&2; exit 1 ;;
    esac
done
