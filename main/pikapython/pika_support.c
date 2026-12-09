// PikaPython platform support that does not belong to the console.
//
// PikaPlatform.c provides these as weak symbols, and off Linux/Windows they
// expand to `while (1) {}`, so a script calling time.time() or time.sleep()
// would hang the interpreter without the definitions below.

#include "pika_support.h"

#include <stdbool.h>
#include <stdint.h>

#include "esp_log.h"
#include "esp_system.h"
#include "esp_timer.h"
#include "freertos/FreeRTOS.h"
#include "freertos/task.h"

#include "PikaObj.h"
#include "PikaPlatform.h"
#include "pikaScript.h"

static const char *kTag = "pika";

static PikaObj *g_root = NULL;
static PikaRootHook g_root_hook = NULL;
static bool g_hook_applied = false;

// The hook runs once: right away when the interpreter already exists, or from
// pika_support_init() when it is set beforehand. Callers therefore do not have
// to care about the order of the two calls.
static void apply_root_hook(void)
{
    if (g_hook_applied || (g_root == NULL) || (g_root_hook == NULL)) {
        return;
    }
    g_hook_applied = true;
    g_root_hook(g_root);
}

void pika_support_set_root_hook(PikaRootHook hook)
{
    g_root_hook = hook;
    apply_root_hook();
}

void pika_support_init(void)
{
    if (g_root != NULL) {
        apply_root_hook();
        return;
    }

    // Runs the script baked into the generated pikaScript.c (the "main"
    // module). Output goes to whatever pika_platform_putchar resolves to: the
    // CDC console when the shell is enabled, newlib stdout (UART) otherwise.
    g_root = pikaPythonInit();
    apply_root_hook();

    ESP_LOGI(kTag, "interpreter ready");
}

void *pika_support_root(void)
{
    return g_root;
}

int64_t pika_platform_get_tick(void)
{
    return (int64_t)(esp_timer_get_time() / 1000);
}

void pika_platform_sleep_ms(uint32_t ms)
{
    vTaskDelay(pdMS_TO_TICKS(ms));
}

// Polled by pika's time.sleep loop and by the event thread. Delaying one tick
// keeps sleep_ms from spinning the core.
void pika_platform_thread_delay(void)
{
    vTaskDelay(1);
}

void pika_platform_reboot(void)
{
    esp_restart();
}
