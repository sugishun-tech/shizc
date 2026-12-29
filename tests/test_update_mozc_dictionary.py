#!/usr/bin/env python3
"""Offline regression tests for the explicit Mozc dictionary updater."""
import contextlib
import fcntl
import importlib.util
import io
import json
import os
from pathlib import Path
import tempfile
import unittest
from unittest import mock
import urllib.error


SCRIPT = Path(__file__).resolve().parents[1] / "tools/update_mozc_dictionary.py"
SPEC = importlib.util.spec_from_file_location("update_mozc_dictionary", SCRIPT)
updater = importlib.util.module_from_spec(SPEC)
SPEC.loader.exec_module(updater)


class Response(io.BytesIO):
    def __init__(self, value, content_length=None):
        super().__init__(value)
        self.headers = {} if content_length is None else {"Content-Length": str(content_length)}


class UpdaterTests(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory(prefix="shizc-updater-test-")
        self.addCleanup(self.tmp.cleanup)
        self.directory = Path(self.tmp.name)
        self.project = self.directory / "shizc"
        self.source = self.directory / "mozc"
        for relative in ("tools/dictc.c", "src/dict_format.h"):
            destination = self.project / relative
            destination.parent.mkdir(parents=True, exist_ok=True)
            destination.write_text("test fixture\n", encoding="utf-8")
        self.source_bytes = {}
        for relative, upstream in updater.SOURCES.items():
            if relative.startswith("data/dictionary"):
                content = "した\t0\t1\t-42\t下\n".encode()
            elif relative == "data/connection.txt":
                content = b"2\n0\n-32768\n32767\n0\n"
            elif relative.endswith("LICENSE.mozc"):
                content = b"BSD 3-Clause source license\n"
            else:
                content = b"IPAdic / Okinawa dictionary license\n"
            target = self.source / upstream
            target.parent.mkdir(parents=True, exist_ok=True)
            target.write_bytes(content)
            self.source_bytes[relative] = content
        self.old = {}
        for relative in updater.TARGETS:
            target = self.project / relative
            target.parent.mkdir(parents=True, exist_ok=True)
            content = ("original " + relative + "\n").encode()
            target.write_bytes(content)
            self.old[relative] = content
        self.user_dictionary = self.project / "dictionary.tsv"
        self.user_dictionary.write_text("した\t↓\n", encoding="utf-8")

    def run_update(self, source=True, check_only=False):
        with contextlib.redirect_stdout(io.StringIO()), contextlib.redirect_stderr(io.StringIO()):
            return updater.update(self.project, self.source if source else None,
                                  "master", 1, 2, check_only)

    def assert_original(self):
        self.assertEqual({path: (self.project / path).read_bytes() for path in self.old}, self.old)
        self.assertEqual(self.user_dictionary.read_text(encoding="utf-8"), "した\t↓\n")

    def change_source(self, relative, content):
        (self.source / updater.SOURCES[relative]).write_bytes(content)

    def test_local_update_preserves_user_dictionary_and_records_hashes(self):
        with mock.patch.object(updater, "request", side_effect=AssertionError("network forbidden")):
            manifest = self.run_update()
        self.assertEqual(manifest["source"]["kind"], "local")
        self.assertIsNone(manifest["source"]["commit"])
        self.assertEqual(manifest["statistics"]["pos_dimension"], 2)
        self.assertEqual(manifest["statistics"]["records_before_deduplication"], 10)
        self.assertEqual(len(manifest["files"]), 13)
        for item in manifest["files"]:
            actual = (self.project / item["path"]).read_bytes()
            self.assertEqual(actual, self.source_bytes[item["path"]])
            self.assertEqual(item["sha256"], updater.hashlib.sha256(actual).hexdigest())
            self.assertEqual(item["size_bytes"], len(actual))
        self.assertEqual(json.loads((self.project / updater.MANIFEST).read_text()), manifest)
        self.assertEqual(self.user_dictionary.read_text(encoding="utf-8"), "した\t↓\n")
        self.assertFalse((self.project / ".mozc-dictionary-update").exists())

    def test_check_only_does_not_install(self):
        self.run_update(check_only=True)
        self.assert_original()

    def test_validation_failures_leave_every_original_intact(self):
        invalid = [
            ("data/connection.txt", b"2\n0\n0\n0\n"),
            ("data/connection.txt", b"2\n0\n0\n0\n0\n1\n"),
            ("data/connection.txt", b"1\n32768\n"),
            ("data/connection.txt", b"8193\n"),
            ("data/dictionary00.txt", b"\xff\t0\t1\t2\tx\n"),
            ("data/dictionary00.txt", b"x\t2\t1\t2\tx\n"),
            ("data/dictionary00.txt", b"x\t0\t1\t100001\tx\n"),
            ("data/dictionary00.txt", b"x\t0\t1\t2\tx\tUNKNOWN_FLAG\n"),
            ("data/dictionary00.txt", b"x\t0\t1\t2\tx\tSPELLING_CORRECTION\textra\n"),
            ("data/dictionary00.txt", b"x\t0\t1\t2\t\x00\n"),
            ("data/dictionary00.txt", b"x\t0\t1\t2\t\x1b\n"),
            ("data/dictionary00.txt", b"x" * 9000 + b"\n"),
            ("data/dictionary00.txt", b"x" * 1024 + b"\t0\t1\t2\tx\n"),
            ("data/dictionary00.txt", b"x\t0\t1\t2\t" + b"y" * 4096 + b"\n"),
            ("data/dictionary00.txt", b"# no entries\n"),
            ("data/upstream/LICENSE.mozc", b"\xff"),
        ]
        for relative, content in invalid:
            with self.subTest(relative=relative, content=content[:50]):
                self.change_source(relative, content)
                with self.assertRaises(updater.UpdateError):
                    self.run_update()
                self.assert_original()
                self.change_source(relative, self.source_bytes[relative])

    def test_spelling_correction_entries_are_validated_but_excluded(self):
        original = self.source_bytes["data/dictionary00.txt"]
        self.change_source("data/dictionary00.txt", original +
                           "した\t0\t1\t0\tシタ\tSPELLING_CORRECTION\r\n".encode())
        manifest = self.run_update()
        self.assertEqual(manifest["statistics"]["records_before_deduplication"], 10)
        self.assertEqual(manifest["statistics"]["spelling_correction_records_excluded"], 1)

    def test_missing_source_leaves_original(self):
        (self.source / updater.SOURCES["data/dictionary01.txt"]).unlink()
        with self.assertRaises(OSError):
            self.run_update()
        self.assert_original()

    def test_combined_format_limits_are_checked_before_installation(self):
        with mock.patch.object(updater, "MAX_RECORDS", 5):
            with self.assertRaisesRegex(updater.UpdateError, "combined dictionary"):
                self.run_update()
        self.assert_original()
        with mock.patch.object(updater, "MAX_FILE", 200):
            with self.assertRaisesRegex(updater.UpdateError, "compiled dictionary"):
                self.run_update()
        self.assert_original()

    def test_failed_second_install_rolls_back_all_files(self):
        real_replace = os.replace
        def fail_once(src, dst):
            if "/new/data/dictionary01.txt" in str(src):
                raise OSError("simulated storage failure")
            return real_replace(src, dst)
        with mock.patch.object(updater.os, "replace", side_effect=fail_once):
            with self.assertRaisesRegex(OSError, "simulated storage failure"):
                self.run_update()
        self.assert_original()
        self.assertFalse((self.project / ".mozc-dictionary-update").exists())

    def test_interrupt_during_install_rolls_back(self):
        real_replace = os.replace
        def interrupt(src, dst):
            if "/new/data/dictionary01.txt" in str(src):
                raise KeyboardInterrupt
            return real_replace(src, dst)
        with mock.patch.object(updater.os, "replace", side_effect=interrupt):
            with self.assertRaises(KeyboardInterrupt):
                self.run_update()
        self.assert_original()

    def test_interrupt_diagnostic_does_not_claim_recovery_completed(self):
        error = io.StringIO()
        with mock.patch.object(updater, "update", side_effect=KeyboardInterrupt), \
                mock.patch.object(updater.signal, "signal"), contextlib.redirect_stderr(error):
            status = updater.main(["--source-dir", str(self.source),
                                   "--project-root", str(self.project)])
        self.assertEqual(status, 130)
        self.assertIn("rerun before building to recover any incomplete update", error.getvalue())
        self.assertNotIn("was rolled back", error.getvalue())

    def prepared_stage(self):
        stage = self.project / ".mozc-dictionary-update"
        for relative, content in self.old.items():
            backup = stage / "backup" / relative
            backup.parent.mkdir(parents=True, exist_ok=True)
            backup.write_bytes(content)
        updater.write_json(stage / "transaction.json", {
            "state": "prepared", "existed": dict.fromkeys(updater.TARGETS, True)})
        return stage

    def test_interrupted_cleanup_does_not_require_deleted_backups(self):
        stage = self.prepared_stage()
        first = updater.TARGETS[0]
        (self.project / first).write_bytes(b"partly installed")

        def interrupted_cleanup(path):
            (path / "backup" / first).unlink()
            raise KeyboardInterrupt

        with contextlib.redirect_stderr(io.StringIO()), \
                mock.patch.object(updater.shutil, "rmtree", side_effect=interrupted_cleanup):
            with self.assertRaises(KeyboardInterrupt):
                updater.recover_transaction(self.project, stage)
        self.assert_original()
        updater.recover_transaction(self.project, stage)
        self.assert_original()
        self.assertFalse(stage.exists())

    def test_missing_backup_leaves_all_destinations_untouched(self):
        stage = self.prepared_stage()
        (stage / "backup" / updater.TARGETS[-1]).unlink()
        first = self.project / updater.TARGETS[0]
        first.write_bytes(b"partly installed")
        with self.assertRaises(OSError):
            updater.recover_transaction(self.project, stage)
        self.assertEqual(first.read_bytes(), b"partly installed")
        self.assertTrue((stage / "transaction.json").exists())

    def test_restart_recovers_incomplete_install_even_after_interrupted_restore(self):
        stage = self.prepared_stage()
        (stage / "restore.tmp").write_bytes(b"interrupted restore")
        (self.project / "data/dictionary00.txt").write_bytes(b"partly installed")
        with contextlib.redirect_stderr(io.StringIO()):
            updater.recover_transaction(self.project, stage)
        self.assert_original()
        self.assertFalse(stage.exists())

    def test_malformed_journal_is_reported_without_touching_backup(self):
        stage = self.project / ".mozc-dictionary-update"
        backup = stage / "backup" / "keep.txt"
        backup.parent.mkdir(parents=True)
        backup.write_bytes(b"preserve this backup")
        journal = stage / "transaction.json"
        invalid_values = [None, [], 1, "text", {},
                          {"state": "prepared", "existed": None},
                          {"state": "prepared", "existed": 1},
                          {"state": "prepared", "existed": list(updater.TARGETS)},
                          {"state": "prepared", "existed": dict.fromkeys(updater.TARGETS, 1)},
                          {"state": "unknown", "existed": dict.fromkeys(updater.TARGETS, True)}]
        invalid_bytes = [json.dumps(value).encode() for value in invalid_values]
        invalid_bytes.extend([b"", b"{broken", b"\xff", b" " * 16385,
                              b"[" * 3000 + b"]" * 3000])
        for body in invalid_bytes:
            with self.subTest(body=body[:100]):
                journal.write_bytes(body)
                error = io.StringIO()
                with contextlib.redirect_stderr(error), mock.patch.object(updater.signal, "signal"):
                    status = updater.main(["--source-dir", str(self.source),
                                           "--project-root", str(self.project)])
                self.assertEqual(status, 1)
                self.assertIn("invalid update journal; backup directory preserved", error.getvalue())
                self.assertNotIn("Traceback", error.getvalue())
                self.assertEqual(journal.read_bytes(), body)
                self.assertEqual(backup.read_bytes(), b"preserve this backup")
                self.assert_original()

    def test_new_files_are_removed_when_rollback_is_needed(self):
        (self.project / updater.MANIFEST).unlink()
        self.old.pop(updater.MANIFEST)
        real_replace = os.replace
        def interrupt_after_manifest(src, dst):
            if Path(src).name == "transaction.json.new" and \
                    json.loads(Path(src).read_text())["state"] == "committed":
                raise KeyboardInterrupt
            return real_replace(src, dst)
        with mock.patch.object(updater.os, "replace", side_effect=interrupt_after_manifest):
            with self.assertRaises(KeyboardInterrupt):
                self.run_update()
        self.assert_original()
        self.assertFalse((self.project / updater.MANIFEST).exists())

    def test_empty_old_file_can_be_backed_up_and_restored(self):
        relative = "data/upstream/LICENSE.mozc"
        (self.project / relative).write_bytes(b"")
        self.old[relative] = b""
        real_replace = os.replace
        def fail_once(src, dst):
            if "/new/data/dictionary01.txt" in str(src):
                raise OSError("disk failure")
            return real_replace(src, dst)
        with mock.patch.object(updater.os, "replace", side_effect=fail_once):
            with self.assertRaises(OSError):
                self.run_update()
        self.assert_original()

    def test_symlink_destination_is_rejected(self):
        target = self.project / "data/dictionary00.txt"
        target.unlink()
        outside = self.directory / "outside.txt"
        outside.write_text("do not change")
        target.symlink_to(outside)
        with self.assertRaises(updater.UpdateError):
            self.run_update()
        self.assertEqual(outside.read_text(), "do not change")

    def test_source_fifo_is_rejected_without_blocking(self):
        path = self.source / updater.SOURCES["data/dictionary00.txt"]
        path.unlink()
        os.mkfifo(path)
        with self.assertRaises(updater.UpdateError):
            self.run_update()
        self.assert_original()

    def test_second_updater_is_rejected(self):
        with (self.project / ".mozc-dictionary-update.lock").open("w") as lock:
            fcntl.flock(lock, fcntl.LOCK_EX | fcntl.LOCK_NB)
            with self.assertRaisesRegex(updater.UpdateError, "already running"):
                self.run_update()
        self.assert_original()

    def test_remote_files_use_one_resolved_commit(self):
        commit = "a" * 40
        urls = []
        by_upstream = {updater.SOURCES[relative]: body for relative, body in self.source_bytes.items()}
        def network(url, timeout):
            urls.append(url)
            if url == updater.API_ROOT + "/commits/master":
                return Response(json.dumps({"sha": commit}).encode())
            prefix = updater.RAW_ROOT + "/" + commit + "/"
            self.assertTrue(url.startswith(prefix), url)
            body = by_upstream[url[len(prefix):]]
            return Response(body, len(body))
        with mock.patch.object(updater, "request", side_effect=network):
            manifest = self.run_update(source=False)
        self.assertEqual(manifest["source"]["commit"], commit)
        self.assertEqual(len(urls), 14)

    def test_full_commit_does_not_resolve_branch(self):
        with mock.patch.object(updater, "request", side_effect=AssertionError("API not needed")):
            self.assertEqual(updater.resolve_revision("B" * 40, 1), "b" * 40)

    def test_invalid_remote_revision_and_short_download_are_rejected(self):
        with mock.patch.object(updater, "request", return_value=Response(b'{"sha":"master"}')):
            with self.assertRaises(updater.UpdateError):
                updater.resolve_revision("master", 1)
        with mock.patch.object(updater, "request", return_value=Response(b"short", 100)):
            with self.assertRaisesRegex(updater.UpdateError, "incomplete download"):
                updater.fetch_file("data/a", "a", self.directory / "download", None, "a" * 40, 1)

    def test_non_https_and_foreign_redirects_are_rejected(self):
        handler = updater.HttpsOnlyRedirect()
        for url in ("http://raw.githubusercontent.com/google/mozc/file",
                    "https://example.com/file", "file:///etc/passwd"):
            with self.subTest(url=url):
                with self.assertRaises(updater.UpdateError):
                    handler.redirect_request(None, None, 302, "Found", {}, url)


if __name__ == "__main__":
    unittest.main()
