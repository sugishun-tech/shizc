#!/bin/sh
set -eu
umask 022
cd "$(dirname "$0")/.."
arch=$(dpkg --print-architecture)
case "$arch" in amd64|arm64) ;; *) printf '%s\n' 'shizc supports Debian amd64/arm64 only' >&2; exit 1;; esac
version=$(sed -n 's/^#define SHIZC_VERSION "\([0-9][0-9.]*\)"$/\1/p' include/shizc.h)
if [ -z "$version" ]; then printf '%s\n' 'Cannot determine shizc version' >&2; exit 1; fi
python3 tools/check_release.py "$version"
mkdir -p dist
stage=$(mktemp -d "${TMPDIR:-/tmp}/shizc-package.XXXXXX")
trap 'rm -rf "$stage"' 0
trap 'exit 129' HUP
trap 'exit 130' INT
trap 'exit 143' TERM
make --no-print-directory BUILD=build-package SANITIZE=0 PREFIX=/usr \
    DATADIR=/usr/share/shizc LIBEXECDIR=/usr/libexec \
    CFLAGS="-O3 -g" CPPFLAGS="" LDFLAGS="" DESTDIR="$stage" install
mkdir -p "$stage/DEBIAN"
find "$stage/usr" -type f -name '*.so' -exec strip --strip-unneeded {} \;
strip --strip-unneeded "$stage/usr/bin/shizc" "$stage/usr/libexec/ibus-engine-shizc"
size=$(du -sk "$stage/usr" | awk '{print $1}')
cat > "$stage/DEBIAN/control" <<CONTROL
Package: shizc
Version: $version
Section: utils
Priority: optional
Architecture: $arch
Maintainer: shizc contributors <shizc@localhost>
Installed-Size: $size
Depends: libc6 (>= 2.38), libibus-1.0-5 (>= 1.5.29), libglib2.0-0t64 (>= 2.80), ibus
Recommends: ibus-gtk, ibus-gtk3, ibus-gtk4, im-config
Description: Local Japanese input method implemented in C
 Read-only Mozc dictionary data with a compact C conversion engine,
 IBus integration and Linux seccomp restrictions. No automatic learning,
 predictions, telemetry, external tools or network clients.
CONTROL
cp debian/copyright "$stage/usr/share/doc/shizc/copyright"
cp debian/changelog "$stage/usr/share/doc/shizc/changelog.Debian"
gzip -n -9 "$stage/usr/share/doc/shizc/changelog.Debian"
find "$stage" -type d -exec chmod 0755 {} +
chmod 0644 "$stage/DEBIAN/control"
SOURCE_DATE_EPOCH="${SOURCE_DATE_EPOCH:-$(dpkg-parsechangelog -S Timestamp)}"
export SOURCE_DATE_EPOCH
find "$stage" -exec touch -h -d "@$SOURCE_DATE_EPOCH" {} +
dpkg-deb --root-owner-group --threads-max=2 --build -Zxz "$stage" "dist/shizc_${version}_${arch}.deb"
