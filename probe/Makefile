BOARD := f1c100s
include ../../hw/bsp/family_support.mk
SRC_C := $(filter-out ${SDK_DIR}/machine/sys-mmu.c ${SDK_DIR}/machine/sys-clock.c,$(SRC_C))
SRC_C += model_s_mmu.c model_s_clock.c
LD_FILE = examples/model-s-probe/f1c200s.ld

INC += .
INC += $(TOP)/lib/fatfs/source
NOFRENDO = lib/retro-go/retro-core/components/nofrendo
SNES9X = lib/snes9x2005
GPSP = lib/gpsp
GPGX = lib/genplusgx
RETRO_LIBS = lib/retro-go/components/retro-go/libs
SNES9X_INC := -I$(TOP)/$(SNES9X)/source -I$(TOP)/$(SNES9X)/libretro-common/include
GPGX_INC := -Igpgx -I$(TOP)/$(GPGX)/core -I$(TOP)/$(GPGX)/core/z80 -I$(TOP)/$(GPGX)/core/m68k \
            -I$(TOP)/$(GPGX)/core/ntsc -I$(TOP)/$(GPGX)/core/sound -I$(TOP)/$(GPGX)/core/sound/minimp3 -I$(TOP)/$(GPGX)/core/input_hw \
            -I$(TOP)/$(GPGX)/core/cd_hw -I$(TOP)/$(GPGX)/core/cart_hw -I$(TOP)/$(GPGX)/core/cart_hw/svp
INC += $(TOP)/lib/emu2149
INC += $(TOP)/$(RETRO_LIBS)/cJSON $(TOP)/$(RETRO_LIBS)/lodepng
CFLAGS += -ffile-prefix-map=$(TOP)=tinyusb
SRC_C += main.c usb_descriptors.c model_s_lcd.c model_s_buttons.c display_test.c
SRC_C += model_s_audio.c model_s_usb_audio.c music_decoder.c music_nsf.c music_psf.c music_player.c model_s_sd.c storage_test.c
SRC_C += lib/fatfs/source/ff.c lib/fatfs/source/ffunicode.c
SRC_C += $(RETRO_LIBS)/miniz/miniz.c
NEZPLAY = lib/nezplay/src/nes
NEZ_CORE := $(addprefix $(NEZPLAY)/,audiosys.c handler.c m_nsf.c nsf6502.c songinfo.c) \
            $(addprefix $(NEZPLAY)/device/,logtable.c s_apu.c s_deltat.c s_fds.c s_fds1.c s_fds2.c s_fds3.c s_fme7.c s_logtbl.c s_mmc5.c s_n106.c s_opl.c s_opltbl.c s_psg.c s_vrc6.c s_vrc7.c)
PSF_CORE := $(addprefix sexypsf/,Misc.c PsxBios.c PsxCounters.c PsxDma.c PsxHLE.c PsxHw.c PsxInterpreter.c PsxMem.c R3000A.c Spu.c spu/spu.c)
SRC_C += $(NEZ_CORE) $(PSF_CORE)
SRC_C += model_s_nes.c map069.c
SRC_C += model_s_gb.c model_s_snes.c model_s_gba.c model_s_md.c model_s_games.c rom_files.c rom_menu.c
SRC_C += resume.c state_stream.c nes_state.c snes_sa1.c snes_apu_blargg.c gpgx_loadrom.c
SRC_C += ui_menu.c ui_settings.c ui_theme.c ui_text.c
PCE_DIR = pce-go
PCE_CORE = $(addprefix $(PCE_DIR)/,pce-go.c pce.c gfx.c psg.c h6280.c)
SRC_C += model_s_pce.c battery.c $(PCE_CORE)
SRC_C += linux_boot.c rgapps_setup.c usb_file.c sd_expand.c
SRC_C += $(RETRO_LIBS)/cJSON/cJSON.c $(RETRO_LIBS)/lodepng/lodepng.c
SRC_C += lib/emu2149/emu2149.c
NES_CORE := $(filter-out $(NOFRENDO)/nes/state.c,$(patsubst $(TOP)/%,%,$(wildcard $(TOP)/$(NOFRENDO)/*.c $(TOP)/$(NOFRENDO)/nes/*.c $(TOP)/$(NOFRENDO)/mappers/*.c)))
SRC_C += $(NES_CORE)
GB_CORE := $(wildcard gnuboy/*.c)
SNES_CORE := $(filter-out $(SNES9X)/source/apu.c $(SNES9X)/source/soundux.c $(SNES9X)/source/spc700.c $(SNES9X)/source/apu_blargg.c $(SNES9X)/source/sa1.c $(SNES9X)/source/dsp1emu.c $(SNES9X)/source/dsp2emu.c $(SNES9X)/source/dsp4emu.c,$(patsubst $(TOP)/%,%,$(wildcard $(TOP)/$(SNES9X)/source/*.c)))
GPSP_C := $(addprefix $(GPSP)/,main.c gba_memory.c savestate.c input.c sound.c cheats.c serial.c gbp.c rfu.c serial_proto.c cpu_threaded.c)
GPSP_CC := $(addprefix $(GPSP)/,video.cc cpu.cc)
GPSP_S := $(addprefix $(GPSP)/,bios_data.S arm/arm_stub.S)
GPGX_CORE := $(filter-out $(GPGX)/core/loadrom.c $(GPGX)/core/sound/ym3438.c $(GPGX)/core/sound/opll.c,$(patsubst $(TOP)/%,%,$(wildcard $(TOP)/$(GPGX)/core/*.c $(TOP)/$(GPGX)/core/z80/*.c $(TOP)/$(GPGX)/core/m68k/*.c $(TOP)/$(GPGX)/core/ntsc/*.c $(TOP)/$(GPGX)/core/sound/*.c $(TOP)/$(GPGX)/core/input_hw/*.c $(TOP)/$(GPGX)/core/cd_hw/*.c $(TOP)/$(GPGX)/core/cart_hw/*.c $(TOP)/$(GPGX)/core/cart_hw/svp/*.c)))
SRC_C += $(GB_CORE) $(SNES_CORE) $(GPSP_C) $(GPGX_CORE)
SRC_S += fel.S jfdot12x10.S $(GPSP_S)
OBJ += $(addprefix $(BUILD)/obj/,$(GPSP_CC:.cc=.o))

include ../../hw/bsp/family_rules.mk

vpath %.cc . $(TOP)
CXX := $(CROSS_COMPILE)g++
GPSP_FLAGS := -DHAVE_DYNAREC -DARM_ARCH -DMMAP_JIT_CACHE -DSMALL_TRANSLATION_CACHE \
              -DFRONTEND_SUPPORTS_RGB565 -DOVERCLOCK_60FPS -DINLINE=inline \
              -DPRId64=\"lld\" -DPRIu64=\"llu\" -DPRIuPTR=\"lu\" -O3 -fomit-frame-pointer \
              -Wno-error -Wno-error=implicit-function-declaration -Wno-format -Wno-unused-variable -Wno-unused-label \
              -Wno-unused-function -Wno-sign-compare -Wno-missing-prototypes -Wno-cast-align -Wno-cast-qual -Wno-shadow \
              -I$(TOP)/$(GPSP) -I$(TOP)/$(GPSP)/libretro -I$(TOP)/$(GPSP)/libretro/libretro-common/include

$(BUILD)/obj/%.o: %.cc
	@echo CXX $(notdir $@)
	@$(CXX) $(filter-out -std=gnu99 -Wstrict-prototypes -Wold-style-definition -Wmissing-prototypes -Werror=strict-prototypes -Werror=old-style-definition -Werror=missing-prototypes -Werror=implicit-function-declaration,$(CFLAGS)) $(filter-out -Wno-missing-prototypes -Wno-error=implicit-function-declaration,$(GPSP_FLAGS)) -fno-rtti -fno-exceptions -std=c++11 -c -o $@ $<

$(OBJ): Makefile
$(BUILD)/obj/jfdot12x10_asm.o: jfdot12x10.bin
$(BUILD)/obj/main.o $(BUILD)/obj/model_s_sd.o $(BUILD)/obj/storage_test.o $(BUILD)/obj/rom_files.o $(BUILD)/obj/rom_menu.o $(BUILD)/obj/resume.o \
$(BUILD)/obj/ui_theme.o $(BUILD)/obj/ui_settings.o $(BUILD)/obj/linux_boot.o $(BUILD)/obj/rgapps_setup.o $(BUILD)/obj/usb_file.o $(BUILD)/obj/sd_expand.o \
$(BUILD)/obj/music_decoder.o $(BUILD)/obj/music_nsf.o $(BUILD)/obj/music_psf.o $(BUILD)/obj/music_player.o \
$(BUILD)/obj/lib/fatfs/source/ff.o $(BUILD)/obj/lib/fatfs/source/ffunicode.o: CFLAGS += -include ffconf.h
$(BUILD)/obj/music_decoder.o: CFLAGS += -I$(TOP)/$(GPGX)/core/sound/minimp3 -I$(TOP)/lib/dr_libs -O3 -Wno-error -Wno-float-equal -Wno-unused-function -Wno-unused-variable -Wno-sign-compare -Wno-cast-align -Wno-shadow -Wno-strict-prototypes -Wno-missing-prototypes -Wno-old-style-definition -Wno-undef -Wno-type-limits
NEZ_FLAGS := -I$(TOP)/$(NEZPLAY) -I$(TOP)/$(NEZPLAY)/device -I$(TOP)/$(NEZPLAY)/km6502 -I$(TOP)/lib/nezplay/sdlplay \
             -O3 -fomit-frame-pointer -fcommon -Wno-error -Wno-format -Wno-unused-function -Wno-unused-variable \
             -Wno-sign-compare -Wno-cast-align -Wno-cast-qual -Wno-shadow -Wno-strict-prototypes \
             -Wno-missing-prototypes -Wno-old-style-definition -Wno-undef -Wno-float-equal -Wno-implicit-fallthrough
$(addprefix $(BUILD)/obj/,$(NEZ_CORE:.c=.o)) $(BUILD)/obj/music_nsf.o: CFLAGS += $(NEZ_FLAGS)
PSF_FLAGS := -Isexypsf -Isexypsf/spu -I$(TOP)/$(RETRO_LIBS)/miniz -include ffconf.h \
             -DPSS_STYLE=1 -DSPSFVERSION=\"0.4.8\" -DMINIZ_NO_STDIO -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_TIME -DMINIZ_NO_DEFLATE_APIS -DMINIZ_USE_UNALIGNED_LOADS_AND_STORES=0 -DMINIZ_LITTLE_ENDIAN=1 \
             -O3 -fomit-frame-pointer -fcommon -Wno-error -Wno-format -Wno-unused-function -Wno-unused-variable \
             -Wno-sign-compare -Wno-cast-align -Wno-cast-qual -Wno-shadow -Wno-strict-prototypes \
             -Wno-missing-prototypes -Wno-old-style-definition -Wno-undef -Wno-pointer-sign -Wno-implicit-fallthrough -Wno-int-conversion -Wno-incompatible-pointer-types
$(addprefix $(BUILD)/obj/,$(PSF_CORE:.c=.o)) $(BUILD)/obj/music_psf.o: CFLAGS += $(PSF_FLAGS)
$(BUILD)/obj/$(RETRO_LIBS)/miniz/miniz.o: CFLAGS += -DMINIZ_NO_STDIO -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_TIME -DMINIZ_NO_DEFLATE_APIS -DMINIZ_USE_UNALIGNED_LOADS_AND_STORES=0 -DMINIZ_LITTLE_ENDIAN=1 -O2 -Wno-error -Wno-unused-function -Wno-unused-variable -Wno-sign-compare -Wno-cast-align -Wno-shadow -Wno-strict-prototypes -Wno-missing-prototypes -Wno-old-style-definition -Wno-undef
$(BUILD)/obj/rgapps_setup.o: CFLAGS += -I$(TOP)/$(RETRO_LIBS)/miniz -DMINIZ_NO_STDIO -DMINIZ_NO_ARCHIVE_APIS -DMINIZ_NO_TIME -DMINIZ_NO_DEFLATE_APIS -DMINIZ_USE_UNALIGNED_LOADS_AND_STORES=0 -DMINIZ_LITTLE_ENDIAN=1 -O2
$(BUILD)/obj/music_player.o: CFLAGS += -O2
$(BUILD)/obj/model_s_usb_audio.o: CFLAGS += -O2
$(addprefix $(BUILD)/obj/,$(NES_CORE:.c=.o)): CFLAGS += -I$(TOP)/$(NOFRENDO) -DRETRO_GO -O3 -fwrapv -Wno-error -Wno-format
# Nofrendo selects its bytewise reads with this define. Only the CPU uses it here.
$(BUILD)/obj/$(NOFRENDO)/nes/cpu.o: CFLAGS += -DIS_BIG_ENDIAN
$(BUILD)/obj/model_s_nes.o $(BUILD)/obj/map069.o: CFLAGS += -I$(TOP)/$(NOFRENDO) -DRETRO_GO -O3
$(BUILD)/obj/lib/emu2149/emu2149.o: CFLAGS += -O3 -Wno-error
$(addprefix $(BUILD)/obj/,$(GB_CORE:.c=.o)): CFLAGS += -Ignuboy -DRETRO_GO -O3 -Wno-error -Wno-format
$(BUILD)/obj/model_s_gb.o: CFLAGS += -Ignuboy -O3
$(BUILD)/obj/model_s_lcd.o: CFLAGS += -O3
# The lookup table clamps underflow separately for all three RGB565 channels.
$(addprefix $(BUILD)/obj/,$(SNES_CORE:.c=.o)) $(BUILD)/obj/snes_sa1.o: CFLAGS += $(SNES9X_INC) -DUSE_BLARGG_APU -DLOAD_FROM_MEMORY -DRIGHTSHIFT_IS_SAR -O3 -fomit-frame-pointer -funroll-loops -Wno-error -Wno-format
$(BUILD)/obj/snes_apu_blargg.o: CFLAGS += $(SNES9X_INC) -DUSE_BLARGG_APU -DLOAD_FROM_MEMORY -DRIGHTSHIFT_IS_SAR -O2 -fomit-frame-pointer -Wno-error -Wno-format
$(BUILD)/obj/model_s_snes.o: CFLAGS += $(SNES9X_INC) -DUSE_BLARGG_APU -DLOAD_FROM_MEMORY -DRIGHTSHIFT_IS_SAR -O3 -fomit-frame-pointer -DREDIRECT_STATE_STREAM -include state_stream.h
$(addprefix $(BUILD)/obj/,$(GPSP_C:.c=.o)): CFLAGS += $(GPSP_FLAGS)
$(BUILD)/obj/model_s_gba.o: CFLAGS += $(GPSP_FLAGS) -include ffconf.h -DREDIRECT_STATE_STREAM -include state_stream.h
$(BUILD)/obj/$(GPSP)/bios_data_asm.o: ASFLAGS += -Wa,-I$(TOP)/$(GPSP)
$(BUILD)/obj/$(GPSP)/arm/arm_stub_asm.o: ASFLAGS += $(GPSP_FLAGS)
GPGX_FLAGS := $(GPGX_INC) -DLSB_FIRST -DALIGN_LONG -DUSE_16BPP_RENDERING -DUSE_DYNAMIC_ALLOC \
              -DMAXROMSIZE=10485760 -O3 -fomit-frame-pointer -Wno-error -Wno-format \
              -Wno-unused-variable -Wno-unused-function -Wno-sign-compare -Wno-missing-prototypes \
              -Wno-strict-prototypes -Wno-cast-align -Wno-cast-qual -Wno-shadow -Wno-undef
$(addprefix $(BUILD)/obj/,$(GPGX_CORE:.c=.o)) $(BUILD)/obj/gpgx_loadrom.o: CFLAGS += $(GPGX_FLAGS)
$(BUILD)/obj/model_s_md.o: CFLAGS += $(GPGX_FLAGS) -DREDIRECT_STATE_STREAM -include state_stream.h
$(BUILD)/obj/nes_state.o: CFLAGS += -I$(TOP)/$(NOFRENDO) -DRETRO_GO -O3 -fwrapv -Wno-error -Wno-format -I$(TOP)/$(NOFRENDO)/nes -DREDIRECT_STATE_STREAM -include state_stream.h
$(BUILD)/obj/gnuboy/gnuboy.o: CFLAGS += -DREDIRECT_STATE_STREAM -include state_stream.h
$(BUILD)/obj/$(RETRO_LIBS)/lodepng/lodepng.o: CFLAGS += -DLODEPNG_NO_COMPILE_ENCODER -DLODEPNG_NO_COMPILE_DISK -Wno-error
$(BUILD)/obj/$(RETRO_LIBS)/cJSON/cJSON.o: CFLAGS += -Wno-float-equal
$(addprefix $(BUILD)/obj/,$(PCE_CORE:.c=.o)) $(BUILD)/obj/model_s_pce.o: CFLAGS += -I$(PCE_DIR) -Dpsg_init=pce_psg_init -Dgfx_init=pce_gfx_init -Dgfx_reset=pce_gfx_reset -DRETRO_GO -O3 -fwrapv -Wno-error -Wno-format -DREDIRECT_STATE_STREAM -include state_stream.h -DSaveState=pce_save_state -DLoadState=pce_load_state
-include $(OBJ:.o=.d)
