#pragma once

// Optional PikaPython REPL on the CDC-ACM console.
//
// The interpreter itself is owned by pika_support.c; this file only attaches a
// REPL task to an already initialised (or lazily initialised) VM. Build with
// CONFIG_RTS_LINK_CONSOLE_ENABLE=n and PikaPython still runs, it just has no
// interactive console.
#ifdef __cplusplus
extern "C" {
#endif

void pika_shell_start(void);

#ifdef __cplusplus
}
#endif
