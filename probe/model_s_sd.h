#ifndef MODEL_S_SD_H
#define MODEL_S_SD_H

#include <stdint.h>

void sd_shutdown(void);
uint32_t sd_sector_count(void);
const char *sd_last_stage(void);
uint32_t sd_last_irq(void);

#endif
