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

namespace rtslink {
namespace {

// ---------------------------------------------------------------------------
// Endpoints and descriptors
// ---------------------------------------------------------------------------

constexpr uint8_t kDapInEp = 0x81;
constexpr uint8_t kDapOutEp = 0x01;

// Second function of the composite device: a CDC-ACM serial port. Endpoint
// numbers are chosen so that the CMSIS-DAP pair (1) is untouched.
constexpr uint8_t kCdcNotifyEp = 0x82;
constexpr uint8_t kCdcOutEp = 0x03;
constexpr uint8_t kCdcInEp = 0x83;
constexpr uint16_t kCdcEpMps = 64;
constexpr uint8_t kCdcFirstInterface = 2;

constexpr uint8_t kWinUsbVendorCode = 0x20;
// Function subset header (8) + compatible ID (20) + registry property (132).
constexpr uint16_t kWinUsbFunctionSubsetLen =
    WINUSB_FUNCTION_SUBSET_HEADER_SIZE + USB_MSOSV2_COMP_ID_FUNCTION_WINUSB_SINGLE_DESCRIPTOR_LEN;
constexpr uint16_t kWinUsbDescriptorSetLen =
    WINUSB_DESCRIPTOR_SET_HEADER_SIZE + kWinUsbFunctionSubsetLen;

constexpr uint16_t kConfigSize =
    9 + 8 + 9 + 7 + 7 + 9 + CDC_ACM_DESCRIPTOR_LEN;
constexpr uint8_t kConfigValue = 1;
constexpr uint8_t kDapInterfaceStringIndex = 4;
constexpr uint8_t kCdcInterfaceStringIndex = 5;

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
    USB_CONFIG_DESCRIPTOR_INIT(kConfigSize, 4, kConfigValue, USB_CONFIG_BUS_POWERED, 100),
    // Interface 1 carries no endpoints. It only completes the interface
    // association so the device is enumerated as composite and Windows binds
    // WinUSB to the whole CMSIS-DAP function.
    USB_IAD_DESCRIPTOR_INIT(0, 2, 0xFF, 0x00, 0x00),
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0x00, 0x02, 0xFF, 0x00, 0x00, kDapInterfaceStringIndex),
    USB_ENDPOINT_DESCRIPTOR_INIT(kDapOutEp, USB_ENDPOINT_TYPE_BULK, DAP_PACKET_SIZE, 0x00),
    USB_ENDPOINT_DESCRIPTOR_INIT(kDapInEp, USB_ENDPOINT_TYPE_BULK, DAP_PACKET_SIZE, 0x00),
    USB_INTERFACE_DESCRIPTOR_INIT(1, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00),
    // CDC-ACM function (control interface 2 + data interface 3). It brings its
    // own IAD, so the WinUSB subset above is unaffected.
    CDC_ACM_DESCRIPTOR_INIT(kCdcFirstInterface, kCdcNotifyEp, kCdcOutEp, kCdcInEp, kCdcEpMps,
                            kCdcInterfaceStringIndex),
};

static const uint8_t kOtherSpeedConfigDescriptor[] = {
    USB_OTHER_SPEED_CONFIG_DESCRIPTOR_INIT(kConfigSize, 4, kConfigValue,
                                           USB_CONFIG_BUS_POWERED, 100),
    USB_IAD_DESCRIPTOR_INIT(0, 2, 0xFF, 0x00, 0x00),
    USB_INTERFACE_DESCRIPTOR_INIT(0, 0x00, 0x02, 0xFF, 0x00, 0x00, kDapInterfaceStringIndex),
    USB_ENDPOINT_DESCRIPTOR_INIT(kDapOutEp, USB_ENDPOINT_TYPE_BULK, DAP_PACKET_SIZE, 0x00),
    USB_ENDPOINT_DESCRIPTOR_INIT(kDapInEp, USB_ENDPOINT_TYPE_BULK, DAP_PACKET_SIZE, 0x00),
    USB_INTERFACE_DESCRIPTOR_INIT(1, 0x00, 0x00, 0xFF, 0x00, 0x00, 0x00),
    CDC_ACM_DESCRIPTOR_INIT(kCdcFirstInterface, kCdcNotifyEp, kCdcOutEp, kCdcInEp, kCdcEpMps,
                            kCdcInterfaceStringIndex),
};

static const uint8_t kDeviceQualifierDescriptor[] = {
    USB_DEVICE_QUALIFIER_DESCRIPTOR_INIT(USB_2_1, 0x00, 0x00, 0x00, 0x01),
};

char kLangIdDescriptor[] = {0x09, 0x04};

const char *g_manufacturer = "RTS";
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
    case kCdcInterfaceStringIndex:
        return "rts-link console";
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

volatile uint16_t g_request_index_in = 0;
volatile uint16_t g_request_index_out = 0;
volatile uint16_t g_request_count_in = 0;
volatile uint16_t g_request_count_out = 0;
volatile bool g_request_idle = true;

volatile uint16_t g_response_index_in = 0;
volatile uint16_t g_response_index_out = 0;
volatile uint16_t g_response_count_in = 0;
volatile uint16_t g_response_count_out = 0;
volatile bool g_response_idle = true;

uint16_t g_response_size[DAP_PACKET_COUNT];

Dap *g_dap = nullptr;
SemaphoreHandle_t g_request_sem = nullptr;

struct usbd_interface g_dap_interface;
struct usbd_endpoint g_dap_out_ep;
struct usbd_endpoint g_dap_in_ep;

struct usbd_interface g_cdc_control_interface;
struct usbd_interface g_cdc_data_interface;
struct usbd_endpoint g_cdc_out_ep;
struct usbd_endpoint g_cdc_in_ep;

inline uint16_t next_index(uint16_t index)
{
    index++;
    return (index == DAP_PACKET_COUNT) ? 0 : index;
}

// Requests received but not yet answered. This also bounds the queued
// responses to DAP_PACKET_COUNT, the pipeline depth a CMSIS-DAP host expects.
inline uint16_t outstanding_requests()
{
    return static_cast<uint16_t>(g_request_count_in - g_response_count_out);
}

// Arm the next OUT read when the pipeline has room. Without this backpressure
// the host can outrun the IN endpoint and overwrite unread responses.
void arm_out_read(bool read_completed)
{
    if (read_completed) {
        g_request_idle = true;
    }
    if (g_request_idle && (outstanding_requests() < DAP_PACKET_COUNT)) {
        g_request_idle = false;
        usbd_ep_start_read(0, kDapOutEp, g_request[g_request_index_in], DAP_PACKET_SIZE);
    }
}

void start_next_response()
{
    if (!g_response_idle || (g_response_count_in == g_response_count_out)) {
        return;
    }

    const uint16_t index = g_response_index_out;
    const uint16_t size = g_response_size[index];
    // Advance the bookkeeping first: the transfer can complete before the
    // call returns.
    g_response_index_out = next_index(g_response_index_out);
    g_response_count_out = static_cast<uint16_t>(g_response_count_out + 1);
    g_response_idle = false;
    usbd_ep_start_write(0, kDapInEp, g_response[index], size);
}

void queue_reset()
{
    g_request_index_in = 0;
    g_request_index_out = 0;
    g_request_count_in = 0;
    g_request_count_out = 0;
    g_request_idle = true;

    g_response_index_in = 0;
    g_response_index_out = 0;
    g_response_count_in = 0;
    g_response_count_out = 0;
    g_response_idle = true;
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

    if (g_request[g_request_index_in][0] == ID_DAP_TransferAbort) {
        // Handled out of band, never queued and never answered.
        if (g_dap != nullptr) {
            g_dap->request_abort();
        }
    } else {
        g_request_index_in = next_index(g_request_index_in);
        g_request_count_in = static_cast<uint16_t>(g_request_count_in + 1);
    }

    arm_out_read(true);

    BaseType_t woken = pdFALSE;
    xSemaphoreGiveFromISR(g_request_sem, &woken);
    portYIELD_FROM_ISR(woken);
}

void dap_in_callback(uint8_t busid, uint8_t ep, uint32_t nbytes)
{
    (void)busid;
    (void)ep;
    (void)nbytes;

    // The previous response is out; send the next one if there is any.
    g_response_idle = true;
    start_next_response();

    // A response slot may have been freed, allow one more request.
    arm_out_read(false);
}

// ---------------------------------------------------------------------------
// CDC-ACM console
// ---------------------------------------------------------------------------

constexpr size_t kCdcRxRingSize = 1024;
constexpr size_t kCdcTxChunk = 512;

USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_cdc_rx_ep_buf[kCdcEpMps];
USB_NOCACHE_RAM_SECTION USB_MEM_ALIGNX uint8_t g_cdc_tx_buf[kCdcTxChunk];

StreamBufferHandle_t g_cdc_rx_ring = nullptr;
SemaphoreHandle_t g_cdc_tx_mutex = nullptr;
SemaphoreHandle_t g_cdc_tx_done = nullptr;
volatile bool g_cdc_tx_busy = false;
volatile bool g_cdc_configured = false;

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
        xStreamBufferSendFromISR(g_cdc_rx_ring, g_cdc_rx_ep_buf, nbytes, &woken);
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
// drop whatever was queued and arm the first OUT read.
void cdc_start()
{
    if (g_cdc_rx_ring != nullptr) {
        xStreamBufferReset(g_cdc_rx_ring);
    }
    g_cdc_tx_busy = false;
    g_cdc_configured = true;
    cdc_arm_read();
}

void cdc_stop()
{
    g_cdc_configured = false;
    g_cdc_tx_busy = false;
    if (g_cdc_rx_ring != nullptr) {
        xStreamBufferReset(g_cdc_rx_ring);
    }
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

} // namespace

extern "C" int cdc_console_read(uint8_t *buf, size_t len, uint32_t timeout_ms)
{
    if ((g_cdc_rx_ring == nullptr) || !g_cdc_configured) {
        return 0;
    }
    return static_cast<int>(
        xStreamBufferReceive(g_cdc_rx_ring, buf, len, pdMS_TO_TICKS(timeout_ms)));
}

extern "C" int cdc_console_write(const uint8_t *buf, size_t len, uint32_t timeout_ms)
{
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
        g_cdc_tx_busy = true;
        usbd_ep_start_write(0, kCdcInEp, g_cdc_tx_buf, chunk);
        sent += chunk;

        if ((chunk % kCdcEpMps) == 0) {
            // A packet-aligned transfer needs a zero-length packet, otherwise
            // the host read stays pending until the next write arrives.
            if (!cdc_wait_tx_idle(timeout_ms)) {
                xSemaphoreGive(g_cdc_tx_mutex);
                return static_cast<int>(sent);
            }
            g_cdc_tx_busy = true;
            usbd_ep_start_write(0, kCdcInEp, nullptr, 0);
        }
        result = static_cast<int>(sent);
    }

    xSemaphoreGive(g_cdc_tx_mutex);
    return result;
}

UsbCherryUsb::UsbCherryUsb(Dap &dap, const char *manufacturer, const char *product,
                           const char *serial)
    : dap_(dap), manufacturer_(manufacturer), product_(product), serial_(serial)
{
}

bool UsbCherryUsb::init()
{
    g_dap = &dap_;
    g_manufacturer = manufacturer_ != nullptr ? manufacturer_ : "RTS";
    g_product = product_ != nullptr ? product_ : DAP_PRODUCT_NAME;
    g_serial = serial_ != nullptr ? serial_ : "";

    if (g_request_sem == nullptr) {
        g_request_sem = xSemaphoreCreateBinary();
        if (g_request_sem == nullptr) {
            return false;
        }
    }

    g_dap_interface = usbd_interface{};

    g_dap_out_ep.ep_addr = kDapOutEp;
    g_dap_out_ep.ep_cb = dap_out_callback;
    g_dap_in_ep.ep_addr = kDapInEp;
    g_dap_in_ep.ep_cb = dap_in_callback;

    // The console receiver runs from the USB interrupt into a stream buffer, so
    // the REPL task never touches the endpoint or the packet memory.
    if (g_cdc_rx_ring == nullptr) {
        g_cdc_rx_ring = xStreamBufferCreate(kCdcRxRingSize, 1);
        g_cdc_tx_mutex = xSemaphoreCreateMutex();
        g_cdc_tx_done = xSemaphoreCreateBinary();
        if ((g_cdc_rx_ring == nullptr) || (g_cdc_tx_mutex == nullptr) ||
            (g_cdc_tx_done == nullptr)) {
            return false;
        }
    }

    g_cdc_control_interface = usbd_interface{};
    g_cdc_data_interface = usbd_interface{};
    g_cdc_out_ep.ep_addr = kCdcOutEp;
    g_cdc_out_ep.ep_cb = cdc_out_callback;
    g_cdc_in_ep.ep_addr = kCdcInEp;
    g_cdc_in_ep.ep_cb = cdc_in_callback;

    usbd_desc_register(0, &s_usb_descriptor);
    usbd_add_interface(0, &g_dap_interface);
    usbd_add_endpoint(0, &g_dap_out_ep);
    usbd_add_endpoint(0, &g_dap_in_ep);
    // Interface numbers follow the order of the add calls and must match the
    // descriptor: 0/1 CMSIS-DAP, 2/3 CDC control and data.
    usbd_add_interface(0, usbd_cdc_acm_init_intf(0, &g_cdc_control_interface));
    usbd_add_interface(0, usbd_cdc_acm_init_intf(0, &g_cdc_data_interface));
    usbd_add_endpoint(0, &g_cdc_out_ep);
    usbd_add_endpoint(0, &g_cdc_in_ep);

    return usbd_initialize(0, ESP_USBD_BASE, usb_event_callback) == 0;
}

void UsbCherryUsb::poll()
{
    if (g_request_sem == nullptr) {
        return;
    }

    if (xSemaphoreTake(g_request_sem, pdMS_TO_TICKS(20)) != pdTRUE) {
        return;
    }

    while (g_request_count_in != g_request_count_out) {
        // Coalesce queued commands into one ExecuteCommands packet.
        uint16_t scan = g_request_index_out;
        while (g_request[scan][0] == ID_DAP_QueueCommands) {
            g_request[scan][0] = ID_DAP_ExecuteCommands;
            scan = next_index(scan);
            if (scan == g_request_index_in) {
                break;
            }
        }

        const uint16_t request_index = g_request_index_out;
        const uint16_t response_index = g_response_index_in;

        g_response_size[response_index] =
            static_cast<uint16_t>(dap_.execute_command(g_request[request_index],
                                                       g_response[response_index]));

        g_request_index_out = next_index(g_request_index_out);
        g_request_count_out = static_cast<uint16_t>(g_request_count_out + 1);

        g_response_index_in = next_index(g_response_index_in);
        g_response_count_in = static_cast<uint16_t>(g_response_count_in + 1);
    }

    start_next_response();
}

} // namespace rtslink
