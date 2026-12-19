#include "cherryUSB_msc.h"

#include "esp_log.h"
#include "sdmmc_cmd.h"
#include "sdcard_c.h"
#include "rts_link_usb.h"

#include "usbd_core.h"
#include "usbd_msc.h"

static const char *TAG = "cherryUSB_msc";

#define MSC_IN_EP          0x81
#define MSC_OUT_EP         0x02

#define USBD_VID           0xFFFF
#define USBD_PID           0xFFFF
#define USBD_MAX_POWER     100

#define MSC_MAX_MPS        64
#define MSC_INTERFACE_STR  4

#define MSC_CONFIG_SIZE    (9 + MSC_DESCRIPTOR_LEN)

static const uint8_t device_descriptor[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_0, 0x00, 0x00, 0x00,
                               USBD_VID, USBD_PID, 0x0100, 0x01),
};

static const uint8_t config_descriptor[] = {
    USB_CONFIG_DESCRIPTOR_INIT(MSC_CONFIG_SIZE, 1, 1,
                               USB_CONFIG_BUS_POWERED, USBD_MAX_POWER),
    MSC_DESCRIPTOR_INIT(0, MSC_OUT_EP, MSC_IN_EP, MSC_MAX_MPS, MSC_INTERFACE_STR),
};

static const uint8_t other_speed_config_descriptor[] = {
    USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT(MSC_CONFIG_SIZE, 1, 1,
                                           USB_CONFIG_BUS_POWERED, USBD_MAX_POWER),
    MSC_DESCRIPTOR_INIT(0, MSC_OUT_EP, MSC_IN_EP, MSC_MAX_MPS, MSC_INTERFACE_STR),
};

static const uint8_t device_qualifier_descriptor[] = {
    USB_DEVICE_QUALIFIER_DESCRIPTOR_INIT(USB_2_0, 0x00, 0x00, 0x00, 0x01),
};

static char langid_descriptor[] = {0x09, 0x04};

static const uint8_t *device_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return device_descriptor;
}

static const uint8_t *config_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return config_descriptor;
}

static const uint8_t *device_quality_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return device_qualifier_descriptor;
}

static const uint8_t *other_speed_config_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return other_speed_config_descriptor;
}

static const char *string_descriptor_callback(uint8_t speed, uint8_t index)
{
    (void)speed;
    switch(index)
    {
    case 0:
        return langid_descriptor;
    case 1:
        return "rts-link";
    case 2:
        return "rts-link SD Card";
    case 3:
        return "RTSLINKMSC";
    case MSC_INTERFACE_STR:
        return "MSC";
    default:
        return NULL;
    }
}

static const struct usb_descriptor msc_descriptor = {
    .device_descriptor_callback = device_descriptor_callback,
    .config_descriptor_callback = config_descriptor_callback,
    .device_quality_descriptor_callback = device_quality_descriptor_callback,
    .other_speed_descriptor_callback = other_speed_config_descriptor_callback,
    .string_descriptor_callback = string_descriptor_callback,
};

static struct usbd_interface msc_interface;
static bool msc_active = false;
static void (*user_event_handler)(uint8_t busid, uint8_t event) = NULL;

static void msc_event_handler(uint8_t busid, uint8_t event)
{
    if(user_event_handler)
    {
        user_event_handler(busid, event);
    }
}

bool cherryUSB_msc_init(void (*event_handler)(uint8_t busid, uint8_t event))
{
    if(msc_active)
    {
        return true;
    }

    if(rts_link_usb_detach() != ESP_OK)
    {
        ESP_LOGE(TAG, "cannot detach CMSIS-DAP USB device");
        return false;
    }

    if(!sdcard_c_enter_usb_mode())
    {
        ESP_LOGE(TAG, "cannot access SD card for USB mass storage");
        rts_link_usb_attach();
        return false;
    }

    user_event_handler = event_handler;
    msc_interface = (struct usbd_interface){0};

    usbd_desc_register(0, &msc_descriptor);
    usbd_add_interface(0, usbd_msc_init_intf(0, &msc_interface, MSC_OUT_EP, MSC_IN_EP));

    if(usbd_initialize(0, ESP_USBD_BASE, msc_event_handler) != 0)
    {
        ESP_LOGE(TAG, "USB mass storage init failed");
        user_event_handler = NULL;
        sdcard_c_exit_usb_mode();
        rts_link_usb_attach();
        return false;
    }

    msc_active = true;
    ESP_LOGI(TAG, "USB mass storage ready");
    return true;
}

void cherryUSB_msc_deinit(void)
{
    if(!msc_active)
    {
        return;
    }

    usbd_deinitialize(0);
    msc_active = false;
    user_event_handler = NULL;

    sdcard_c_exit_usb_mode();
    rts_link_usb_attach();
    ESP_LOGI(TAG, "USB mass storage stopped");
}

void usbd_msc_get_cap(uint8_t busid, uint8_t lun, uint32_t *block_num, uint32_t *block_size)
{
    (void)busid;
    (void)lun;

    sdmmc_card_t *card = (sdmmc_card_t *)sdcard_c_get_card();
    if(card == NULL)
    {
        *block_num = 0;
        *block_size = 0;
        return;
    }

    *block_size = card->csd.sector_size;
    *block_num = card->csd.capacity;
}

int usbd_msc_sector_read(uint8_t busid, uint8_t lun, uint32_t sector,
                         uint8_t *buffer, uint32_t length)
{
    (void)busid;
    (void)lun;

    sdmmc_card_t *card = (sdmmc_card_t *)sdcard_c_get_card();
    if(card == NULL || card->csd.sector_size == 0)
    {
        return -1;
    }

    const uint32_t sector_size = card->csd.sector_size;
    if((length % sector_size) != 0)
    {
        return -1;
    }

    const size_t sector_count = length / sector_size;
    if(sdmmc_read_sectors(card, buffer, sector, sector_count) != ESP_OK)
    {
        ESP_LOGE(TAG, "read sectors failed: sector=%lu count=%u",
                 (unsigned long)sector, (unsigned)sector_count);
        return -1;
    }
    return 0;
}

int usbd_msc_sector_write(uint8_t busid, uint8_t lun, uint32_t sector,
                          uint8_t *buffer, uint32_t length)
{
    (void)busid;
    (void)lun;

    sdmmc_card_t *card = (sdmmc_card_t *)sdcard_c_get_card();
    if(card == NULL || card->csd.sector_size == 0)
    {
        return -1;
    }

    const uint32_t sector_size = card->csd.sector_size;
    if((length % sector_size) != 0)
    {
        return -1;
    }

    const size_t sector_count = length / sector_size;
    if(sdmmc_write_sectors(card, buffer, sector, sector_count) != ESP_OK)
    {
        ESP_LOGE(TAG, "write sectors failed: sector=%lu count=%u",
                 (unsigned long)sector, (unsigned)sector_count);
        return -1;
    }
    return 0;
}
