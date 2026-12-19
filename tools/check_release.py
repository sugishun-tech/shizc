# SPDX-License-Identifier: BSD-3-Clause
"""Validate a native Debian release and its optional upgrade fixture."""
import argparse
import hashlib
import json
import os
from pathlib import Path
import re
import subprocess
import sys
import tarfile
import xml.etree.ElementTree as ET

TAG = re.compile(r"(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)\.(0|[1-9][0-9]*)")
ROOT = Path(__file__).resolve().parents[1]


def require(condition, message):
    if not condition:
        raise ValueError(message)


def older(previous, current):
    result = subprocess.run(["dpkg", "--compare-versions", previous, "lt", current])
    require(result.returncode in (0, 1), "invalid Debian version")
    return result.returncode == 0


def check_source(tag, root=ROOT):
    require(TAG.fullmatch(tag), "expected a bare numeric X.Y.Z tag")
    versions = re.findall(r'^#define SHIZC_VERSION "([^"]+)"$',
                          (root / "include/shizc.h").read_text(), re.M)
    require(versions == [tag], "SHIZC_VERSION mismatch")
    debian = re.findall(r"^shizc \(([^)]+)\) ", (root / "debian/changelog").read_text(), re.M)
    require(debian and debian[0] == tag, "native Debian version mismatch")
    require(all(older(old, new) for new, old in zip(debian, debian[1:])),
            "debian/changelog must be in descending version order")
    require((root / "NOTICE").read_text().splitlines()[0] == f"shizc {tag}", "NOTICE mismatch")
    heading = re.search(r"^## (\S+)", (root / "CHANGELOG.md").read_text(), re.M)
    require(heading and heading[1] == tag, "CHANGELOG.md mismatch")
    component = ET.parse(root / "data/shizc.xml.in")
    require(component.findtext("version") == tag, "IBus component version mismatch")


def previous_asset(tag, releases):
    """Choose the highest earlier package, including any Debian revision."""
    best = None
    for release in releases:
        version = release["tag_name"]
        if release["draft"] or release["prerelease"] or not TAG.fullmatch(version):
            continue
        for asset in release["assets"]:
            match = re.fullmatch(r"shizc_(" + re.escape(version) +
                                 r"(?:-[A-Za-z0-9+.~]+)?)_amd64\.deb", asset["name"])
            if not match:
                continue
            candidate = match[1]
            require(older(candidate, tag), f"release would not upgrade {candidate}")
            if not best or older(best[0], candidate):
                best = (candidate, asset)
    return best


def download_previous(tag, directory):
    best = previous_asset(tag, (json.loads(line) for line in sys.stdin))
    if not best:
        print("No earlier numeric release with a shizc amd64 package. Skipping upgrade.")
        return
    version, asset = best
    print(f"Upgrade fixture: {asset['name']}")
    path = directory / asset["name"]
    endpoint = f"repos/{os.environ['GITHUB_REPOSITORY']}/releases/assets/{int(asset['id'])}"
    with path.open("xb") as out:
        subprocess.run(["gh", "api", "-H", "Accept: application/octet-stream", endpoint],
                       stdout=out, check=True)
    if asset.get("digest"):
        digest = hashlib.sha256(path.read_bytes()).hexdigest()
        require(asset["digest"] == "sha256:" + digest, "previous asset digest mismatch")
    check_metadata(path, version)


def check_metadata(path, version):
    def field(key):
        return subprocess.check_output(["dpkg-deb", "-f", path, key], text=True).strip()
    for key, value in (("Package", "shizc"), ("Version", version), ("Architecture", "amd64")):
        require(field(key) == value, f"unexpected package {key}")
    require(not any(field(key) for key in ("Conflicts", "Breaks", "Replaces")),
            "unexpected package conflict or replacement")
    deps = {dep.strip().split()[0] for dep in field("Depends").split(",") if dep.strip()}
    require({"libc6", "libibus-1.0-5", "libglib2.0-0t64", "ibus"} <= deps,
            "missing runtime dependency")


def check_package(tag, path):
    require(path.name == f"shizc_{tag}_amd64.deb", "unexpected filename")
    check_metadata(path, tag)
    programs = {"usr/bin/shizc", "usr/libexec/ibus-engine-shizc"}
    files = programs | {"usr/share/shizc/shizc.dat", "usr/share/ibus/component/shizc.xml",
                        "usr/share/icons/hicolor/scalable/apps/shizc.svg",
                        "usr/share/icons/hicolor/scalable/apps/shizc-symbolic.svg"}
    required = files | {"usr/share/doc/shizc/" + name for name in (
        "LICENSE", "LICENSE.mozc", "NOTICE", "copyright", "changelog.Debian.gz",
        "README.md", "CHANGELOG.md", "docs/source-provenance.txt", "docs/README.md",
        "upstream/manifest.json", "upstream/README.dictionary.txt",
        "upstream/LICENSE.mozc")}
    directories = {str(parent) for f in required for parent in Path(f).parents}
    seen = set()
    with subprocess.Popen(["dpkg-deb", "--fsys-tarfile", path], stdout=subprocess.PIPE) as proc:
        with tarfile.open(fileobj=proc.stdout, mode="r|") as archive:
            for member in archive:
                name = member.name.removeprefix("./")
                require(not member.uid and not member.gid, f"non-root owner: {name}")
                mode = 0o755 if member.isdir() or name in programs else 0o644
                require(member.mode == mode, f"unexpected permissions: {name}")
                if member.isdir():
                    require(name in directories, f"unexpected directory: {name}")
                    continue
                require(member.isfile() and member.size and name not in seen and
                        ".." not in Path(name).parts and
                        (name in files or name.startswith("usr/share/doc/shizc/")),
                        f"unexpected package member: {name}")
                seen.add(name)
        proc.stdout.close()
        require(proc.wait() == 0, "dpkg-deb failed")
    require(required <= seen, f"missing package files: {sorted(required - seen)}")


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("tag")
    options = parser.add_mutually_exclusive_group()
    options.add_argument("--package", type=Path)
    options.add_argument("--previous", type=Path, help="download prior asset from release JSON lines")
    args = parser.parse_args()
    check_source(args.tag)
    if args.package:
        check_package(args.tag, args.package)
    if args.previous:
        download_previous(args.tag, args.previous)


if __name__ == "__main__":
    try:
        main()
    except ValueError as error:
        sys.exit(str(error))
