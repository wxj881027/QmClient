---
name: qmclient-pr-workflow
description: 派发和跟进 QmClient 并行 PR 任务（Orca 临时 worktree）；用户要求“派发 PR 任务”、并列开多个 PR、查看/合并 PR 或清理临时 worktree 时使用。
---

# QmClient 并行 PR 工作流

## 日常入口

在 QmClient 主工作区或任意 Orca chat 中，用一条命令派发一个独立 PR 任务：

```bash
python qmclient_scripts/pr_workflow.py dispatch <slug> \
  --title "<PR 标题>" --task-file tmp/<task>.md
```

也可以由 agent 执行同样的命令（任务说明可放 `--task`）。脚本会：

- 通过 `orca worktree create` 创建临时工作树 `pr-<slug>`；
- 创建分支 `codex/<slug>`，基线 `origin/master`；
- 以 `--setup skip` 跳过 Orca 当前仓库的 setup hook（它配置的是不适用的 `pnpm install`），由任务说明负责必要时初始化子模块；
- 启动指定 agent（默认 `omp`）并注入标准任务说明；
- 把任务说明落盘到 `tmp/pr-tasks/<slug>.md`，便于审阅和重试。

脚本只授权 agent **提交、推送当前分支、创建 PR**；不授权合并 PR、推送 `master` 或修改其他分支。

## 任务执行者约束

- 只处理任务说明里的内容；按根 `AGENTS.md` 和命中的 skills 实现、验证。
- 新 worktree 若子模块为空，执行 `git submodule update --init --recursive`。
- 按 `qmclient-verification-gate` 做最小充分验证，不因并行任务改动其他工作区。
- 提交信息用 `qmclient_scripts/check_commit_msg.py` 校验；PR 文案按 `.github/pull_request_template.md`。
- 完成后报告 PR URL、分支、工作树名、验证命令与结果、剩余风险。

## 审阅、合并与清理

- 查看进行中工作树：`orca worktree list` / `orca worktree ps`。
- 查看打开 PR：`gh pr list --repo wxj881027/QmClient --state open`。
- PR 优先；本地直接合并到 `master` 仅当用户明确授权时作为例外，不绕过保护。
- 合并用 GitHub PR 流程（用户或显式授权后执行 `gh pr merge <n> --merge`）；不自动轮询 CI，除非用户明确要求。
- PR 合并后 GitHub `delete_branch_on_merge` 自动删远端头分支；`.github/workflows/cleanup-merged-branches.yml` 兜底处理直接合并的分支。
- 回收临时工作树：`orca worktree rm --worktree name:pr-<slug> --delete-branch --json`。`--delete-branch` 只在能证明分支已并入 base 时删除；`--force` 仅用于明确丢弃未提交内容。
- 派发器只创建临时 worktree 并启动 agent，**不会自动回收**；需要手动 `orca worktree rm`，或在 Orca 设置中配置 workspace cleanup rules（可用 `orca workspace cleanup preview --json` 预览）。

## 资源控制与 bot 边界

- 本机最多并行 2 条重型 C++ 构建，遵循 `.agents/machine.local.json` 的 `max_concurrent_heavy_builds` 和 `total_build_job_budget`；纯文档任务不受此限。
- `fetch.prune=true` 只是主工作树 `.git/config` 的本地配置，不会随提交到远端或自动出现在其他 clone；新 clone/执行环境需要重新设置。同一仓库 linked worktree 通常共享配置，但不要依赖，派发后按需确认。
- 本地派发不需要 Orca bot 或 merge bot：当前入口就是 Orca chat/终端 + `pr_workflow.py`；合并仍走 GitHub PR。
- 只有需要从 Slack/飞书/GitHub issue 事件触发、或定时自动运行时，才需要创建 Orca bot + automation；这需要额外授权和连接器登录，当前仓库未配置 bot。
