#include "resume.h"

#include "ff.h"
#include "model_s_games.h"
#include "model_s_lcd.h"
#include "model_s_sd.h"
#include "rg_system.h"
#include "rom_files.h"
#include "state_stream.h"
#include "tusb.h"

#include <stdio.h>
#include <string.h>

enum { HEADER_BYTES = 1536, WRITE_BYTES = 32768, BUFFER_SIZE = 1024 * 1024, FORMAT_VERSION = 2 };
enum { LEGACY_PATH_BYTES = 256, LEGACY_HEADER_BYTES = 512 };
static const char *const slots[] = {"0:/RGRES0.BIN", "0:/RGRES1.BIN"};
static const char menu_marker[] = "0:/RGNOAUTO.FLG";
static const uint32_t magic = 0x56534752; // RGSV

struct Snapshot {
    uint32_t magic, version, generation, rom_crc, bytes;
    char path[ROM_PATH_SIZE];
    uint32_t checksum;
};
_Static_assert(sizeof(struct Snapshot) <= HEADER_BYTES, "Snapshot header must fit one sector");

static uint8_t buffer[BUFFER_SIZE];
static struct Snapshot pending;
static FATFS volume;
static FIL file;
static uint32_t generation, game_crc, write_started, last_duration, last_size;
static char game_path[ROM_PATH_SIZE];
static const char *status = "idle";
static bool dirty, writing, restored, last_save_ok;
static unsigned latest_slot;
static size_t written;
static bool boot_to_menu;

bool resume_autoboot_enabled(void)
{
    if (f_mount(&volume, "0:", 1) != FR_OK) {
        f_mount(NULL, "0:", 0);
        return false;
    }
    FRESULT result = f_stat(menu_marker, NULL);
    f_mount(NULL, "0:", 0);
    boot_to_menu = result == FR_OK;
    return result == FR_NO_FILE;
}

bool resume_to_menu(void)
{
    resume_drain();
    if (boot_to_menu) {
        return true;
    }
    FIL marker;
    bool ok = f_mount(&volume, "0:", 1) == FR_OK &&
              f_open(&marker, menu_marker, FA_WRITE | FA_OPEN_ALWAYS) == FR_OK;
    if (ok) {
        ok = f_close(&marker) == FR_OK;
    }
    f_mount(NULL, "0:", 0);
    boot_to_menu = ok;
    return ok;
}

// The ordinary Quit marker is empty. A Linux handoff stores the browser
// position in that same marker, so the next native save clears both.
struct LinuxSelection {
    unsigned tag, system, row;
    char path[ROM_PATH_SIZE];
};

bool resume_mark_linux(const char *path, unsigned system, unsigned row)
{
    // linux_boot has already mounted the card and checked the kernel.
    struct LinuxSelection s = {0x31554e4d, system, row, {0}};
    if (strlen(path) >= sizeof(s.path)) return false;
    strcpy(s.path, path);
    FIL marker;
    UINT n;
    if (f_open(&marker, menu_marker, FA_WRITE | FA_CREATE_ALWAYS) != FR_OK) return false;
    boot_to_menu = true;
    FRESULT rc = f_write(&marker, &s, sizeof(s), &n);
    return f_close(&marker) == FR_OK && rc == FR_OK && n == sizeof(s);
}

bool resume_linux_selection(char *path, unsigned *system, unsigned *row)
{
    if (!boot_to_menu) return false;
    struct LinuxSelection s;
    FIL marker;
    UINT n;
    bool ok = f_mount(&volume, "0:", 1) == FR_OK && f_open(&marker, menu_marker, FA_READ) == FR_OK;
    if (ok) {
        ok = f_read(&marker, &s, sizeof(s), &n) == FR_OK && n == sizeof(s);
        f_close(&marker);
    }
    if (ok) {
        s.path[sizeof(s.path)-1] = 0;
        ok = s.tag == 0x31554e4d && !strncmp(s.path, "0:/Roms/", 8) &&
             !strstr(s.path, "/../") && f_stat(s.path, NULL) == FR_OK;
    }
    f_mount(NULL,"0:",0);
    if (!ok) return false;
    strcpy(path, s.path);
    *system = s.system;
    *row = s.row;
    return true;
}

static bool valid_path(const char *path)
{
    return strncmp(path, "0:/Roms/", 8) == 0 && !strstr(path, "/../") && rom_system(path) != ROM_NONE;
}

static bool read_header(FIL *slot, struct Snapshot *header)
{
    UINT count;
    unsigned prefix = offsetof(struct Snapshot, path);
    if (f_read(slot, header, prefix, &count) != FR_OK || count != prefix ||
        header->magic != magic || (header->version != 1 && header->version != FORMAT_VERSION) ||
        !header->generation || !header->bytes || header->bytes > sizeof(buffer)) {
        return false;
    }
    unsigned path_size = header->version == 1 ? LEGACY_PATH_BYTES : sizeof(header->path);
    unsigned payload_offset = header->version == 1 ? LEGACY_HEADER_BYTES : HEADER_BYTES;
    return f_size(slot) >= payload_offset + header->bytes &&
           f_read(slot, header->path, path_size, &count) == FR_OK && count == path_size &&
           memchr(header->path, 0, path_size) && valid_path(header->path) &&
           f_read(slot, &header->checksum, sizeof(header->checksum), &count) == FR_OK && count == sizeof(header->checksum);
}

static uint32_t checksum(const struct Snapshot *header)
{
    unsigned path_size = header->version == 1 ? LEGACY_PATH_BYTES : sizeof(header->path);
    uint32_t crc = rg_crc32(0, (const uint8_t *)header, offsetof(struct Snapshot, path) + path_size);
    return rg_crc32(crc, buffer, header->bytes);
}

static bool load_slot(unsigned slot, struct Snapshot *header, bool payload)
{
    FIL candidate;
    if (f_open(&candidate, slots[slot], FA_READ) != FR_OK) {
        return false;
    }
    bool ok = read_header(&candidate, header);
    if (ok && payload) {
        ok = f_lseek(&candidate, header->version == 1 ? LEGACY_HEADER_BYTES : HEADER_BYTES) == FR_OK;
    }
    for (UINT offset = 0; ok && payload && offset < header->bytes;) {
        UINT remaining = header->bytes - offset;
        UINT size = remaining < 32768 ? remaining : 32768;
        UINT count;
        ok = f_read(&candidate, buffer + offset, size, &count) == FR_OK && count == size;
        offset += size;
        tud_task();
    }
    f_close(&candidate);
    return ok && (!payload || checksum(header) == header->checksum);
}

bool resume_boot(bool restore)
{
    struct Snapshot headers[2] = {{0}};
    if (f_mount(&volume, "0:", 1) != FR_OK) {
        f_mount(NULL, "0:", 0);
        return false;
    }
    bool valid[2] = {load_slot(0, &headers[0], false), load_slot(1, &headers[1], false)};
    f_mount(NULL, "0:", 0);
    unsigned first = valid[1] && (!valid[0] || (int32_t)(headers[1].generation - headers[0].generation) > 0);
    for (unsigned i = 0; i < 2; ++i) {
        unsigned slot = first ^ i;
        if (!valid[slot]) {
            continue;
        }
        struct Snapshot header;
        bool loaded = f_mount(&volume, "0:", 1) == FR_OK && load_slot(slot, &header, true);
        f_mount(NULL, "0:", 0);
        if (!loaded) {
            continue;
        }
        if (!generation) {
            generation = header.generation;
            latest_slot = slot;
        }
        if (!restore) {
            return false;
        }
        char reply[80];
        if (model_s_game_start(header.path, reply, sizeof(reply))) {
            state_stream_begin(buffer, header.bytes, false);
            bool ok = game_crc == header.rom_crc && model_s_game_state(MODEL_S_STATE_STREAM, false);
            if (!state_stream_end()) {
                ok = false;
            }
            if (ok) {
                latest_slot = slot;
                generation = header.generation;
                restored = true;
                dirty = false;
                last_size = header.bytes;
                status = "restored";
                return true;
            }
            model_s_game_stop();
        }
    }
    dirty = false;
    return false;
}

void resume_game_started(const char *path)
{
    snprintf(game_path, sizeof(game_path), "%s", path);
    game_crc = rom_file_crc();
    dirty = valid_path(game_path);
    restored = false;
    status = "waiting";
}

static bool state_path_for(const char *rom_path, char *out, size_t out_size)
{
    if (!rom_path || !rom_path[0]) {
        return false;
    }
    const char *dot = strrchr(rom_path, '.');
    const char *slash = strrchr(rom_path, '/');
    size_t stem = (dot && (!slash || dot > slash)) ? (size_t)(dot - rom_path) : strlen(rom_path);
    if (stem + 5 > out_size) {
        return false;
    }
    memcpy(out, rom_path, stem);
    memcpy(out + stem, ".sta", 5);
    return true;
}

static bool save_rom_state_file(void)
{
    char sta_path[ROM_PATH_SIZE];
    if (!state_path_for(game_path, sta_path, sizeof(sta_path))) {
        return false;
    }
    FIL sta;
    bool ok = false;
    if (f_mount(&volume, "0:", 1) == FR_OK &&
        f_open(&sta, sta_path, FA_WRITE | FA_CREATE_ALWAYS) == FR_OK) {
        UINT count = 0;
        ok = f_lseek(&sta, HEADER_BYTES) == FR_OK;
        for (UINT offset = 0; ok && offset < pending.bytes;) {
            UINT left = pending.bytes - offset;
            UINT size = left < 32768u ? left : 32768u;
            ok = f_write(&sta, buffer + offset, size, &count) == FR_OK && count == size;
            offset += size;
            tud_task();
            lcd_poll();
        }
        if (ok) {
            ok = f_sync(&sta) == FR_OK && f_lseek(&sta, 0) == FR_OK &&
                 f_write(&sta, &pending, sizeof(pending), &count) == FR_OK && count == sizeof(pending);
        }
        if (f_close(&sta) != FR_OK) {
            ok = false;
        }
    }
    f_mount(NULL, "0:", 0);
    return ok;
}

static void write_done(bool ok)
{
    if (f_close(&file) != FR_OK) {
        ok = false;
    }
    if (ok && boot_to_menu) {
        FRESULT result = f_unlink(menu_marker);
        if (result == FR_OK || result == FR_NO_FILE) {
            boot_to_menu = false;
        }
    }
    f_mount(NULL, "0:", 0);
    writing = false;
    last_save_ok = ok;
    if (ok) {
        latest_slot ^= 1;
        generation = pending.generation;
        last_duration = tusb_time_millis_api() - write_started;
        last_size = pending.bytes;
        status = "saved";
        save_rom_state_file();
        model_s_game_save_sram();
    } else {
        status = sd_last_stage();
    }
}

static void begin_write(void)
{
    dirty = false;
    write_started = tusb_time_millis_api();
    state_stream_begin(buffer, sizeof(buffer), true);
    bool ok = model_s_game_state(MODEL_S_STATE_STREAM, true);
    size_t bytes = state_stream_end();
    if (!ok || !bytes) {
        status = "state-error";
        return;
    }

    pending = (struct Snapshot){
        .magic = magic, .version = FORMAT_VERSION,
        .generation = generation == UINT32_MAX ? 1 : generation + 1,
        .rom_crc = game_crc, .bytes = (uint32_t)bytes,
    };
    strcpy(pending.path, game_path);
    pending.checksum = checksum(&pending);
    if (f_mount(&volume, "0:", 1) != FR_OK ||
        f_open(&file, slots[latest_slot ^ 1], FA_WRITE | FA_OPEN_ALWAYS) != FR_OK) {
        f_mount(NULL, "0:", 0);
        status = "open-error";
        return;
    }
    if (f_lseek(&file, HEADER_BYTES) != FR_OK) {
        write_done(false);
        return;
    }
    written = 0;
    writing = true;
    status = "writing";
}

static void write_step(void)
{
    UINT left = pending.bytes - (UINT)written;
    UINT count;
    if (left) {
        UINT size = left < WRITE_BYTES ? left : WRITE_BYTES;
        if (f_write(&file, buffer + written, size, &count) != FR_OK || count != size) {
            write_done(false);
        } else {
            written += size;
        }
    } else {
        // Finish the payload before publishing its generation and checksum.
        bool ok = f_sync(&file) == FR_OK && f_lseek(&file, 0) == FR_OK &&
                  f_write(&file, &pending, sizeof(pending), &count) == FR_OK && count == sizeof(pending);
        write_done(ok);
    }
}

void resume_poll(uint16_t buttons)
{
    (void)buttons;
    if (writing) {
        write_step();
    }
}

void resume_finish(void)
{
    resume_drain();
}

void resume_drain(void)
{
    while (writing) {
        write_step();
        tud_task();
        lcd_poll();
    }
}

bool resume_save_start(void)
{
    if (!model_s_game_running() || !valid_path(game_path)) {
        last_save_ok = false;
        return false;
    }
    resume_drain();
    last_save_ok = false;
    begin_write();
    return writing;
}

bool resume_writing(void)
{
    return writing;
}

bool resume_save_ok(void)
{
    return last_save_ok;
}

bool resume_save_now(void)
{
    if (!resume_save_start()) {
        return false;
    }
    resume_drain();
    return last_save_ok;
}

bool resume_load_current(void)
{
    if (!model_s_game_running() || !valid_path(game_path)) {
        return false;
    }
    char sta_path[ROM_PATH_SIZE];
    if (!state_path_for(game_path, sta_path, sizeof(sta_path))) {
        return false;
    }
    struct Snapshot header = {0};
    bool loaded = false;
    if (f_mount(&volume, "0:", 1) == FR_OK) {
        FIL candidate;
        if (f_open(&candidate, sta_path, FA_READ) == FR_OK) {
            bool ok = read_header(&candidate, &header) &&
                      header.rom_crc == game_crc &&
                      f_lseek(&candidate, header.version == 1 ? LEGACY_HEADER_BYTES : HEADER_BYTES) == FR_OK;
            for (UINT offset = 0; ok && offset < header.bytes;) {
                UINT remaining = header.bytes - offset;
                UINT size = remaining < 32768u ? remaining : 32768u;
                UINT count = 0;
                ok = f_read(&candidate, buffer + offset, size, &count) == FR_OK && count == size;
                offset += size;
                tud_task();
                lcd_poll();
            }
            f_close(&candidate);
            loaded = ok && checksum(&header) == header.checksum;
        }
    }
    f_mount(NULL, "0:", 0);
    if (!loaded) {
        return false;
    }
    state_stream_begin(buffer, header.bytes, false);
    bool ok = model_s_game_state(MODEL_S_STATE_STREAM, false);
    size_t bytes = state_stream_end();
    if (ok && bytes) {
        restored = true;
        dirty = false;
        last_size = header.bytes;
        status = "restored";
    }
    return ok && bytes;
}

bool resume_reload_current(void)
{
    resume_drain();
    if (!model_s_game_running() || f_mount(&volume, "0:", 1) != FR_OK) {
        f_mount(NULL, "0:", 0);
        return false;
    }
    struct Snapshot header;
    bool found = false;
    for (unsigned i = 0; i < 2 && !found; ++i) {
        found = load_slot(latest_slot ^ i, &header, true) &&
                game_crc == header.rom_crc && strcmp(game_path, header.path) == 0;
    }
    f_mount(NULL, "0:", 0);
    if (!found) {
        return false;
    }
    state_stream_begin(buffer, header.bytes, false);
    bool ok = model_s_game_state(MODEL_S_STATE_STREAM, false);
    size_t bytes = state_stream_end();
    if (ok && bytes) {
        restored = true;
        dirty = false;
        last_size = header.bytes;
        status = "restored";
    }
    return ok && bytes;
}

bool resume_restart_current(void)
{
    resume_drain();
    if (!model_s_game_running()) {
        return false;
    }
    char path[ROM_PATH_SIZE], reply[80];
    strcpy(path, game_path);
    model_s_game_stop();
    return model_s_game_start(path, reply, sizeof(reply));
}

bool resume_last_path(char *out, size_t size)
{
    if (!out || !size) {
        return false;
    }
    if (game_path[0]) {
        snprintf(out, size, "%s", game_path);
        return true;
    }
    resume_drain();
    if (f_mount(&volume, "0:", 1) != FR_OK) {
        f_mount(NULL, "0:", 0);
        return false;
    }
    struct Snapshot best = {0};
    bool found = false;
    for (unsigned i = 0; i < 2; ++i) {
        struct Snapshot header = {0};
        if (load_slot(i, &header, false) && (!found || header.generation > best.generation)) {
            best = header;
            found = true;
        }
    }
    f_mount(NULL, "0:", 0);
    if (!found || !best.path[0]) {
        return false;
    }
    snprintf(out, size, "%s", best.path);
    return true;
}

void resume_status(char *reply, size_t size)
{
    snprintf(reply, size, "resume=%s generation=%lu bytes=%lu ms=%lu restored=%u irq=%08lx\r\n",
             status, (unsigned long)generation, (unsigned long)last_size,
             (unsigned long)last_duration, restored ? 1u : 0u, (unsigned long)sd_last_irq());
}
