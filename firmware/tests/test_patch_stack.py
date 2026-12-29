"""Bootstrap may resume overlapping changes, never guess at a modified source."""
import subprocess
import tempfile
import unittest
from pathlib import Path
from unittest.mock import patch

from scripts.check_patch_stack import check


class PatchStack(unittest.TestCase):
    def setUp(self):
        tmp = tempfile.TemporaryDirectory()
        self.addCleanup(tmp.cleanup)
        self.root = Path(tmp.name)
        self.repo = self.root / "dep"
        self.repo.mkdir()
        self.source = self.repo / "source.c"
        self.source.write_text("original\n")
        for args in (["init", "-q"], ["add", "source.c"],
                     ["-c", "user.email=test@example.invalid", "-c", "user.name=Test",
                      "-c", "commit.gpgsign=false", "commit", "-qm", "base"]):
            subprocess.run(["git", *args], cwd=self.repo, check=True)
        self.series = []
        for old, new in (("original", "first"), ("first", "second"), ("second", "last")):
            entry = self.root / (new + ".patch")
            entry.write_text(f"--- a/source.c\n+++ b/source.c\n@@ -1 +1 @@\n-{old}\n+{new}\n")
            self.series.append(entry)

    def test_resume_exact_prefix_and_repeat_inside_worktree(self):
        self.source.write_text("second\n")
        with patch.object(tempfile, "tempdir", str(self.repo)):
            check(self.repo, self.series, apply=True)
            check(self.repo, self.series, apply=True)
            check(self.repo, self.series)
        self.assertEqual(self.source.read_text(), "last\n")
        subprocess.run(["git", "diff", "--cached", "--exit-code"], cwd=self.repo, check=True)

    def test_drift_is_never_repaired_implicitly(self):
        for apply in (False, True):
            self.source.write_text("local edit\n")
            with self.assertRaisesRegex(SystemExit, "source.c"):
                check(self.repo, self.series, apply=apply)
            self.assertEqual(self.source.read_text(), "local edit\n")

    def test_check_does_not_install_missing_patches(self):
        with self.assertRaisesRegex(SystemExit, "source.c"):
            check(self.repo, self.series)
        self.assertEqual(self.source.read_text(), "original\n")
        check(self.repo, self.series, apply=True)
        self.assertEqual(self.source.read_text(), "last\n")
