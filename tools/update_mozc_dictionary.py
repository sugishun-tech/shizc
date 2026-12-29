#!/usr/bin/env python3
"""Explicitly update shizc's bundled dictionary from google/mozc.

Python 3.9+ standard library only. The IME never invokes this tool.
All downloads use one resolved commit, and the existing dictionary is untouched
until all files have passed validation. An interrupted installation is recovered
from its journal when this tool next runs.
"""
from __future__ import annotations

import argparse
from concurrent.futures import ThreadPoolExecutor, as_completed
from contextlib import contextmanager
from datetime import datetime, timezone
import fcntl
import hashlib
import json
import os
from pathlib import Path
import re
import shutil
import signal
import stat
import subprocess
import sys
import urllib.error
import urllib.parse
import urllib.request


REPOSITORY = "https://github.com/google/mozc"
RAW_ROOT = "https://raw.githubusercontent.com/google/mozc"
API_ROOT = "https://api.github.com/repos/google/mozc"
MAX_FILE = 512 * 1024 * 1024
MAX_POS = 8192
MAX_RECORDS = 4_000_000
CHUNK = 1024 * 1024
SOURCES = {
    **{f"data/dictionary{i:02d}.txt":
       f"src/data/dictionary_oss/dictionary{i:02d}.txt" for i in range(10)},
    "data/connection.txt": "src/data/dictionary_oss/connection_single_column.txt",
    "data/upstream/LICENSE.mozc": "LICENSE",
    "data/upstream/README.dictionary.txt": "src/data/dictionary_oss/README.txt",
}
MANIFEST = "data/upstream/manifest.json"
TARGETS = (*SOURCES, MANIFEST)
SHA_RE = re.compile(r"[0-9a-fA-F]{40}\Z")


class UpdateError(Exception):
    """A failed update with a short, actionable diagnostic."""


class HttpsOnlyRedirect(urllib.request.HTTPRedirectHandler):
    def redirect_request(self, req, fp, code, msg, headers, newurl):
        parsed = urllib.parse.urlsplit(newurl)
        if parsed.scheme != "https" or parsed.hostname not in {
            "api.github.com", "raw.githubusercontent.com"
        }:
            raise UpdateError("refused a redirect outside the official HTTPS source")
        return super().redirect_request(req, fp, code, msg, headers, newurl)


def request(url: str, timeout: float):
    opener = urllib.request.build_opener(HttpsOnlyRedirect())
    req = urllib.request.Request(url, headers={
        "User-Agent": "shizc-dictionary-updater/1",
        "Accept": "application/vnd.github+json" if url.startswith(API_ROOT) else "*/*",
        "Accept-Encoding": "identity",
    })
    return opener.open(req, timeout=timeout)


def resolve_revision(revision: str, timeout: float) -> str:
    if SHA_RE.fullmatch(revision):
        return revision.lower()
    if not revision or len(revision) > 256 or any(ord(c) < 32 for c in revision):
        raise UpdateError("invalid revision")
    url = f"{API_ROOT}/commits/{urllib.parse.quote(revision, safe='')}"
    with request(url, timeout) as response:
        body = response.read(CHUNK + 1)
    if len(body) > CHUNK:
        raise UpdateError("GitHub revision response is too large")
    try:
        commit = json.loads(body)["sha"]
    except (ValueError, KeyError, TypeError) as exc:
        raise UpdateError("invalid GitHub revision response") from exc
    if not isinstance(commit, str) or not SHA_RE.fullmatch(commit):
        raise UpdateError("GitHub did not return a full commit ID")
    return commit.lower()


@contextmanager
def regular_reader(path: Path):
    flags = os.O_RDONLY | os.O_NONBLOCK | getattr(os, "O_NOFOLLOW", 0)
    fd = os.open(path, flags)
    try:
        info = os.fstat(fd)
        if not stat.S_ISREG(info.st_mode) or not 0 <= info.st_size <= MAX_FILE:
            raise UpdateError(f"{path.name}: expected a regular file of at most 512 MiB")
        with os.fdopen(fd, "rb", closefd=False) as stream:
            yield stream
    finally:
        os.close(fd)


def copy_stream(stream, destination: Path, limit: int = MAX_FILE,
                allow_empty: bool = False) -> tuple[int, str]:
    destination.parent.mkdir(parents=True, exist_ok=True)
    digest = hashlib.sha256()
    size = 0
    with destination.open("xb") as output:
        while block := stream.read(CHUNK):
            size += len(block)
            if size > limit:
                raise UpdateError(f"{destination.name}: exceeds the download size limit")
            output.write(block)
            digest.update(block)
        output.flush()
        os.fsync(output.fileno())
    if size == 0 and not allow_empty:
        raise UpdateError(f"{destination.name}: empty source file")
    return size, digest.hexdigest()


def fetch_file(relative: str, upstream: str, new: Path, source: Path | None,
               commit: str | None, timeout: float) -> dict:
    destination = new / relative
    if source is not None:
        with regular_reader(source / upstream) as stream:
            size, digest = copy_stream(stream, destination)
    else:
        url = f"{RAW_ROOT}/{commit}/{upstream}"
        with request(url, timeout) as response:
            declared = response.headers.get("Content-Length")
            if declared is not None and (not declared.isdecimal() or int(declared) > MAX_FILE):
                raise UpdateError(f"{relative}: invalid or excessive Content-Length")
            size, digest = copy_stream(response, destination)
            if declared is not None and size != int(declared):
                raise UpdateError(f"{relative}: incomplete download")
    return {"path": relative, "upstream_path": upstream,
            "size_bytes": size, "sha256": digest}


def line_bytes(stream, cap: int, name: str, number: int) -> bytes | None:
    raw = stream.readline(cap + 1)
    if not raw:
        return None
    line = raw[:-1] if raw.endswith(b"\n") else raw
    if len(line) >= cap or b"\0" in line:
        raise UpdateError(f"{name}:{number}: overlong line or embedded NUL")
    return line[:-1] if line.endswith(b"\r") else line


def integer(value: bytes, low: int, high: int, location: str) -> int:
    digits = value[1:] if value.startswith((b"+", b"-")) else value
    if not digits or not digits.isdigit() or len(digits) > 12:
        raise UpdateError(f"{location}: invalid integer")
    result = int(value)
    if not low <= result <= high:
        raise UpdateError(f"{location}: integer outside {low}..{high}")
    return result


def validate_matrix(path: Path) -> int:
    name = path.name
    with regular_reader(path) as stream:
        first = line_bytes(stream, 128, name, 1)
        dimension = integer(first or b"", 1, MAX_POS, f"{name}:1")
        for index in range(dimension * dimension):
            number = index + 2
            line = line_bytes(stream, 128, name, number)
            if line is None:
                raise UpdateError(f"{name}:{number}: missing matrix cell")
            integer(line, -32768, 32767, f"{name}:{number}")
        if line_bytes(stream, 128, name, dimension * dimension + 2) is not None:
            raise UpdateError(f"{name}: extra matrix data")
    return dimension


def valid_text(value: bytes, maximum: int, location: str) -> None:
    if not 0 < len(value) < maximum:
        raise UpdateError(f"{location}: invalid text length")
    try:
        text = value.decode("utf-8", "strict")
    except UnicodeDecodeError as exc:
        raise UpdateError(f"{location}: invalid UTF-8") from exc
    if any(ord(c) < 32 or ord(c) == 127 for c in text):
        raise UpdateError(f"{location}: text contains a control character")


def validate_dictionary(path: Path, dimension: int) -> tuple[int, int, int]:
    records = skipped = strings = 0
    with regular_reader(path) as stream:
        number = 0
        while True:
            number += 1
            line = line_bytes(stream, 8192, path.name, number)
            if line is None:
                break
            if not line or line.startswith(b"#"):
                continue
            location = f"{path.name}:{number}"
            fields = line.split(b"\t")
            if len(fields) not in (5, 6):
                raise UpdateError(f"{location}: expected 5 or 6 tab-separated fields")
            if len(fields) == 6 and fields[5] != b"SPELLING_CORRECTION":
                raise UpdateError(f"{location}: unsupported entry flag")
            valid_text(fields[0], 1024, location)
            valid_text(fields[4], 4096, location)
            integer(fields[1], 0, dimension - 1, location)
            integer(fields[2], 0, dimension - 1, location)
            integer(fields[3], -100000, 100000, location)
            if len(fields) == 6:
                skipped += 1
            else:
                records += 1
                strings += len(fields[0]) + len(fields[4]) + 2
                if records > MAX_RECORDS:
                    raise UpdateError("too many dictionary entries")
    if records + skipped == 0:
        raise UpdateError(f"{path.name}: no dictionary records")
    return records, skipped, strings


def validate_sources(new: Path) -> dict:
    dimension = validate_matrix(new / "data/connection.txt")
    counts = [validate_dictionary(new / f"data/dictionary{i:02d}.txt", dimension)
              for i in range(10)]
    records = sum(item[0] for item in counts)
    if not 0 < records <= MAX_RECORDS:
        raise UpdateError("empty or oversized combined dictionary")
    strings = sum(item[2] for item in counts)
    # A conservative pre-deduplication upper bound also covers dictc's input
    # string arena, key/word tables, padding and the complete POS matrix.
    if 96 + records * 32 + strings + dimension * dimension * 2 + 7 > MAX_FILE:
        raise UpdateError("compiled dictionary could exceed the 512 MiB format limit")
    for relative in ("data/upstream/LICENSE.mozc", "data/upstream/README.dictionary.txt"):
        with regular_reader(new / relative) as stream:
            body = stream.read(CHUNK + 1)
        if not body or len(body) > CHUNK or b"\0" in body:
            raise UpdateError(f"{relative}: invalid license document")
        try:
            body.decode("utf-8", "strict")
        except UnicodeDecodeError as exc:
            raise UpdateError(f"{relative}: invalid UTF-8") from exc
    return {"pos_dimension": dimension, "records_before_deduplication": records,
            "spelling_correction_records_excluded": sum(item[1] for item in counts)}


def fsync_directory(path: Path) -> None:
    fd = os.open(path, os.O_RDONLY | os.O_DIRECTORY)
    try:
        os.fsync(fd)
    finally:
        os.close(fd)


def write_json(path: Path, value: dict) -> None:
    path.parent.mkdir(parents=True, exist_ok=True)
    temporary = path.with_name(path.name + ".new")
    with temporary.open("w", encoding="utf-8", newline="\n") as stream:
        json.dump(value, stream, indent=2, ensure_ascii=False)
        stream.write("\n")
        stream.flush()
        os.fsync(stream.fileno())
    os.replace(temporary, path)
    fsync_directory(path.parent)


def check_destination(root: Path) -> None:
    for relative in TARGETS:
        destination = root / relative
        for parent in destination.parents:
            if parent == root:
                break
            if parent.is_symlink() or (parent.exists() and not parent.is_dir()):
                raise UpdateError(f"{relative}: destination parent is not a regular directory")
        if destination.is_symlink() or (destination.exists() and not destination.is_file()):
            raise UpdateError(f"{relative}: destination is not a regular file")


def recover_transaction(root: Path, stage: Path) -> None:
    if not stage.exists():
        return
    if stage.is_symlink() or not stage.is_dir():
        raise UpdateError(f"{stage.name}: invalid update staging directory")
    journal = stage / "transaction.json"
    if journal.exists() or journal.is_symlink():
        invalid_journal = "invalid update journal; backup directory preserved"
        with regular_reader(journal) as stream:
            body = stream.read(16385)
        if len(body) > 16384:
            raise UpdateError(invalid_journal)
        try:
            state = json.loads(body)
        except (ValueError, RecursionError) as exc:
            raise UpdateError(invalid_journal) from exc
        if not isinstance(state, dict) or \
                state.get("state") not in ("prepared", "committed") or \
                not isinstance(state.get("existed"), dict) or \
                set(state["existed"]) != set(TARGETS) or \
                any(type(v) is not bool for v in state["existed"].values()):
            raise UpdateError(invalid_journal)
        if state["state"] == "prepared":
            check_destination(root)
            # Detect an incomplete backup set before changing even one file.
            for relative in TARGETS:
                if state["existed"][relative]:
                    with regular_reader(stage / "backup" / relative):
                        pass
            for relative in TARGETS:
                destination = root / relative
                if state["existed"][relative]:
                    backup = stage / "backup" / relative
                    temporary = stage / "restore.tmp"
                    temporary.unlink(missing_ok=True)
                    with regular_reader(backup) as stream:
                        copy_stream(stream, temporary, allow_empty=True)
                    destination.parent.mkdir(parents=True, exist_ok=True)
                    os.replace(temporary, destination)
                    fsync_directory(destination.parent)
                else:
                    destination.unlink(missing_ok=True)
                    if destination.parent.exists():
                        fsync_directory(destination.parent)
            # The rollback is durable. Retire the journal before rmtree can
            # remove any backup, even if cleanup itself is interrupted.
            journal.unlink()
            fsync_directory(stage)
            print("Recovered the previous dictionary before retrying.", file=sys.stderr)
    shutil.rmtree(stage)
    fsync_directory(root)


def install_transaction(root: Path, stage: Path) -> None:
    check_destination(root)
    existed = {}
    for relative in TARGETS:
        destination = root / relative
        existed[relative] = destination.exists()
        if existed[relative]:
            with regular_reader(destination) as stream:
                copy_stream(stream, stage / "backup" / relative, allow_empty=True)
    # Persist directory entries as well as file contents before publishing
    # the recovery journal. The stage is a new directory under root.
    for directory, _, _ in os.walk(stage / "backup", topdown=False):
        fsync_directory(Path(directory))
    fsync_directory(root)
    write_json(stage / "transaction.json", {"state": "prepared", "existed": existed})
    for relative in TARGETS:
        destination = root / relative
        destination.parent.mkdir(parents=True, exist_ok=True)
        os.replace(stage / "new" / relative, destination)
        fsync_directory(destination.parent)
    write_json(stage / "transaction.json", {"state": "committed", "existed": existed})


def local_revision(source: Path) -> dict:
    result = {"kind": "local", "commit": None, "local_changes": None}
    try:
        base = ["git", "-c", "core.fsmonitor=false", "-C", str(source)]
        top = subprocess.run(base + ["rev-parse", "--show-toplevel"],
                             capture_output=True, text=True, check=True, timeout=10)
        if Path(top.stdout.strip()).resolve() != source:
            return result
        head = subprocess.run(base + ["rev-parse", "--verify", "HEAD"],
                              capture_output=True, text=True, check=True, timeout=10)
        commit = head.stdout.strip()
        if SHA_RE.fullmatch(commit):
            result["commit"] = commit.lower()
            status = subprocess.run(base + ["status", "--porcelain", "--untracked-files=all",
                                           "--", *SOURCES.values()],
                                    capture_output=True, text=True, check=True, timeout=10)
            result["local_changes"] = bool(status.stdout)
    except (OSError, subprocess.SubprocessError):
        pass  # A local source archive does not need Git.
    return result


def update(root: Path, source: Path | None, revision: str, timeout: float,
           jobs: int, check_only: bool) -> dict:
    root = root.resolve(strict=True)
    if not (root / "tools/dictc.c").is_file() or not (root / "src/dict_format.h").is_file():
        raise UpdateError("project root must contain tools/dictc.c and src/dict_format.h")
    check_destination(root)
    lock_fd = os.open(root / ".mozc-dictionary-update.lock",
                      os.O_RDWR | os.O_CREAT | getattr(os, "O_NOFOLLOW", 0), 0o600)
    try:
        if not stat.S_ISREG(os.fstat(lock_fd).st_mode):
            raise UpdateError("update lock must be a regular file")
        try:
            fcntl.flock(lock_fd, fcntl.LOCK_EX | fcntl.LOCK_NB)
        except BlockingIOError as exc:
            raise UpdateError("another dictionary update is already running") from exc
        stage = root / ".mozc-dictionary-update"
        recover_transaction(root, stage)
        stage.mkdir(mode=0o700)
        try:
            source_info = (local_revision(source) if source else
                           {"kind": "github", "commit": resolve_revision(revision, timeout)})
            commit = source_info["commit"]
            print(f"Mozc source: {commit or 'local files (no Git commit)'}", flush=True)
            files = []
            with ThreadPoolExecutor(max_workers=jobs) as pool:
                futures = {pool.submit(fetch_file, path, upstream, stage / "new", source,
                                       commit, timeout): path for path, upstream in SOURCES.items()}
                for future in as_completed(futures):
                    files.append(future.result())
                    print(f"Fetched {futures[future]}", flush=True)
            print("Validating dictionary and connection matrix...", flush=True)
            statistics = validate_sources(stage / "new")
            manifest = {"schema_version": 1, "repository": REPOSITORY, "source": source_info,
                        "updated_at_utc": datetime.now(timezone.utc).isoformat(),
                        "statistics": statistics, "files": sorted(files, key=lambda f: f["path"])}
            write_json(stage / "new" / MANIFEST, manifest)
            if not check_only:
                install_transaction(root, stage)
            else:
                print("Validation succeeded; --check-only leaves the dictionary unchanged.")
        except BaseException:
            recover_transaction(root, stage)
            raise
        recover_transaction(root, stage)
        return manifest
    finally:
        os.close(lock_fd)


def interrupted(signum, frame):
    raise KeyboardInterrupt


def main(argv=None) -> int:
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("--revision", help="GitHub branch, tag or full commit ID (default: master)")
    parser.add_argument("--source-dir", type=Path, help="local Mozc checkout/archive root; no network")
    parser.add_argument("--project-root", type=Path, default=Path(__file__).resolve().parents[1],
                        help="shizc source directory (default: this script's parent project)")
    parser.add_argument("--check-only", action="store_true", help="fetch and validate without installing")
    parser.add_argument("--timeout", type=float, default=30, help="network timeout in seconds (default: 30)")
    parser.add_argument("--jobs", type=int, default=4, help="parallel downloads, 1..8 (default: 4)")
    args = parser.parse_args(argv)
    if args.source_dir is not None and args.revision is not None:
        parser.error("--source-dir and --revision cannot be used together")
    if not 0 < args.timeout <= 300 or not 1 <= args.jobs <= 8:
        parser.error("--timeout must be in (0, 300] and --jobs must be in 1..8")
    signal.signal(signal.SIGTERM, interrupted)
    try:
        source = args.source_dir.resolve(strict=True) if args.source_dir else None
        result = update(args.project_root, source, args.revision or "master", args.timeout,
                        args.jobs, args.check_only)
    except KeyboardInterrupt:
        print("update-mozc: interrupted; rerun before building to recover any incomplete update",
              file=sys.stderr)
        return 130
    except (OSError, ValueError, UpdateError, urllib.error.URLError) as exc:
        print(f"update-mozc: {exc}", file=sys.stderr)
        return 1
    count = result["statistics"]["records_before_deduplication"]
    print(f"Validated {count:,} entries. " +
          ("Run make, then make deb to rebuild." if not args.check_only else "No files installed."))
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
