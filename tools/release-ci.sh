#!/bin/bash
# SPDX-License-Identifier: BSD-3-Clause
# Installs and removes packages. Run only in the disposable release container.
set -euo pipefail
if [[ ${1:-} != --disposable-container || ! -f /.dockerenv || ! -d /previous || ! -d /out ]]; then
    echo 'Use the disposable Docker command in docs/release.md.' >&2
    exit 2
fi
export DEBIAN_FRONTEND=noninteractive LC_ALL=C.UTF-8
source /etc/os-release
[[ "$ID" == debian && "$(dpkg --print-architecture)" == amd64 ]]
apt-get -o APT::Update::Error-Mode=any update
# Require the image codename to match a signed stable package index.
apt-cache policy | grep -F "o=Debian,a=stable,n=$VERSION_CODENAME,"
apt-get install -y --no-install-recommends build-essential pkg-config libibus-1.0-dev \
    python3 ibus dbus-daemon xvfb xauth
# A slim image may have no machine ID for the isolated D-Bus session.
mkdir -p /var/lib/dbus
dbus-uuidgen --ensure
printf 'Debian %s (%s) amd64\n' "$VERSION_ID" "$VERSION_CODENAME"
gcc --version
dpkg-query -W -f='${binary:Package}\t${Version}\n' | sort

# Never mount the runner workspace or credentials into the writable build tree.
work=$(mktemp -d)
cp -r /src/. "$work"
cd "$work"
python3 tools/check_release.py "$TAG"
make -j2 check
make -j2 check-sanitize
xvfb-run -a make check-desktop
make -j2 deb
package="shizc_${TAG}_amd64.deb"
deb="dist/$package"
dpkg-deb --info "$deb"
dpkg-deb --contents "$deb"
python3 tools/check_release.py "$TAG" --package "$deb"

export HOME="$work/profile"
export XDG_CONFIG_HOME="$HOME/.config"
mkdir -p "$XDG_CONFIG_HOME/shizc"
user_dict="$XDG_CONFIG_HOME/shizc/dictionary.tsv"
printf 'した\t↓\n' > "$user_dict"
sha256sum "$user_dict" > profile.sha256
xml=/usr/share/ibus/component/shizc.xml
engine=/usr/libexec/ibus-engine-shizc
data=/usr/share/shizc/shizc.dat
docs=/usr/share/doc/shizc
package_files() {
    dpkg-query -L shizc | while IFS= read -r file; do
        if [[ -f "$file" || -L "$file" ]]; then printf '%s\n' "$file"; fi
    done | sort
}
check_absent() {
    while IFS= read -r path; do
        if [[ -e "$path" || -L "$path" ]]; then echo "Stale file: $path" >&2; exit 1; fi
    done
}
install_package() {
    # Debian slim filters documentation during unpack. Keep this exception
    # local to the tested package, including its nested license files.
    dpkg --path-include='/usr/share/doc/shizc' \
         --path-include='/usr/share/doc/shizc/*' -i "$1"
}
install_and_test() {
    install_package "$deb"
    apt-get check
    [[ "$(dpkg-query -W -f='${Status} ${Version}' shizc)" == "install ok installed $TAG" ]]
    package_files > installed.list
    [[ "$(/usr/bin/shizc --version)" == "shizc $TAG" ]]
    [[ "$("$engine" --version)" == "shizc $TAG" ]]
    [[ "$(/usr/bin/shizc --romaji --limit 1 nihongo)" == 日本語 ]]
    [[ "$(/usr/bin/shizc --limit 1 した)" == ↓ ]]
    sha256sum -c profile.sha256
    cmp build/shizc.dat "$data"
    cmp debian/copyright "$docs/copyright"
    gzip -cd "$docs/changelog.Debian.gz" | cmp debian/changelog -
    for file in LICENSE LICENSE.mozc NOTICE CHANGELOG.md README.md docs/source-provenance.txt; do cmp "$file" "$docs/$file"; done
    for file in data/upstream/*; do cmp "$file" "$docs/upstream/${file##*/}"; done
    # The installed component must launch the default executable and dictionary.
    sed -e 's|@LIBEXECDIR@|/usr/libexec|g' -e 's|@PREFIX@|/usr|g' data/shizc.xml.in | cmp "$xml" -
    SHIZC_TEST_COMPONENT="$xml" sh tests/test_desktop.sh build/test_real_ibus "$engine" "$data"
}
remove_and_test() {
    dpkg --remove shizc
    check_absent < installed.list
    sha256sum -c profile.sha256
    dpkg --purge shizc
    check_absent < installed.list
    sha256sum -c profile.sha256
}

install_and_test
remove_and_test
for old in /previous/shizc_*_amd64.deb; do
    [[ -f "$old" ]] || continue
    old_version=$(dpkg-deb -f "$old" Version)
    dpkg --compare-versions "$old_version" lt "$TAG"
    install_package "$old"
    package_files > old.list
    sha256sum -c profile.sha256
    install_and_test
    comm -23 old.list installed.list | check_absent
    remove_and_test
done
cp "$deb" /out/
cd /out
sha256sum "$package" > SHA256SUMS
sha256sum -c SHA256SUMS
