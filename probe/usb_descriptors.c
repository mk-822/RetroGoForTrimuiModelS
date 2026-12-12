#include "tusb.h"

enum {
    INTERFACE_CDC,
    INTERFACE_CDC_DATA,
    INTERFACE_COUNT
};

static const tusb_desc_device_t device = {
    .bLength = sizeof(tusb_desc_device_t),
    .bDescriptorType = TUSB_DESC_DEVICE,
    .bcdUSB = 0x0200,
    .bDeviceClass = TUSB_CLASS_MISC,
    .bDeviceSubClass = MISC_SUBCLASS_COMMON,
    .bDeviceProtocol = MISC_PROTOCOL_IAD,
    .bMaxPacketSize0 = CFG_TUD_ENDPOINT0_SIZE,
    // TinyUSB's example VID/PID for local testing.
    .idVendor = 0xcafe,
    .idProduct = 0x4001,
    .bcdDevice = 0x0100,
    .iManufacturer = 1,
    .iProduct = 2,
    .bNumConfigurations = 1
};

static const uint8_t configuration[] = {
    TUD_CONFIG_DESCRIPTOR(1, INTERFACE_COUNT, 0,
                          TUD_CONFIG_DESC_LEN + TUD_CDC_DESC_LEN, 0, 100),
    TUD_CDC_DESCRIPTOR(INTERFACE_CDC, 0, 0x81, 8, 0x02, 0x82, 64)
};

const uint8_t *tud_descriptor_device_cb(void)
{
    return (const uint8_t *)&device;
}

const uint8_t *tud_descriptor_configuration_cb(uint8_t index)
{
    return index == 0 ? configuration : NULL;
}

const uint16_t *tud_descriptor_string_cb(uint8_t index, uint16_t language)
{
    (void)language;
    static const char *const strings[] = {NULL, "Retro-Go development", "Model S RAM probe"};
    static uint16_t descriptor[32];
    if (index == 0) {
        descriptor[0] = (TUSB_DESC_STRING << 8) | 4;
        descriptor[1] = 0x0409;
        return descriptor;
    }
    if (index >= TU_ARRAY_SIZE(strings)) {
        return NULL;
    }
    size_t count = 0;
    while (count < TU_ARRAY_SIZE(descriptor) - 1 && strings[index][count]) {
        descriptor[count + 1] = (uint8_t)strings[index][count];
        ++count;
    }
    descriptor[0] = (TUSB_DESC_STRING << 8) | (uint16_t)(2 * (count + 1));
    return descriptor;
}
