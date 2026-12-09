# AI Agent Guide

## Start here

1. Read [`README.md`](README.md) for the architecture, current behavior, and verification commands.
2. Inspect the relevant implementation and tests before editing; check `git status` first and preserve unrelated worktree changes.
3. Use a matching skill in `.agents/skills/` for specialized workflows.

## Project boundaries

- `components/rts_link/dap/`, `flasher/`, and `portable/` contain portable logic and interfaces; `port/esp32/` is the ESP32-S3 platform implementation.
- `probe_esp32.*` and `probe_esp32_dedic.*` are intentionally separate implementations. Do not change one as a side effect of changing the other.
- `main/` contains the ESP-IDF application and PikaPython integration.
- `components/python/pikapython/` is upstream PikaPython source. Do not edit it manually; follow the upgrade procedure in `README.md`.
- `managed_components/` contains dependency-managed code and must not be modified.
- `ui_design/` is outside the editable project scope and must not be modified.
- Do not manually edit generated build output, `sdkconfig`, or `dependencies.lock`.

## Changes and verification

- Keep changes focused and follow existing patterns. Update `README.md` when project behavior, architecture, or verification steps change.
- For firmware code changes, run `idf.py build`.
- For portable `SwdHost` changes, run the PC unit tests using the commands in `README.md`. For changes involving SWD, flashing, or hardware timing, also run the documented device test when hardware is available.
- If device testing is not possible, say so explicitly; do not report it as passing.
- Documentation-only changes do not require a firmware build.
