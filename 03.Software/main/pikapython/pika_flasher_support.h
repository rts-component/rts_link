#pragma once

// Binds the offline flasher to the PikaPython console.
//
// pika_flasher_support_init() only records the DAP instance; the script commands
// are registered through the pika root hook, like the file-system port.
#ifdef __cplusplus
extern "C" {
#endif

// `dap` is a rtslink::Dap*, passed as void* so this header stays C-friendly.
void pika_flasher_support_init(void *dap);

// `root` is a PikaObj*. Adds flash()/flminfo()/elfinfo().
void pika_flasher_support_register_commands(void *root);

#ifdef __cplusplus
}
#endif
