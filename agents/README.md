# Agent workspace notes

本目录放 AI 协作用的长效资料，避免每个任务都重读 PikaPython 内核和 rts-link 全栈。

- `AGENTS.md` — 给 AI 的入口说明：必读顺序、代码地图、硬约束、验证方式、已知坑。
- `project-notes.md` — `flash()` NameError 的根因与验证（结论：固件不做过滤），可当范例看。
- `copilot-instructions.md` — VS Code Copilot Chat 用的极短版本。它要自动注入，需要放在
  仓库根的 `.github/copilot-instructions.md`；放在本目录只是备查。

任务结束时只保留**结论、复现片段和下一步**，不要放构建产物或拷贝的第三方源码。
「试过但不行、以及为什么」比成功路径更值得记录。
