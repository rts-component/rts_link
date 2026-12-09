---
name: swdhost-test
description: Use when changing or debugging SWD access, the Flasher, target probing, or SWD host tests in this repository.
---

# SWD and flasher workflow

## Read first

- Read the SWD and offline-flashing sections and the unit-test section in the repository `README.md`.
- Inspect the relevant code under `components/rts_link/dap/`, `components/rts_link/flasher/`, `components/rts_link/port/esp32/`, and `components/rts_link/test/swdhost/`.
- Check the existing worktree changes before editing and preserve unrelated changes.

## Work carefully

- Keep portable logic dependent on the existing `Probe` abstraction; keep ESP32-specific behavior in the ESP32 port.
- Treat the bitbang and dedicated-GPIO probe implementations as separate variants. Change only the implementation required by the task.
- Preserve existing fake-target tests and use distinct data patterns for memory transfers across the 1 KiB MEM-AP window.
- Do not perform erase or programming operations on a physical target unless the task calls for them and the target is confirmed to be safe for testing.

## Verify

1. Run the PC unit tests using the PowerShell commands in `README.md` (`cmake` configure, build, then `swd_host_tests.exe`).
2. For changes affecting SWD transactions, flashing, or hardware timing, run `hosttest()` on the device when available. The final result should be:

   ```text
   hosttest: fake=0 hardware=0 failure(s) -> PASS
   ```

3. Run `idf.py build` for firmware changes.
4. Report exactly which checks passed. If hardware is unavailable, state that device validation remains outstanding.
