#pragma once

// Shared entry point and helpers for the SwdHost test suites.
//
// The fake-target suite is compiled both into the PC test binary and into the
// firmware (hosttest()), so PC and board run the same cases against the same
// protocol layer.

#include <cstdint>

#include "swdhost.h"
#include "unity.h"

// Drives SwdHost against FakeSwdTarget. Returns the number of failed tests.
int swdhost_run_fake_target_tests();

// Human readable HostStatus, so a failure prints "TransferFault" and not "5".
inline const char *swdhost_status_name(rtslink::HostStatus status)
{
    switch (status) {
    case rtslink::HostStatus::Ok: return "Ok";
    case rtslink::HostStatus::NotInitialized: return "NotInitialized";
    case rtslink::HostStatus::InvalidArgument: return "InvalidArgument";
    case rtslink::HostStatus::NoTarget: return "NoTarget";
    case rtslink::HostStatus::TransferError: return "TransferError";
    case rtslink::HostStatus::TransferFault: return "TransferFault";
    case rtslink::HostStatus::TransferWait: return "TransferWait";
    case rtslink::HostStatus::NotHalted: return "NotHalted";
    case rtslink::HostStatus::Busy: return "Busy";
    }
    return "unknown";
}

#define TEST_ASSERT_HOST_STATUS(expected, actual)                                  \
    TEST_ASSERT_EQUAL_STRING_MESSAGE(swdhost_status_name(expected),                 \
                                     swdhost_status_name(actual), #actual)
