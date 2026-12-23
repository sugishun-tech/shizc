# Debian stable amd64 releases

## Build and inspect a package

From the repository root on Debian stable amd64, run the following commands.
The native Debian version matches the source version exactly. The ordinary
build uses the bundled Mozc data and tables offline.

```sh
sudo apt install build-essential pkg-config libibus-1.0-dev python3 ibus dbus-daemon
version=$(dpkg-parsechangelog -S Version)
python3 tools/check_release.py "$version"
make check
make check-sanitize
make check-desktop
make deb
deb="dist/shizc_${version}_amd64.deb"
dpkg-deb --info "$deb"
dpkg-deb --contents "$deb"
python3 tools/check_release.py "$version" --package "$deb"
```

`make deb` invokes `tools/package-deb.sh`. A real-daemon check that prints
`SKIP` leaves activation unverified. The installed-package test in CI requires
successful daemon activation.

## Install or upgrade

For a published release, download the package and `SHA256SUMS` into the same
directory. Run these commands there. For a local build, enter `dist/` and
start at the install command.

```sh
sha256sum --check SHA256SUMS
sudo apt install ./shizc_0.1.7_amd64.deb ibus-gtk ibus-gtk3 ibus-gtk4 im-config
shizc --version
/usr/libexec/ibus-engine-shizc --version
shizc --romaji --limit 1 nihongo
```

The same install command upgrades an older package. Log out and back in to
load the new engine and dictionary. Follow the [quick start](../README.md)
for first-time activation. To uninstall, select another input method first,
then run `sudo apt remove shizc` or `sudo apt purge shizc`. Neither command
removes the private `~/.config/shizc/dictionary.tsv`.

## Publish a release

Use a reviewed commit on `main` with synchronized versions in
`include/shizc.h`, `debian/changelog`, `CHANGELOG.md`, `NOTICE` and
`data/shizc.xml.in`. Verify that the working tree is clean and the tag is
unused. Only the owner creates and pushes the tag.

```sh
set -eu
git fetch origin --tags
git switch main
test -z "$(git status --porcelain)"
version=0.1.7
python3 tools/check_release.py "$version"
python3 tests/test_release.py
test -z "$(git tag --list "$version")"
git push origin main
git tag -a "$version" -m "shizc $version"
git push origin "refs/tags/$version"
```

The single workflow in `.github/workflows/release.yml` accepts bare numeric
tags such as `0.1.7`. Prefixes, suffixes and leading zeroes fail validation.
The read-only job exports the pushed commit and pulls a fresh
`debian:stable-slim` amd64 image. It checks the image codename against
APT's signed stable index, logs installed versions, tests and builds in the
container. No runner libraries enter the package.

The job checks package files, modes, dependencies, fresh installation,
CLI conversion, installed XML activation on a private IBus daemon, removal
and purge. It repeats these checks across an upgrade from the highest
previous published numeric release with a matching amd64 package, including
Debian revisions in the comparison. Without a previous package the log
records the omitted upgrade. Checks include stale files and a synthetic
user dictionary. These tests do not exercise a graphical text editor.

Debian slim can exclude files under `/usr/share/doc` while unpacking a
package. The release test passes `--path-include` to dpkg for the shizc
documentation directory and its contents on each installation. This keeps
the installed changelog and license checks active without changing the
system configuration or the installation policy on user machines.

Only the final job can write a GitHub Release. It verifies the transferred
package checksum, the version and the remote tag target before publishing
the package and `SHA256SUMS`. An existing release blocks replacement.
Investigate partial uploads or drafts manually. For changed code use a
new version and a new tag.

## Reproduce the container checks

Run from a clean commit with Docker. To test an upgrade, place a trusted
older `shizc_*_amd64.deb` in the temporary `previous/` directory before
starting Docker. The test installs and removes packages inside the disposable
container only. The verified package and checksum remain under `out/`.

```sh
set -eu
work=$(mktemp -d)
mkdir "$work/source" "$work/previous" "$work/out"
git archive HEAD | tar -x -C "$work/source"
export TAG=$(dpkg-parsechangelog -S Version)
docker run --rm --pull=always --platform linux/amd64 -e TAG \
  -v "$work/source:/src:ro" -v "$work/previous:/previous:ro" \
  -v "$work/out:/out" debian:stable-slim \
  bash /src/tools/release-ci.sh --disposable-container
(cd "$work/out" && sha256sum --check SHA256SUMS)
printf '%s\n' "$work/out"
```
