/*
 * SPDX-FileCopyrightText: 2022-2024 Espressif Systems (Shanghai) CO LTD
 *
 * SPDX-License-Identifier: Apache-2.0
 */

#include "lvgl_helper.h"
#include "esp_err.h"
#include "esp_log.h"
#include "esp_check.h"
#include "driver/i2c_master.h"
#include "driver/gpio.h"
#include "driver/spi_master.h"
#include "esp_heap_caps.h"
#include "esp_lcd_panel_io.h"
#include "esp_lcd_io_i2c.h"
#include "esp_lcd_panel_vendor.h"
#include "esp_lcd_panel_ops.h"
#include "esp_lvgl_port.h"
#include "driver_iic.h"
#include "driver_pca9557.h"
#include "esp_lcd_touch_ft5x06.h"
#include "src/draw/lv_draw_buf_private.h"
#include "ui.h"

/* LCD size */
#define EXAMPLE_LCD_H_RES            (320)
#define EXAMPLE_LCD_V_RES            (240)

/* LCD settings */
#define EXAMPLE_LCD_SPI_NUM          (SPI3_HOST)
#define EXAMPLE_LCD_PIXEL_CLK_HZ     (80 * 1000 * 1000)
#define EXAMPLE_LCD_CMD_BITS         (8)
#define EXAMPLE_LCD_PARAM_BITS       (8)
#define EXAMPLE_LCD_RGB_ELEM_ORDER   (LCD_RGB_ELEMENT_ORDER_RGB)
#define EXAMPLE_LCD_BITS_PER_PIXEL   (16)
#define EXAMPLE_LCD_DRAW_BUFF_DOUBLE (1)
#define EXAMPLE_LCD_DRAW_BUFF_HEIGHT (30)
#define EXAMPLE_LCD_BL_ON_LEVEL      (0)

/* LCD pins */
#define EXAMPLE_LCD_GPIO_SCLK        (GPIO_NUM_41)
#define EXAMPLE_LCD_GPIO_MOSI        (GPIO_NUM_40)
#define EXAMPLE_LCD_GPIO_RST         (GPIO_NUM_NC)
#define EXAMPLE_LCD_GPIO_DC          (GPIO_NUM_39)
#define EXAMPLE_LCD_GPIO_CS          (GPIO_NUM_NC)
#define EXAMPLE_LCD_GPIO_BL          (GPIO_NUM_42)

static const char *TAG = "lvgl_helper";

/* LCD IO and panel */
static esp_lcd_panel_io_handle_t lcd_io = NULL;
static esp_lcd_panel_handle_t lcd_panel = NULL;
static esp_lcd_touch_handle_t touch_handle = NULL;

/* LVGL display and touch */
static lv_display_t *lvgl_disp = NULL;
static lv_indev_t *lvgl_touch_indev = NULL;

static void *lvgl_draw_buf_malloc(size_t size, lv_color_format_t color_format)
{
    (void)color_format;
    size_t alloc_size = size + LV_DRAW_BUF_ALIGN - 1;
    uint32_t caps = alloc_size > 64 * 1024
                        ? (MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT)
                        : (MALLOC_CAP_DEFAULT | MALLOC_CAP_8BIT);
    void *buf = heap_caps_malloc(alloc_size, caps);
    if(buf == NULL && (caps & MALLOC_CAP_SPIRAM) == 0)
    {
        buf = heap_caps_malloc(alloc_size, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
    }
    return buf;
}

static void lvgl_draw_buf_free(void *buf)
{
    if(buf != NULL)
    {
        heap_caps_free(buf);
    }
}

static void lvgl_draw_buf_init_psram_fallback(void)
{
    lv_draw_buf_handlers_t *handlers = lv_draw_buf_get_handlers();
    handlers->buf_malloc_cb = lvgl_draw_buf_malloc;
    handlers->buf_free_cb = lvgl_draw_buf_free;
}

#define LVGL_PSRAM_POOL_COUNT 4
#define LVGL_PSRAM_POOL_SIZE  (64 * 1024)

static void lvgl_mem_init_psram_pools(void)
{
    for(int i = 0; i < LVGL_PSRAM_POOL_COUNT; i++)
    {
        void *pool = heap_caps_malloc(LVGL_PSRAM_POOL_SIZE, MALLOC_CAP_SPIRAM | MALLOC_CAP_8BIT);
        if(pool == NULL)
        {
            ESP_LOGW(TAG, "cannot allocate LVGL PSRAM pool %d", i);
            break;
        }
        if(lv_mem_add_pool(pool, LVGL_PSRAM_POOL_SIZE) == NULL)
        {
            ESP_LOGW(TAG, "cannot add LVGL PSRAM pool %d", i);
            heap_caps_free(pool);
            break;
        }
    }
}

static esp_err_t app_lcd_init(void)
{
    esp_err_t ret = ESP_OK;

    /* LCD backlight */
    gpio_config_t bk_gpio_config = {
        .mode = GPIO_MODE_OUTPUT,
        .pin_bit_mask = 1ULL << EXAMPLE_LCD_GPIO_BL};
    ESP_ERROR_CHECK(gpio_config(&bk_gpio_config));

    /* LCD initialization */
    ESP_LOGD(TAG, "Initialize SPI bus");
    const spi_bus_config_t buscfg = {
        .sclk_io_num = EXAMPLE_LCD_GPIO_SCLK,
        .mosi_io_num = EXAMPLE_LCD_GPIO_MOSI,
        .miso_io_num = GPIO_NUM_NC,
        .quadwp_io_num = GPIO_NUM_NC,
        .quadhd_io_num = GPIO_NUM_NC,
        .max_transfer_sz = EXAMPLE_LCD_H_RES * EXAMPLE_LCD_DRAW_BUFF_HEIGHT * sizeof(uint16_t),
    };
    ESP_RETURN_ON_ERROR(spi_bus_initialize(EXAMPLE_LCD_SPI_NUM, &buscfg, SPI_DMA_CH_AUTO), TAG, "SPI init failed");

    ESP_LOGD(TAG, "Install panel IO");
    const esp_lcd_panel_io_spi_config_t io_config = {
        .dc_gpio_num = EXAMPLE_LCD_GPIO_DC,
        .cs_gpio_num = EXAMPLE_LCD_GPIO_CS,
        .pclk_hz = EXAMPLE_LCD_PIXEL_CLK_HZ,
        .lcd_cmd_bits = EXAMPLE_LCD_CMD_BITS,
        .lcd_param_bits = EXAMPLE_LCD_PARAM_BITS,
        .spi_mode = 2,
        .trans_queue_depth = 10,
    };
    ESP_GOTO_ON_ERROR(esp_lcd_new_panel_io_spi((esp_lcd_spi_bus_handle_t)EXAMPLE_LCD_SPI_NUM, &io_config, &lcd_io), err, TAG, "New panel IO failed");

    ESP_LOGD(TAG, "Install LCD driver");
    const esp_lcd_panel_dev_config_t panel_config = {
        .rgb_ele_order = EXAMPLE_LCD_RGB_ELEM_ORDER,
        .bits_per_pixel = EXAMPLE_LCD_BITS_PER_PIXEL,
        .reset_gpio_num = EXAMPLE_LCD_GPIO_RST,
    };
    ESP_GOTO_ON_ERROR(esp_lcd_new_panel_st7789(lcd_io, &panel_config, &lcd_panel), err, TAG, "New panel failed");

    esp_lcd_panel_reset(lcd_panel);
    pca9557_set_output_state(LCD_CS_GPIO, 0);
    esp_lcd_panel_init(lcd_panel);
    esp_lcd_panel_invert_color(lcd_panel, true);
    esp_lcd_panel_swap_xy(lcd_panel, true);
    esp_lcd_panel_mirror(lcd_panel, true, false);
    esp_lcd_panel_disp_on_off(lcd_panel, true);

    /* LCD backlight on */
    ESP_ERROR_CHECK(gpio_set_level(EXAMPLE_LCD_GPIO_BL, EXAMPLE_LCD_BL_ON_LEVEL));

    return ret;

err:
    if(lcd_panel)
    {
        esp_lcd_panel_del(lcd_panel);
    }
    if(lcd_io)
    {
        esp_lcd_panel_io_del(lcd_io);
    }
    spi_bus_free(EXAMPLE_LCD_SPI_NUM);
    return ret;
}

static esp_err_t app_touch_init(void)
{
    /* Initilize I2C */
    driver_iic_init();

    /* Initialize touch HW */
    const esp_lcd_touch_config_t tp_cfg = {
        .x_max = EXAMPLE_LCD_V_RES,
        .y_max = EXAMPLE_LCD_H_RES,
        .rst_gpio_num = GPIO_NUM_NC, // Shared with LCD reset
        .int_gpio_num = GPIO_NUM_NC,
        .levels = {
            .reset = 0,
            .interrupt = 0,
        },
        .flags = {
            .swap_xy = 1,
            .mirror_x = 1,
            .mirror_y = 0,
        },
    };
    esp_lcd_panel_io_handle_t tp_io_handle = NULL;
    const esp_lcd_panel_io_i2c_config_t tp_io_config = ESP_LCD_TOUCH_IO_I2C_FT5x06_CONFIG();
    ESP_RETURN_ON_ERROR(esp_lcd_new_panel_io_i2c(driver_iic_get_bus(), &tp_io_config, &tp_io_handle), TAG, "");
    return esp_lcd_touch_new_i2c_ft5x06(tp_io_handle, &tp_cfg, &touch_handle);
}

static esp_err_t app_lvgl_init(void)
{
    /* Initialize LVGL */
    const lvgl_port_cfg_t lvgl_cfg = {
        .task_priority = 4,       /* LVGL task priority */
        .task_stack = 20 * 1024,  /* LVGL task stack size */
        .task_affinity = -1,      /* LVGL task pinned to core (-1 is no affinity) */
        .task_max_sleep_ms = 500, /* Maximum sleep in LVGL task */
        .timer_period_ms = 5      /* LVGL timer tick period in ms */
    };
    ESP_RETURN_ON_ERROR(lvgl_port_init(&lvgl_cfg), TAG, "LVGL port initialization failed");

    /* Add LCD screen */
    ESP_LOGD(TAG, "Add LCD screen");
    const lvgl_port_display_cfg_t disp_cfg = {
        .io_handle = lcd_io,
        .panel_handle = lcd_panel,
        .buffer_size = EXAMPLE_LCD_H_RES * EXAMPLE_LCD_DRAW_BUFF_HEIGHT,
        .double_buffer = EXAMPLE_LCD_DRAW_BUFF_DOUBLE,
        .hres = EXAMPLE_LCD_H_RES,
        .vres = EXAMPLE_LCD_V_RES,
        .monochrome = false,
#if LVGL_VERSION_MAJOR >= 9
        .color_format = LV_COLOR_FORMAT_RGB565,
#endif
        .rotation = {
            .swap_xy = true,
            .mirror_x = true,
            .mirror_y = false,
        },
        .flags = {
            .buff_dma = true,
#if LVGL_VERSION_MAJOR >= 9
            .swap_bytes = true,
#endif
        }};
    lvgl_disp = lvgl_port_add_disp(&disp_cfg);

    /* Add touch input (for selected screen) */
    const lvgl_port_touch_cfg_t touch_cfg = {
        .disp = lvgl_disp,
        .handle = touch_handle,
    };
    lvgl_touch_indev = lvgl_port_add_touch(&touch_cfg);

    return ESP_OK;
}

#include "lv_demos.h"

void lvgl_helper(void)
{
    /* LCD HW initialization */
    ESP_ERROR_CHECK(app_lcd_init());

    /* Touch initialization */
    ESP_ERROR_CHECK(app_touch_init());

    /* LVGL initialization */
    ESP_ERROR_CHECK(app_lvgl_init());

    /* Show LVGL objects */
    lvgl_port_lock(0);

    lvgl_draw_buf_init_psram_fallback();
    lvgl_mem_init_psram_pools();
    ui_init();

    lvgl_port_unlock();
}

void lvgl_helper_eez_task(void *pvParameters)
{

    while(1)
    {
        lvgl_port_lock(0);
        ui_tick();
        lvgl_port_unlock();
        vTaskDelay(pdMS_TO_TICKS(10));
    }
}