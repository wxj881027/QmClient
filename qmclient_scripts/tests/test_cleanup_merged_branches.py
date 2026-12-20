from __future__ import annotations

import http.server
import json
import subprocess
import sys
import threading
import unittest
import urllib.parse
from pathlib import Path


REPO_ROOT = Path(__file__).resolve().parents[2]
SCRIPT = REPO_ROOT / "qmclient_scripts/cleanup_merged_branches.py"
sys.path.insert(0, str(REPO_ROOT / "qmclient_scripts"))

from cleanup_merged_branches import ApiError, cleanup_merged_branches  # noqa: E402


class FakeGitHubHandler(http.server.BaseHTTPRequestHandler):
    def _send_json(self, status, payload=None):
        body = b"" if payload is None else json.dumps(payload).encode("utf-8")
        self.send_response(status)
        if payload is not None:
            self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        if body:
            self.wfile.write(body)

    def do_GET(self):
        state = self.server.state
        if self.headers.get("Authorization") != "Bearer test-token":
            self._send_json(401, {"message": "Unauthorized"})
            return
        path = urllib.parse.urlparse(self.path).path
        prefix = "/repos/owner/repo"
        if path == prefix + "/branches":
            self._send_json(200, state["branches"])
        elif path == prefix + "/pulls":
            self._send_json(200, [])
        elif path.startswith(prefix + "/compare/master..."):
            sha = path.rsplit("...", 1)[1]
            self._send_json(200, {"status": state["statuses"].get(sha, "ahead")})
        elif path.startswith(prefix + "/branches/"):
            name = path.rsplit("/", 1)[1]
            if name in state["branch_names"]:
                self._send_json(200, {"name": name})
            else:
                self._send_json(404, {"message": "Branch not found"})
        else:
            self._send_json(404, {"message": "Not Found"})

    def do_DELETE(self):
        state = self.server.state
        if self.headers.get("Authorization") != "Bearer test-token":
            self._send_json(401, {"message": "Unauthorized"})
            return
        path = urllib.parse.urlparse(self.path).path
        prefix = "/repos/owner/repo/git/refs/heads/"
        if not path.startswith(prefix):
            self._send_json(404, {"message": "Not Found"})
            return
        name = path[len(prefix):]
        if state["delete_missing_after"]:
            state["branch_names"].discard(name)
            self._send_json(404, {"message": "Reference does not exist"})
        elif state["delete_failure"]:
            self._send_json(422, {"message": state["delete_failure"]})
        else:
            state["branch_names"].discard(name)
            self._send_json(204)

    def log_message(self, *_args):
        pass


class FakeGitHubServer:
    def __init__(self, branches, statuses, delete_failure=None, delete_missing_after=False):
        self.state = {
            "branches": branches,
            "branch_names": {item["name"] for item in branches},
            "statuses": statuses,
            "delete_failure": delete_failure,
            "delete_missing_after": delete_missing_after,
        }
        self.httpd = http.server.ThreadingHTTPServer(("127.0.0.1", 0), FakeGitHubHandler)
        self.httpd.state = self.state
        self.thread = threading.Thread(target=self.httpd.serve_forever, daemon=True)
        self.thread.start()

    @property
    def url(self):
        host, port = self.httpd.server_address
        return f"http://{host}:{port}"

    def close(self):
        self.httpd.shutdown()
        self.httpd.server_close()
        self.thread.join(timeout=5)


class FakeApi:
    def __init__(self, branches, statuses, open_heads=()):
        self._branches = branches
        self._statuses = statuses
        self._open_heads = set(open_heads)
        self.deleted: list[str] = []
        self.failed_deletes: dict[str, Exception] = {}
        self.exists_after_delete: dict[str, bool] = {}
        self.existence_checks: list[str] = []

    def branches(self):
        return self._branches

    def open_pull_request_heads(self):
        return self._open_heads

    def compare_status(self, base, head_sha):
        return self._statuses[head_sha]

    def delete_branch(self, branch):
        if branch in self.failed_deletes:
            raise self.failed_deletes[branch]
        self.deleted.append(branch)

    def branch_exists(self, branch):
        self.existence_checks.append(branch)
        return self.exists_after_delete.get(branch, True)


def branch(name, sha, protected=False):
    return {"name": name, "protected": protected, "commit": {"sha": sha}}


class CleanupMergedBranchesTest(unittest.TestCase):
    def test_only_deletes_merged_branches_and_respects_safety_skips(self):
        api = FakeApi(
            branches=[
                branch("master", "m"),
                branch("merged", "a"),
                branch("identical", "b"),
                branch("unmerged", "c"),
                branch("protected", "d", protected=True),
                branch("serverlist-snapshot", "e"),
                branch("open-pr", "f"),
            ],
            statuses={
                "a": "behind",
                "b": "identical",
                "c": "ahead",
                "d": "behind",
                "e": "behind",
                "f": "behind",
            },
            open_heads={"open-pr"},
        )
        result = cleanup_merged_branches(api, "master", {"serverlist-snapshot"}, log=lambda _: None)
        self.assertEqual(api.deleted, ["merged", "identical"])
        self.assertEqual(result.deleted, ["merged", "identical"])
        self.assertEqual(result.failures, [])
        self.assertNotIn("master", api.deleted)
        self.assertNotIn("unmerged", api.deleted)
        self.assertNotIn("protected", api.deleted)
        self.assertNotIn("serverlist-snapshot", api.deleted)
        self.assertNotIn("open-pr", api.deleted)

    def test_delete_failure_verifies_missing_branch_before_treating_as_deleted(self):
        api = FakeApi(
            branches=[branch("master", "m"), branch("already-gone", "a")],
            statuses={"a": "behind"},
        )
        api.failed_deletes["already-gone"] = ApiError(422, "Reference does not exist")
        api.exists_after_delete["already-gone"] = False
        logs: list[str] = []
        result = cleanup_merged_branches(api, "master", log=logs.append)
        self.assertEqual(api.existence_checks, ["already-gone"])
        self.assertEqual(result.deleted, ["already-gone"])
        self.assertEqual(result.failures, [])
        self.assertTrue(any("远端已确认不存在" in line for line in logs))

    def test_delete_failure_keeps_failure_when_branch_still_exists(self):
        api = FakeApi(
            branches=[branch("master", "m"), branch("still-there", "a")],
            statuses={"a": "behind"},
        )
        api.failed_deletes["still-there"] = ApiError(422, "Protected branch")
        api.exists_after_delete["still-there"] = True
        result = cleanup_merged_branches(api, "master", log=lambda _: None)
        self.assertEqual(api.existence_checks, ["still-there"])
        self.assertEqual(result.deleted, [])
        self.assertEqual(len(result.failures), 1)
        self.assertIn("still-there", result.failures[0])

    def test_missing_base_branch_fails_without_deleting(self):
        api = FakeApi(branches=[branch("other", "a")], statuses={"a": "behind"})
        with self.assertRaises(RuntimeError):
            cleanup_merged_branches(api, "master", log=lambda _: None)
        self.assertEqual(api.deleted, [])

    def _run_cli(self, server):
        return subprocess.run(
            [
                sys.executable,
                str(SCRIPT),
                "--repo",
                "owner/repo",
                "--base",
                "master",
                "--api-url",
                server.url,
                "--token",
                "test-token",
            ],
            capture_output=True,
            text=True,
            encoding="utf-8",
            timeout=30,
        )

    def test_cli_deletes_merged_dyl_dev_over_http(self):
        # 复现历史场景：dyl_dev 已快进/并入 master 后，由工作流残留路径自动删除。
        server = FakeGitHubServer(
            [branch("master", "m"), branch("dyl_dev", "d"), branch("feature", "u")],
            {"d": "behind", "u": "ahead"},
        )
        self.addCleanup(server.close)
        process = self._run_cli(server)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(server.state["branch_names"], {"master", "feature"})
        self.assertIn("[deleted] dyl_dev", process.stdout)

    def test_cli_verifies_absent_after_delete_ref_error(self):
        # 复现历史场景：删除请求报错时不能直接断言已删除，必须先查远端确认。
        server = FakeGitHubServer(
            [branch("master", "m"), branch("dyl_dev", "d")],
            {"d": "behind"},
            delete_missing_after=True,
        )
        self.addCleanup(server.close)
        process = self._run_cli(server)
        self.assertEqual(process.returncode, 0, process.stderr)
        self.assertEqual(server.state["branch_names"], {"master"})
        self.assertIn("远端已确认不存在", process.stdout)

    def test_cli_fails_when_delete_request_fails_and_branch_still_exists(self):
        server = FakeGitHubServer(
            [branch("master", "m"), branch("dyl_dev", "d")],
            {"d": "behind"},
            delete_failure="Reference is protected",
        )
        self.addCleanup(server.close)
        process = self._run_cli(server)
        self.assertNotEqual(process.returncode, 0)
        self.assertIn("dyl_dev", server.state["branch_names"])
        self.assertIn("dyl_dev", process.stderr)

    def test_workflow_runs_automatically_on_master_push(self):
        workflow = (REPO_ROOT / ".github/workflows/cleanup-merged-branches.yml").read_text(encoding="utf-8")
        self.assertIn("  push:\n    branches: [master]", workflow)
        self.assertIn("contents: write", workflow)
        self.assertIn("pull-requests: read", workflow)
        self.assertIn("--keep serverlist-snapshot", workflow)
        self.assertIn("cleanup_merged_branches.py", workflow)


if __name__ == "__main__":
    unittest.main()
