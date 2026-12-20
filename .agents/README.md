# 项目 Agent Skills

项目级入口为 `.agents/skills/<name>/SKILL.md`，供本地 agent 工具共用。入口按操作职责组织；合并时同步迁移参考、agent 描述和任务路由，避免为同一操作保留多个规则来源。

`AGENTS.md` 管全局授权、项目边界和任务路由；skill 管一项操作；`references/` 放按需命令或检查参考。功能设计、方案和实施安排放 `docs/规格/`；历史调研、修复记录和被替代的方案放 `docs/归档/`。新增说明文档的日期命名、复用与归档遵循 `docs/AGENTS.md`，正文按实际内容组织，不套用 skill 模板，也不再创建工具或插件专属的文档目录。

测试的完整规则（层级定义、编写与保留、源码合同边界、覆盖要求）由 `src/test/AGENTS.md` 的「测试规则」一节维护；根 `AGENTS.md` 只负责任务路由，不重复测试规则。`src/test/benchmark/AGENTS.md` 路由到 verification skill 的性能参考。目录规则继承上述入口，不另设验证、授权或性能证据标准。README 只提供导航，不承担必须读取的规则入口。

## 本地机器偏好

机器路径、主工作树分支、构建目录与资源预算配置在 Git 忽略的 `machine.local.json`；从 [machine.example.json](machine.example.json) 复制后按机器修改，不提交、不推送、不写入版本化报告。该文件不被 Git 跟踪，每个工作树各有一份；修改构建目录、并行预算或分支名时两份同步。

当前流程只使用主工作树和 `QmClient-wt-1` 两个独立区域。主工作树使用 `integration_branch`，`QmClient-wt-1` 固定使用普通分支 `dev1`，不使用 detached HEAD，也不创建其他分支。启动时只核对当前目录、当前分支、HEAD 和本地构建预算；不读取或继承另一个工作区的交接状态，也不要求两边提交同步。`QmClient-wt-1` 可随时从远程 `master` 重建。

读取后校验：`schema_version` 受支持；`primary_worktree` 指向实际登记的主工作树；`secondary_worktree` 与主工作树路径不同，存在时属于同一仓库；`secondary_branch` 为 `dev1`；当前目录是两者之一；`build_directory` 为不含 `..` 的工作树内相对目录；烟测模式为 `windowed`；最小化字段为布尔值；构建资源为正整数，单次 job 数与最大并行 job 总数均不超过预算。配置无效时说明具体问题，不据此切换分支或操作其他目录。

配置只作为数据读取，不执行其中内容，不自动创建、切换、重置或删除 Worktree，也不扩大任务授权。机器路径和构建预算不写入版本化报告。

## 维护原则

- 每条规则只有一个维护位置，其他入口引用即可；引用不表示必须加载全部关联文件。
- description 说明触发任务，正文保留项目特有步骤、约束和完成条件，省略通用编程训诫。
- 参考文件不重新定义授权、验证或输出格式；分别遵循根 `AGENTS.md`、`docs/AGENTS.md` 及相关 skill。
- 可机械判断的约束优先复用现有脚本；不为了缩短文档改变脚本门禁。
- 修改后核对入口、相对链接、规则一致性和代表任务的执行路径；不要把文本行数当实际 token 节省。

## 职责

| Skill | 维护内容 |
| --- | --- |
| `qmclient-cpp-conventions` | DDNet C++ 风格、共享 UI 职责与专项实现风险 |
| `qmclient-verification-gate` | 风险分层、构建测试、Google Benchmark、gate 和证据复用 |
| `qmclient-git-commit` | commit/PR 文案、开发/正式版本和发布操作 |
| `qmclient-pr-workflow` | 并行 PR 派发、Orca 临时 worktree、审阅合并与清理 |
| `qmclient-code-review` | 缺陷证据、严重度、边界审查与按需深度质量审计 |
| `qmclient-i18n-workflow` | 翻译维护源、生成链、草稿质量、覆盖及按需迁移/漂移审计；不在每个任务默认运行，需用户确认后才同步 |

深度质量材料归入 `qmclient-code-review/references/`，原 `audit-qmclient-quality` 不再作为独立 skill；翻译审计归入 `qmclient-i18n-workflow/references/audit.md`，原 `qmclient-i18n-audit` 不再作为独立 skill。历史任务文档中的旧名称只作当时的记录，不重新定义当前入口。

C++ 专项仍在 `references/advanced/`，仅触发相关风险时读取；两份旧性能参考合并为 `performance-workflow.md`，构建、过滤运行和性能证据统一由 verification skill 的 `references/performance.md` 维护。Google Benchmark 是代码性能验证的优先入口，`qmclient_scripts/perf/` 保留为真实客户端日志的离线诊断工具，常规验证不要求 HTML 报表。
