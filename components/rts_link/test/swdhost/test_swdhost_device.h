#pragma once

namespace rtslink {
class Probe;
}

// Device-side checks for the SwdHost layer.
//
// hosttest() on the script console runs two suites:
//   * the same fake-target suite the PC build uses, so the protocol logic is
//     verified with identical code on the MCU;
//   * a hardware suite that talks to the board on the SWD pins.
// Returns the number of failed checks.
int swdhost_selftest_run(rtslink::Probe &probe);

// Records the probe used by hosttest().
void swdhost_selftest_init(void *probe);

// Adds hosttest() to the script root (PikaObj* passed as void*).
void swdhost_selftest_register_commands(void *root);
