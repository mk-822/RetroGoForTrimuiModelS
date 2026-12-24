#ifndef MODEL_S_USB_AUDIO_H
#define MODEL_S_USB_AUDIO_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

typedef unsigned (*usb_audio_fill_cb)(int16_t *stereo_out, unsigned max_frames);

enum UsbAudioEvent {
    USB_AUDIO_EVENT_NONE = 0,
    USB_AUDIO_EVENT_CONNECTED,
    USB_AUDIO_EVENT_DISCONNECTED
};

void usb_audio_enter(usb_audio_fill_cb fill_cb);
void usb_audio_exit(void);
enum UsbAudioEvent usb_audio_poll(void);
bool usb_audio_connected(void);
unsigned usb_audio_sample_rate(void);
void usb_audio_set_streaming(bool active);
void usb_audio_diag(char *out, size_t size);
const uint8_t *usb_audio_last_cfg(uint16_t *len_out);

#endif
