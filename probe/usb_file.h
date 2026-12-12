#ifndef MODEL_S_USB_FILE_H
#define MODEL_S_USB_FILE_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

bool usb_file_active(void);
bool usb_file_command(const char *command, bool can_start, char *reply, size_t size);
void usb_file_poll(uint32_t now, bool connected);

#endif
