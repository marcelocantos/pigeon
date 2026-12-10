# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""scripts/check-test-targets.py against trees with a planted uncalled target.

Each negative test builds a small tree (a Makefile, workflows, scripts, an
exclusions file) in which one target that runs tests is called by no gate,
and expects the check to fail and to name that target; the matching
positive test shows the same tree passing once the target is called or
excluded with a reason. A check that always passed, or always failed,
cannot satisfy both. The last tests run the check on the real repository,
and on a copy of it with a test target planted.
"""
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CHECK = REPO / "scripts" / "check-test-targets.py"

MAKEFILE = textwrap.dedent("""\
    .PHONY: bullseye test-a test-b

    bullseye: test-a
    \t@echo gate

    test-a:
    \tgo test ./...

    test-b:
    \tgo test ./other/...
    """)

CI_BODY = "jobs:\n  t:\n    steps:\n      - run: {run}\n"


class Tree:
    """A throwaway repository root."""

    def __init__(self, makefile=MAKEFILE, ci="echo nothing", exclusions=None, scripts=None):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name)
        (self.root / "Makefile").write_text(makefile)
        wf = self.root / ".github" / "workflows"
        wf.mkdir(parents=True)
        (wf / "ci.yml").write_text(CI_BODY.format(run=ci))
        (self.root / "scripts").mkdir()
        for name, body in (scripts or {}).items():
            (self.root / "scripts" / name).write_text(body)
        if exclusions is not None:
            (self.root / "scripts" / "test-target-exclusions.txt").write_text(exclusions)

    def run(self, *args):
        return subprocess.run(
            [sys.executable, "-I", str(CHECK), "--root", str(self.root), *args],
            capture_output=True, text=True)

    def close(self):
        self.dir.cleanup()


class CheckTestTargets(unittest.TestCase):
    def tree(self, **kw):
        t = Tree(**kw)
        self.addCleanup(t.close)
        return t

    def test_an_uncalled_test_target_fails_and_is_named(self):
        r = self.tree().run()
        self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
        self.assertIn("`make test-b` runs tests", r.stderr)
        self.assertNotIn("`make test-a`", r.stderr)

    def test_a_ci_make_call_counts(self):
        r = self.tree(ci="make test-b").run()
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_a_ci_script_calling_make_counts(self):
        t = self.tree(ci="bash scripts/ci-b.sh", scripts={"ci-b.sh": "#!/bin/bash\nmake test-b\n"})
        self.assertEqual(t.run().returncode, 0, t.run().stderr)

    def test_a_script_called_by_a_script_called_by_ci_counts(self):
        t = self.tree(ci="bash scripts/outer.sh", scripts={
            "outer.sh": "bash scripts/inner.sh\n", "inner.sh": "make -s test-b\n"})
        self.assertEqual(t.run().returncode, 0, t.run().stderr)

    def test_a_make_call_in_a_comment_does_not_count(self):
        t = self.tree(ci="bash scripts/ci-b.sh", scripts={"ci-b.sh": "# make test-b\necho hi\n"})
        r = t.run()
        self.assertEqual(r.returncode, 1)
        self.assertIn("`make test-b` runs tests", r.stderr)

    def test_an_exclusion_with_a_reason_passes(self):
        r = self.tree(exclusions="test-b | developer-run; slow and needs a device\n").run()
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_an_exclusion_without_a_reason_fails(self):
        for entry in ("test-b\n", "test-b |\n", "test-b | no\n"):
            with self.subTest(entry=entry):
                r = self.tree(exclusions=entry).run()
                self.assertEqual(r.returncode, 1)
                self.assertIn("want `target | reason`", r.stderr)

    def test_a_stale_exclusion_fails(self):
        for entry, why in (
            ("gone | the target was deleted long ago\n", "is not a Makefile target"),
            ("bullseye-note | never ran any test at all\n", "is not a Makefile target"),
            ("test-a | claims it is not run, but bullseye runs it\n", "is called now"),
        ):
            with self.subTest(entry=entry):
                r = self.tree(ci="make test-b", exclusions=entry).run()
                self.assertEqual(r.returncode, 1, r.stderr)
                self.assertIn(why, r.stderr)

    def test_an_exclusion_of_a_target_that_runs_no_test_fails(self):
        mk = MAKEFILE + "\nlint:\n\tgofmt -l .\n"
        r = self.tree(makefile=mk, ci="make test-b", exclusions="lint | not a test, so not excludable\n").run()
        self.assertEqual(r.returncode, 1)
        self.assertIn("does not run tests", r.stderr)

    def test_make_of_an_uncalled_test_target_is_a_test_target(self):
        mk = MAKEFILE + "\nwrap:\n\t$(MAKE) --no-print-directory test-b\n"
        r = self.tree(makefile=mk).run()
        self.assertEqual(r.returncode, 1)
        self.assertIn("`make wrap` runs tests (calls test-b)", r.stderr)
        self.assertIn("`make test-b` runs tests", r.stderr)

    def test_a_prerequisite_on_a_test_target_is_a_test_target(self):
        mk = MAKEFILE + "\nall-tests: test-b\n"
        r = self.tree(makefile=mk).run()
        self.assertEqual(r.returncode, 1)
        self.assertIn("`make all-tests` runs tests (calls test-b)", r.stderr)

    def test_a_target_the_gate_reaches_through_make_or_prerequisites(self):
        mk = textwrap.dedent("""\
            bullseye: prep
            \t( $(MAKE) -s inner ) &
            prep: test-pre
            inner:
            \t$(MAKE) --no-print-directory leaf
            leaf:
            \tswift test
            test-pre:
            \tnpm test
            """)
        r = self.tree(makefile=mk).run()
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_every_kind_of_test_runner_is_recognised(self):
        runners = {
            "go": "go test ./...",
            "swift": "swift test",
            "gradle": "JAVA_HOME=x android/gradlew -p android :pigeon:test --no-daemon",
            "npm": "cd web && npm test",
            "npm-run": "cd web && npm run test:e2e",
            "cbin": "ASAN_OPTIONS=x ./c/test/test_thing",
            "pytests": "python3 -I scripts/tests/test_x.py",
        }
        for name, cmd in runners.items():
            with self.subTest(runner=name):
                mk = f"bullseye:\n\t@true\nrun-{name}:\n\t{cmd}\n"
                r = self.tree(makefile=mk).run()
                self.assertEqual(r.returncode, 1, r.stdout + r.stderr)
                self.assertIn(f"`make run-{name}` runs tests", r.stderr)

    def test_a_continued_recipe_line_is_one_command(self):
        mk = "bullseye:\n\t@true\nrun-g:\n\tJAVA_HOME=x android/gradlew -p android \\\n\t\t:pigeon:test\n"
        r = self.tree(makefile=mk).run()
        self.assertEqual(r.returncode, 1)
        self.assertIn("`make run-g` runs tests", r.stderr)

    def test_a_target_that_builds_but_runs_nothing_is_not_flagged(self):
        mk = "bullseye:\n\t@true\nbuild:\n\tgo build ./...\n\tclang -o c/test/x c/test/x.c\n"
        r = self.tree(makefile=mk).run()
        self.assertEqual(r.returncode, 0, r.stderr)

    def test_a_makefile_without_the_gate_fails(self):
        r = self.tree(makefile="test-b:\n\tgo test ./...\n").run()
        self.assertEqual(r.returncode, 1)
        self.assertIn("has no bullseye target", r.stderr)


class RealRepository(unittest.TestCase):
    def test_the_repository_passes(self):
        r = subprocess.run([sys.executable, "-I", str(CHECK)], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stderr)

    def copy_of_repo(self):
        d = tempfile.TemporaryDirectory()
        self.addCleanup(d.cleanup)
        root = Path(d.name)
        shutil.copy(REPO / "Makefile", root / "Makefile")
        shutil.copytree(REPO / ".github" / "workflows", root / ".github" / "workflows")
        (root / "scripts").mkdir()
        for f in (REPO / "scripts").iterdir():
            if f.is_file():
                shutil.copy(f, root / "scripts" / f.name)
        return root

    def run_in(self, root):
        return subprocess.run([sys.executable, "-I", str(CHECK), "--root", str(root)],
                              capture_output=True, text=True)

    def test_a_planted_uncalled_target_in_the_real_makefile_fails(self):
        root = self.copy_of_repo()
        with open(root / "Makefile", "a") as f:
            f.write("\ntest-planted:\n\tgo test ./planted/...\n")
        r = self.run_in(root)
        self.assertEqual(r.returncode, 1)
        self.assertIn("`make test-planted` runs tests", r.stderr)

    def test_dropping_the_seam_tests_from_the_gate_fails(self):
        # The real defect this check exists for: a test target nothing calls.
        root = self.copy_of_repo()
        mk = (root / "Makefile").read_text()
        self.assertIn("$(MAKE) test-c-ngtcp2-seam", mk)
        (root / "Makefile").write_text(mk.replace("$(MAKE) test-c-ngtcp2-seam", "true"))
        wf = root / ".github" / "workflows" / "ci.yml"
        wf.write_text(wf.read_text().replace("run: make test-c-ngtcp2-seam", "run: true"))
        r = self.run_in(root)
        self.assertEqual(r.returncode, 1)
        self.assertIn("`make test-c-ngtcp2-seam` runs tests", r.stderr)

    def test_removing_an_exclusion_from_the_real_list_fails(self):
        root = self.copy_of_repo()
        path = root / "scripts" / "test-target-exclusions.txt"
        lines = [l for l in path.read_text().splitlines() if not l.startswith("bench |")]
        path.write_text("\n".join(lines) + "\n")
        r = self.run_in(root)
        self.assertEqual(r.returncode, 1)
        self.assertIn("`make bench` runs tests", r.stderr)


if __name__ == "__main__":
    unittest.main()
