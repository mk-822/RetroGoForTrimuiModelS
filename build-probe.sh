#!/bin/sh
set -eu
cd "$(dirname "$0")"

tinyusb_commit=dae3f9a366bfcddbf9dcf1b48d7500286a849539
driver_commit=8e5e89e8e132c0fd90e72d5422e5d3d68232b756
fatfs_commit=30ca13c62615df0d2e9104ab41256985b96590c1
retro_go_commit=4ced120669750ca7228fd0414211430c1d923166
emu2149_commit=441f3dc295a9b82db16921461f0678b483db8304
snes9x2005_commit=a79dfe9047e7fec58808aefe48ad2bf499c7af11
gpsp_commit=5819380c2ffb0900219d700a382ee68c464ebb99

fetch_dependency() {
    path=$1
    url=$2
    revision=$3
    if [ ! -d "$path/.git" ]; then
        mkdir -p "$path"
        git init -q "$path"
    fi
    if ! git -C "$path" cat-file -e "$revision^{commit}" 2>/dev/null; then
        git -C "$path" fetch --depth=1 "$url" "$revision"
    fi
    if [ "$(git -C "$path" rev-parse --verify HEAD 2>/dev/null || true)" != "$revision" ]; then
        git -C "$path" -c core.autocrlf=false checkout -q --detach "$revision"
    fi
}

tinyusb=.deps/tinyusb
fetch_dependency "$tinyusb" https://github.com/hathach/tinyusb.git "$tinyusb_commit"
fetch_dependency "$tinyusb/hw/mcu/allwinner" https://github.com/hathach/allwinner_driver.git "$driver_commit"
fetch_dependency "$tinyusb/lib/fatfs" https://github.com/abbrev/fatfs.git "$fatfs_commit"
fetch_dependency "$tinyusb/lib/retro-go" https://github.com/ducalex/retro-go.git "$retro_go_commit"
fetch_dependency "$tinyusb/lib/emu2149" https://github.com/digital-sound-antiques/emu2149.git "$emu2149_commit"
fetch_dependency "$tinyusb/lib/snes9x2005" https://github.com/libretro/snes9x2005.git "$snes9x2005_commit"
fetch_dependency "$tinyusb/lib/gpsp" https://github.com/libretro/gpsp.git "$gpsp_commit"

stage=$tinyusb/examples/model-s-probe
mkdir -p "$stage/mappers" "$stage/gnuboy" build
for source in probe/*; do
    destination=$stage/${source##*/}
    if ! cmp -s "$source" "$destination"; then
        cp "$source" "$destination"
    fi
done
mapper_header=$tinyusb/lib/retro-go/retro-core/components/nofrendo/mappers/mappers.h
awk '/^\/\* implemented mapper interfaces/ { print "extern mapintf_t map69_intf;\n" }
     /&map70_intf,/ { print "    &map69_intf," }
     { print }' "$mapper_header" > "$stage/mappers/mappers.h.tmp"
grep -q '&map69_intf,' "$stage/mappers/mappers.h.tmp"
if cmp -s "$stage/mappers/mappers.h.tmp" "$stage/mappers/mappers.h"; then
    rm "$stage/mappers/mappers.h.tmp"
else
    mv "$stage/mappers/mappers.h.tmp" "$stage/mappers/mappers.h"
fi
for source in "$tinyusb/lib/retro-go/retro-core/components/gnuboy/"*.[ch]; do
    filename=${source##*/}
    destination=$stage/gnuboy/$filename
    case $filename in
        hw.h)
            # ARM926 cannot directly access odd 16-bit addresses.
            sed -e 's/(a \& 0xFFF) == 0xFFF/(a \& 1u) != 0/g' \
                -e 's@// Page crossed or not mapped@// Unaligned or not mapped@' \
                -e 's/readb(a + 1)/readb((a + 1) \& 0xffffu)/' \
                -e 's/writeb(a + 1, /writeb((a + 1) \& 0xffffu, /' "$source" > "$destination.tmp"
            ;;
        gnuboy.c)
            # An LCD-off transition can hold LY at zero inside the frame loop.
            sed -e 's/while (R_LY <= 144) {/for (int lines = 160; R_LY <= 144 \&\& (R_LCDC \& 0x80) \&\& lines > 0; --lines) {/' \
                -e '/\/\* When using GB_PIXEL_PALETTED/i\    if (R_LY <= 144 || !(R_LCDC \& 0x80)) return;\n' \
                -e 's/while (R_LY > 0) {/for (int lines = 20; R_LY > 0 \&\& (R_LCDC \& 0x80) \&\& lines > 0; --lines) {/' \
                -e 's/header\[i\]\[0\] = \*(uint32_t \*)svars\[i\].key;/memcpy(\&header[i][0], svars[i].key, 4);/' \
                -e 's/header\[j\]\[0\] == \*(uint32_t \*)svars\[i\].key/memcmp(\&header[j][0], svars[i].key, 4) == 0/' \
                -e 's/if (fwrite(blocks\[i\].ptr, 4096, blocks\[i\].len, fp) < 1)/if (fwrite(blocks[i].ptr, 4096, blocks[i].len, fp) != blocks[i].len)/' \
                -e 's/if (fread(blocks\[i\].ptr, 4096, blocks\[i\].len, fp) < 1)/if (fread(blocks[i].ptr, 4096, blocks[i].len, fp) != blocks[i].len)/' \
                "$source" > "$destination.tmp"
            ;;
        *)
            cp "$source" "$destination.tmp"
            ;;
    esac
    if cmp -s "$destination.tmp" "$destination"; then
        rm "$destination.tmp"
    else
        mv "$destination.tmp" "$destination"
    fi
done
snapshot=$tinyusb/lib/retro-go/retro-core/components/snes9x/src/snapshot.c
sed -e 's/fread(IAPU.RAM, 0x10000/fread(IAPU_RAM, 0x10000/' \
    -e '/printf("Loaded chunks = %d\\n", chunks);/a\   if (chunks != 12) goto fail;' \
    -e 's/IAPU.PC = IAPU.PC - IAPU.RAM + IAPU_RAM;/IAPU.PC = IAPU_RAM + IAPU.Registers.PC;/' \
    -e 's/IAPU.DirectPage = IAPU.DirectPage - IAPU.RAM + IAPU_RAM;/IAPU.DirectPage = IAPU_RAM + ((IAPU.Registers.P \& DirectPageFlag) ? 0x100 : 0);/' \
    -e 's/IAPU.WaitAddress1 = IAPU.WaitAddress1 - IAPU.RAM + IAPU_RAM;/IAPU.WaitAddress1 = NULL;/' \
    -e 's/IAPU.WaitAddress2 = IAPU.WaitAddress2 - IAPU.RAM + IAPU_RAM;/IAPU.WaitAddress2 = NULL;/' \
    -e '/S9xFixSoundAfterSnapshotLoad();/a\   for (unsigned i = 0; i < NUM_CHANNELS; ++i) SoundData.channels[i].block = SoundData.channels[i].decoded;\n   CPU.WaitAddress = NULL;\n   CPU.PCAtOpcodeStart = NULL;' \
    "$snapshot" > "$stage/snes_snapshot.c.tmp"
if cmp -s "$stage/snes_snapshot.c.tmp" "$stage/snes_snapshot.c"; then
    rm "$stage/snes_snapshot.c.tmp"
else
    mv "$stage/snes_snapshot.c.tmp" "$stage/snes_snapshot.c"
fi
nes_state=$tinyusb/lib/retro-go/retro-core/components/nofrendo/nes/state.c
# ARM926 cannot safely do unaligned 16/32-bit loads from byte buffers.
sed -e 's/uint8 buffer\[600\];/uint8 buffer[600] __attribute__((aligned(4)));/' \
    -e 's/swap32(\*((uint32\*)\&buffer\[4\]))/(((uint32)buffer[4] << 24) | ((uint32)buffer[5] << 16) | ((uint32)buffer[6] << 8) | buffer[7])/' \
    -e 's/swap32(\*((uint32\*)\&buffer\[8\]))/(((uint32)buffer[8] << 24) | ((uint32)buffer[9] << 16) | ((uint32)buffer[10] << 8) | buffer[11])/' \
    -e 's/swap16(\*((uint16\*)\&buffer\[0x5\]))/(((uint16)buffer[0x5] << 8) | buffer[0x6])/' \
    -e 's/swap16(\*((uint16\*)\&buffer\[0x4\]))/(((uint16)buffer[0x4] << 8) | buffer[0x5])/' \
    -e 's/swap16(((uint16\*)buffer)\[i\])/(((uint16)buffer[(i) * 2] << 8) | buffer[(i) * 2 + 1])/' \
    -e 's/swap16(((uint16\*)buffer)\[4 + i\])/(((uint16)buffer[8 + (i) * 2] << 8) | buffer[8 + (i) * 2 + 1])/' \
    -e '/MESSAGE_INFO("state_load: Game restored\\n");/i\   machine->cpu->int_pending = false;\n   machine->cpu->jammed = false;\n   machine->cpu->burn_cycles = 0;' \
    "$nes_state" > "$stage/nes_state.c.tmp"
if cmp -s "$stage/nes_state.c.tmp" "$stage/nes_state.c"; then
    rm "$stage/nes_state.c.tmp"
else
    mv "$stage/nes_state.c.tmp" "$stage/nes_state.c"
fi
make -C "$stage" -j "${JOBS:-4}"
cp "$stage/_build/f1c100s/model-s-probe.bin" build/
cp "$stage/_build/f1c100s/model-s-probe.elf" build/
