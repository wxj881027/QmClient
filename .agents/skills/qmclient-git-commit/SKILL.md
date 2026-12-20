---
name: qmclient-git-commit
description: 用户要求 git commit、PR、版本更新或 Release 时使用；维护提交文案与发布边界，不用于普通最终回复。
---

# QmClient Git 与发布

## 操作范围

按用户已授权的步骤执行。“提交”不自动授权推送、开 PR、合并或删除分支；写文案不授权 Git 操作。已授权的步骤无需重复确认。

工作树可包含并行任务：检查 diff，只暂存本次改动。默认一个聚焦提交，只有用户要求或边界清晰时拆分。`QmClient-wt-1` 固定使用 `dev1`，不创建其他分支；提交、推送和 PR 都基于当前工作区分支。受保护分支遵守仓库权限，已授权推送时优先分支/PR，不绕过保护。

## Commit

标题用 `<type>(<scope>): <中文简述>`，例如 `fix(hud): 修复通知栏锚点错误`。常用 type 使用 `feat`、`fix`、`perf`、`refactor`、`docs`、`test`、`chore`、`ci`、`revert`；scope 用短英文模块名；`build`、`style`、`improve` 等其他受支持类型以 `check_commit_msg.py` 的 `KNOWN_TYPES` 为准。

默认带简短 body：说明实际问题、变更行为及必要验证；多类独立改动才按类型分组，不放空组或完整日志。

特殊标题：

- merge 保留 Git 默认 message。
- 上游同步用 `chore(sync): <中文简述>`。
- cherry-pick 沿用类型规范，可保留来源尾注。
- 版本提交用 `chore: bump version to X.Y`，预览版使用 `chore: bump version to X.Y-preview.N`。

提交消息校验入口为 `qmclient_scripts/check_commit_msg.py`；不要为了文案重新定义其规则。

## PR

采用仓库 [.github/pull_request_template.md](../../../.github/pull_request_template.md)，删除不适用的分组、示例检查和占位。模板中的示例命令不扩大验证范围，实际检查由 `qmclient-verification-gate` 决定。

写作前先以 `git log <base>..HEAD` 和 `git diff <base>...HEAD` 确定本 PR 的净改动：

- 只描述当前分支相对 base 真正带来的改动。已经进入 base 的远程/上游提交（包括为合并而拉入的提交）不是本 PR 的内容，不能列成 feat/fix。
- 合并上游后，只有在本地为适配上游而实际改了行为或接口时才写“适配/接入”，不要把上游已有功能写成自己的交付。
- 标题写玩家或维护者能感知的能力与问题，不要用“同步/合并/拉取”这类过程词充当主题。
- 若 base 已包含相关上游实现，可用一句范围说明划清边界，避免 reviewer 误以为本 PR 引入了整块上游功能。

标题与最终 squash commit 风格一致。正文让未读对话的 reviewer 看懂问题、最终行为、验证与真实限制。只勾选已执行项；范围变化后同步重写标题和正文。

开 PR 后不主动查看、轮询或等待 CI；只有用户明确要求时才检查 CI 状态或日志。

并行拆多个 PR 任务时使用 `.agents/skills/qmclient-pr-workflow/SKILL.md` 与 `qmclient_scripts/pr_workflow.py` 创建 Orca 临时 worktree；合并仍需用户授权，PR 优先，本地直接合并到 `master` 只作为明确授权的例外。

## 分支清理

- 合并进 `master` 的远程分支自动删除：GitHub 仓库设置 `delete_branch_on_merge` 负责 PR 合并；`.github/workflows/cleanup-merged-branches.yml` 在 `master` push 后调用 `qmclient_scripts/cleanup_merged_branches.py` 清理直接合并的分支。不要手工列远程分支删除清单；需要预览时用该脚本 `--dry-run`。
- 本工作区已开启 `fetch.prune=true`，`git fetch` 会自动移除远端已删除的跟踪引用；新 clone 执行 `git config --local fetch.prune true`。
- 远端分支状态以 `git ls-remote --heads <remote> refs/heads/<branch>` 为准；`git push --delete` 报错只说明本次删除请求失败，不能据此断言分支此前已删除。

## 版本与 Release

版本格式与通道以 [版本号与发布通道](../../../docs/归档/版本号与发布通道.md) 为唯一规则来源。仅在用户授权时通过 `python qmclient_scripts/bump_version.py --tag <目标 Tag>` 切换基础版本，不手改版本源，不再使用独立开发版本参数；预览批次由发布 CI 按构建序号生成，源码里始终是 `0`，不要手写批次号。纯调查、文档与规则维护不升任何版本。

发布任务再读 [release.md](references/release.md)，通道与说明以现有生成脚本及对应 workflow 为准。版本参数使用本次实际目标，先以 `--dry-run` 核对版本解析（该选项不展示文件 diff），实际更新后检查目标文件差异；发版脚本或生成逻辑变动按风险补验证。

提交前验证由 `qmclient-verification-gate` 统一决定，已完成的相关测试证据可复用。普通最终回复直接说明结果，不套本 skill 的提交结构。
