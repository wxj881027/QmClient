# RenderDoc 抓帧参考

## 安装与 layer 注册（Windows）

```text
scoop install renderdoc
renderdoccmd vulkanlayer --explain
renderdoccmd vulkanlayer --register --system   # 需要管理员；--user 在本机版本不可用
```

注册成功标志：`--explain` 输出 "correctly registered"。Linux 走发行版包或官方 tarball 后同样先跑 `--explain`；macOS 无 Vulkan 抓帧，走 Xcode Instruments。

## 抓帧方式（2026-12-12 本机实测结论）

实测有效路径是 **capture 启动**（脚本 `runtime_diagnostics/run.py --renderdoc` 走这条）：

```text
renderdoccmd capture -c <模板路径> <客户端 exe> <参数...>
```

- 启动参数不要加 `--` 分隔符，`--` 会被当成可执行文件名；
- 触发抓帧需要真实 F12 按下的**异步键状态**：Vulkan 层在 Present 钩子里轮询 `GetAsyncKeyState(VK_F12)`。`PostMessage` 只进消息队列、不改异步状态，触发无效；`SendInput` 可以，但 x64 的 `INPUT` 结构必须是 40 字节布局（type@0、wVk@8、dwFlags@12、dwExtraInfo@24），写错尺寸系统直接拒绝。按键要按住约 0.5 秒再释放，瞬时按下+释放可能整段落在两帧之间被错过；
- **inject 已运行进程在本机未挂上钩子**（日志只有 `Injecting into PID ...`，按住 F12 也无 `.rdc` 产出），不要在脚本里走这条，除非先现场验证；
- 测试构建（`QMCLIENT_TEST_STORAGE=ON`）必须带环境变量 `QMCLIENT_TEST_STORAGE_ROOT=<目录>`，缺了客户端停在 Storage Error 对话框、根本不进渲染循环；
- 杀 `renderdoccmd` 的 wrapper 不会杀它拉起的客户端子进程，必须按子进程 PID 单独清理，否则留下孤儿客户端。

抓帧文件为 `.rdc`，有效性冒烟：`renderdoccmd thumb --out=<png> <file>.rdc`（能写出缩略图即结构完整）；用 `renderdoccmd replay` 或 GUI 打开看 draw call、管线状态与资源绑定。

## 读帧时先看什么

1. draw call 总数与单帧提交是否异常多（小图重复绘制、过度状态切换）；
2. 管线切换次数（着色器/布局切换贵时优先怀疑）；
3. 命令缓冲录制与提交的拆分（本项目 Vulkan 后端多线程录制时，录制侧 CPU 与 GPU 执行是两件事）；
4. 资源绑定与描述符更新是否每帧全量重写。

## 已知限制

- 单文件单帧：`.rdc` 只能证明被抓那一帧的结构，不能推断稳态分布；
- 抓帧本身会扰动时序（同步点与重放开销），时间数字不可直接当生产帧耗时；
- macOS 的 Metal 路径走 Instruments，RenderDoc 的 Vulkan 结论不外推；
- 抓帧会扰动被测进程（同步与重放开销），拿抓帧轮次的 `qm_perf` 数据与无抓帧轮次直接比没有意义。
