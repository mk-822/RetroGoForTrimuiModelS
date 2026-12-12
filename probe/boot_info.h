#ifndef MODEL_S_BOOT_INFO_H
#define MODEL_S_BOOT_INFO_H

#include <stdint.h>

// Reserved between the 8 MiB application region and the heap at 0x81000000.
#define SD_BOOT_INFO ((volatile struct BootInfo *)0x80800000u)
#define SD_BOOT_TAG UINT32_C(0x53444254)

struct BootInfo {
    uint32_t tag;
    uint32_t loader_ms;
};

#endif
