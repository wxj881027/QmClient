from __future__ import annotations

import contextlib
import io
import sys
import tempfile
import unittest
from pathlib import Path
from types import SimpleNamespace
from unittest import mock


REPO_ROOT = Path(__file__).resolve().parents[2]
sys.path.insert(0, str(REPO_ROOT / "qmclient_scripts"))

import pr_workflow  # noqa: E402


class PrWorkflowTest(unittest.TestCase):
    def test_build_spec_contains_task_and_pr_boundaries(self):
        spec = pr_workflow.build_spec("my-feature", "feat: 示例", "codex/my-feature", "origin/master", "实现示例功能")
        self.assertIn("实现示例功能", spec)
        self.assertIn("codex/my-feature", spec)
        self.assertIn("origin/master", spec)
        self.assertIn("qmclient-verification-gate", spec)
        self.assertIn("git submodule update --init --recursive", spec)
        self.assertIn("不要合并 PR", spec)
        self.assertIn("不要推送 `master`", spec)

    @contextlib.contextmanager
    def _spec_dir(self):
        with tempfile.TemporaryDirectory() as directory:
            old = pr_workflow.SPEC_DIR
            pr_workflow.SPEC_DIR = Path(directory)
            try:
                yield Path(directory)
            finally:
                pr_workflow.SPEC_DIR = old

    def test_dispatch_calls_orca_worktree_create_with_branch_and_agent(self):
        with self._spec_dir():
            fake_run = mock.Mock(
                return_value=SimpleNamespace(
                    returncode=0,
                    stdout='{"result":{"launch":{"outcome":{"handle":"chat:123"}}}}',
                    stderr="",
                )
            )
            with mock.patch.object(pr_workflow.subprocess, "run", fake_run):
                with contextlib.redirect_stdout(io.StringIO()) as stdout:
                    code = pr_workflow.main(
                        [
                            "dispatch",
                            "my-feature",
                            "--title",
                            "feat: 示例",
                            "--task",
                            "实现示例功能",
                            "--orca",
                            "orca-test",
                        ]
                    )
            self.assertEqual(code, 0)
            command = fake_run.call_args.args[0]
            self.assertIn("worktree", command)
            self.assertIn("create", command)
            self.assertIn("codex/my-feature", command)
            self.assertIn("pr-my-feature", command)
            self.assertIn("origin/master", command)
            self.assertIn("omp", command)
            self.assertIn("skip", command)
            self.assertIn("实现示例功能", " ".join(command))
            self.assertTrue((pr_workflow.SPEC_DIR / "my-feature.md").exists())
            self.assertIn("chat:123", stdout.getvalue())

    def test_dispatch_failure_returns_nonzero_and_keeps_spec(self):
        with self._spec_dir():
            fake_run = mock.Mock(return_value=SimpleNamespace(returncode=1, stdout="", stderr="branch exists"))
            with mock.patch.object(pr_workflow.subprocess, "run", fake_run):
                with contextlib.redirect_stderr(io.StringIO()) as stderr:
                    code = pr_workflow.main(
                        ["dispatch", "my-feature", "--task", "实现示例功能", "--orca", "orca-test"]
                    )
            self.assertNotEqual(code, 0)
            self.assertIn("branch exists", stderr.getvalue())
            self.assertTrue((pr_workflow.SPEC_DIR / "my-feature.md").exists())

    def test_dry_run_does_not_call_orca(self):
        with self._spec_dir():
            with mock.patch.object(pr_workflow.subprocess, "run") as fake_run:
                with contextlib.redirect_stdout(io.StringIO()) as stdout:
                    code = pr_workflow.main(
                        ["dispatch", "my-feature", "--task", "实现示例功能", "--orca", "orca-test", "--dry-run"]
                    )
            self.assertEqual(code, 0)
            fake_run.assert_not_called()
            self.assertIn("codex/my-feature", stdout.getvalue())

    def test_invalid_slug_is_rejected_before_orca(self):
        with self._spec_dir():
            with mock.patch.object(pr_workflow.subprocess, "run") as fake_run:
                with contextlib.redirect_stderr(io.StringIO()) as stderr:
                    code = pr_workflow.main(
                        ["dispatch", "Bad_Slug", "--task", "实现示例功能", "--orca", "orca-test"]
                    )
            self.assertEqual(code, 2)
            fake_run.assert_not_called()
            self.assertIn("slug", stderr.getvalue())


if __name__ == "__main__":
    unittest.main()
