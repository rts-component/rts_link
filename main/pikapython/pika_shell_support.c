// PikaPython runtime for the rts-link firmware: the CDC-ACM console.
//
// This is the same shape as PikaPython's own ESP32 port - read a byte, write a
// byte - plus the two things this console needs: output is sent per message
// (one USB transfer per character made long logs crawl) and a lone '\n' gets
// its '\r', because Pika's error printer appends a bare '\n' and a plain
// terminal turns that into a staircase.
//
// The hooks live here rather than in pika_support.c on purpose: PikaPlatform.c
// defines them weak, and an archive member nobody references is dropped, so
// app_main calling pika_shell_start() is what pulls this object into the link.
// Time/reboot hooks and the VM live in pika_support.c.

#include "pika_shell_support.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>

#include "esp_log.h"
#include "esp_system.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "PikaObj.h"
#include "PikaPlatform.h"
#include "pikaScript.h"

#include "cdc_console.h"
#include "pika_support.h"

static const char *kTag = "pika";

#define kReadTimeoutMs 100u
#define kWriteTimeoutMs 100u
#define kStackSize (16 * 1024)
#define kPriority 2
#define kCore 1

static char g_last_tx_char = '\0';
static bool g_greeted = false;
static TaskHandle_t g_shell_task = NULL;

static char g_version_number[16];
static char g_version_line[80];

// Send everything or report failure; a host that is not reading must never
// stall the interpreter.
static bool console_send(const char *data, size_t length)
{
    size_t sent = 0;

    while (sent < length) {
        int written = cdc_console_write((const uint8_t *)data + sent,
                                        length - sent, kWriteTimeoutMs);
        if (written <= 0) {
            return false;
        }
        sent += (size_t)written;
    }
    return true;
}

// Write one message, adding '\r' in front of every '\n' that has none.
static bool console_write(const char *data, size_t length)
{
    size_t start = 0;
    bool ok = true;

    for (size_t i = 0; i < length; i++) {
        char prev = (i > 0) ? data[i - 1] : g_last_tx_char;

        if ((data[i] == '\n') && (prev != '\r')) {
            if (i > start) {
                ok = console_send(data + start, i - start) && ok;
            }
            ok = console_send("\r\n", 2) && ok;
            start = i + 1;
        }
    }
    if (length > start) {
        ok = console_send(data + start, length - start) && ok;
    }
    if (length > 0) {
        g_last_tx_char = data[length - 1];
    }
    return ok;
}

// The boot banner is written before anybody can be listening, so the console
// announces itself again once a host attaches or sends the first byte.
static void greet_once(void)
{
    static const char banner[] =
        "\r\nrts-link console -- version() / help('modules')\r\n>>> ";

    if (g_greeted) {
        return;
    }
    g_greeted = console_write(banner, sizeof(banner) - 1);
}

// `version()` - PikaPython has no script-visible accessor for its own version
// and the binding table is generated, so the command is registered here.
static void console_version(PikaObj *self, Args *args)
{
    (void)self;
    pika_platform_printf(g_version_line);
    method_returnStr(args, g_version_number);
}

static void register_console_commands(PikaObj *root)
{
    static char version_name[] = "version";
    static char no_args[] = "";

    snprintf(g_version_number, sizeof(g_version_number), "%d.%d.%d",
             PIKA_VERSION_MAJOR, PIKA_VERSION_MINOR, PIKA_VERSION_MICRO);
    snprintf(g_version_line, sizeof(g_version_line), "PikaPython v%s (%s)\r\n",
             g_version_number, PIKA_EDIT_TIME);

    class_defineMethod(root, version_name, no_args, console_version);
}

static void shell_task(void *arg)
{
    PikaObj *root;

    (void)arg;
    ESP_LOGI(kTag, "attaching REPL (heap %d bytes)", esp_get_free_heap_size());

    pika_support_init();
    root = (PikaObj *)pika_support_root();
    if (root == NULL) {
        ESP_LOGE(kTag, "interpreter unavailable");
        g_shell_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    register_console_commands(root);

    // Pika's own line editor: echo, backspace, history, tab completion, cursor
    // keys, ':' blocks and the overflow warning.
    pikaPythonShell(root);

    ESP_LOGW(kTag, "shell exited");
    g_shell_task = NULL;
    vTaskDelete(NULL);
}

// ---------------------------------------------------------------------------
// PikaPython platform layer
// ---------------------------------------------------------------------------

char pika_platform_getchar(void)
{
    uint8_t ch = 0;

    for (;;) {
        if (cdc_console_take_connect_event()) {
            greet_once();
        }
        if (cdc_console_read(&ch, 1, kReadTimeoutMs) == 1) {
            greet_once();
            return (char)ch;
        }
        if (!cdc_console_connected()) {
            // No host on the port; do not spin on an empty buffer.
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

int pika_platform_putchar(char ch)
{
    console_write(&ch, 1);
    return 0;
}

// Pika's default printf writes one character at a time (pika_vprintf ->
// pika_putchar); overriding the hook sends every message as one transfer.
// PikaPlatform.h declares it behind `#ifndef`, so a strong definition wins.
void pika_platform_printf(char *fmt, ...)
{
    char line[PIKA_SPRINTF_BUFF_SIZE];
    va_list args;
    int length;

    if (fmt == NULL) {
        return;
    }

    va_start(args, fmt);
    length = vsnprintf(line, sizeof(line), fmt, args);
    va_end(args);
    if (length <= 0) {
        return;
    }
    if ((size_t)length >= sizeof(line)) {
        // Longer than Pika's own printf buffer; print what fits.
        length = (int)sizeof(line) - 1;
    }
    console_write(line, (size_t)length);
}

void pika_platform_clear(void)
{
    // ANSI clear-screen plus home. Pika's default clears and reboots.
    static const char clear_screen[] = "\033[2J\033[H";

    console_write(clear_screen, sizeof(clear_screen) - 1);
}

void pika_shell_start(void)
{
    if (g_shell_task != NULL) {
        return;
    }
    // The parser is recursive, so the task stack is much larger than the 3.5 KB
    // default of the main task.
    if (xTaskCreatePinnedToCore(shell_task, "pika_shell", kStackSize, NULL,
                                kPriority, &g_shell_task, kCore) != pdPASS) {
        ESP_LOGE(kTag, "cannot create shell task");
        g_shell_task = NULL;
    }
}
