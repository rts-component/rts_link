# rts_mz — Copilot 说明

先读仓库根的 [`AGENTS.md`](../AGENTS.md)，再按其中的「必读顺序」读 `03.Software/README.md`。

速记：

- 代码只在 `03.Software/`；`components/python/pikapython/**` 是上游 v1.14.0，禁止手改。
- 改动后至少 `idf.py build`；涉及 SwdHost / 烧录的改动要在设备上跑 `hosttest()`，最后一行必须是
  `fake=0 hardware=0 failure(s) -> PASS`。
- 不要顺手重构无关代码；不要编辑 `build/`、`sdkconfig`、`dependencies.lock`。
- 任务结束把结论与复现写进 `03.Software/agent/`。
