#include "rgapps_setup.h"

#include <ctype.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>

#include "miniz.h"

#ifndef RGAPPS_SETUP_HOST_TEST
#include "display_test.h"
#include "ff.h"
#include "model_s_lcd.h"
#include "rg_system.h"
#include "tusb.h"
#include "ui_settings.h"
#include "ui_text.h"
#include "ui_theme.h"
#else
#include <dirent.h>
#include <errno.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

/* -------------------------------------------------------------------------- */
/* Platform abstraction (FatFs + LCD on device, POSIX + stdout on host test)  */
/* -------------------------------------------------------------------------- */

#ifdef RGAPPS_SETUP_HOST_TEST

static char g_host_root[512] = ".";

void rgapps_setup_host_set_root(const char *root)
{
    snprintf(g_host_root, sizeof(g_host_root), "%s", root);
}

static uint32_t host_crc32(uint32_t crc, const void *data, size_t len)
{
    const uint8_t *p = (const uint8_t *)data;
    crc = ~crc;
    for (size_t i = 0; i < len; ++i) {
        crc ^= p[i];
        for (int b = 0; b < 8; ++b) {
            crc = (crc >> 1) ^ (0xedb88320u & (uint32_t)-(int32_t)(crc & 1u));
        }
    }
    return ~crc;
}
#define setup_crc32(c, d, l) host_crc32((c), (d), (l))

static void host_path(const char *vpath, char *out, size_t cap)
{
    if (strncmp(vpath, "0:/", 3) == 0) {
        vpath += 3;
    } else if (vpath[0] == '/') {
        vpath += 1;
    }
    if (vpath[0] == '\0') {
        snprintf(out, cap, "%s", g_host_root);
    } else {
        snprintf(out, cap, "%s/%s", g_host_root, vpath);
    }
}

typedef struct {
    FILE *fp;
} SetupFile;

static bool sf_mount(void) { return true; }
static void sf_unmount(void) {}

static bool sf_open_read(SetupFile *f, const char *vpath)
{
    char p[768];
    host_path(vpath, p, sizeof(p));
    f->fp = fopen(p, "rb");
    return f->fp != NULL;
}

static bool sf_open_write(SetupFile *f, const char *vpath)
{
    char p[768];
    host_path(vpath, p, sizeof(p));
    f->fp = fopen(p, "wb");
    return f->fp != NULL;
}

static bool sf_close(SetupFile *f)
{
    if (!f->fp) return true;
    int rc = fclose(f->fp);
    f->fp = NULL;
    return rc == 0;
}

static uint64_t sf_size(SetupFile *f)
{
    long cur = ftell(f->fp);
    fseek(f->fp, 0, SEEK_END);
    long end = ftell(f->fp);
    fseek(f->fp, cur, SEEK_SET);
    return end >= 0 ? (uint64_t)end : 0;
}

static bool sf_seek(SetupFile *f, uint64_t off)
{
    return fseek(f->fp, (long)off, SEEK_SET) == 0;
}

static bool sf_read_exact(SetupFile *f, void *buf, size_t len)
{
    return len == 0 || fread(buf, 1, len, f->fp) == len;
}

static bool sf_write_exact(SetupFile *f, const void *buf, size_t len)
{
    return len == 0 || fwrite(buf, 1, len, f->fp) == len;
}

static bool sf_mkdir(const char *vpath)
{
    char p[768];
    host_path(vpath, p, sizeof(p));
    return mkdir(p, 0755) == 0 || errno == EEXIST;
}

static bool sf_exists(const char *vpath)
{
    char p[768];
    struct stat st;
    host_path(vpath, p, sizeof(p));
    return stat(p, &st) == 0;
}

static bool sf_unlink(const char *vpath)
{
    char p[768];
    host_path(vpath, p, sizeof(p));
    return unlink(p) == 0;
}

static void setup_poll(void) {}
static void show_progress(unsigned pct, const char *step_en, const char *step_ja, const char *detail)
{
    (void)step_ja;
    printf("[%3u%%] %s%s%s\n", pct, step_en, detail && detail[0] ? " - " : "", detail ? detail : "");
}

typedef void (*RootScanCb)(const char *name, uint64_t size, bool is_dir, void *ctx);

static bool sf_scan_root(RootScanCb cb, void *ctx)
{
    DIR *d = opendir(g_host_root);
    if (!d) return false;
    struct dirent *de;
    while ((de = readdir(d)) != NULL) {
        if (strcmp(de->d_name, ".") == 0 || strcmp(de->d_name, "..") == 0) continue;
        char full[768];
        snprintf(full, sizeof(full), "%s/%s", g_host_root, de->d_name);
        struct stat st;
        if (stat(full, &st) != 0) continue;
        cb(de->d_name, (uint64_t)st.st_size, S_ISDIR(st.st_mode), ctx);
    }
    closedir(d);
    return true;
}

#else /* Device (FatFs + TRIMUI MODEL S LCD) */

static FATFS g_volume;

#define setup_crc32(c, d, l) rg_crc32((c), (d), (l))

typedef struct {
    FIL fil;
    bool open;
} SetupFile;

static bool sf_mount(void)
{
    return f_mount(&g_volume, "0:", 1) == FR_OK;
}

static void sf_unmount(void)
{
    f_mount(NULL, "0:", 0);
}

static void setup_poll(void)
{
    tud_task();
    lcd_poll();
}

static bool sf_open_read(SetupFile *f, const char *vpath)
{
    f->open = (f_open(&f->fil, vpath, FA_READ) == FR_OK);
    return f->open;
}

static bool sf_open_write(SetupFile *f, const char *vpath)
{
    f->open = (f_open(&f->fil, vpath, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK);
    return f->open;
}

static bool sf_close(SetupFile *f)
{
    if (!f->open) return true;
    FRESULT rc = f_close(&f->fil);
    f->open = false;
    return rc == FR_OK;
}

static uint64_t sf_size(SetupFile *f)
{
    return (uint64_t)f_size(&f->fil);
}

static bool sf_seek(SetupFile *f, uint64_t off)
{
    if (off > 0xffffffffu) return false;
    return f_lseek(&f->fil, (FSIZE_t)off) == FR_OK;
}

static bool sf_read_exact(SetupFile *f, void *buf, size_t len)
{
    uint8_t *dst = (uint8_t *)buf;
    size_t pos = 0;
    while (pos < len) {
        UINT chunk = (len - pos) > 32768u ? 32768u : (UINT)(len - pos);
        UINT got = 0;
        if (f_read(&f->fil, dst + pos, chunk, &got) != FR_OK || got == 0) {
            return false;
        }
        pos += got;
        setup_poll();
    }
    return true;
}

static bool sf_write_exact(SetupFile *f, const void *buf, size_t len)
{
    const uint8_t *src = (const uint8_t *)buf;
    size_t pos = 0;
    while (pos < len) {
        UINT chunk = (len - pos) > 32768u ? 32768u : (UINT)(len - pos);
        UINT put = 0;
        if (f_write(&f->fil, src + pos, chunk, &put) != FR_OK || put != chunk) {
            return false;
        }
        pos += put;
        setup_poll();
    }
    return true;
}

static bool sf_mkdir(const char *vpath)
{
    FRESULT rc = f_mkdir(vpath);
    return rc == FR_OK || rc == FR_EXIST;
}

static bool sf_exists(const char *vpath)
{
    return f_stat(vpath, NULL) == FR_OK;
}

static bool sf_unlink(const char *vpath)
{
    return f_unlink(vpath) == FR_OK;
}

static void show_progress(unsigned pct, const char *step_en, const char *step_ja, const char *detail)
{
    if (pct > 100u) pct = 100u;
    bool ja = ui_lang_ja();
    uint32_t *fb = lcd_draw_buffer();
    for (unsigned i = 0; i < LCD_WIDTH * LCD_HEIGHT; ++i) {
        fb[i] = 0x10141c;
    }

    unsigned x = 20, w = LCD_WIDTH - 40;
    ui_text(fb, x, 46, w, ja ? "RGApps セットアップ" : "RGApps Setup", 2, 0x80c0ff);
    ui_text(fb, x, 80, w, ja ? "電源を切らないでください" : "Do not power off", 1, 0xf0c060);
    ui_text(fb, x, 108, w, ja ? step_ja : step_en, 1, 0xffffff);
    if (detail && detail[0]) {
        ui_text(fb, x, 126, w, detail, 1, 0xb0bac8);
    }

    /* Progress bar */
    unsigned bx = x, by = 152, bw = w, bh = 14;
    screen_rect(fb, bx, by, bw, bh, 0x3b4658);
    screen_rect(fb, bx + 1, by + 1, bw - 2, bh - 2, 0x181f2c);
    unsigned fill = ((bw - 4) * pct) / 100u;
    if (fill > 0) {
        screen_rect(fb, bx + 2, by + 2, fill, bh - 4, 0x4ca8ff);
    }

    char pct_buf[16];
    snprintf(pct_buf, sizeof(pct_buf), "%u%%", pct);
    ui_text(fb, bx + bw - ui_text_width(pct_buf), by + 20, 48, pct_buf, 1, 0xd0d8e4);

    lcd_present();
    for (unsigned i = 0; i < 2; ++i) {
        setup_poll();
    }
}

typedef void (*RootScanCb)(const char *name, uint64_t size, bool is_dir, void *ctx);

static bool sf_scan_root(RootScanCb cb, void *ctx)
{
    DIR dir;
    if (f_opendir(&dir, "0:/") != FR_OK) {
        return false;
    }
    FILINFO info;
    while (f_readdir(&dir, &info) == FR_OK && info.fname[0] != '\0') {
        cb(info.fname, (uint64_t)info.fsize, (info.fattrib & AM_DIR) != 0, ctx);
    }
    f_closedir(&dir);
    return true;
}

#endif

/* -------------------------------------------------------------------------- */
/* Helpers                                                                    */
/* -------------------------------------------------------------------------- */

static uint16_t rd_le16(const uint8_t *p)
{
    return (uint16_t)p[0] | ((uint16_t)p[1] << 8);
}

static uint32_t rd_le32(const uint8_t *p)
{
    return (uint32_t)p[0] | ((uint32_t)p[1] << 8) |
           ((uint32_t)p[2] << 16) | ((uint32_t)p[3] << 24);
}

static uint64_t rd_le64(const uint8_t *p)
{
    return (uint64_t)rd_le32(p) | ((uint64_t)rd_le32(p + 4) << 32);
}

static uint16_t rd_be16(const uint8_t *p)
{
    return ((uint16_t)p[0] << 8) | (uint16_t)p[1];
}

static uint32_t rd_be32(const uint8_t *p)
{
    return ((uint32_t)p[0] << 24) | ((uint32_t)p[1] << 16) |
           ((uint32_t)p[2] << 8) | (uint32_t)p[3];
}

static void wr_le32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)(v & 0xffu);
    p[1] = (uint8_t)((v >> 8) & 0xffu);
    p[2] = (uint8_t)((v >> 16) & 0xffu);
    p[3] = (uint8_t)((v >> 24) & 0xffu);
}

static void wr_be32(uint8_t *p, uint32_t v)
{
    p[0] = (uint8_t)((v >> 24) & 0xffu);
    p[1] = (uint8_t)((v >> 16) & 0xffu);
    p[2] = (uint8_t)((v >> 8) & 0xffu);
    p[3] = (uint8_t)(v & 0xffu);
}

static bool ends_with_ci(const char *s, const char *suffix)
{
    size_t ls = strlen(s), lf = strlen(suffix);
    return ls >= lf && strcasecmp(s + ls - lf, suffix) == 0;
}

static bool starts_with_ci(const char *s, const char *prefix)
{
    size_t lf = strlen(prefix);
    return strncasecmp(s, prefix, lf) == 0;
}

static bool ensure_parent_dirs(const char *vpath)
{
    char tmp[300];
    size_t len = strlen(vpath);
    if (len >= sizeof(tmp)) return false;
    memcpy(tmp, vpath, len + 1);
    char *p = tmp;
    if (strncmp(p, "0:/", 3) == 0) p += 3;
    for (char *slash = strchr(p, '/'); slash != NULL; slash = strchr(slash + 1, '/')) {
        *slash = '\0';
        if (tmp[0] && !sf_mkdir(tmp)) {
            return false;
        }
        *slash = '/';
    }
    return true;
}

static bool path_is_safe(const char *rel)
{
    if (!rel || !rel[0] || rel[0] == '/' || rel[0] == '\\') return false;
    if (strchr(rel, '\\') || strchr(rel, ':')) return false;
    const char *p = rel;
    while (*p) {
        if (p[0] == '.' && p[1] == '.' && (p[2] == '\0' || p[2] == '/')) return false;
        const char *next = strchr(p, '/');
        if (!next) break;
        p = next + 1;
    }
    return true;
}

/* -------------------------------------------------------------------------- */
/* Root file detection                                                        */
/* -------------------------------------------------------------------------- */

struct SetupInputs {
    char stock_img[264];
    char minui_zip[264];
    char base_zip[264];
};

static bool check_imagewty_magic(const char *vpath)
{
    SetupFile f = {0};
    uint8_t hdr[8];
    if (!sf_open_read(&f, vpath)) return false;
    bool ok = sf_read_exact(&f, hdr, 8) && memcmp(hdr, "IMAGEWTY", 8) == 0;
    sf_close(&f);
    return ok;
}

static void on_root_entry(const char *name, uint64_t size, bool is_dir, void *ctx)
{
    struct SetupInputs *in = (struct SetupInputs *)ctx;
    if (is_dir || name[0] == '.') return;

    if (!in->base_zip[0] && strcasecmp(name, "rgapps-base.zip") == 0) {
        snprintf(in->base_zip, sizeof(in->base_zip), "0:/%s", name);
        return;
    }
    if (!in->minui_zip[0] && ends_with_ci(name, ".zip") &&
        (starts_with_ci(name, "MinUI") || strcasecmp(name, "TrimuiUpdate_MinUI.zip") == 0)) {
        snprintf(in->minui_zip, sizeof(in->minui_zip), "0:/%s", name);
        return;
    }
    if (!in->stock_img[0] && ends_with_ci(name, ".img") && size >= 64u * 1024u * 1024u) {
        char candidate[264];
        snprintf(candidate, sizeof(candidate), "0:/%s", name);
        if (check_imagewty_magic(candidate)) {
            snprintf(in->stock_img, sizeof(in->stock_img), "%s", candidate);
        }
    }
}

static bool find_setup_inputs(struct SetupInputs *in)
{
    memset(in, 0, sizeof(*in));
    if (!sf_scan_root(on_root_entry, in)) {
        return false;
    }
    return in->stock_img[0] != '\0' && in->minui_zip[0] != '\0' && in->base_zip[0] != '\0';
}

bool rgapps_setup_available(void)
{
    if (!sf_mount()) {
        return false;
    }
    struct SetupInputs in;
    bool ok = find_setup_inputs(&in);
    sf_unmount();
    return ok;
}

/* -------------------------------------------------------------------------- */
/* IMAGEWTY container lookup                                                  */
/* -------------------------------------------------------------------------- */

struct ImageItem {
    uint64_t offset;
    uint64_t size;
};

static bool imagewty_find(SetupFile *img, uint64_t img_size,
                          const char *target_name, struct ImageItem *out)
{
    uint8_t hdr[64];
    if (!sf_seek(img, 0) || !sf_read_exact(img, hdr, sizeof(hdr))) return false;
    if (memcmp(hdr, "IMAGEWTY", 8) != 0) return false;
    uint32_t count = rd_le32(hdr + 0x3c);
    if (count == 0 || count > 256u) return false;

    uint8_t ent[0x150];
    for (uint32_t i = 0; i < count; ++i) {
        uint64_t off = 1024u + (uint64_t)i * 1024u;
        if (off + sizeof(ent) > img_size) return false;
        if (!sf_seek(img, off) || !sf_read_exact(img, ent, sizeof(ent))) return false;
        char fname[257];
        memcpy(fname, ent + 36, 256);
        fname[256] = '\0';
        if (strcmp(fname, target_name) == 0) {
            uint64_t orig_len = rd_le64(ent + 0x12c);
            uint64_t data_off = rd_le64(ent + 0x134);
            if (orig_len == 0 || data_off + orig_len > img_size) return false;
            out->offset = data_off;
            out->size = orig_len;
            return true;
        }
    }
    return false;
}

/* -------------------------------------------------------------------------- */
/* FDT (Device Tree Blob) in-place property patcher                           */
/* -------------------------------------------------------------------------- */

#define FDT_MAGIC      0xd00dfeedU
#define FDT_BEGIN_NODE 1U
#define FDT_END_NODE   2U
#define FDT_PROP       3U
#define FDT_NOP        4U
#define FDT_END        9U

static bool fdt_replace_prop(uint8_t *dtb, size_t cap,
                             const char *target_path, const char *prop_name,
                             const void *new_val, uint32_t new_len)
{
    if (rd_be32(dtb) != FDT_MAGIC) return false;
    uint32_t totalsize = rd_be32(dtb + 4);
    uint32_t off_struct = rd_be32(dtb + 8);
    uint32_t off_strings = rd_be32(dtb + 12);
    uint32_t size_strings = rd_be32(dtb + 32);
    uint32_t size_struct = rd_be32(dtb + 36);
    if (totalsize > cap || off_struct + size_struct > totalsize || off_strings + size_strings > totalsize) {
        return false;
    }

    char path_buf[256];
    size_t path_lens[16];
    unsigned depth = 0;
    path_buf[0] = '\0';

    uint32_t pos = off_struct;
    uint32_t end = off_struct + size_struct;
    while (pos + 4 <= end) {
        uint32_t tok = rd_be32(dtb + pos);
        if (tok == FDT_BEGIN_NODE) {
            const char *name = (const char *)(dtb + pos + 4);
            size_t nlen = strnlen(name, end - (pos + 4));
            if (pos + 4 + nlen >= end) return false;
            if (depth >= 16) return false;
            path_lens[depth] = strlen(path_buf);
            if (depth == 0) {
                /* root node has empty name */
                path_buf[0] = '\0';
            } else {
                size_t cur = path_lens[depth];
                if (cur + 1 + nlen + 1 >= sizeof(path_buf)) return false;
                path_buf[cur] = '/';
                memcpy(path_buf + cur + 1, name, nlen);
                path_buf[cur + 1 + nlen] = '\0';
            }
            depth++;
            pos = (uint32_t)((pos + 4 + nlen + 1 + 3) & ~3u);
        } else if (tok == FDT_END_NODE) {
            if (depth == 0) return false;
            depth--;
            path_buf[path_lens[depth]] = '\0';
            pos += 4;
        } else if (tok == FDT_PROP) {
            if (pos + 12 > end) return false;
            uint32_t old_len = rd_be32(dtb + pos + 4);
            uint32_t nameoff = rd_be32(dtb + pos + 8);
            uint32_t old_pad = (old_len + 3u) & ~3u;
            if (pos + 12 + old_pad > end || nameoff >= size_strings) return false;
            const char *pname = (const char *)(dtb + off_strings + nameoff);
            const char *cur_path = path_buf[0] ? path_buf : "/";
            if (strcmp(cur_path, target_path) == 0 && strcmp(pname, prop_name) == 0) {
                uint32_t new_pad = (new_len + 3u) & ~3u;
                int32_t delta = (int32_t)new_pad - (int32_t)old_pad;
                if ((int64_t)totalsize + delta > (int64_t)cap || (int64_t)totalsize + delta < 40) {
                    return false;
                }
                uint32_t tail_off = pos + 12 + old_pad;
                if (delta != 0) {
                    memmove(dtb + pos + 12 + new_pad, dtb + tail_off, totalsize - tail_off);
                }
                wr_be32(dtb + pos + 4, new_len);
                if (new_pad > 0) {
                    memset(dtb + pos + 12, 0, new_pad);
                    if (new_len > 0) {
                        memcpy(dtb + pos + 12, new_val, new_len);
                    }
                }
                totalsize = (uint32_t)((int32_t)totalsize + delta);
                size_struct = (uint32_t)((int32_t)size_struct + delta);
                if (off_strings > off_struct) {
                    off_strings = (uint32_t)((int32_t)off_strings + delta);
                }
                wr_be32(dtb + 4, totalsize);
                wr_be32(dtb + 12, off_strings);
                wr_be32(dtb + 36, size_struct);
                return true;
            }
            pos += 12 + old_pad;
        } else if (tok == FDT_NOP) {
            pos += 4;
        } else if (tok == FDT_END) {
            break;
        } else {
            return false;
        }
    }
    return false;
}

static bool extract_and_patch_dtb(SetupFile *img, const struct ImageItem *sunxi,
                                  uint32_t *out_crc)
{
    if (sunxi->size < 64 || sunxi->size > 128u * 1024u) return false;
    size_t cap = (size_t)sunxi->size + 4096u;
    uint8_t *buf = (uint8_t *)malloc(cap);
    if (!buf) return false;

    bool ok = false;
    if (sf_seek(img, sunxi->offset) && sf_read_exact(img, buf, (size_t)sunxi->size)) {
        if (rd_be32(buf) == FDT_MAGIC) {
            uint32_t dtb_size = rd_be32(buf + 4);
            if (dtb_size >= 64 && dtb_size <= sunxi->size) {
                uint8_t mem_reg[16];
                wr_be32(mem_reg + 0, 0);
                wr_be32(mem_reg + 4, 0x80000000u);
                wr_be32(mem_reg + 8, 0);
                wr_be32(mem_reg + 12, 0x04000000u);

                static const char status_disabled[] = "disabled";
                static const char bootargs[] =
                    "console=ttyS1,115200 loglevel=5 root=179:1 rootfstype=vfat "
                    "rootflags=utf8,shortname=mixed rootwait rw init=/RGApps/init "
                    "cma=8M fb_base=0x83f00000 boot_type=1 panic=12";

                if (fdt_replace_prop(buf, cap, "/memory@80000000", "reg",
                                     mem_reg, sizeof(mem_reg)) &&
                    fdt_replace_prop(buf, cap, "/soc/spinand@01c05000", "status",
                                     status_disabled, sizeof(status_disabled)) &&
                    fdt_replace_prop(buf, cap, "/chosen", "bootargs",
                                     bootargs, sizeof(bootargs))) {
                    uint32_t final_size = rd_be32(buf + 4);
                    SetupFile out = {0};
                    if (sf_open_write(&out, "0:/RGApps/board.dtb")) {
                        bool wr = sf_write_exact(&out, buf, final_size);
                        bool cl = sf_close(&out);
                        if (wr && cl) {
                            *out_crc = setup_crc32(0, buf, final_size);
                            ok = true;
                        }
                    }
                }
            }
        }
    }
    free(buf);
    return ok;
}

/* -------------------------------------------------------------------------- */
/* LZO1X safe decompressor & kernel Image extraction                          */
/* -------------------------------------------------------------------------- */

static bool lzo1x_decompress_safe(const uint8_t *in, size_t in_len,
                                  uint8_t *out, size_t *out_len)
{
    const uint8_t *ip = in;
    const uint8_t *const ip_end = in + in_len;
    uint8_t *op = out;
    uint8_t *const op_end = out + *out_len;
    size_t t;

    if (in_len == 0) return false;

    if (*ip > 17) {
        t = (size_t)(*ip++) - 17;
        if (t < 4) goto match_next;
        if ((size_t)(ip_end - ip) < t || (size_t)(op_end - op) < t) return false;
        do { *op++ = *ip++; } while (--t > 0);
        goto first_literal_run;
    }

    for (;;) {
        if (ip >= ip_end) return false;
        t = *ip++;
        if (t >= 16) goto match;
        if (t == 0) {
            while (ip < ip_end && *ip == 0) {
                t += 255;
                ip++;
            }
            if (ip >= ip_end) return false;
            t += (size_t)15 + *ip++;
        }
        t += 3;
        if ((size_t)(ip_end - ip) < t || (size_t)(op_end - op) < t) return false;
        do { *op++ = *ip++; } while (--t > 0);

first_literal_run:
        if (ip >= ip_end) return false;
        t = *ip++;
        if (t >= 16) goto match;
        if (ip >= ip_end) return false;
        {
            const uint8_t *m_pos = op - (1 + 0x0800) - (t >> 2) - ((size_t)(*ip++) << 2);
            if (m_pos < out || (size_t)(op_end - op) < 3) return false;
            *op++ = *m_pos++;
            *op++ = *m_pos++;
            *op++ = *m_pos++;
            goto match_done;
        }

        for (;;) {
match:
            if (t >= 64) {
                if (ip >= ip_end) return false;
                const uint8_t *m_pos = op - 1 - ((t >> 2) & 7) - ((size_t)(*ip++) << 3);
                size_t m_len = (t >> 5) - 1 + 2;
                if (m_pos < out || (size_t)(op_end - op) < m_len) return false;
                do { *op++ = *m_pos++; } while (--m_len > 0);
            } else if (t >= 32) {
                size_t m_len = t & 31;
                if (m_len == 0) {
                    while (ip < ip_end && *ip == 0) {
                        m_len += 255;
                        ip++;
                    }
                    if (ip >= ip_end) return false;
                    m_len += (size_t)31 + *ip++;
                }
                if ((size_t)(ip_end - ip) < 2) return false;
                uint16_t next = (uint16_t)ip[0] | ((uint16_t)ip[1] << 8);
                ip += 2;
                const uint8_t *m_pos = op - 1 - (next >> 2);
                m_len += 2;
                if (m_pos < out || (size_t)(op_end - op) < m_len) return false;
                do { *op++ = *m_pos++; } while (--m_len > 0);
                t = next & 3;
                goto match_next_check;
            } else if (t >= 16) {
                const uint8_t *m_pos = op - ((t & 8) << 11);
                size_t m_len = t & 7;
                if (m_len == 0) {
                    while (ip < ip_end && *ip == 0) {
                        m_len += 255;
                        ip++;
                    }
                    if (ip >= ip_end) return false;
                    m_len += (size_t)7 + *ip++;
                }
                if ((size_t)(ip_end - ip) < 2) return false;
                uint16_t next = (uint16_t)ip[0] | ((uint16_t)ip[1] << 8);
                ip += 2;
                m_pos -= (next >> 2);
                if (m_pos == op) {
                    /* End of compressed stream */
                    *out_len = (size_t)(op - out);
                    return true;
                }
                m_pos -= 0x4000;
                m_len += 2;
                if (m_pos < out || (size_t)(op_end - op) < m_len) return false;
                do { *op++ = *m_pos++; } while (--m_len > 0);
                t = next & 3;
                goto match_next_check;
            } else {
                if (ip >= ip_end) return false;
                const uint8_t *m_pos = op - 1 - (t >> 2) - ((size_t)(*ip++) << 2);
                if (m_pos < out || (size_t)(op_end - op) < 2) return false;
                *op++ = *m_pos++;
                *op++ = *m_pos++;
            }

match_done:
            t = (size_t)ip[-2] & 3;
match_next_check:
            if (t == 0) break;
match_next:
            if ((size_t)(ip_end - ip) < t || (size_t)(op_end - op) < t) return false;
            do { *op++ = *ip++; } while (--t > 0);
            if (ip >= ip_end) return false;
            t = *ip++;
        }
    }
}

static bool parse_lzop_header(const uint8_t *buf, size_t len, size_t start,
                              size_t *blocks_off, uint32_t *flags_out)
{
    static const uint8_t magic[9] = {0x89, 0x4c, 0x5a, 0x4f, 0x00, 0x0d, 0x0a, 0x1a, 0x0a};
    if (start + 32 > len || memcmp(buf + start, magic, 9) != 0) return false;
    size_t p = start + 9;
    uint16_t version = rd_be16(buf + p);
    if (version < 0x0900u || version > 0x2000u) return false;
    p += 7u + (version >= 0x0940u ? 1u : 0u);
    if (p + 20 > len) return false;
    uint32_t flags = rd_be32(buf + p);
    p += 4u + ((flags & 0x0800u) ? 4u : 0u) + 8u + (version >= 0x0940u ? 4u : 0u);
    if (p + 1 > len) return false;
    uint8_t nlen = buf[p];
    p += 1u + nlen + 4u;
    if (p + 12 > len) return false;
    uint32_t dst = rd_be32(buf + p);
    uint32_t src = rd_be32(buf + p + 4);
    if (dst == 0 || src == 0 || src > dst || dst > 262144u) return false;
    *blocks_off = p;
    *flags_out = flags;
    return true;
}

static bool extract_kernel_image(SetupFile *img, const struct ImageItem *boot,
                                 uint32_t *out_crc)
{
    if (boot->size < 1024 || boot->size > 8u * 1024u * 1024u) return false;
    uint8_t *boot_buf = (uint8_t *)malloc((size_t)boot->size);
    uint8_t *dst_buf = (uint8_t *)malloc(262144u);
    if (!boot_buf || !dst_buf) {
        free(boot_buf);
        free(dst_buf);
        return false;
    }

    bool ok = false;
    if (sf_seek(img, boot->offset) && sf_read_exact(img, boot_buf, (size_t)boot->size)) {
        size_t p = 0;
        uint32_t flags = 0;
        bool found = false;
        for (size_t i = 0; i + 32 < (size_t)boot->size; ++i) {
            if (boot_buf[i] == 0x89 && boot_buf[i + 1] == 0x4c &&
                parse_lzop_header(boot_buf, (size_t)boot->size, i, &p, &flags)) {
                found = true;
                break;
            }
        }
        if (found) {
            SetupFile out = {0};
            if (sf_open_write(&out, "0:/RGApps/Image")) {
                uint32_t crc = 0;
                uint32_t total = 0;
                bool stream_ok = true;
                bool has_d_chk = (flags & (0x0001u | 0x0100u)) != 0;
                bool has_c_chk = (flags & (0x0002u | 0x0200u)) != 0;
                for (unsigned blk = 0; blk < 1024u; ++blk) {
                    if (p + 4 > (size_t)boot->size) { stream_ok = false; break; }
                    uint32_t dst_len = rd_be32(boot_buf + p);
                    p += 4;
                    if (dst_len == 0) break;
                    if (p + 4 > (size_t)boot->size) { stream_ok = false; break; }
                    uint32_t src_len = rd_be32(boot_buf + p);
                    p += 4;
                    if (has_d_chk) p += 4;
                    if (has_c_chk && src_len < dst_len) p += 4;
                    if (src_len == 0 || src_len > dst_len || dst_len > 262144u ||
                        p + src_len > (size_t)boot->size) {
                        stream_ok = false;
                        break;
                    }
                    const uint8_t *write_ptr = NULL;
                    if (src_len == dst_len) {
                        write_ptr = boot_buf + p;
                    } else {
                        size_t out_n = dst_len;
                        if (!lzo1x_decompress_safe(boot_buf + p, src_len, dst_buf, &out_n) ||
                            out_n != dst_len) {
                            stream_ok = false;
                            break;
                        }
                        write_ptr = dst_buf;
                    }
                    p += src_len;
                    if (!sf_write_exact(&out, write_ptr, dst_len)) {
                        stream_ok = false;
                        break;
                    }
                    crc = setup_crc32(crc, write_ptr, dst_len);
                    total += dst_len;
                    if ((blk & 7u) == 0) {
                        unsigned pct = 8u + (unsigned)((p * 17u) / (size_t)boot->size);
                        show_progress(pct, "Extracting Linux kernel...", "Linuxカーネルを展開中...", "Image");
                    }
                }
                bool cl = sf_close(&out);
                if (stream_ok && cl && total >= 1024u * 1024u && total <= 0x700000u) {
                    *out_crc = crc;
                    ok = true;
                }
            }
        }
    }

    free(dst_buf);
    free(boot_buf);
    return ok;
}

/* -------------------------------------------------------------------------- */
/* Read-only ext4 extractor (for rootfs.fex inside V0.108.img)                */
/* -------------------------------------------------------------------------- */

struct Ext4Fs {
    SetupFile *img;
    uint64_t base_off;
    uint64_t fs_size;
    uint32_t block_size;
    uint32_t inodes_per_group;
    uint32_t inode_size;
    uint32_t desc_size;
    uint32_t bgdt_off;
    uint8_t *blk_buf;
};

struct Ext4Inode {
    uint16_t mode;
    uint64_t size;
    uint32_t flags;
    uint8_t i_block[60];
};

static bool ext4_init(struct Ext4Fs *fs, SetupFile *img, const struct ImageItem *rootfs)
{
    memset(fs, 0, sizeof(*fs));
    fs->img = img;
    fs->base_off = rootfs->offset;
    fs->fs_size = rootfs->size;

    uint8_t sb[1024];
    if (rootfs->size < 2048 || !sf_seek(img, fs->base_off + 1024u) ||
        !sf_read_exact(img, sb, sizeof(sb))) {
        return false;
    }
    if (rd_le16(sb + 56) != 0xef53u) return false;
    uint32_t log_bs = rd_le32(sb + 24);
    if (log_bs > 4) return false;
    fs->block_size = 1024u << log_bs;
    fs->inodes_per_group = rd_le32(sb + 40);
    uint32_t rev = rd_le32(sb + 76);
    fs->inode_size = (rev >= 1) ? rd_le16(sb + 88) : 128u;
    uint32_t incompat = rd_le32(sb + 96);
    fs->desc_size = (incompat & 0x80u) ? rd_le16(sb + 254) : 32u;
    if (fs->desc_size < 32u) fs->desc_size = 32u;
    if (fs->inodes_per_group == 0 || fs->inode_size < 128u || fs->inode_size > 1024u) {
        return false;
    }
    fs->bgdt_off = (fs->block_size == 1024u) ? 2048u : fs->block_size;
    fs->blk_buf = (uint8_t *)malloc(fs->block_size);
    return fs->blk_buf != NULL;
}

static void ext4_free(struct Ext4Fs *fs)
{
    free(fs->blk_buf);
    fs->blk_buf = NULL;
}

static bool ext4_read_block(struct Ext4Fs *fs, uint64_t blk, uint8_t *dst)
{
    uint64_t off = blk * fs->block_size;
    if (off + fs->block_size > fs->fs_size) return false;
    return sf_seek(fs->img, fs->base_off + off) && sf_read_exact(fs->img, dst, fs->block_size);
}

static bool ext4_read_inode(struct Ext4Fs *fs, uint32_t ino, struct Ext4Inode *out)
{
    if (ino == 0) return false;
    uint32_t group = (ino - 1u) / fs->inodes_per_group;
    uint32_t idx = (ino - 1u) % fs->inodes_per_group;

    uint8_t gd[64];
    uint32_t read_gd = fs->desc_size > sizeof(gd) ? (uint32_t)sizeof(gd) : fs->desc_size;
    uint64_t gd_off = (uint64_t)fs->bgdt_off + (uint64_t)group * fs->desc_size;
    if (gd_off + read_gd > fs->fs_size) return false;
    if (!sf_seek(fs->img, fs->base_off + gd_off) || !sf_read_exact(fs->img, gd, read_gd)) {
        return false;
    }
    uint64_t itable = rd_le32(gd + 8);
    if (fs->desc_size >= 64u) {
        itable |= ((uint64_t)rd_le32(gd + 40) << 32);
    }

    uint8_t raw[128];
    uint64_t ioff = itable * fs->block_size + (uint64_t)idx * fs->inode_size;
    if (ioff + sizeof(raw) > fs->fs_size) return false;
    if (!sf_seek(fs->img, fs->base_off + ioff) || !sf_read_exact(fs->img, raw, sizeof(raw))) {
        return false;
    }
    out->mode = rd_le16(raw + 0);
    out->size = (uint64_t)rd_le32(raw + 4);
    if ((out->mode & 0xf000u) == 0x8000u) {
        out->size |= ((uint64_t)rd_le32(raw + 108) << 32);
    }
    out->flags = rd_le32(raw + 32);
    memcpy(out->i_block, raw + 40, 60);
    return true;
}

typedef bool (*Ext4BlockCb)(uint32_t logical_blk, uint64_t phys_blk, bool is_zero, void *ctx);

static bool ext4_walk_extents(struct Ext4Fs *fs, const uint8_t *node, size_t node_bytes,
                              unsigned depth_guard, Ext4BlockCb cb, void *ctx)
{
    if (depth_guard > 6 || node_bytes < 12) return false;
    if (rd_le16(node + 0) != 0xf30au) return false;
    uint16_t entries = rd_le16(node + 2);
    uint16_t depth = rd_le16(node + 6);
    if (12u + (size_t)entries * 12u > node_bytes) return false;

    if (depth == 0) {
        for (uint16_t i = 0; i < entries; ++i) {
            const uint8_t *e = node + 12u + (size_t)i * 12u;
            uint32_t ee_block = rd_le32(e + 0);
            uint16_t ee_len_raw = rd_le16(e + 4);
            bool uninit = ee_len_raw > 32768u;
            uint16_t ee_len = uninit ? (uint16_t)(ee_len_raw - 32768u) : ee_len_raw;
            uint64_t ee_start = (uint64_t)rd_le32(e + 8) | ((uint64_t)rd_le16(e + 6) << 32);
            for (uint16_t k = 0; k < ee_len; ++k) {
                if (!cb(ee_block + k, ee_start + k, uninit, ctx)) return false;
            }
        }
        return true;
    }

    uint8_t *child = (uint8_t *)malloc(fs->block_size);
    if (!child) return false;
    bool ok = true;
    for (uint16_t i = 0; i < entries; ++i) {
        const uint8_t *idx = node + 12u + (size_t)i * 12u;
        uint64_t leaf = (uint64_t)rd_le32(idx + 4) | ((uint64_t)rd_le16(idx + 8) << 32);
        if (!ext4_read_block(fs, leaf, child) ||
            !ext4_walk_extents(fs, child, fs->block_size, depth_guard + 1, cb, ctx)) {
            ok = false;
            break;
        }
    }
    free(child);
    return ok;
}

struct DirLookupCtx {
    struct Ext4Fs *fs;
    const char *name;
    size_t name_len;
    uint32_t found_ino;
};

static bool dir_lookup_cb(uint32_t logical_blk, uint64_t phys_blk, bool is_zero, void *vctx)
{
    (void)logical_blk;
    struct DirLookupCtx *c = (struct DirLookupCtx *)vctx;
    if (c->found_ino != 0 || is_zero) return true;
    if (!ext4_read_block(c->fs, phys_blk, c->fs->blk_buf)) return false;
    uint32_t off = 0;
    while (off + 8 <= c->fs->block_size) {
        uint32_t ino = rd_le32(c->fs->blk_buf + off);
        uint16_t rec_len = rd_le16(c->fs->blk_buf + off + 4);
        uint8_t nlen = c->fs->blk_buf[off + 6];
        if (rec_len < 8 || off + rec_len > c->fs->block_size) break;
        if (ino != 0 && nlen == c->name_len &&
            memcmp(c->fs->blk_buf + off + 8, c->name, nlen) == 0) {
            c->found_ino = ino;
            return true;
        }
        off += rec_len;
    }
    return true;
}

static uint32_t ext4_lookup_path(struct Ext4Fs *fs, const char *path)
{
    uint32_t ino = 2; /* root inode */
    const char *p = path;
    while (*p == '/') p++;
    while (*p) {
        const char *slash = strchr(p, '/');
        size_t len = slash ? (size_t)(slash - p) : strlen(p);
        struct Ext4Inode dir_in;
        if (!ext4_read_inode(fs, ino, &dir_in) || (dir_in.mode & 0xf000u) != 0x4000u ||
            (dir_in.flags & 0x80000u) == 0) {
            return 0;
        }
        struct DirLookupCtx ctx = {fs, p, len, 0};
        if (!ext4_walk_extents(fs, dir_in.i_block, sizeof(dir_in.i_block), 0, dir_lookup_cb, &ctx)) {
            return 0;
        }
        if (ctx.found_ino == 0) return 0;
        ino = ctx.found_ino;
        if (!slash) break;
        p = slash + 1;
        while (*p == '/') p++;
    }
    return ino;
}

struct FileExtractCtx {
    struct Ext4Fs *fs;
    SetupFile *out1;
    SetupFile *out2;
    uint64_t total_size;
    uint32_t expected_blk;
    uint64_t written;
};

static bool file_extract_cb(uint32_t logical_blk, uint64_t phys_blk, bool is_zero, void *vctx)
{
    struct FileExtractCtx *c = (struct FileExtractCtx *)vctx;
    /* Fill any sparse hole between expected_blk and logical_blk with zeroes */
    while (c->expected_blk < logical_blk && c->written < c->total_size) {
        uint64_t rem = c->total_size - c->written;
        size_t n = rem < c->fs->block_size ? (size_t)rem : c->fs->block_size;
        memset(c->fs->blk_buf, 0, n);
        if (!sf_write_exact(c->out1, c->fs->blk_buf, n)) return false;
        if (c->out2 && !sf_write_exact(c->out2, c->fs->blk_buf, n)) return false;
        c->written += n;
        c->expected_blk++;
    }
    if (c->written >= c->total_size) return true;

    uint64_t rem = c->total_size - c->written;
    size_t n = rem < c->fs->block_size ? (size_t)rem : c->fs->block_size;
    if (is_zero) {
        memset(c->fs->blk_buf, 0, n);
    } else {
        if (!ext4_read_block(c->fs, phys_blk, c->fs->blk_buf)) return false;
    }
    if (!sf_write_exact(c->out1, c->fs->blk_buf, n)) return false;
    if (c->out2 && !sf_write_exact(c->out2, c->fs->blk_buf, n)) return false;
    c->written += n;
    c->expected_blk = logical_blk + 1u;
    return true;
}

static bool ext4_extract_file(struct Ext4Fs *fs, const char *src_path,
                              const char *dst1, const char *dst2)
{
    uint32_t ino = ext4_lookup_path(fs, src_path);
    if (ino == 0) return false;
    struct Ext4Inode in;
    if (!ext4_read_inode(fs, ino, &in) || (in.mode & 0xf000u) != 0x8000u ||
        (in.flags & 0x80000u) == 0) {
        return false;
    }
    if (!ensure_parent_dirs(dst1) || (dst2 && !ensure_parent_dirs(dst2))) return false;

    SetupFile out1 = {0}, out2 = {0};
    if (!sf_open_write(&out1, dst1)) return false;
    if (dst2 && !sf_open_write(&out2, dst2)) {
        sf_close(&out1);
        return false;
    }

    struct FileExtractCtx ctx = {fs, &out1, dst2 ? &out2 : NULL, in.size, 0, 0};
    bool ok = ext4_walk_extents(fs, in.i_block, sizeof(in.i_block), 0, file_extract_cb, &ctx);
    while (ok && ctx.written < in.size) {
        uint64_t rem = in.size - ctx.written;
        size_t n = rem < fs->block_size ? (size_t)rem : fs->block_size;
        memset(fs->blk_buf, 0, n);
        if (!sf_write_exact(&out1, fs->blk_buf, n)) { ok = false; break; }
        if (dst2 && !sf_write_exact(&out2, fs->blk_buf, n)) { ok = false; break; }
        ctx.written += n;
    }
    bool c1 = sf_close(&out1);
    bool c2 = dst2 ? sf_close(&out2) : true;
    return ok && c1 && c2;
}

static bool extract_stock_rootfs(SetupFile *img, const struct ImageItem *rootfs)
{
    static const struct {
        const char *src;
        const char *dst1;
        const char *dst2;
    } table[] = {
        {"/lib/modules/3.10.65/gpio_keys_polled.ko", "0:/RGApps/gpio_keys_polled.ko", NULL},
        {"/lib/ld-2.23.so",                          "0:/RGApps/stock/ld-linux.so.3", NULL},
        {"/lib/libc-2.23.so",                        "0:/RGApps/stock/libc.so.6", NULL},
        {"/lib/libm-2.23.so",                        "0:/RGApps/stock/libm.so.6", NULL},
        {"/lib/libdl-2.23.so",                       "0:/RGApps/stock/libdl.so.2", NULL},
        {"/lib/libpthread-2.23.so",                  "0:/RGApps/stock/libpthread.so.0", NULL},
        {"/lib/librt-2.23.so",                       "0:/RGApps/stock/librt.so.0", NULL},
        {"/lib/libgcc_s.so.1",                       "0:/RGApps/stock/libgcc_s.so.1", NULL},
        {"/usr/lib/libstdc++.so.6.0.22",             "0:/RGApps/stock/libstdc++.so.6", NULL},
        {"/usr/lib/libpng12.so.0.56.0",              "0:/RGApps/stock/libpng12.so.0", NULL},
        {"/usr/lib/libjpeg.so.9.1.0",                "0:/RGApps/stock/libjpeg.so.9", NULL},
        {"/usr/lib/libz.so.1.2.8",                   "0:/RGApps/stock/libz.so.1", NULL},
        {"/usr/lib/libfreetype.so.6.11.4",           "0:/RGApps/stock/libfreetype.so.6", NULL},
        {"/usr/lib/libbz2.so.1.0.6",                 "0:/RGApps/stock/libbz2.so.1", "0:/RGApps/stock/libbz2.so.1.0"},
        {"/usr/lib/libasound.so.2.0.0",              "0:/RGApps/stock/libasound.so.2", NULL},
        {"/usr/trimui/lib/libSDL_ttf-2.0.so.0.10.1", "0:/RGApps/stock/libSDL_ttf-2.0.so.0", NULL},
        {"/usr/trimui/lib/libSDL_image-1.2.so.0.8.4","0:/RGApps/stock/libSDL_image-1.2.so.0", NULL},
    };
    const unsigned count = (unsigned)(sizeof(table) / sizeof(table[0]));

    struct Ext4Fs fs;
    if (!ext4_init(&fs, img, rootfs)) return false;

    bool ok = true;
    for (unsigned i = 0; i < count; ++i) {
        const char *slash = strrchr(table[i].dst1, '/');
        show_progress(28u + (i * 17u) / count,
                      "Extracting stock libraries...", "純正ライブラリを展開中...",
                      slash ? slash + 1 : table[i].dst1);
        if (!ext4_extract_file(&fs, table[i].src, table[i].dst1, table[i].dst2)) {
            ok = false;
            break;
        }
    }
    ext4_free(&fs);
    return ok;
}

/* -------------------------------------------------------------------------- */
/* Streaming ZIP extractor using tinfl_decompress                             */
/* -------------------------------------------------------------------------- */

struct ZipEntry {
    char name[256];
    uint16_t method;
    uint32_t crc;
    uint32_t comp_size;
    uint32_t uncomp_size;
    uint32_t lh_off;
};

static bool zip_find_eocd(SetupFile *f, uint64_t base_off, uint64_t slice_size,
                          uint32_t *cd_off, uint32_t *cd_size, uint16_t *cd_entries)
{
    if (slice_size < 22) return false;
    size_t tail = slice_size > 65557u ? 65557u : (size_t)slice_size;
    uint8_t *buf = (uint8_t *)malloc(tail);
    if (!buf) return false;
    bool ok = false;
    if (sf_seek(f, base_off + slice_size - tail) && sf_read_exact(f, buf, tail)) {
        for (size_t i = tail - 22; ; --i) {
            if (rd_le32(buf + i) == 0x06054b50u) {
                uint16_t comment_len = rd_le16(buf + i + 20);
                if (i + 22u + comment_len == tail) {
                    *cd_entries = rd_le16(buf + i + 10);
                    *cd_size = rd_le32(buf + i + 12);
                    *cd_off = rd_le32(buf + i + 16);
                    ok = ((uint64_t)(*cd_off) + (uint64_t)(*cd_size) <= slice_size);
                    break;
                }
            }
            if (i == 0) break;
        }
    }
    free(buf);
    return ok;
}

static bool zip_entry_data_offset(SetupFile *f, uint64_t base_off, uint64_t slice_size,
                                  const struct ZipEntry *e, uint64_t *data_off_out)
{
    if ((uint64_t)e->lh_off + 30u > slice_size) return false;
    uint8_t lh[30];
    if (!sf_seek(f, base_off + e->lh_off) || !sf_read_exact(f, lh, sizeof(lh))) return false;
    if (rd_le32(lh) != 0x04034b50u) return false;
    uint16_t nlen = rd_le16(lh + 26);
    uint16_t elen = rd_le16(lh + 28);
    uint64_t rel = (uint64_t)e->lh_off + 30u + nlen + elen;
    if (rel + e->comp_size > slice_size) return false;
    *data_off_out = base_off + rel;
    return true;
}

static bool zip_stream_extract(SetupFile *zf, uint64_t data_off, const struct ZipEntry *e,
                               const char *dst1, const char *dst2,
                               uint8_t *in_buf, uint8_t *dict_buf, tinfl_decompressor *infl)
{
    if (!ensure_parent_dirs(dst1) || (dst2 && !ensure_parent_dirs(dst2))) return false;
    SetupFile out1 = {0}, out2 = {0};
    if (!sf_open_write(&out1, dst1)) return false;
    if (dst2 && !sf_open_write(&out2, dst2)) {
        sf_close(&out1);
        return false;
    }

    bool ok = false;
    uint32_t crc = 0;
    uint64_t written = 0;

    if (e->method == 0) {
        if (e->comp_size == e->uncomp_size && sf_seek(zf, data_off)) {
            ok = true;
            uint32_t rem = e->comp_size;
            while (rem > 0) {
                size_t n = rem > 32768u ? 32768u : rem;
                if (!sf_read_exact(zf, in_buf, n) ||
                    !sf_write_exact(&out1, in_buf, n) ||
                    (dst2 && !sf_write_exact(&out2, in_buf, n))) {
                    ok = false;
                    break;
                }
                crc = setup_crc32(crc, in_buf, n);
                written += n;
                rem -= (uint32_t)n;
            }
        }
    } else if (e->method == 8) {
        if (sf_seek(zf, data_off)) {
            tinfl_init(infl);
            uint32_t in_rem = e->comp_size;
            size_t in_avail = 0;
            size_t in_pos = 0;
            size_t out_ofs = 0;
            ok = true;
            for (;;) {
                if (in_avail == 0 && in_rem > 0) {
                    size_t to_read = in_rem > 32768u ? 32768u : in_rem;
                    if (!sf_read_exact(zf, in_buf, to_read)) {
                        ok = false;
                        break;
                    }
                    in_pos = 0;
                    in_avail = to_read;
                    in_rem -= (uint32_t)to_read;
                }
                size_t in_bytes = in_avail;
                size_t out_bytes = TINFL_LZ_DICT_SIZE - out_ofs;
                mz_uint32 flags = (in_rem > 0) ? TINFL_FLAG_HAS_MORE_INPUT : 0;
                tinfl_status st = tinfl_decompress(infl, in_buf + in_pos, &in_bytes,
                                                   dict_buf, dict_buf + out_ofs, &out_bytes, flags);
                in_pos += in_bytes;
                in_avail -= in_bytes;
                if (out_bytes > 0) {
                    if (!sf_write_exact(&out1, dict_buf + out_ofs, out_bytes) ||
                        (dst2 && !sf_write_exact(&out2, dict_buf + out_ofs, out_bytes))) {
                        ok = false;
                        break;
                    }
                    crc = setup_crc32(crc, dict_buf + out_ofs, out_bytes);
                    written += out_bytes;
                    out_ofs = (out_ofs + out_bytes) & (TINFL_LZ_DICT_SIZE - 1u);
                }
                if (st == TINFL_STATUS_DONE) {
                    break;
                }
                if (st < TINFL_STATUS_DONE) {
                    ok = false;
                    break;
                }
                if (st == TINFL_STATUS_NEEDS_MORE_INPUT && in_avail == 0 && in_rem == 0) {
                    ok = false;
                    break;
                }
            }
        }
    }

    bool c1 = sf_close(&out1);
    bool c2 = dst2 ? sf_close(&out2) : true;
    return ok && c1 && c2 && written == e->uncomp_size && crc == e->crc;
}

typedef bool (*ZipRouteCb)(const struct ZipEntry *e, char *dst1, size_t cap1,
                           char *dst2, size_t cap2, void *ctx);

static bool zip_extract_slice(SetupFile *zf, uint64_t base_off, uint64_t slice_size,
                              ZipRouteCb route, void *ctx,
                              unsigned pct_start, unsigned pct_span,
                              const char *step_en, const char *step_ja,
                              unsigned *extracted_count)
{
    uint32_t cd_off = 0, cd_size = 0;
    uint16_t cd_entries = 0;
    if (!zip_find_eocd(zf, base_off, slice_size, &cd_off, &cd_size, &cd_entries)) {
        return false;
    }
    if (cd_size == 0 || cd_size > 2u * 1024u * 1024u) return false;

    uint8_t *cd = (uint8_t *)malloc(cd_size);
    uint8_t *in_buf = (uint8_t *)malloc(32768u);
    uint8_t *dict_buf = (uint8_t *)malloc(TINFL_LZ_DICT_SIZE);
    tinfl_decompressor *infl = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
    if (!cd || !in_buf || !dict_buf || !infl) {
        free(cd); free(in_buf); free(dict_buf); free(infl);
        return false;
    }

    bool ok = sf_seek(zf, base_off + cd_off) && sf_read_exact(zf, cd, cd_size);
    unsigned count = 0;
    uint32_t pos = 0;
    for (uint16_t idx = 0; ok && idx < cd_entries && pos + 46u <= cd_size; ++idx) {
        if (rd_le32(cd + pos) != 0x02014b50u) { ok = false; break; }
        uint16_t method = rd_le16(cd + pos + 10);
        uint32_t crc = rd_le32(cd + pos + 16);
        uint32_t comp_size = rd_le32(cd + pos + 20);
        uint32_t uncomp_size = rd_le32(cd + pos + 24);
        uint16_t nlen = rd_le16(cd + pos + 28);
        uint16_t elen = rd_le16(cd + pos + 30);
        uint16_t clen = rd_le16(cd + pos + 32);
        uint32_t lh_off = rd_le32(cd + pos + 42);
        if (pos + 46u + nlen + elen + clen > cd_size) { ok = false; break; }

        struct ZipEntry e;
        memset(&e, 0, sizeof(e));
        if (nlen < sizeof(e.name)) {
            memcpy(e.name, cd + pos + 46u, nlen);
            e.name[nlen] = '\0';
        }
        e.method = method;
        e.crc = crc;
        e.comp_size = comp_size;
        e.uncomp_size = uncomp_size;
        e.lh_off = lh_off;
        pos += 46u + nlen + elen + clen;

        if (nlen == 0 || nlen >= sizeof(e.name) || e.name[nlen - 1] == '/') {
            continue;
        }
        if (!path_is_safe(e.name)) {
            continue;
        }

        char dst1[300] = {0}, dst2[300] = {0};
        if (!route(&e, dst1, sizeof(dst1), dst2, sizeof(dst2), ctx) || !dst1[0]) {
            continue;
        }

        const char *slash = strrchr(dst1, '/');
        unsigned pct = pct_start + (unsigned)(((uint32_t)idx * pct_span) / (cd_entries ? cd_entries : 1u));
        show_progress(pct, step_en, step_ja, slash ? slash + 1 : dst1);

        uint64_t data_off = 0;
        if (!zip_entry_data_offset(zf, base_off, slice_size, &e, &data_off) ||
            !zip_stream_extract(zf, data_off, &e, dst1, dst2[0] ? dst2 : NULL, in_buf, dict_buf, infl)) {
            ok = false;
            break;
        }
        count++;
    }

    if (extracted_count) *extracted_count = count;
    free(infl);
    free(dict_buf);
    free(in_buf);
    free(cd);
    return ok;
}

/* MinUI inner zip routing */
static bool route_minui_inner(const struct ZipEntry *e, char *dst1, size_t cap1,
                              char *dst2, size_t cap2, void *ctx)
{
    (void)ctx;
    if (strncmp(e->name, "System/res/", 11) == 0 && e->name[11] != '\0') {
        snprintf(dst1, cap1, "0:/%s", e->name);
        return true;
    }
    if (strncmp(e->name, "System/lib/", 11) == 0 && e->name[11] != '\0') {
        const char *libname = e->name + 11;
        if (strchr(libname, '/') != NULL) return false;
        snprintf(dst1, cap1, "0:/RGApps/stock/%s", libname);
        if (strcmp(libname, "libSDL-1.2.so.0") == 0) {
            snprintf(dst2, cap2, "0:/RGApps/lib/%s", libname);
        }
        return true;
    }
    if (strcmp(e->name, "Emus/PlayStation.pak/pcsx") == 0) {
        snprintf(dst1, cap1, "0:/RGApps/psx/pcsx");
        return true;
    }
    return false;
}

/* Locate TrimuiUpdate_MinUI.zip inside outer MinUI zip */
static bool extract_minui_zip(const char *minui_path)
{
    SetupFile zf = {0};
    if (!sf_open_read(&zf, minui_path)) return false;
    uint64_t fsz = sf_size(&zf);

    /* Check if this is already TrimuiUpdate_MinUI.zip directly, or the outer zip */
    uint32_t cd_off = 0, cd_size = 0;
    uint16_t cd_entries = 0;
    if (!zip_find_eocd(&zf, 0, fsz, &cd_off, &cd_size, &cd_entries) ||
        cd_size == 0 || cd_size > 2u * 1024u * 1024u) {
        sf_close(&zf);
        return false;
    }

    uint8_t *cd = (uint8_t *)malloc(cd_size);
    if (!cd) {
        sf_close(&zf);
        return false;
    }
    bool ok = sf_seek(&zf, cd_off) && sf_read_exact(&zf, cd, cd_size);
    bool has_nested = false;
    struct ZipEntry nested;
    memset(&nested, 0, sizeof(nested));

    uint32_t pos = 0;
    for (uint16_t i = 0; ok && i < cd_entries && pos + 46u <= cd_size; ++i) {
        if (rd_le32(cd + pos) != 0x02014b50u) { ok = false; break; }
        uint16_t nlen = rd_le16(cd + pos + 28);
        uint16_t elen = rd_le16(cd + pos + 30);
        uint16_t clen = rd_le16(cd + pos + 32);
        if (pos + 46u + nlen + elen + clen > cd_size) { ok = false; break; }
        if (nlen == 22 && memcmp(cd + pos + 46u, "TrimuiUpdate_MinUI.zip", 22) == 0) {
            has_nested = true;
            memcpy(nested.name, "TrimuiUpdate_MinUI.zip", 23);
            nested.method = rd_le16(cd + pos + 10);
            nested.crc = rd_le32(cd + pos + 16);
            nested.comp_size = rd_le32(cd + pos + 20);
            nested.uncomp_size = rd_le32(cd + pos + 24);
            nested.lh_off = rd_le32(cd + pos + 42);
            break;
        }
        pos += 46u + nlen + elen + clen;
    }
    free(cd);

    unsigned extracted = 0;
    if (ok) {
        if (!has_nested) {
            /* Direct TrimuiUpdate_MinUI.zip */
            ok = zip_extract_slice(&zf, 0, fsz, route_minui_inner, NULL,
                                   48u, 17u, "Extracting MinUI files...", "MinUIファイルを展開中...",
                                   &extracted);
        } else if (nested.method == 0) {
            /* Fast zero-copy slice directly inside outer zip */
            uint64_t inner_off = 0;
            ok = zip_entry_data_offset(&zf, 0, fsz, &nested, &inner_off) &&
                 zip_extract_slice(&zf, inner_off, nested.uncomp_size, route_minui_inner, NULL,
                                   48u, 17u, "Extracting MinUI files...", "MinUIファイルを展開中...",
                                   &extracted);
        } else {
            /* Fallback: inflate nested zip to a temporary file */
            static const char tmp_zip[] = "0:/RGApps/.tmp_minui.zip";
            uint64_t inner_off = 0;
            uint8_t *in_buf = (uint8_t *)malloc(32768u);
            uint8_t *dict_buf = (uint8_t *)malloc(TINFL_LZ_DICT_SIZE);
            tinfl_decompressor *infl = (tinfl_decompressor *)malloc(sizeof(tinfl_decompressor));
            ok = in_buf && dict_buf && infl &&
                 zip_entry_data_offset(&zf, 0, fsz, &nested, &inner_off) &&
                 zip_stream_extract(&zf, inner_off, &nested, tmp_zip, NULL, in_buf, dict_buf, infl);
            free(infl); free(dict_buf); free(in_buf);
            if (ok) {
                SetupFile inner = {0};
                if (sf_open_read(&inner, tmp_zip)) {
                    ok = zip_extract_slice(&inner, 0, sf_size(&inner), route_minui_inner, NULL,
                                           48u, 17u, "Extracting MinUI files...", "MinUIファイルを展開中...",
                                           &extracted);
                    sf_close(&inner);
                } else {
                    ok = false;
                }
            }
            sf_unlink(tmp_zip);
        }
    }
    sf_close(&zf);
    return ok && extracted >= 10u;
}

/* rgapps-base.zip routing */
static bool route_base_zip(const struct ZipEntry *e, char *dst1, size_t cap1,
                           char *dst2, size_t cap2, void *ctx)
{
    (void)dst2;
    (void)cap2;
    (void)ctx;
    if (strncmp(e->name, "RGApps/", 7) != 0 || e->name[7] == '\0') {
        return false;
    }
    snprintf(dst1, cap1, "0:/%s", e->name);
    return true;
}

static bool extract_base_zip(const char *base_path)
{
    SetupFile zf = {0};
    if (!sf_open_read(&zf, base_path)) return false;
    unsigned extracted = 0;
    bool ok = zip_extract_slice(&zf, 0, sf_size(&zf), route_base_zip, NULL,
                                66u, 30u, "Extracting EasyRPG & init...", "EasyRPG・initを展開中...",
                                &extracted);
    sf_close(&zf);
    return ok && extracted >= 10u;
}

/* -------------------------------------------------------------------------- */
/* Top-level setup flow                                                       */
/* -------------------------------------------------------------------------- */

static bool create_required_dirs(void)
{
    static const char *const dirs[] = {
        "0:/usr",
        "0:/usr/lib",
        "0:/dev",
        "0:/proc",
        "0:/sys",
        "0:/mnt",
        "0:/tmp",
        "0:/lib",
        "0:/.minui",
        "0:/System",
        "0:/System/res",
        "0:/RGApps",
        "0:/RGApps/easy",
        "0:/RGApps/lib",
        "0:/RGApps/stock",
        "0:/RGApps/psx",
        "0:/RGApps/psx/bios",
        "0:/RGApps/psx/.pcsx",
        "0:/RGApps/psx/.pcsx/memcards",
        "0:/RGApps/psx/.pcsx/sstates",
        "0:/Roms",
        "0:/Roms/psx",
        "0:/Roms/easyrpg",
        "0:/Roms/easyrpg/rtp",
    };
    for (unsigned i = 0; i < sizeof(dirs) / sizeof(dirs[0]); ++i) {
        if (!sf_mkdir(dirs[i])) return false;
    }
    return true;
}

static bool verify_outputs(void)
{
    static const char *const req[] = {
        "0:/RGApps/init",
        "0:/RGApps/Image",
        "0:/RGApps/board.dtb",
        "0:/RGApps/boot.crc",
        "0:/RGApps/gpio_keys_polled.ko",
        "0:/RGApps/ld-linux.so.3",
        "0:/RGApps/easyrpg-player",
        "0:/RGApps/lib/libSDL-1.2.so.0",
        "0:/RGApps/stock/libSDL-1.2.so.0",
        "0:/RGApps/stock/libbz2.so.1.0",
        "0:/RGApps/psx/pcsx",
    };
    for (unsigned i = 0; i < sizeof(req) / sizeof(req[0]); ++i) {
        if (!sf_exists(req[i])) return false;
    }
    return true;
}

bool rgapps_setup_run(char *error_msg, size_t error_size)
{
    if (error_msg && error_size > 0) error_msg[0] = '\0';

#ifndef RGAPPS_SETUP_HOST_TEST
#define FAIL(en, ja) do { \
    if (error_msg && error_size > 0) { \
        snprintf(error_msg, error_size, "%s", ui_lang_ja() ? (ja) : (en)); \
    } \
    goto fail; \
} while (0)
#else
#define FAIL(en, ja) do { \
    if (error_msg && error_size > 0) { \
        snprintf(error_msg, error_size, "%s", (en)); \
    } \
    (void)(ja); \
    goto fail; \
} while (0)
#endif

    if (!sf_mount()) {
        FAIL("microSD mount failed", "microSDをマウントできません");
    }

    struct SetupInputs in;
    if (!find_setup_inputs(&in)) {
        FAIL("Missing setup files in /", "ルート直下に必要ファイルがありません");
    }

    show_progress(2, "Preparing folders...", "フォルダを作成中...", "");
    if (!create_required_dirs()) {
        FAIL("Failed to create folders", "フォルダの作成に失敗しました");
    }

    SetupFile img = {0};
    if (!sf_open_read(&img, in.stock_img)) {
        FAIL("Cannot open V0.108 .img", "V0.108イメージを開けません");
    }
    uint64_t img_size = sf_size(&img);

    show_progress(5, "Inspecting V0.108 image...", "V0.108イメージを解析中...", "");
    struct ImageItem sunxi, boot, rootfs;
    if (!imagewty_find(&img, img_size, "sunxi.fex", &sunxi) ||
        !imagewty_find(&img, img_size, "boot.fex", &boot) ||
        !imagewty_find(&img, img_size, "rootfs.fex", &rootfs)) {
        sf_close(&img);
        FAIL("Invalid V0.108 image", "対応していないファームイメージです");
    }

    show_progress(8, "Extracting Linux kernel...", "Linuxカーネルを展開中...", "Image");
    uint32_t kernel_crc = 0;
    if (!extract_kernel_image(&img, &boot, &kernel_crc)) {
        sf_close(&img);
        FAIL("Kernel extraction failed", "カーネルの展開に失敗しました");
    }

    show_progress(26, "Patching device tree...", "デバイスツリーを構築中...", "board.dtb");
    uint32_t dtb_crc = 0;
    if (!extract_and_patch_dtb(&img, &sunxi, &dtb_crc)) {
        sf_close(&img);
        FAIL("DTB patch failed", "DTBの生成に失敗しました");
    }

    {
        uint8_t crc_bytes[8];
        wr_le32(crc_bytes + 0, kernel_crc);
        wr_le32(crc_bytes + 4, dtb_crc);
        SetupFile cf = {0};
        if (!sf_open_write(&cf, "0:/RGApps/boot.crc") ||
            !sf_write_exact(&cf, crc_bytes, sizeof(crc_bytes)) ||
            !sf_close(&cf)) {
            sf_close(&cf);
            sf_close(&img);
            FAIL("boot.crc write failed", "boot.crcの書き込みに失敗しました");
        }
    }

    if (!extract_stock_rootfs(&img, &rootfs)) {
        sf_close(&img);
        FAIL("Stock library extract failed", "純正ライブラリの展開に失敗しました");
    }
    sf_close(&img);

    if (!extract_minui_zip(in.minui_zip)) {
        FAIL("MinUI zip extract failed", "MinUIの展開に失敗しました");
    }

    if (!extract_base_zip(in.base_zip)) {
        FAIL("rgapps-base.zip extract failed", "rgapps-base.zipの展開に失敗しました");
    }

    show_progress(97, "Verifying installation...", "インストールを検証中...", "");
    if (!verify_outputs()) {
        FAIL("Verification failed", "展開ファイルの検証に失敗しました");
    }

    show_progress(99, "Cleaning up setup files...", "元ファイルを削除中...", "");
    (void)sf_unlink(in.stock_img);
    (void)sf_unlink(in.minui_zip);
    (void)sf_unlink(in.base_zip);

    show_progress(100, "RGApps setup complete!", "RGApps セットアップ完了！", "");
    sf_unmount();
    return true;

fail:
    sf_unmount();
    return false;
#undef FAIL
}
