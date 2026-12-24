#ifndef MODEL_S_ROM_FILES_H
#define MODEL_S_ROM_FILES_H

#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>

enum RomSystem { ROM_NONE, ROM_NES, ROM_GB, ROM_SNES, ROM_GBA, ROM_GG, ROM_MD, ROM_PCE, ROM_MUSIC };
enum { ROM_PATH_SIZE = 1024 };

enum RomSystem rom_system(const char *name);
uint32_t rom_file_crc(void);
void rom_file_set_crc(uint32_t crc);
uint8_t *rom_file_load(const char *path, size_t *length, char *reply, size_t reply_size);
bool rom_sram_load(const char *rom_path, uint8_t *buffer, size_t max_size, size_t *loaded_size);
bool rom_sram_save(const char *rom_path, const uint8_t *buffer, size_t size);

#endif
