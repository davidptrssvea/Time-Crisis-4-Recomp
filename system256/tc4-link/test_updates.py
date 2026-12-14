"""Offline patch tests. No network, installation or game data is needed."""
import io
import os
import tempfile
import zipfile
from pathlib import Path
from unittest import TestCase, main
from unittest.mock import Mock, patch
import updates


def fixture(version, extra=None):
    data = io.BytesIO()
    with zipfile.ZipFile(data, "w") as archive:
        for name in updates.FILES:
            value = b"pass\n" if name.endswith(".py") else b"MZtest"
            if name.endswith(".txt"):
                value = (version + "\n").encode()
            archive.writestr(name, value)
        archive.writestr("UPDATE.txt", "Example")
        if extra:
            archive.writestr(extra, "unexpected")
    return data.getvalue()


class UpdateStatusTests(TestCase):
    def test_check_result(self):
        bar = updates.UpdateBar.__new__(updates.UpdateBar)
        bar.button = Mock()
        bar.marker = Mock()
        bar.results = updates.queue.Queue()
        bar.installing = False
        for offer, error, expected in (
                (None, None, "Up to date   /   Check again"),
                (None, "Offline", "Check for updates"),
                ("0.1.2", None, "Update available   /   v0.1.2")):
            bar.results.put((offer, error))
            bar.finish(False)
            args = bar.button.configure.call_args.kwargs
            self.assertEqual(args["text"], expected)
            self.assertEqual(args["state"], "normal")
        bar.marker.touch.assert_called_once()


class PatchTests(TestCase):
    def setUp(self):
        directory = tempfile.TemporaryDirectory()
        self.addCleanup(directory.cleanup)
        self.home = Path(directory.name)
        self.version = self.home / updates.FILES[-1]
        self.version.parent.mkdir(parents=True)
        for name in (*updates.FILES, "system256/link-controls.ini", "disk.chd"):
            (self.home / name).write_bytes(b"untouched")
        self.version.write_bytes(b"0.1.9\n")

    def test_patch(self):
        updates.apply(self.home, "0.1.10", fixture("0.1.10"))
        self.assertEqual(self.version.read_bytes(), b"0.1.10\n")
        for name in ("system256/link-controls.ini", "disk.chd"):
            self.assertEqual((self.home / name).read_bytes(), b"untouched")
        self.assertFalse(list(self.home.glob(".tc4-patch-*")))

    def test_bad_release(self):
        for version, archive in (("0.1.9", fixture("0.1.9")), ("0.1.8", fixture("0.1.8")),
                                 ("0.1.10", fixture("0.1.11")), ("1.0.0", fixture("1.0.0", "../escape")),
                                 ("1.0.0", fixture("1.0.0", "disk.chd")), ("1.0.0", b"broken")):
            with self.assertRaises((ValueError, zipfile.BadZipFile)):
                updates.apply(self.home, version, archive)
            self.assertUnchanged()

    def assertUnchanged(self):
        self.assertEqual(self.version.read_bytes(), b"0.1.9\n")
        for name in updates.FILES[:-1]:
            self.assertEqual((self.home / name).read_bytes(), b"untouched")
        self.assertFalse(list(self.home.glob(".tc4-patch-*")))

    def test_rollback(self):
        replace = os.replace

        def locked(src, dst):
            if dst == self.version:
                raise PermissionError("locked")
            return replace(src, dst)

        with patch.object(os, "replace", locked), self.assertRaises(PermissionError):
            updates.apply(self.home, "1.0.0", fixture("1.0.0"))
        self.assertUnchanged()


if __name__ == "__main__":
    main()
