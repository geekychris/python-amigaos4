"""Regression test for PYAOS4-1: no credentials may be committed.

Asserts (without ever printing a secret value) that:
  * tools/s3cli/s3-env-local and s3-env-play are not tracked by git and
    are gitignored, with *.example placeholders shipped instead;
  * amiga/s3 does not hardcode PLAY_ACCESS / PLAY_SECRET constants.

Run:  python3 tests/test_no_committed_s3_creds.py
"""
import os
import re
import subprocess
import unittest

ROOT = os.path.abspath(os.path.join(os.path.dirname(__file__), ".."))
ENV_FILES = ["tools/s3cli/s3-env-local", "tools/s3cli/s3-env-play"]


def git(*args):
    return subprocess.run(["git", *args], cwd=ROOT, capture_output=True,
                          text=True)


class NoCommittedCreds(unittest.TestCase):
    def test_env_files_untracked(self):
        tracked = git("ls-files", "--", *ENV_FILES).stdout.split()
        self.assertEqual(tracked, [], "real env files are tracked: %s" % tracked)

    def test_env_files_gitignored(self):
        for f in ENV_FILES:
            self.assertEqual(git("check-ignore", "-q", f).returncode, 0,
                             "%s is not gitignored" % f)

    def test_examples_shipped(self):
        for f in ENV_FILES:
            self.assertTrue(os.path.exists(os.path.join(ROOT, f + ".example")),
                            "%s.example missing" % f)

    def test_no_hardcoded_creds_in_library(self):
        src = open(os.path.join(ROOT, "amiga_bindings/amiga/s3/__init__.py"),
                   encoding="utf-8").read()
        hits = re.findall(r'^PLAY_(?:ACCESS|SECRET)\s*=\s*["\'][^"\']+["\']',
                          src, re.M)
        self.assertEqual(len(hits), 0,
                         "%d hardcoded PLAY_* credential assignment(s)" % len(hits))


if __name__ == "__main__":
    unittest.main()
