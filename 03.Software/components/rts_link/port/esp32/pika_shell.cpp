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

constexpr uint32_t kReadTimeoutMs = 100;
constexpr uint32_t kWriteTimeoutMs = 100;
constexpr uint32_t kStackSize = 16 * 1024;
constexpr UBaseType_t kPriority = 2;
constexpr BaseType_t kCore = 1;

char g_last_tx_char = '\0';
bool g_greeted = false;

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

bool write_all(const char *data, size_t length, int attempts)
{
    size_t sent = 0;
    while (sent < length) {
        const int written = cdc_console_write(
            reinterpret_cast<const uint8_t *>(data) + sent, length - sent, kWriteTimeoutMs);
        if (written > 0) {
            sent += static_cast<size_t>(written);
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
void console_write(const char *data, size_t length)
{
    char chunk[128];
    size_t used = 0;

    for (size_t i = 0; i < length; ++i) {
        const char ch = data[i];
        const char prev = (i > 0) ? data[i - 1] : g_last_tx_char;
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
bool greet()
{
    char line[112];
    const int length = std::snprintf(
        line, sizeof(line),
        "\r\nrts-link console, PikaPython %s -- version() / help('modules')\r\n>>> ",
        g_version_number);
    if (length <= 0) {
        return true;
    }
    return write_all(line, static_cast<size_t>(length), 4);
}

// Retried by the read loop until it actually reaches the host: a transfer left
// over from boot blocks the endpoint until someone reads it.
void greet_once()
{
    if (g_greeted) {
        return;
    }
    g_greeted = greet();
}

void shell_task(void *)
{
    ESP_LOGI(kTag, "starting interpreter (heap %d bytes)", esp_get_free_heap_size());

    // Started unconditionally: the console must work even for hosts that never
    // raise DTR, and the interpreter has to be ready before the first line.
    PikaObj *root = pikaPythonInit();
    register_console_commands(root);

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
        if (cdc_console_take_connect_event()) {
            greet_once();
        }
        if (cdc_console_read(&ch, 1, kReadTimeoutMs) == 1) {
            greet_once();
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
    greet_once();
    *ch = static_cast<char>(byte);
    return 0;
}

// Read exactly `size` bytes, or as many as arrive before `timeout` expires.
extern "C" int pika_platform_repl_recv(uint8_t *buff, size_t size, uint32_t timeout)
{
    if (cdc_console_take_connect_event()) {
        greet_once();
    }

    const bool forever = (timeout == PIKA_TIMEOUT_FOREVER);
    const TickType_t start = xTaskGetTickCount();
    size_t received = 0;

    while (received < size) {
        greet_once();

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
    console_write(&ch, 1);
    return 0;
}

// Every printf is written in one go: the shell echoes each keystroke with
// printf("%c"), so a line-buffered sink would make typing look dead.
extern "C" int pika_platform_vprintf(char *fmt, va_list args)
{
    if (fmt == nullptr) {
        return -1;
    }

    char local[PIKA_SPRINTF_BUFF_SIZE];
    va_list measuring;
    va_copy(measuring, args);
    const int needed = std::vsnprintf(local, sizeof(local), fmt, measuring);
    va_end(measuring);
    if (needed < 0) {
        return needed;
    }
    if (static_cast<size_t>(needed) < sizeof(local)) {
        console_write(local, static_cast<size_t>(needed));
        return needed;
    }

    // Longer than the stack buffer: format again into exactly sized memory
    // instead of truncating.
    char *heap = static_cast<char *>(pika_platform_malloc(static_cast<size_t>(needed) + 1));
    if (heap == nullptr) {
        console_write(local, sizeof(local) - 1);
        return needed;
    }
    std::vsnprintf(heap, static_cast<size_t>(needed) + 1, fmt, args);
    console_write(heap, static_cast<size_t>(needed));
    pika_platform_free(heap);
    return needed;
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
