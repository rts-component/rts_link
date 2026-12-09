#pragma once

// Board-level PikaPython runtime support. It knows nothing about the console:
// it creates the interpreter and provides the hooks the VM needs (time, task
// delay, reboot). The REPL lives in pika_shell_support.c and is optional.
#ifdef __cplusplus
extern "C" {
#endif

// Runs once the interpreter root object exists. `root` is a PikaObj*, passed as
// void* so callers do not need Pika internals. Used by the application to
// register board-specific commands (the file system, for instance).
typedef void (*PikaRootHook)(void *root);

void pika_support_set_root_hook(PikaRootHook hook);

// Creates the interpreter (idempotent) and runs the root hook. Also keeps this
// object in the link: the defaults in PikaPlatform.c are weak and expand to
// `while (1) {}` on this platform, and an archive member nobody references
// would be dropped.
void pika_support_init(void);

// Interpreter root, NULL until pika_support_init() has run.
void *pika_support_root(void);

#ifdef __cplusplus
}
#endif
