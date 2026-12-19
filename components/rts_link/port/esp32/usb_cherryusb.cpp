#include "usb_cherryusb.h"

#include <cstring>

#include "cdc_console.h"
#include "dap.h"
#include "dap_config.h"
#include "dap_protocol.h"

extern "C" {
#include "usbd_core.h"
#include "usbd_cdc_acm.h"
}

#include "freertos/FreeRTOS.h"
#include "freertos/semphr.h"
#include "freertos/stream_buffer.h"
#include "freertos/task.h"

#ifndef CONFIG_RTS_LINK_CONSOLE_ENABLE
#define CONFIG_RTS_LINK_CONSOLE_ENABLE 0
#endif

namespace rtslink {
namespace {

// ---------------------------------------------------------------------------
// Endpoints and descriptors
// ---------------------------------------------------------------------------

constexpr uint8_t kDapInEp = 0x81;
constexpr uint8_t kDapOutEp = 0x01;

#if CONFIG_RTS_LINK_CONSOLE_ENABLE
// Second function of the composite device: a CDC-ACM serial port. Endpoint
// numbers are chosen so that the CMSIS-DAP pair (1) is untouched.
constexpr uint8_t kCdcNotifyEp = 0x82;
constexpr uint8_t kCdcOutEp = 0x03;
constexpr uint8_t kCdcInEp = 0x83;
constexpr uint16_t kCdcEpMps = 64;
constexpr uint8_t kCdcFirstInterface = 2;
#endif

constexpr uint8_t kWinUsbVendorCode = 0x20;
// Function subset header (8) + compatible ID (20) + registry property (132).
constexpr uint16_t kWinUsbFunctionSubsetLen =
    WINUSB_FUNCTION_SUBSET_HEADER_SIZE + USB_MSOSV2_COMP_ID_FUNCTION_WINUSB_SINGLE_DESCRIPTOR_LEN;
constexpr uint16_t kWinUsbDescriptorSetLen =
    WINUSB_DESCRIPTOR_SET_HEADER_SIZE + kWinUsbFunctionSubsetLen;

#if CONFIG_RTS_LINK_CONSOLE_ENABLE
constexpr uint16_t kConfigSize =
    9 + 8 + 9 + 7 + 7 + 9 + CDC_ACM_DESCRIPTOR_LEN;
constexpr uint8_t kConfigInterfaceCount = 4;
constexpr uint8_t kCdcInterfaceStringIndex = 5;
#else
constexpr uint16_t kConfigSize = 9 + 8 + 9 + 7 + 7 + 9;
constexpr uint8_t kConfigInterfaceCount = 2;
#endif
constexpr uint8_t kConfigValue = 1;
constexpr uint8_t kDapInterfaceStringIndex = 4;

// Microsoft OS 2.0 descriptor set. The device is a composite (bDeviceClass 0xEF)
// device like DAPLink, so the compatible ID lives in a function subset that
// covers the CMSIS-DAP function (interfaces 0 and 1). The GUID property must be
// REG_MULTI_SZ, else WinUSB registers no device interface and libusb/pyOCD
// cannot open the probe.
__ALIGN_BEGIN const uint8_t kWinUsbDescriptorSet[] = {
    USB_MSOSV2_COMP_ID_SET_HEADER_DESCRIPTOR_INIT(kWinUsbDescriptorSetLen),
    USB_MSOSV2_COMP_ID_FUNCTION_WINUSB_MULTI_DESCRIPTOR_INIT(0),
};

static_assert(sizeof(kWinUsbDescriptorSet) == kWinUsbDescriptorSetLen,
              "MS OS 2.0 descriptor set length does not match the header");

__ALIGN_BEGIN const uint8_t kBosDescriptor[] = {
    USB_BOS_HEADER_DESCRIPTOR_INIT(
        5 + USB_BOS_CAP_PLATFORM_WINUSB_DESCRIPTOR_LEN, 1),
    USB_BOS_CAP_PLATFORM_WINUSB_DESCRIPTOR_INIT(
        kWinUsbVendorCode, sizeof(kWinUsbDescriptorSet)),
};

static const uint8_t kDeviceDescriptor[] = {
    USB_DEVICE_DESCRIPTOR_INIT(USB_2_1, 0xEF, 0x02, 0x01,
                               DAP_VID, DAP_PID, 0x0100, 0x01),
};

static const uint8_t kConfigDescriptor[] = {
    USB_CONFIG_DESCRIPTOR_INIT(kConfigSize, kConfigInterfaceCount, kConfigValue,
                               USB_CONFIG_BUS_POWERED, 100),
    // Interface 1 carries no endpoints. It only completes the interface
    // association so the device is enumerated as composite and Windows binds
    // WinUSB to the whole CMSIS-DAP function.
    USB_IAD_DESCRIPTOR_INIT(0, 2, 0xFF, 0x00, 0x00),
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0x00, 0x02, 0xFF, 0x00, 0x00, kDapInterfaceStringIndex),
    USB_ENDPOINT_DESCRIPTOR_INIT(kDapOutEp, USB_ENDPOINT_TYPE_BULK, DAP_PACKET_SIZE, 0x00),
    USB_ENDPOINT_DESCRIPTOR_INIT(kDapInEp, USB_ENDPOINT_TYPE_BULK, DAP_PACKET_SIZE, 0x00),
    USB_INTERFACE_DESCRIPTOR_INIT(1, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00),
#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    // CDC-ACM function (control interface 2 + data interface 3). It brings its
    // own IAD, so the WinUSB subset above is unaffected.
    CDC_ACM_DESCRIPTOR_INIT(kCdcFirstInterface, kCdcNotifyEp, kCdcOutEp, kCdcInEp, kCdcEpMps,
                            kCdcInterfaceStringIndex),
#endif
};

static const uint8_t kOtherSpeedConfigDescriptor[] = {
    USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT(kConfigSize, kConfigInterfaceCount, kConfigValue,
                                           USB_CONFIG_BUS_POWERED, 100),
    USB_IAD_DESCRIPTOR_INIT(0, 2, 0xFF, 0x00, 0x00),
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0x00, 0x02, 0xFF, 0x00, 0x00, kDapInterfaceStringIndex),
    USB_ENDPOINT_DESCRIPTOR_INIT(kDapOutEp, USB_ENDPOINT_TYPE_BULK, DAP_PACKET_SIZE, 0x00),
    USB_ENDPOINT_DESCRIPTOR_INIT(kDapInEp, USB_ENDPOINT_TYPE_BULK, DAP_PACKET_SIZE, 0x00),
    USB_INTERFACE_DESCRIPTOR_INIT(1, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00),
#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    CDC_ACM_DESCRIPTOR_INIT(kCdcFirstInterface, kCdcNotifyEp, kCdcOutEp, kCdcInEp, kCdcEpMps,
                            kCdcInterfaceStringIndex),
#endif
};

static const uint8_t kDeviceQualifierDescriptor[] = {
    USB_DEVICE_QUALIFIER_DESCRIPTOR_INIT(USB_2_1, 0x00, 0x00, 0x00, 0x01),
};

char kLangIdDescriptor[] = {0x09, 0x04};

const char *g_manufacturer = DAP_MANUFACTURER_NAME;
const char *g_product = DAP_PRODUCT_NAME;
const char *g_serial = "000000000000";

const uint8_t *device_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return kDeviceDescriptor;
}

const uint8_t *config_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return kConfigDescriptor;
}

const uint8_t *device_quality_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return kDeviceQualifierDescriptor;
}

const uint8_t *other_speed_config_descriptor_callback(uint8_t speed)
{
    (void)speed;
    return kOtherSpeedConfigDescriptor;
}

const char *string_descriptor_callback(uint8_t speed, uint8_t index)
{
    (void)speed;
    switch (index) {
    case 0:
        return kLangIdDescriptor;
    case USB_STRING_MFC_INDEX:
        return g_manufacturer;
    case USB_STRING_PRODUCT_INDEX:
        return g_product;
    case USB_STRING_SERIAL_INDEX:
        return g_serial;
    case kDapInterfaceStringIndex:
        return "CMSIS-DAP";
#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    case kCdcInterfaceStringIndex:
        return "rts-link console";
#endif
    default:
        return nullptr;
    }
}

static struct usb_msosv2_descriptor s_msosv2 = {
    kWinUsbDescriptorSet,
    kWinUsbDescriptorSetLen,
    kWinUsbVendorCode,
};

static struct usb_bos_descriptor s_bos = {
    kBosDescriptor,
    sizeof(kBosDescriptor),
};

static const struct usb_descriptor s_usb_descriptor = {
    device_descriptor_callback,
    config_descriptor_callback,
    device_quality_descriptor_callback,
    other_speed_config_descriptor_callback,
    string_descriptor_callback,
    nullptr, // msosv1
    &s_msosv2,
    nullptr, // webusb
    &s_bos,
};

// ---------------------------------------------------------------------------
// Request/response queues between USB interrupts and the DAP task
// ---------------------------------------------------------------------------

USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_request[DAP_PACKET_COUNT][DAP_PACKET_SIZE];
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_response[DAP_PACKET_COUNT][DAP_PACKET_SIZE];

// Queue state is shared between the USB interrupt callbacks and the service
// task, so every access is made under g_queue_mux. The counters are free
// running 16-bit values; differences give the number of items in a ring.
portMUX_TYPE g_queue_mux = portMUX_INITIALIZER_UNLOCKED;

uint16_t g_request_size[DAP_PACKET_COUNT];
uint16_t g_response_size[DAP_PACKET_COUNT];

uint16_t g_request_index_in = 0;
uint16_t g_request_index_out = 0;
uint16_t g_request_count_in = 0;
uint16_t g_request_count_out = 0;
bool g_request_idle = true;

uint16_t g_response_index_in = 0;
uint16_t g_response_index_out = 0;
uint16_t g_response_count_in = 0;
uint16_t g_response_count_started = 0;
uint16_t g_response_count_completed = 0;
bool g_response_inflight = false;
uint32_t g_queue_generation = 0;

Dap *g_dap = nullptr;
SemaphoreHandle_t g_request_sem = nullptr;
SemaphoreHandle_t g_usb_lock = nullptr;
volatile bool g_usb_active = false;

struct usbd_interface g_dap_interface;
struct usbd_endpoint g_dap_out_ep;
struct usbd_endpoint g_dap_in_ep;

#if CONFIG_RTS_LINK_CONSOLE_ENABLE
struct usbd_interface g_cdc_control_interface;
struct usbd_interface g_cdc_data_interface;
struct usbd_endpoint g_cdc_out_ep;
struct usbd_endpoint g_cdc_in_ep;
#endif

inline uint16_t next_index(uint16_t index)
{
    index++;
    return (index == DAP_PACKET_COUNT) ? 0 : index;
}

// Requests whose response has not completed on the IN endpoint yet. Limiting
// this to DAP_PACKET_COUNT bounds both rings, including the response slot that
// is currently being transmitted.
inline uint16_t unanswered_requests()
{
    return static_cast<uint16_t>(g_request_count_in - g_response_count_completed);
}

// Arm the next OUT read when the pipeline has room. Without this backpressure
// the host can outrun the IN endpoint and overwrite unread responses.
void arm_out_read(bool read_completed)
{
    uint16_t slot = 0;
    bool start = false;

    portENTER_CRITICAL_SAFE(&g_queue_mux);
    if (read_completed) {
        g_request_idle = true;
    }
    if (g_request_idle && (unanswered_requests() < DAP_PACKET_COUNT)) {
        g_request_idle = false;
        slot = g_request_index_in;
        start = true;
    }
    portEXIT_CRITICAL_SAFE(&g_queue_mux);

    if (start) {
        usbd_ep_start_read(0, kDapOutEp, g_request[slot], DAP_PACKET_SIZE);
    }
}

void start_next_response()
{
    uint16_t slot = 0;
    uint16_t size = 0;
    bool start = false;

    portENTER_CRITICAL_SAFE(&g_queue_mux);
    if (!g_response_inflight && (g_response_count_in != g_response_count_started)) {
        slot = g_response_index_out;
        size = g_response_size[slot];
        g_response_index_out = next_index(g_response_index_out);
        g_response_count_started = static_cast<uint16_t>(g_response_count_started + 1);
        g_response_inflight = true;
        start = true;
    }
    portEXIT_CRITICAL_SAFE(&g_queue_mux);

    if (start) {
        usbd_ep_start_write(0, kDapInEp, g_response[slot], size);
    }
}

void queue_reset()
{
    portENTER_CRITICAL_SAFE(&g_queue_mux);
    g_queue_generation++;
    g_request_index_in = 0;
    g_request_index_out = 0;
    g_request_count_in = 0;
    g_request_count_out = 0;
    g_request_idle = true;

    g_response_index_in = 0;
    g_response_index_out = 0;
    g_response_count_in = 0;
    g_response_count_started = 0;
    g_response_count_completed = 0;
    g_response_inflight = false;
    portEXIT_CRITICAL_SAFE(&g_queue_mux);
}

void dap_out_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;

    if (nbytes == 0) {
        // Zero-length packet terminates an exact multiple of the endpoint size.
        // It is not a command and must not produce a response.
        arm_out_read(true);
        return;
    }

    uint16_t slot = 0;
    bool queued = false;
    uint8_t command = 0;

    portENTER_CRITICAL_SAFE(&g_queue_mux);
    slot = g_request_index_in;
    command = g_request[slot][0];
    if (command != ID_DAP_TransferAbort) {
        // TransferAbort is handled out of band, never queued and never answered.
        g_request_size[slot] = static_cast<uint16_t>(nbytes);
        g_request_index_in = next_index(g_request_index_in);
        g_request_count_in = static_cast<uint16_t>(g_request_count_in + 1);
        queued = true;
    }
    portEXIT_CRITICAL_SAFE(&g_queue_mux);

    if (!queued) {
        if (g_dap != nullptr) {
            g_dap->request_abort();
        }
    }

    arm_out_read(true);

    if (queued) {
        BaseType_t woken = pdFALSE;
        xSemaphoreGiveFromISR(g_request_sem, &woken);
        portYIELD_FROM_ISR(woken);
    }
}

void dap_in_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;
    (void)nbytes;

    // The previous response is out; its slot can now be reused and the next
    // request may be armed.
    portENTER_CRITICAL_SAFE(&g_queue_mux);
    g_response_inflight = false;
    g_response_count_completed = static_cast<uint16_t>(g_response_count_completed + 1);
    portEXIT_CRITICAL_SAFE(&g_queue_mux);

    start_next_response();
    arm_out_read(false);
}

// ---------------------------------------------------------------------------
// CDC-ACM console
// ---------------------------------------------------------------------------

#if CONFIG_RTS_LINK_CONSOLE_ENABLE

constexpr size_t kCdcRxRingSize = 1024;
constexpr size_t kCdcTxChunk = 512;

USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_cdc_rx_ep_buf[kCdcEpMps];
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_cdc_tx_buf[kCdcTxChunk];

portMUX_TYPE g_cdc_mux = portMUX_INITIALIZER_UNLOCKED;
StreamBufferHandle_t g_cdc_rx_ring = nullptr;
SemaphoreHandle_t g_cdc_tx_mutex = nullptr;
SemaphoreHandle_t g_cdc_tx_done = nullptr;
volatile bool g_cdc_tx_busy = false;
volatile bool g_cdc_configured = false;
volatile bool g_cdc_reset_pending = false;

void cdc_arm_read()
{
    usbd_ep_start_read(0, kCdcOutEp, g_cdc_rx_ep_buf, kCdcEpMps);
}

void cdc_out_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;

    BaseType_t woken = pdFALSE;
    if ((nbytes != 0) && (g_cdc_rx_ring != nullptr)) {
        portENTER_CRITICAL_SAFE(&g_cdc_mux);
        xStreamBufferSendFromISR(g_cdc_rx_ring, g_cdc_rx_ep_buf, nbytes, &woken);
        portEXIT_CRITICAL_SAFE(&g_cdc_mux);
    }
    cdc_arm_read();
    portYIELD_FROM_ISR(woken);
}

void cdc_in_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;
    (void)nbytes;

    g_cdc_tx_busy = false;
    BaseType_t woken = pdFALSE;
    if (g_cdc_tx_done != nullptr) {
        xSemaphoreGiveFromISR(g_cdc_tx_done, &woken);
    }
    portYIELD_FROM_ISR(woken);
}

// Called on SET_CONFIGURATION: the host may have restarted the data toggle, so
// drop whatever was queued and arm the first OUT read. The stream buffer is
// reset later from task context, where xStreamBufferReset() is legal.
void cdc_start()
{
    portENTER_CRITICAL_SAFE(&g_cdc_mux);
    g_cdc_tx_busy = false;
    g_cdc_configured = true;
    g_cdc_reset_pending = true;
    portEXIT_CRITICAL_SAFE(&g_cdc_mux);
    cdc_arm_read();
}

void cdc_stop()
{
    portENTER_CRITICAL_SAFE(&g_cdc_mux);
    g_cdc_configured = false;
    g_cdc_tx_busy = false;
    g_cdc_reset_pending = true;
    portEXIT_CRITICAL_SAFE(&g_cdc_mux);
}

// Block until the endpoint that is currently carrying data reports completion.
bool cdc_wait_tx_idle(uint32_t timeout_ms)
{
    while (g_cdc_tx_busy) {
        if (xSemaphoreTake(g_cdc_tx_done, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
            return false;
        }
    }
    return true;
}

// Start one IN transfer. A completion token may be left over from a transfer
// whose callback arrived after cdc_console_write() returned; consume it before
// the endpoint is marked busy again, otherwise the next wait returns at once
// and starts a second transfer while the first one is still in flight.
bool cdc_start_tx(const uint8_t *data, size_t length)
{
    (void)xSemaphoreTake(g_cdc_tx_done, 0);
    g_cdc_tx_busy = true;
    if (usbd_ep_start_write(0, kCdcInEp, data, length) != 0) {
        g_cdc_tx_busy = false;
        return false;
    }
    return true;
}

void usb_event_callback(uint8_t busid, uint8_t event)
{
    (void)busid;

    switch (event) {
    case USBD_EVENT_RESET:
        queue_reset();
        cdc_stop();
        break;
    case USBD_EVENT_CONFIGURED:
        queue_reset();
        arm_out_read(false);
        cdc_start();
        break;
    default:
        break;
    }
}

#else

void cdc_start()
{
}

void cdc_stop()
{
}

void usb_event_callback(uint8_t busid, uint8_t event)
{
    (void)busid;

    switch (event) {
    case USBD_EVENT_RESET:
        queue_reset();
        break;
    case USBD_EVENT_CONFIGURED:
        queue_reset();
        arm_out_read(false);
        break;
    default:
        break;
    }
}

#endif

} // namespace

extern "C" int cdc_console_read(uint8_t *buf, size_t len, uint32_t timeout_ms)
{
#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    if ((g_cdc_rx_ring == nullptr) || !g_cdc_configured) {
        return 0;
    }
    portENTER_CRITICAL_SAFE(&g_cdc_mux);
    if (g_cdc_reset_pending) {
        g_cdc_reset_pending = false;
        xStreamBufferReset(g_cdc_rx_ring);
    }
    portEXIT_CRITICAL_SAFE(&g_cdc_mux);
    return static_cast<int>(
        xStreamBufferReceive(g_cdc_rx_ring, buf, len, pdMS_TO_TICKS(timeout_ms)));
#else
    (void)buf;
    (void)len;
    (void)timeout_ms;
    return 0;
#endif
}

extern "C" int cdc_console_write(const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    if ((g_cdc_tx_mutex == nullptr) || (g_cdc_tx_done == nullptr) || !g_cdc_configured) {
        return -1;
    }
    if (xSemaphoreTake(g_cdc_tx_mutex, pdMS_TO_TICKS(timeout_ms)) != pdTRUE) {
        return 0;
    }

    size_t sent = 0;
    int result = static_cast<int>(sent);
    while (sent < len) {
        if (!cdc_wait_tx_idle(timeout_ms)) {
            result = (sent > 0) ? static_cast<int>(sent) : 0;
            xSemaphoreGive(g_cdc_tx_mutex);
            return result;
        }

        size_t chunk = len - sent;
        if (chunk > kCdcTxChunk) {
            chunk = kCdcTxChunk;
        }
        memcpy(g_cdc_tx_buf, buf + sent, chunk);
        if (!cdc_start_tx(g_cdc_tx_buf, chunk)) {
            xSemaphoreGive(g_cdc_tx_mutex);
            return result;
        }
        sent += chunk;

        if ((chunk % kCdcEpMps) == 0) {
            // A packet-aligned transfer needs a zero-length packet, otherwise
            // the host read stays pending until the next write arrives.
            if (!cdc_wait_tx_idle(timeout_ms)) {
                xSemaphoreGive(g_cdc_tx_mutex);
                return static_cast<int>(sent);
            }
            if (!cdc_start_tx(nullptr, 0)) {
                xSemaphoreGive(g_cdc_tx_mutex);
                return static_cast<int>(sent);
            }
        }
        result = static_cast<int>(sent);
    }

    xSemaphoreGive(g_cdc_tx_mutex);
    return result;
#else
    (void)buf;
    (void)len;
    (void)timeout_ms;
    return -1;
#endif
}

UsbCherryUsb::UsbCherryUsb(Dap &dap)
    : dap_(dap)
{
}

bool UsbCherryUsb::init()
{
    if (g_usb_lock == nullptr) {
        g_usb_lock = xSemaphoreCreateMutex();
        if (g_usb_lock == nullptr) {
            return false;
        }
    }
    if (xSemaphoreTake(g_usb_lock, portMAX_DELAY) != pdTRUE) {
        return false;
    }
    if (g_usb_active) {
        xSemaphoreGive(g_usb_lock);
        return true;
    }

    const DapInfo &info = dap_.info();

    g_dap = &dap_;
    g_manufacturer = info.vendor != nullptr ? info.vendor : DAP_MANUFACTURER_NAME;
    g_product = info.product != nullptr ? info.product : DAP_PRODUCT_NAME;
    g_serial = info.serial != nullptr ? info.serial : "";

    if (g_request_sem == nullptr) {
        g_request_sem = xSemaphoreCreateBinary();
        if (g_request_sem == nullptr) {
            xSemaphoreGive(g_usb_lock);
            return false;
        }
    }

    g_dap_interface = usbd_interface{};

    g_dap_out_ep.ep_addr = kDapOutEp;
    g_dap_out_ep.ep_cb = dap_out_callback;
    g_dap_in_ep.ep_addr = kDapInEp;
    g_dap_in_ep.ep_cb = dap_in_callback;

#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    // The console receiver runs from the USB interrupt into a stream buffer, so
    // the REPL task never touches the endpoint or the packet memory.
    if (g_cdc_rx_ring == nullptr) {
        g_cdc_rx_ring = xStreamBufferCreate(kCdcRxRingSize, 1);
        g_cdc_tx_mutex = xSemaphoreCreateMutex();
        g_cdc_tx_done = xSemaphoreCreateBinary();
        if ((g_cdc_rx_ring == nullptr) || (g_cdc_tx_mutex == nullptr) ||
            (g_cdc_tx_done == nullptr)) {
            xSemaphoreGive(g_usb_lock);
            return false;
        }
    }

    g_cdc_control_interface = usbd_interface{};
    g_cdc_data_interface = usbd_interface{};
    g_cdc_out_ep.ep_addr = kCdcOutEp;
    g_cdc_out_ep.ep_cb = cdc_out_callback;
    g_cdc_in_ep.ep_addr = kCdcInEp;
    g_cdc_in_ep.ep_cb = cdc_in_callback;
#endif

    usbd_desc_register(0, &s_usb_descriptor);
    usbd_add_interface(0, &g_dap_interface);
    usbd_add_endpoint(0, &g_dap_out_ep);
    usbd_add_endpoint(0, &g_dap_in_ep);
#if CONFIG_RTS_LINK_CONSOLE_ENABLE
    // Interface numbers follow the order of the add calls and must match the
    // descriptor: 0/1 CMSIS-DAP, 2/3 CDC control and data.
    usbd_add_interface(0, usbd_cdc_acm_init_intf(0, &g_cdc_control_interface));
    usbd_add_interface(0, usbd_cdc_acm_init_intf(0, &g_cdc_data_interface));
    usbd_add_endpoint(0, &g_cdc_out_ep);
    usbd_add_endpoint(0, &g_cdc_in_ep);
#endif

    queue_reset();
    xSemaphoreTake(g_request_sem, 0);
    if (usbd_initialize(0, ESP_USBD_BASE, usb_event_callback) != 0) {
        xSemaphoreGive(g_usb_lock);
        return false;
    }
    g_usb_active = true;
    xSemaphoreGive(g_usb_lock);
    return true;
}

void UsbCherryUsb::deinit()
{
    if ((g_usb_lock == nullptr) || (xSemaphoreTake(g_usb_lock, portMAX_DELAY) != pdTRUE)) {
        return;
    }
    if (g_usb_active) {
        g_usb_active = false;
        usbd_deinitialize(0);
        queue_reset();
        cdc_stop();
        if (g_request_sem != nullptr) {
            xSemaphoreTake(g_request_sem, 0);
        }
    }
    xSemaphoreGive(g_usb_lock);
}

void UsbCherryUsb::poll()
{
    if ((g_request_sem == nullptr) || (g_usb_lock == nullptr)) {
        return;
    }

    if (xSemaphoreTake(g_request_sem, pdMS_TO_TICKS(20)) != pdTRUE) {
        return;
    }
    if (xSemaphoreTake(g_usb_lock, portMAX_DELAY) != pdTRUE) {
        return;
    }
    if (!g_usb_active) {
        xSemaphoreGive(g_usb_lock);
        return;
    }

    // The DAP command runs outside the queue lock, into a local packet buffer.
    // The response is published only if the queue was not reset meanwhile.
    uint8_t response[DAP_PACKET_SIZE];

    for (;;) {
        uint16_t request_index = 0;
        uint16_t request_size = 0;
        uint32_t generation = 0;
        bool have_request = false;

        portENTER_CRITICAL_SAFE(&g_queue_mux);
        if (g_request_count_in != g_request_count_out) {
            request_index = g_request_index_out;
            request_size = g_request_size[request_index];
            g_request_index_out = next_index(g_request_index_out);
            g_request_count_out = static_cast<uint16_t>(g_request_count_out + 1);
            generation = g_queue_generation;
            have_request = true;
        }
        portEXIT_CRITICAL_SAFE(&g_queue_mux);

        if (!have_request) {
            break;
        }

        const uint32_t lengths = dap_.execute_command(
            g_request[request_index], request_size, response, sizeof(response));
        const size_t response_length = lengths & 0xFFFFu;
        if (response_length == 0) {
            continue;
        }

        portENTER_CRITICAL_SAFE(&g_queue_mux);
        if ((g_queue_generation == generation) &&
            (static_cast<uint16_t>(g_response_count_in - g_response_count_completed) <
             DAP_PACKET_COUNT)) {
            const uint16_t response_index = g_response_index_in;
            memcpy(g_response[response_index], response, response_length);
            g_response_size[response_index] = static_cast<uint16_t>(response_length);
            g_response_index_in = next_index(g_response_index_in);
            g_response_count_in = static_cast<uint16_t>(g_response_count_in + 1);
        }
        portEXIT_CRITICAL_SAFE(&g_queue_mux);
    }

    start_next_response();
    xSemaphoreGive(g_usb_lock);
}

} // namespace rtslink
