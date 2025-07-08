#include "DAP_config.h"
#include "esp_log.h"

void PORT_SWD_SETUP(void)
{
    static bool is_swd_setup = false;
    
    if(is_swd_setup)
    {
        ESP_LOGW("TAG", "SWD Port already setup");
        return;
    }
    ESP_LOGW("TAG", "SWD Port Setup");
    // FIXME: later on Rev. 3.1 this should be removed
    gpio_set_drive_capability(PIN_SWCLK, GPIO_DRIVE_CAP_1);
    gpio_set_drive_capability(PIN_SWDIO, GPIO_DRIVE_CAP_2);

    // Set SWCLK HIGH, pull-up only
    gpio_ll_output_enable(&GPIO, PIN_SWCLK);
    gpio_ll_od_disable(&GPIO, PIN_SWCLK);
    gpio_ll_set_level(&GPIO, PIN_SWCLK, 1);
    gpio_ll_pulldown_dis(&GPIO, PIN_SWCLK);
    gpio_ll_pullup_en(&GPIO, PIN_SWCLK);
    gpio_ll_pin_filter_disable(&GPIO, PIN_SWCLK);

    // Set SWDIO HIGH, pull-up only
    gpio_ll_output_enable(&GPIO, PIN_SWDIO);
    gpio_ll_od_disable(&GPIO, PIN_SWDIO);
    gpio_ll_set_level(&GPIO, PIN_SWDIO, 1);
    gpio_ll_pulldown_dis(&GPIO, PIN_SWDIO);
    gpio_ll_pullup_en(&GPIO, PIN_SWDIO);
    gpio_ll_pin_filter_disable(&GPIO, PIN_SWDIO);

#if (PIN_nRST >= 0)
    // Set RESET HIGH, pull - up only
    gpio_ll_output_enable(&GPIO, PIN_nRST);
    gpio_ll_od_disable(&GPIO, PIN_nRST);
    gpio_ll_set_level(&GPIO, PIN_nRST, 1);
    gpio_ll_pulldown_dis(&GPIO, PIN_nRST);
    gpio_ll_pullup_en(&GPIO, PIN_nRST);
#endif
    is_swd_setup = true;
}

void PORT_OFF(void)
{
    ESP_LOGW("TAG", "PORT_OFF");
    //     gpio_ll_output_disable(&GPIO, PIN_SWCLK);
    //     gpio_ll_output_disable(&GPIO, PIN_SWDIO);
    // #if (PIN_nRST >= 0)
    //     gpio_ll_output_disable(&GPIO, PIN_nRST);
    // #endif

    //     gpio_ll_input_enable(&GPIO, PIN_SWCLK);
    //     gpio_ll_input_enable(&GPIO, PIN_SWDIO);
    // #if (PIN_nRST >= 0)
    //     gpio_ll_input_enable(&GPIO, PIN_nRST);
    // #endif
}