#pragma once

#ifdef __cplusplus
extern "C" {
#endif

// PikaPython file-system port for this board.
//
// The pika_platform_f* hooks in this translation unit forward to newlib, whose
// VFS serves the FATFS mount at /sdcard. PikaStdData.FILEIO only exposes
// open/read/write/seek/close, so the generated bindings cannot delete files or
// handle directories; those helpers are registered on the interpreter root.
//
// `root` is a PikaObj*, passed as void* so this header stays free of Pika
// internals.
void pika_fs_register_commands(void *root);

#ifdef __cplusplus
}
#endif
