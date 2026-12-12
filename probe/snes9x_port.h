#pragma once
#pragma GCC system_header
#include "snes9x.h"
#ifdef USE_BLARGG_APU
#include "apu_blargg.h"
#else
#include "soundux.h"
#include "apu.h"
#endif
#include "memmap.h"
#include "display.h"
#include "gfx.h"
#include "cpuexec.h"
#include "srtc.h"
#include "sa1.h"
#include "spc7110.h"
#include "fxemu.h"
#include "sdd1.h"
#include "dma.h"
#include "ppu.h"
