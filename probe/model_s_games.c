#include "model_s_games.h"
#include "model_s_audio.h"
#include "model_s_nes.h"
#include "model_s_gb.h"
#include "model_s_snes.h"
#include "model_s_gba.h"
#include "model_s_md.h"
#include "model_s_pce.h"
#include "rom_files.h"
#include "resume.h"

#include <stdio.h>

struct GameCore {
    bool (*start)(const char *, char *, size_t);
    void (*poll)(uint16_t);
    void (*status)(char *, size_t);
    void (*stop)(void);
    bool (*state)(const char *, bool);
    void (*save_sram)(void);
};

static const struct GameCore cores[] = {
    [ROM_NES] = {model_s_nes_start, model_s_nes_poll, model_s_nes_status, model_s_nes_stop, model_s_nes_state, model_s_nes_save_sram},
    [ROM_GB] = {model_s_gb_start, model_s_gb_poll, model_s_gb_status, model_s_gb_stop, model_s_gb_state, model_s_gb_save_sram},
    [ROM_SNES] = {model_s_snes_start, model_s_snes_poll, model_s_snes_status, model_s_snes_stop, model_s_snes_state, model_s_snes_save_sram},
    [ROM_GBA] = {model_s_gba_start, model_s_gba_poll, model_s_gba_status, model_s_gba_stop, model_s_gba_state, model_s_gba_save_sram},
    [ROM_GG] = {model_s_md_start, model_s_md_poll, model_s_md_status, model_s_md_stop, model_s_md_state, model_s_md_save_sram},
    [ROM_PCE] = {model_s_pce_start, model_s_pce_poll, model_s_pce_status, model_s_pce_stop, model_s_pce_state, NULL},
    [ROM_MD] = {model_s_md_start, model_s_md_poll, model_s_md_status, model_s_md_stop, model_s_md_state, model_s_md_save_sram}
};
static enum RomSystem current;

bool model_s_game_start(const char *path, char *reply, size_t size)
{
    enum RomSystem system = rom_system(path);
    if (system == ROM_NONE || !cores[system].start) {
        snprintf(reply, size, "game=error extension\r\n");
        return false;
    }
    resume_finish();
    model_s_game_stop();
    speaker_stop();
    if (!cores[system].start(path, reply, size)) {
        return false;
    }
    current = system;
    resume_game_started(path);
    return true;
}

bool model_s_game_running(void)
{
    return current != ROM_NONE;
}

enum RomSystem model_s_game_system(void)
{
    return current;
}

void model_s_game_poll(uint16_t buttons)
{
    if (current != ROM_NONE) {
        cores[current].poll(buttons);
    }
}

void model_s_game_status(char *reply, size_t size)
{
    if (current != ROM_NONE) {
        cores[current].status(reply, size);
    } else {
        snprintf(reply, size, "game=idle\r\n");
    }
}

void model_s_game_audio_status(char *reply, size_t size)
{
    if (current == ROM_NES) {
        model_s_nes_audio_status(reply, size);
    } else {
        snprintf(reply, size, "gameaudio pcm=%lu under=%lu\r\n",
                 (unsigned long)speaker_samples(), (unsigned long)speaker_pcm_underruns());
    }
}

void model_s_game_stop(void)
{
    if (current != ROM_NONE) {
        cores[current].stop();
        current = ROM_NONE;
    }
}

bool model_s_game_state(const char *file, bool save)
{
    return current != ROM_NONE && cores[current].state(file, save);
}

void model_s_game_save_sram(void)
{
    if (current != ROM_NONE && cores[current].save_sram) {
        cores[current].save_sram();
    }
}
