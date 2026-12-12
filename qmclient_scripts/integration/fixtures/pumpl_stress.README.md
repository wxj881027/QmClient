# pumpl_stress.demo 溯源

- 来源：`Pumpl_2026-12-12_20-12-55.demo`（客户端自动录制，服务端 50Hz 快照流），总长约 60s。
- 裁剪：按 demo chunk 文件格式在 t+40s 关键帧字节切分（tick 166564→168580），保留尾部约 19.6s——该段视野内有 3 个以上 Tee 同屏活动（抓帧验证），数据密度约为前段 3 倍。
- 用途：`qmclient_scripts/runtime_diagnostics/run.py --demo-fixture` 的回放负载；自带内嵌地图（Pumpl），不依赖服务器地图。
- 局限：仍非满员对局；需要更重负载时在人多的对局另录并按同样方式在关键帧边界裁首段。
