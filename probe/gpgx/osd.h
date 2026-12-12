#ifndef _OSD_H
#define _OSD_H

#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "rg_system.h"

#define MAX_INPUTS 8
#define MAX_KEYS 8
#define MAXPATHLEN 1024

#ifndef TRUE
#define TRUE 1
#endif

#ifndef FALSE
#define FALSE 0
#endif

#ifndef M_PI
#define M_PI 3.1415926535897932385
#endif

#define crc32(crc, buf, len) rg_crc32((crc), (const uint8_t *)(buf), (uint32_t)(len))
#define CHEATS_UPDATE() do {} while (0)

#define MAX_SPRITES_PER_LINE 80
#define TMS_MAX_SPRITES_PER_LINE 4
#define MODE4_MAX_SPRITES_PER_LINE 8
#define MODE5_MAX_SPRITES_PER_LINE (bitmap.viewport.w >> 4)
#define MODE5_MAX_SPRITE_PIXELS max_sprite_pixels

typedef struct
{
  int8_t device;
  uint8_t port;
  uint8_t padtype;
} t_input_config;

typedef struct
{
  char version[16];
  uint8_t hq_fm;
  uint8_t filter;
  uint8_t hq_psg;
  uint8_t ym2612;
  uint8_t ym2413;
  uint8_t mono;
  int16_t psg_preamp;
  int16_t fm_preamp;
  int16_t cdda_volume;
  int16_t pcm_volume;
  uint16_t lp_range;
  int16_t low_freq;
  int16_t high_freq;
  int16_t lg;
  int16_t mg;
  int16_t hg;
  uint8_t system;
  uint8_t region_detect;
  uint8_t master_clock;
  uint8_t vdp_mode;
  uint8_t force_dtack;
  uint8_t addr_error;
  uint8_t bios;
  uint8_t lock_on;
  uint8_t add_on;
  uint8_t overscan;
  uint8_t aspect_ratio;
  uint8_t ntsc;
  uint8_t lcd;
  uint8_t gg_extra;
  uint8_t left_border;
  uint8_t render;
  t_input_config input[MAX_INPUTS];
  uint8_t invert_mouse;
  uint8_t gun_cursor;
  uint32_t overclock;
  uint8_t no_sprite_limit;
  uint8_t enhanced_vscroll;
  uint8_t enhanced_vscroll_limit;
  uint8_t cd_latency;
  bool cd_precache;
} t_config;

extern t_config config;

extern char GG_ROM[256];
extern char AR_ROM[256];
extern char SK_ROM[256];
extern char SK_UPMEM[256];
extern char GG_BIOS[256];
extern char MD_BIOS[256];
extern char CD_BIOS_EU[256];
extern char CD_BIOS_US[256];
extern char CD_BIOS_JP[256];
extern char MS_BIOS_US[256];
extern char MS_BIOS_EU[256];
extern char MS_BIOS_JP[256];

extern void osd_input_update(void);
extern int load_archive(char *filename, unsigned char *buffer, int maxsize, char *extension);

/* Cartridge-only build: CD streams always fail cleanly so load_rom falls through to load_archive(). */
#define cdStream            void
static inline cdStream *gpgx_cd_open(const char *fname) { (void)fname; return NULL; }
static inline int gpgx_cd_close(cdStream *f) { (void)f; return 0; }
static inline size_t gpgx_cd_read(void *buf, size_t sz, size_t cnt, cdStream *f) { (void)buf; (void)sz; (void)cnt; (void)f; return 0; }
static inline int gpgx_cd_seek(cdStream *f, long off, int w) { (void)f; (void)off; (void)w; return -1; }
static inline long gpgx_cd_tell(cdStream *f) { (void)f; return 0; }
static inline char *gpgx_cd_gets(char *buf, int n, cdStream *f) { (void)buf; (void)n; (void)f; return NULL; }

#define cdStreamOpen(fname) gpgx_cd_open(fname)
#define cdStreamClose(f)    gpgx_cd_close(f)
#define cdStreamRead(b,s,c,f) gpgx_cd_read((b),(s),(c),(f))
#define cdStreamSeek(f,o,w) gpgx_cd_seek((f),(o),(w))
#define cdStreamTell(f)     gpgx_cd_tell(f)
#define cdStreamGets(b,n,f) gpgx_cd_gets((b),(n),(f))

/* Avoid symbol collisions with gpSP and Nofrendo cores */
#define load_bios   gpgx_load_bios
#define state_load  gpgx_state_load
#define state_save  gpgx_state_save
#define input_init  gpgx_input_init
#define input_reset gpgx_input_reset
#define reg         gpgx_vdp_reg
#define vram        gpgx_vdp_vram

#endif /* _OSD_H */
