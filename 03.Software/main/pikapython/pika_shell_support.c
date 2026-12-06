// PikaPython runtime for the rts-link firmware: platform hooks plus the REPL
// task that runs on the CDC-ACM console.
//
// The console-facing pika_platform_* overrides live in this translation unit on
// purpose. The defaults in PikaPlatform.c are weak, and a strong definition in
// an archive member that nothing references is never pulled in - app_main
// calling pika_shell_start() is what guarantees this object gets linked.
// Non-console hooks (time, reboot) and the VM itself live in pika_support.c;
// board ports such as the file system plug in through pika_support_set_root_hook().

#include "pika_shell_support.h"

#include <stdarg.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <string.h>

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

// `version()` - PikaPython has no script-visible accessor for its own version,
// and the binding table that would declare one is generated, so the command is
// registered on the root object at start-up instead.
static char g_version_number[16];
static char g_version_line[80];

static TaskHandle_t g_shell_task = NULL;

static void console_version(PikaObj *self, Args *args)
{
    (void)self;
    pika_platform_printf(g_version_line);
    method_returnStr(args, g_version_number);
}

static bool write_all(const char *data, size_t length, int attempts)
{
    size_t sent = 0;

    while (sent < length) {
        int written = cdc_console_write((const uint8_t *)data + sent,
                                        length - sent, kWriteTimeoutMs);
        if (written > 0) {
            sent += (size_t)written;
            continue;
        }
        if (--attempts <= 0) {
            // Nobody is reading: drop instead of stalling the interpreter.
            return false;
        }
    }
    return true;
}

// Normal output must never block the VM: one attempt per chunk, then drop.
static void console_write(const char *data, size_t length)
{
    char chunk[128];
    size_t used = 0;
    size_t i;

    for (i = 0; i < length; ++i) {
        char ch = data[i];
        char prev = (i > 0) ? data[i - 1] : g_last_tx_char;

        // A bare LF moves the cursor down without returning to column 0, which
        // turns every prompt into a staircase in a plain terminal.
        if ((ch == '\n') && (prev != '\r')) {
            if ((used + 2) > sizeof(chunk)) {
                write_all(chunk, used, 1);
                used = 0;
            }
            chunk[used++] = '\r';
        }
        if ((used + 1) > sizeof(chunk)) {
            write_all(chunk, used, 1);
            used = 0;
        }
        chunk[used++] = ch;
    }
    if (used > 0) {
        write_all(chunk, used, 1);
    }
    if (length > 0) {
        g_last_tx_char = data[length - 1];
    }
}

// The boot banner is written before anybody can be listening, so the console
// announces itself again when a host attaches or sends the first byte.
static bool greet(void)
{
    char line[112];
    int length = snprintf(
        line, sizeof(line),
        "\r\nrts-link console, PikaPython %s -- version() / help('modules')\r\n>>> ",
        g_version_number);

    if (length <= 0) {
        return true;
    }
    return write_all(line, (size_t)length, 4);
}

// Retried by the read loop until it actually reaches the host: a transfer left
// over from boot blocks the endpoint until someone reads it.
static void greet_once(void)
{
    if (g_greeted) {
        return;
    }
    g_greeted = greet();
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

    // Lazily creates the VM if app_main did not, so this task never depends on
    // the order in which the application set things up.
    pika_support_init();
    root = (PikaObj *)pika_support_root();
    if (root == NULL) {
        ESP_LOGE(kTag, "interpreter unavailable");
        g_shell_task = NULL;
        vTaskDelete(NULL);
        return;
    }

    register_console_commands(root);

    pikaPythonShell(root);

    // The shell only returns if it is asked to exit; keep the task out of the
    // way instead of falling through.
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

// Returns -1 when nothing arrived, 0 when a character was stored.
int pika_platform_getchar_nonblocking(char *ch)
{
    uint8_t byte = 0;

    if ((ch == NULL) || (cdc_console_read(&byte, 1, 0) != 1)) {
        return -1;
    }
    greet_once();
    *ch = (char)byte;
    return 0;
}

// Read exactly `size` bytes, or as many as arrive before `timeout` expires.
int pika_platform_repl_recv(uint8_t *buff, size_t size, uint32_t timeout)
{
    bool forever = (timeout == PIKA_TIMEOUT_FOREVER);
    TickType_t start = xTaskGetTickCount();
    size_t received = 0;

    if (cdc_console_take_connect_event()) {
        greet_once();
    }

    while (received < size) {
        int got;

        greet_once();

        got = cdc_console_read(buff + received, size - received, kReadTimeoutMs);
        if (got > 0) {
            received += (size_t)got;
            continue;
        }
        if (forever) {
            continue;
        }
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout)) {
            break;
        }
    }
    return (int)received;
}

int pika_platform_putchar(char ch)
{
    console_write(&ch, 1);
    return 0;
}

// Every printf is written in one go: the shell echoes each keystroke with
// printf("%c"), so a line-buffered sink would make typing look dead.
int pika_platform_vprintf(char *fmt, va_list args)
{
    char local[PIKA_SPRINTF_BUFF_SIZE];
    va_list measuring;
    int needed;
    char *heap;

    if (fmt == NULL) {
        return -1;
    }

    va_copy(measuring, args);
    needed = vsnprintf(local, sizeof(local), fmt, measuring);
    va_end(measuring);
    if (needed < 0) {
        return needed;
    }
    if ((size_t)needed < sizeof(local)) {
        console_write(local, (size_t)needed);
        return needed;
    }

    // Longer than the stack buffer: format again into exactly sized memory
    // instead of truncating.
    heap = (char *)pika_platform_malloc((size_t)needed + 1);
    if (heap == NULL) {
        console_write(local, sizeof(local) - 1);
        return needed;
    }
    vsnprintf(heap, (size_t)needed + 1, fmt, args);
    console_write(heap, (size_t)needed);
    pika_platform_free(heap);
    return needed;
}

void pika_platform_clear(void)
{
    // ANSI clear-screen plus home, as expected by pika's shell.
    static char clear_screen[] = "\033[2J\033[H";

    pika_platform_printf(clear_screen);
}

// ---------------------------------------------------------------------------
// Entry point used by app_main
// ---------------------------------------------------------------------------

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
