#pragma once

// PikaPython configuration for the rts-link firmware.
// pika_config_valid.h includes this file because this component's CMakeLists
// defines PIKA_CONFIG_ENABLE for the kernel and everything that consumes it.

#define PIKA_OPTIMIZE PIKA_OPTIMIZE_SPEED

// Upstream sizes its buffers for a 64 KB MCU. A REPL that silently truncates a
// long line is worse than a few hundred extra bytes here.
#define PIKA_LINE_BUFF_SIZE 512
#define PIKA_SPRINTF_BUFF_SIZE 512

// try/except and raise unwind through setjmp/longjmp, so a script error returns
// to the REPL instead of leaving the interpreter wedged.
#define PIKA_SETJMP_ENABLE 1
