// PikaPython runtime for the rts-link firmware: platform hooks plus the REPL
// task that runs on the CDC-ACM console.
//
// Every pika_platform_* override lives in this single translation unit on
// purpose. The defaults in PikaPlatform.c are weak, and a strong definition in
// an archive member that nothing references is never pulled in - app_main
// calling pika_shell_start() is what guarantees this object gets linked.

#include <cstdint>
#include <cstdio>
#include <cstring>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

extern "C" {
#include "PikaObj.h"
#include "PikaPlatform.h"
#include "pikaScript.h"
}

#include "cdc_console.h"
#include "pika_shell.h"

namespace {

const char *kTag = "pika";

// The interpreter prints through pika_platform_putchar, one character at a
// time. Batching them into a line keeps the console from spending a USB
// transaction per byte.
constexpr size_t kTxBufferSize = 256;
char g_tx_buffer[kTxBufferSize];
size_t g_tx_length = 0;
char g_last_tx_char = '\0';

constexpr uint32_t kReadTimeoutMs = 100;
constexpr uint32_t kStackSize = 16 * 1024;
constexpr UBaseType_t kPriority = 2;
constexpr BaseType_t kCore = 1;

char s_greeting[] =
    "rts-link console: PikaPython REPL, type help() for help\r\n";

// `version()` — PikaPython has no script-visible accessor for its own version,
// and the binding table that would declare one is generated, so the command is
// registered on the root object at start-up instead.
char g_version_number[16];
char g_version_line[80];

void console_version(PikaObj *self, Args *args)
{
    (void)self;
    pika_platform_printf(g_version_line);
    method_returnStr(args, g_version_number);
}

void register_console_commands(PikaObj *root)
{
    std::snprintf(g_version_number, sizeof(g_version_number), "%d.%d.%d",
                  PIKA_VERSION_MAJOR, PIKA_VERSION_MINOR, PIKA_VERSION_MICRO);
    std::snprintf(g_version_line, sizeof(g_version_line), "PikaPython v%s (%s)\r\n",
                  g_version_number, PIKA_EDIT_TIME);

    static char command[] = "version";
    static char typelist[] = "";
    class_defineMethod(root, command, typelist, console_version);
}

TaskHandle_t g_shell_task = nullptr;

void console_flush()
{
    if (g_tx_length == 0) {
        return;
    }
    cdc_console_write(reinterpret_cast<const uint8_t *>(g_tx_buffer), g_tx_length, 1000);
    g_tx_length = 0;
}

void shell_task(void *)
{
    // Nothing to show before the host opens the port, and whatever is written
    // then would block on an IN transfer nobody reads.
    while (!cdc_console_connected()) {
        vTaskDelay(pdMS_TO_TICKS(100));
    }

    ESP_LOGI(kTag, "console open, starting interpreter (heap %d bytes)",
             esp_get_free_heap_size());

    PikaObj *root = pikaPythonInit();
    register_console_commands(root);
    pika_platform_printf(s_greeting);

    ESP_LOGI(kTag, "interpreter ready");

    pikaPythonShell(root);

    // The shell only returns if it is asked to exit; keep the task out of the
    // way instead of falling through.
    ESP_LOGW(kTag, "shell exited");
    g_shell_task = nullptr;
    vTaskDelete(nullptr);
}

} // namespace

// ---------------------------------------------------------------------------
// PikaPython platform layer
// ---------------------------------------------------------------------------

extern "C" char pika_platform_getchar(void)
{
    uint8_t ch = 0;
    for (;;) {
        // Flush first: whatever was printed before the read is the prompt.
        console_flush();
        if (cdc_console_read(&ch, 1, kReadTimeoutMs) == 1) {
            return static_cast<char>(ch);
        }
        if (!cdc_console_connected()) {
            // No host on the port; do not spin on an empty buffer.
            vTaskDelay(pdMS_TO_TICKS(20));
        }
    }
}

// Returns -1 when nothing arrived, 0 when a character was stored.
extern "C" int pika_platform_getchar_nonblocking(char *ch)
{
    uint8_t byte = 0;
    if ((ch == nullptr) || (cdc_console_read(&byte, 1, 0) != 1)) {
        return -1;
    }
    *ch = static_cast<char>(byte);
    return 0;
}

// Read exactly `size` bytes, or as many as arrive before `timeout` expires.
extern "C" int pika_platform_repl_recv(uint8_t *buff, size_t size, uint32_t timeout)
{
    console_flush();

    const bool forever = (timeout == PIKA_TIMEOUT_FOREVER);
    const TickType_t start = xTaskGetTickCount();
    size_t received = 0;

    while (received < size) {
        const int got = cdc_console_read(buff + received, size - received, kReadTimeoutMs);
        if (got > 0) {
            received += static_cast<size_t>(got);
            continue;
        }
        if (forever) {
            continue;
        }
        if ((xTaskGetTickCount() - start) >= pdMS_TO_TICKS(timeout)) {
            break;
        }
    }
    return static_cast<int>(received);
}

extern "C" int pika_platform_putchar(char ch)
{
    if (g_tx_length == kTxBufferSize) {
        console_flush();
    }
    // A bare LF moves the cursor down without returning to column 0, which
    // turns every prompt into a staircase in a plain terminal.
    if ((ch == '\n') && (g_last_tx_char != '\r')) {
        g_tx_buffer[g_tx_length++] = '\r';
        if (g_tx_length == kTxBufferSize) {
            console_flush();
        }
    }
    g_tx_buffer[g_tx_length++] = ch;
    g_last_tx_char = ch;
    if (ch == '\n') {
        console_flush();
    }
    return 0;
}

extern "C" int64_t pika_platform_get_tick(void)
{
    return static_cast<int64_t>(esp_timer_get_time() / 1000);
}

extern "C" void pika_platform_sleep_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

// Polled by pika's time.sleep loop and by the event thread. Delaying one tick
// keeps sleep_ms from spinning the core.
extern "C" void pika_platform_thread_delay(void)
{
    vTaskDelay(1);
}

extern "C" void pika_platform_clear(void)
{
    // ANSI clear-screen plus home, as expected by pika's shell.
    static char clear_screen[] = "\033[2J\033[H";
    pika_platform_printf(clear_screen);
}

extern "C" void pika_platform_reboot(void)
{
    esp_restart();
}

// ---------------------------------------------------------------------------
// Entry point used by app_main
// ---------------------------------------------------------------------------

extern "C" void pika_shell_start(void)
{
    if (g_shell_task != nullptr) {
        return;
    }
    // The parser is recursive, so the task stack is much larger than the 3.5 KB
    // default of the main task.
    if (xTaskCreatePinnedToCore(shell_task, "pika_shell", kStackSize, nullptr, kPriority,
                                &g_shell_task, kCore) != pdPASS) {
        ESP_LOGE(kTag, "cannot create shell task");
        g_shell_task = nullptr;
    }
}
