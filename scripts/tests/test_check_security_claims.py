# Copyright 2026 Marcelo Cantos
# SPDX-License-Identifier: Apache-2.0
"""scripts/check-security-claims.py against small trees with one planted failure.

Each negative test starts from a tree in which the gate passes (a claims
file, the four documents with their tags, a Go test, a ProVerif model,
the gate's logs, a git history with a commit that records a red run, the
generated threat model and the ratchet file), breaks one thing, and expects
the gate to fail and to say what. The baseline test shows the unbroken tree
passing, so a gate that always failed, or always passed, cannot satisfy
both. The last test runs the static half of the gate on the real repository.
"""
import importlib.util
import shutil
import subprocess
import sys
import tempfile
import textwrap
import unittest
from pathlib import Path

REPO = Path(__file__).resolve().parents[2]
CHECK = REPO / "scripts" / "check-security-claims.py"

CLAIMS = textwrap.dedent("""\
    version: 1
    claims:
      - id: alpha
        claim: "Alpha holds."
        attacker: "relay"
        attack: "An attack on alpha."
        defence: "The defence of alpha."
        where:
          - file: README.md
            phrase: "Alpha is secure"
        checks:
          - check: "go:.:TestReal"
            red:
              - kind: commit
                commit: "COMMIT"
                quote: "planted defect"
          - check: "proverif:m:L1"
            red:
              - kind: proverif-mutant
                id: "M1"
                lemma: "L1"
        residue: "Nothing."
      - id: beta
        claim: "Beta is conceded."
        concession: true
        attacker: "network"
        attack: "An attack on beta."
        defence: "None."
        where:
          - file: docs/protocol-v2.md
            phrase: "Beta is not protected"
        check: none
        reason: "An absence of protection."
        residue: "Nothing."
    """)

GO_TEST = "package m\n\nimport \"testing\"\n\nfunc TestReal(t *testing.T) {}\nfunc TestOther(t *testing.T) {}\n"

PROVERIF_SH = textwrap.dedent("""\
    lemma_table() {
        cat <<'EOF'
    L1 m true not event(X)
    EOF
    }
    mutant_table() {
        cat <<'EOF'
    M1 m L1 the mutant
    EOF
    }
    """)

GOTEST_LOG = textwrap.dedent("""\
    === RUN   TestReal
    --- PASS: TestReal (0.00s)
    === RUN   TestOther
    --- PASS: TestOther (0.00s)
    PASS
    ok  \texample.com/m\t0.01s
    """)

PROVERIF_LOG = textwrap.dedent("""\
    Base models (ProVerif proverif-2.05):
      ok   L1 (m): true
    Mutants (each target lemma must be false):
      ok   M1 (the mutant): L1 (m) false
    """)

DOCS = {
    "README.md": "# R\n\nAlpha is secure. <!-- claim: alpha -->\n",
    "SECURITY.md": "# S\n",
    "CLAUDE.md": "# C\n",
    "docs/protocol-v2.md": "# P\n\n## 17. Audit\n\nrow\n\n## 18. What v2 does not protect\n\n- Beta is not protected. <!-- claim: beta -->\n\n## 19. Removed\n",
}


def load_module():
    spec = importlib.util.spec_from_file_location("check_security_claims", CHECK)
    mod = importlib.util.module_from_spec(spec)
    spec.loader.exec_module(mod)
    return mod


class Tree:
    """A throwaway repository holding a passing gate."""

    def __init__(self):
        self.dir = tempfile.TemporaryDirectory()
        self.root = Path(self.dir.name)
        git = lambda *a: subprocess.run(["git", "-C", str(self.root), *a], check=True, capture_output=True, text=True)
        git("init", "-q")
        git("config", "user.email", "t@example.com")
        git("config", "user.name", "t")
        self.write("go.mod", "module example.com/m\n")
        self.write("m_test.go", GO_TEST)
        self.write("scripts/formal-proverif.sh", PROVERIF_SH)
        self.write("formal/proverif/m.pv", "query x: bitstring; (* @L1 *)\n")
        for rel, text in DOCS.items():
            self.write(rel, text)
        git("add", "-A")
        git("commit", "-q", "-m", "a planted defect turned the check red\n")
        sha = git("rev-parse", "HEAD").stdout.strip()
        self.write("docs/security-claims.yaml", CLAIMS.replace("COMMIT", sha))
        self.write(".build/bullseye/gotest.log", GOTEST_LOG)
        self.write(".build/bullseye/gotest.status", "ok\n")
        self.write(".build/bullseye/proverif.log", PROVERIF_LOG)
        self.write(".build/bullseye/proverif.status", "ok\n")
        for step in ("interop", "flood", "tamper", "tamper-clients"):
            self.write(".build/bullseye/%s.status" % step, "ok\n")
            self.write(".build/bullseye/%s.log" % step, "")
        r = self.run("--write", "--update-baseline")
        assert r.returncode == 0, r.stdout + r.stderr

    def write(self, rel, text):
        p = self.root / rel
        p.parent.mkdir(parents=True, exist_ok=True)
        p.write_text(text, encoding="utf-8")

    def read(self, rel):
        return (self.root / rel).read_text(encoding="utf-8")

    def edit(self, rel, old, new):
        text = self.read(rel)
        assert old in text, (rel, old)
        self.write(rel, text.replace(old, new))

    def run(self, *args):
        return subprocess.run(
            [sys.executable, "-I", str(CHECK), "--root", str(self.root), *args],
            capture_output=True, text=True)

    def gate(self):
        r = self.run()
        return r.returncode, r.stdout + r.stderr


class GateTest(unittest.TestCase):
    def setUp(self):
        self.t = Tree()
        self.addCleanup(self.t.dir.cleanup)

    def assertFails(self, *needles):
        code, out = self.t.gate()
        self.assertNotEqual(code, 0, "the gate passed:\n" + out)
        for n in needles:
            self.assertIn(n, out)

    def test_unbroken_tree_passes(self):
        code, out = self.t.gate()
        self.assertEqual(code, 0, out)
        self.assertIn("2 claims (1 concessions), 2 checks", out)
        self.assertIn("claims with `check: none`: 1", out)

    # --- the checks themselves

    def test_a_check_naming_a_missing_test_fails(self):
        self.t.edit("docs/security-claims.yaml", "go:.:TestReal", "go:.:TestNoSuchTest")
        self.assertFails("go:.:TestNoSuchTest", "does not exist")

    def test_a_missing_lemma_fails(self):
        self.t.edit("docs/security-claims.yaml", "proverif:m:L1", "proverif:m:L9")
        self.assertFails("proverif:m:L9", "does not exist")

    def test_a_skipped_check_fails(self):
        self.t.edit(".build/bullseye/gotest.log", "--- PASS: TestReal", "--- SKIP: TestReal")
        self.assertFails("alpha: go:.:TestReal", "was skipped")

    def test_a_check_absent_from_the_logs_fails(self):
        self.t.edit("docs/security-claims.yaml", "go:.:TestReal", "go:.:TestOther")
        self.t.edit(".build/bullseye/gotest.log", "--- PASS: TestOther (0.00s)\n", "")
        self.assertFails("go:.:TestOther", "did not run")

    def test_a_skipped_subtest_under_a_passing_parent_fails(self):
        self.t.edit("docs/security-claims.yaml", "go:.:TestReal", "go:.:TestReal/*")
        self.t.edit(".build/bullseye/gotest.log", "--- PASS: TestReal (0.00s)\n",
                    "    --- PASS: TestReal/a (0.00s)\n    --- SKIP: TestReal/b (0.00s)\n--- PASS: TestReal (0.00s)\n")
        self.assertFails("was skipped", "TestReal/b")

    def test_all_subtests_passing_is_green(self):
        self.t.edit("docs/security-claims.yaml", "go:.:TestReal", "go:.:TestReal/*")
        self.t.edit(".build/bullseye/gotest.log", "--- PASS: TestReal (0.00s)\n",
                    "    --- PASS: TestReal/a (0.00s)\n--- PASS: TestReal (0.00s)\n")
        self.assertEqual(self.t.run("--write").returncode, 0)
        code, out = self.t.gate()
        self.assertEqual(code, 0, out)

    def test_a_test_in_another_package_does_not_count(self):
        self.t.edit(".build/bullseye/gotest.log", "ok  \texample.com/m\t", "ok  \texample.com/other\t")
        self.assertFails("did not run")

    def test_a_line_a_test_prints_is_not_a_package_result(self):
        self.t.edit(".build/bullseye/gotest.log", "PASS\nok  ", "FAIL sdk=c skipped (-only)\nPASS\nok  ")
        code, out = self.t.gate()
        self.assertEqual(code, 0, out)

    def test_a_failed_step_fails(self):
        self.t.write(".build/bullseye/gotest.status", "fail\n")
        self.assertFails("step gotest", "status is 'fail'")

    def test_a_missing_log_fails(self):
        (self.t.root / ".build/bullseye/gotest.log").unlink()
        (self.t.root / ".build/bullseye/gotest.status").unlink()
        self.assertFails("step gotest", "no log or status")

    def test_a_skipped_step_fails(self):
        self.t.write(".build/bullseye/gotest.status", "ok-skipped\n")
        self.assertFails("step gotest")

    def test_a_proverif_lemma_with_the_wrong_verdict_fails(self):
        self.t.edit(".build/bullseye/proverif.log", "ok   L1 (m): true", "ok   L1 (m): false")
        self.assertFails("proverif:m:L1", "did not run")

    def test_scoped_run_leaves_other_steps_unevaluated(self):
        for f in (".build/bullseye/gotest.log", ".build/bullseye/gotest.status"):
            (self.t.root / f).unlink()
        r = self.t.run("--steps", "proverif")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)
        self.assertIn("not evaluated in this run", r.stdout)

    def test_static_only_run_needs_no_logs(self):
        shutil.rmtree(self.t.root / ".build")
        r = self.t.run("--steps", "none")
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    # --- red runs

    def test_a_missing_proverif_mutant_run_fails(self):
        self.t.edit(".build/bullseye/proverif.log", "ok   M1 (the mutant): L1 (m) false", "ok   M1 (the mutant): L1 (m) true")
        self.assertFails("mutant M1 did not falsify L1")

    def test_a_mutant_that_does_not_target_the_lemma_fails(self):
        self.t.edit("scripts/formal-proverif.sh", "M1 m L1 the mutant", "M1 m L2 the mutant")
        self.assertFails("has no mutant M1 of model m that targets L1")

    def test_a_commit_that_does_not_record_the_red_run_fails(self):
        self.t.edit("docs/security-claims.yaml", "planted defect\"", "a defect nobody planted\"")
        self.assertFails("does not contain")

    def test_a_commit_that_does_not_exist_fails(self):
        sha = subprocess.run(["git", "-C", str(self.t.root), "rev-parse", "HEAD"], capture_output=True, text=True).stdout.strip()
        self.t.edit("docs/security-claims.yaml", sha, "0" * 40)
        self.assertFails("commit " + "0" * 40)

    def test_a_check_with_no_red_run_is_counted_and_ratcheted(self):
        self.t.edit("docs/security-claims.yaml",
                    "          - kind: proverif-mutant\n            id: \"M1\"\n            lemma: \"L1\"\n",
                    "          - kind: none\n            reason: \"Nothing plants it.\"\n")
        self.assertFails("ratchet red-none: 1 now, 0 in docs/security-claims-baseline.txt")

    def test_a_check_with_no_red_field_fails(self):
        self.t.edit("docs/security-claims.yaml",
                    "        red:\n          - kind: proverif-mutant\n            id: \"M1\"\n            lemma: \"L1\"\n", "")
        self.assertFails("`red` must list a red run")

    # --- tags

    def test_a_tagged_sentence_with_no_entry_fails(self):
        self.t.edit("SECURITY.md", "# S\n", "# S\n\nGamma is secure. <!-- claim: gamma -->\n")
        self.assertFails("SECURITY.md:3", "tag `claim: gamma` has no entry")

    def test_an_entry_whose_tag_is_gone_fails(self):
        self.t.edit("README.md", " <!-- claim: alpha -->", "")
        self.assertFails("alpha: no `<!-- claim: alpha -->` tag in README.md")

    def test_an_entry_whose_phrase_is_not_in_the_tagged_sentence_fails(self):
        self.t.edit("README.md", "Alpha is secure. <!-- claim: alpha -->", "Alpha is secure.\n\nSomething else. <!-- claim: alpha -->")
        self.assertFails("the phrase 'Alpha is secure' is not in the sentence tagged in README.md")

    def test_a_tag_in_a_list_item_is_bounded_by_the_item(self):
        self.t.edit("README.md", "Alpha is secure. <!-- claim: alpha -->",
                    "- Alpha is secure.\n- Other item. <!-- claim: alpha -->")
        self.assertFails("is not in the sentence tagged")

    def test_a_claim_tag_outside_sections_17_and_18_fails(self):
        self.t.edit("docs/protocol-v2.md", "# P\n", "# P\n\nA line. <!-- claim: alpha -->\n")
        self.assertFails("outside sections 17 and 18")

    # --- the threat model and the ratchets

    def test_a_stale_threat_model_fails(self):
        self.t.edit("docs/threat-model.md", "An attack on alpha.", "A different attack.")
        self.assertFails("docs/threat-model.md is stale")

    def test_a_claim_changed_without_regenerating_the_threat_model_fails(self):
        self.t.edit("docs/security-claims.yaml", "The defence of alpha.", "A better defence of alpha.")
        self.assertFails("docs/threat-model.md is stale")

    def test_write_regenerates_the_threat_model(self):
        self.t.edit("docs/security-claims.yaml", "The defence of alpha.", "A better defence of alpha.")
        self.assertEqual(self.t.run("--write").returncode, 0)
        code, out = self.t.gate()
        self.assertEqual(code, 0, out)
        self.assertIn("A better defence of alpha.", self.t.read("docs/threat-model.md"))

    def test_the_threat_model_groups_by_attacker(self):
        text = self.t.read("docs/threat-model.md")
        self.assertLess(text.index("## Attacker: network"), text.index("## Attacker: relay"))
        for needle in ("**Attack:**", "**Defence:**", "**Check:**", "**Residue:**", "(accepted concession, NO CHECK)"):
            self.assertIn(needle, text)

    def test_a_grown_check_none_count_fails(self):
        self.t.edit("docs/security-claims.yaml", "      - file: README.md\n        phrase: \"Alpha is secure\"\n    checks:",
                    "      - file: README.md\n        phrase: \"Alpha is secure\"\n    checks:")
        # Take alpha's checks away: it becomes an unchecked claim.
        text = self.t.read("docs/security-claims.yaml")
        start = text.index("    checks:")
        end = text.index("    residue: \"Nothing.\"", start)
        self.t.write("docs/security-claims.yaml", text[:start] + "    check: none\n    reason: \"Dropped.\"\n" + text[end:])
        self.assertEqual(self.t.run("--write").returncode, 0)
        self.assertFails("ratchet check-none: 2 now, 1 in docs/security-claims-baseline.txt", "NO CHECK  alpha")

    def test_a_shrunk_check_none_count_fails_until_the_baseline_moves(self):
        text = self.t.read("docs/security-claims.yaml")
        text = text.replace("    check: none\n    reason: \"An absence of protection.\"\n",
                            "    checks:\n      - check: \"go:.:TestOther\"\n        red:\n          - kind: none\n            reason: \"x\"\n")
        self.t.write("docs/security-claims.yaml", text)
        self.assertEqual(self.t.run("--write").returncode, 0)
        self.assertFails("ratchet check-none: 0 now, 1 in", "an improvement")
        self.assertEqual(self.t.run("--update-baseline").returncode, 0)
        code, out = self.t.gate()
        self.assertEqual(code, 0, out)

    def test_a_missing_baseline_fails(self):
        (self.t.root / "docs/security-claims-baseline.txt").unlink()
        self.assertFails("docs/security-claims-baseline.txt is missing")

    def test_check_none_entries_are_printed_every_run(self):
        code, out = self.t.gate()
        self.assertIn("NO CHECK  beta: An absence of protection.", out)

    # --- the claims file

    def test_an_unknown_attacker_fails(self):
        self.t.edit("docs/security-claims.yaml", 'attacker: "relay"', 'attacker: "gremlin"')
        self.assertFails("`attacker` must be one of")

    def test_a_claim_with_neither_checks_nor_none_fails(self):
        self.t.edit("docs/security-claims.yaml", "    check: none\n    reason: \"An absence of protection.\"\n", "")
        self.assertFails("needs `checks`, or `check: none` with a `reason`")

    def test_a_duplicate_id_fails(self):
        self.t.edit("docs/security-claims.yaml", "id: beta", "id: alpha")
        self.assertFails("duplicate id")

    def test_a_malformed_claims_file_fails(self):
        self.t.write("docs/security-claims.yaml", "version: 1\nclaims:\n  - id: [a, b]\n")
        self.assertFails("docs/security-claims.yaml")


class YamlSubsetTest(unittest.TestCase):
    @classmethod
    def setUpClass(cls):
        cls.mod = load_module()

    def parse(self, text):
        return self.mod.parse_yaml(textwrap.dedent(text))

    def test_scalars_and_nesting(self):
        got = self.parse("""\
            a: "x: y \\"q\\" \\\\ z"
            b: 'it''s'
            c: plain text
            d: true
            e: []
            f:
              - one
              - key: v
                other: w
              -
                nested: 1
            """)
        self.assertEqual(got["a"], 'x: y "q" \\ z')
        self.assertEqual(got["b"], "it's")
        self.assertEqual(got["c"], "plain text")
        self.assertIs(got["d"], True)
        self.assertEqual(got["e"], [])
        self.assertEqual(got["f"], ["one", {"key": "v", "other": "w"}, {"nested": "1"}])

    def test_check_strings_with_colons_are_scalars(self):
        self.assertEqual(self.parse("- go:.:TestX\n- proverif:session:L1a\n"), ["go:.:TestX", "proverif:session:L1a"])

    def test_block_scalars(self):
        got = self.parse("""\
            folded: >-
              one two
              three

              four
            literal: |-
              a
               b
            after: x
            """)
        self.assertEqual(got["folded"], "one two three\nfour")
        self.assertEqual(got["literal"], "a\n b")
        self.assertEqual(got["after"], "x")

    def test_what_is_not_in_the_subset_is_refused(self):
        for bad in ("a: [1, 2]\n", "a: {b: 1}\n", "a: &x 1\n", "a: b # c\n", "a: 1\na: 2\n", "\ta: 1\n", "a: \"open\n", "a:\n  b: 1\n c: 2\n"):
            with self.assertRaises(self.mod.YamlError, msg=bad):
                self.mod.parse_yaml(bad)

    def test_a_dash_inside_a_value_is_text(self):
        self.assertEqual(self.parse("a: - not a list\n"), {"a": "- not a list"})


class RealRepositoryTest(unittest.TestCase):
    def test_the_static_half_of_the_gate_passes_on_this_repository(self):
        shallow = subprocess.run(["git", "-C", str(REPO), "rev-parse", "--is-shallow-repository"], capture_output=True, text=True)
        if shallow.stdout.strip() != "false":
            self.skipTest("a shallow clone cannot show the commits that record red runs")
        r = subprocess.run([sys.executable, "-I", str(CHECK), "--root", str(REPO), "--steps", "none"], capture_output=True, text=True)
        self.assertEqual(r.returncode, 0, r.stdout + r.stderr)

    def test_every_attacker_the_threat_model_names_is_described(self):
        mod = load_module()
        self.assertTrue(all(isinstance(v, str) and v for v in mod.ATTACKERS.values()))


if __name__ == "__main__":
    unittest.main()
