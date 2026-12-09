---
name: pika-console
description: Use when changing or debugging the PikaPython CDC console, REPL integration, script bindings, or PikaPython upgrades in this repository.
---

# PikaPython console workflow

## Read first

- Read the PikaPython console and upgrade sections in the repository `README.md`.
- Inspect the relevant integration under `main/pikapython/` and the CDC implementation under `components/rts_link/port/esp32/`.
- Check `git status` and preserve unrelated worktree changes.

## Work carefully

- Keep console/platform integration in `main/pikapython/`; preserve the existing division between the PikaPython shell and the CDC byte transport.
- Do not hand-edit `components/python/pikapython/`, which contains upstream source. For an upgrade, follow the versioned procedure documented in `README.md`.
- When changing script modules or bindings, check the project’s PikaPython package configuration and generated bindings before deciding which files should change.
- Avoid changing CDC or shell behavior beyond the task’s scope.

## Verify

1. Run `idf.py build` for firmware, binding, or package-configuration changes.
2. For console behavior changes, test on the device when available: connect to the CDC console and run `version()` plus the command or interaction changed by the task.
3. State which checks were run; if device access is unavailable, report that limitation explicitly.
