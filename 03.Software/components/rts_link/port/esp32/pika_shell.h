#pragma once

// Starts the PikaPython runtime and hands it to the CDC-ACM console.
// Everything the interpreter needs on the platform side lives in
// pika_shell.cpp; app_main only pulls the task in.
#ifdef __cplusplus
extern "C" {
#endif

void pika_shell_start(void);

#ifdef __cplusplus
}
#endif
