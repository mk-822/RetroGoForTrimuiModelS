#include <stdint.h>
#include <stdbool.h>
#include "boot_info.h"

// One raw LZ4 block. The existing SPL checks the complete packed image CRC.
// Both buffers are limited to 8 MiB, including all extended lengths.
static inline bool length(const uint8_t **p, const uint8_t *end, unsigned *n)
{
    if (*n == 15) {
        unsigned extra;
        do {
            if (*p == end) return false;
            extra = *(*p)++;
            *n += extra;
            if (*n > 0x800000) return false;
        } while (extra == 255);
    }
    return true;
}

bool decode_block(const uint8_t *in, unsigned size, uint8_t *out, unsigned capacity)
{
    const uint8_t *end = in + size;
    unsigned pos = 0;
    while (in < end) {
        unsigned token = *in++;
        unsigned n = token >> 4;
        if (!length(&in, end, &n) || n > (unsigned)(end - in) || n > capacity - pos)
            return false;
        while (n--) out[pos++] = *in++;
        if (in == end) return pos == capacity;
        if (end - in < 2) return false;
        unsigned distance = in[0] | (in[1] << 8);
        in += 2;
        if (!distance || distance > pos) return false;
        n = token & 15;
        if (!length(&in, end, &n) || n + 4 > capacity - pos) return false;
        // Forward copy permits overlapping matches, including byte runs.
        unsigned src = pos - distance;
        n += 4;
        while (n--) out[pos++] = out[src++];
    }
    return false;
}

#ifdef APP_BYTES
_Static_assert(APP_BYTES > 0 && APP_BYTES <= 0x800000, "Invalid application size");
extern const uint8_t packed[], packed_end[];
bool unpack(void)
{
    return decode_block(packed, (uintptr_t)packed_end - (uintptr_t)packed,
                        (uint8_t *)0x80000000, APP_BYTES);
}

void finish_timer(void)
{
    volatile uint32_t *timer = (volatile uint32_t *)0x01c20c00;
    uint32_t elapsed = UINT32_MAX - timer[6];
    timer[4] = 0;
    timer[1] = 1;
    if (SD_BOOT_INFO->tag == SD_BOOT_TAG)
        SD_BOOT_INFO->loader_ms += (elapsed + 12000u) / 24000u;
}
#endif
