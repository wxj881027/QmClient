#!/usr/bin/env python3
"""删除已并入目标分支的远程分支（GitHub Actions 与本地 dry-run 共用）。

判定标准：分支头提交是目标分支的祖先（GitHub compare 返回 behind/identical）。
默认跳过目标分支、受保护分支、--keep 指定分支和仍被打开 PR 使用的分支。
删除请求失败时不直接断言分支状态，会再次查询远端确认。

用法：
  GH_TOKEN=... python3 qmclient_scripts/cleanup_merged_branches.py --repo owner/name --base master
  GH_TOKEN=... python3 qmclient_scripts/cleanup_merged_branches.py --repo owner/name --base master --dry-run
"""

from __future__ import annotations

import argparse
import json
import os
import sys
import urllib.error
import urllib.parse
import urllib.request
from dataclasses import dataclass, field
from typing import Callable

DEFAULT_API_URL = "https://api.github.com"
PER_PAGE = 100


class ApiError(RuntimeError):
    def __init__(self, status: int, message: str):
        super().__init__(f"GitHub API {status}: {message}")
        self.status = status
        self.message = message


class GitHubApi:
    def __init__(self, repo: str, token: str, api_url: str = DEFAULT_API_URL):
        self.repo = repo
        self.token = token
        self.api_url = api_url.rstrip("/")

    def _request(self, method: str, path: str, *, allow_404: bool = False):
        url = f"{self.api_url}{path}"
        request = urllib.request.Request(
            url,
            method=method,
            headers={
                "Accept": "application/vnd.github+json",
                "Authorization": f"Bearer {self.token}",
                "X-GitHub-Api-Version": "2022-11-28",
                "User-Agent": "qmclient-branch-cleanup",
            },
        )
        try:
            with urllib.request.urlopen(request, timeout=30) as response:
                body = response.read()
                if not body:
                    return None
                return json.loads(body)
        except urllib.error.HTTPError as error:
            if allow_404 and error.code == 404:
                return None
            detail = error.read().decode("utf-8", "replace")[:500]
            raise ApiError(error.code, f"{method} {path}: {detail}") from error
        except urllib.error.URLError as error:
            raise RuntimeError(f"{method} {path}: {error.reason}") from error

    def _get_pages(self, path: str) -> list[dict]:
        separator = "&" if "?" in path else "?"
        page = 1
        items: list[dict] = []
        while True:
            batch = self._request("GET", f"{path}{separator}per_page={PER_PAGE}&page={page}")
            if not batch:
                return items
            items.extend(batch)
            if len(batch) < PER_PAGE:
                return items
            page += 1

    def branches(self) -> list[dict]:
        return self._get_pages(f"/repos/{self.repo}/branches")

    def open_pull_request_heads(self) -> set[str]:
        pulls = self._get_pages(f"/repos/{self.repo}/pulls?state=open")
        return {item["head"]["ref"] for item in pulls if isinstance(item.get("head"), dict)}

    def compare_status(self, base: str, head_sha: str) -> str:
        base_path = urllib.parse.quote(base, safe="")
        payload = self._request("GET", f"/repos/{self.repo}/compare/{base_path}...{head_sha}")
        return payload.get("status", "unknown") if isinstance(payload, dict) else "unknown"

    def delete_branch(self, branch: str) -> None:
        branch_path = urllib.parse.quote(branch, safe="/")
        self._request("DELETE", f"/repos/{self.repo}/git/refs/heads/{branch_path}")

    def branch_exists(self, branch: str) -> bool:
        branch_path = urllib.parse.quote(branch, safe="/")
        return self._request("GET", f"/repos/{self.repo}/branches/{branch_path}", allow_404=True) is not None


@dataclass
class CleanupResult:
    deleted: list[str] = field(default_factory=list)
    would_delete: list[str] = field(default_factory=list)
    skipped: list[str] = field(default_factory=list)
    failures: list[str] = field(default_factory=list)


def cleanup_merged_branches(
    api: GitHubApi,
    base: str,
    keep: set[str] | None = None,
    dry_run: bool = False,
    log: Callable[[str], None] = print,
) -> CleanupResult:
    result = CleanupResult()
    keep_names = {base, *(keep or set())}
    branches = api.branches()
    if not any(branch.get("name") == base for branch in branches):
        raise RuntimeError(f"目标分支不存在或无权读取: {base}")
    open_heads = api.open_pull_request_heads()
    for branch in branches:
        name = branch.get("name", "")
        if not name:
            continue
        if name in keep_names or branch.get("protected") or name in open_heads:
            result.skipped.append(name)
            log(f"[skip] {name}")
            continue
        status = api.compare_status(base, branch["commit"]["sha"])
        if status not in ("behind", "identical"):
            continue
        if dry_run:
            result.would_delete.append(name)
            log(f"[dry-run] 将删除已并入 {base} 的分支: {name}")
            continue
        try:
            api.delete_branch(name)
        except ApiError as error:
            # 删除请求失败不能直接推断远端状态；先核实分支是否仍存在。
            if api.branch_exists(name):
                result.failures.append(f"{name}: {error}")
                log(f"[fail] 删除 {name} 失败且分支仍存在: {error}")
            else:
                result.deleted.append(name)
                log(f"[deleted] {name}（远端已确认不存在）")
            continue
        result.deleted.append(name)
        log(f"[deleted] {name}")
    return result


def main(argv: list[str] | None = None) -> int:
    parser = argparse.ArgumentParser(description="删除已合并到目标分支的远程分支")
    parser.add_argument("--repo", default=os.environ.get("GITHUB_REPOSITORY", ""), help="owner/name，默认读取 GITHUB_REPOSITORY")
    parser.add_argument("--base", default="master", help="目标分支，默认 master")
    parser.add_argument("--keep", action="append", default=[], help="始终保留的分支，可重复指定")
    parser.add_argument("--dry-run", action="store_true", help="只列出将删除的分支，不实际删除")
    parser.add_argument("--api-url", default=DEFAULT_API_URL, help="GitHub API 地址，默认 https://api.github.com")
    parser.add_argument(
        "--token",
        default=os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN") or "",
        help="GitHub token，默认读取 GH_TOKEN/GITHUB_TOKEN",
    )
    args = parser.parse_args(argv)
    if not args.repo:
        parser.error("缺少 --repo 或 GITHUB_REPOSITORY")
    if not args.token:
        parser.error("缺少 --token 或 GH_TOKEN/GITHUB_TOKEN")

    api = GitHubApi(args.repo, args.token, args.api_url)
    try:
        result = cleanup_merged_branches(api, args.base, set(args.keep), args.dry_run)
    except (ApiError, RuntimeError) as error:
        print(f"[error] {error}", file=sys.stderr)
        return 1
    if result.failures:
        for failure in result.failures:
            print(f"[error] {failure}", file=sys.stderr)
        return 1
    if args.dry_run:
        print(f"Dry run: {len(result.would_delete)} branch(es) would be deleted.")
    else:
        print(f"Deleted {len(result.deleted)} branch(es).")
    return 0


if __name__ == "__main__":
    raise SystemExit(main())
