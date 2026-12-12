#ifndef MODEL_S_RETRO_GO_SYSTEM_H
#define MODEL_S_RETRO_GO_SYSTEM_H

#include <stddef.h>
#include <stdint.h>
#include <stdio.h>

#define IRAM_ATTR
#define rg_system_log(level, tag, ...) printf(__VA_ARGS__)

uint32_t rg_crc32(uint32_t crc, const uint8_t *data, size_t bytes);

#endif
