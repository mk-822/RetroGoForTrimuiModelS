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
genplusgx_commit=51348f65738b0c75f4b8b4488fbc67645e3769af
dr_libs_commit=dfbebc36e7a17a0f9511798c1bd77d96f0e74413
nezplay_commit=f9ce17387220612898870e6b4eb9777a2b0e73ea
sexypsf_commit=bb00cdab16d0089755b813b6332af683bb74e8f7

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
fetch_dependency "$tinyusb/lib/genplusgx" https://github.com/libretro/Genesis-Plus-GX.git "$genplusgx_commit"
fetch_dependency "$tinyusb/lib/dr_libs" https://github.com/mackron/dr_libs.git "$dr_libs_commit"
fetch_dependency "$tinyusb/lib/nezplay" https://github.com/BouKiCHi/nezplay.git "$nezplay_commit"
fetch_dependency "$tinyusb/lib/sexypsf" https://github.com/CoreDumpling/sexypsf.git "$sexypsf_commit"

stage=$tinyusb/examples/model-s-probe
mkdir -p "$stage/mappers" "$stage/gnuboy" "$stage/gpgx" build
for source in probe/*; do
    [ -f "$source" ] || continue
    destination=$stage/${source##*/}
    if ! cmp -s "$source" "$destination"; then
        cp "$source" "$destination"
    fi
done
# ARM926 cannot load halfwords at odd addresses. Fetch the two bytes
# independently, including operands that cross an 8 KiB mapper boundary.
python3 - "$tinyusb/lib/retro-go/retro-core/components/pce-go" "$stage/pce-go" <<'PY'
from pathlib import Path
import sys
source, dest = map(Path, sys.argv[1:])
dest.mkdir(exist_ok=True)
for item in source.glob('*.[ch]'):
    data = item.read_text()
    if item.name == 'pce.h':
        old = 'return (*((uint16_t*)(PageR[addr >> 13] + (addr))));'
        assert old in data
        data = data.replace(old, 'uint16_t lo = pce_read8(addr); return lo | (pce_read8((uint16_t)(addr + 1)) << 8);')
        data = data.replace('*((uint16_t*)(PageW[addr >> 13] + (addr))) = word;',
                            'pce_write8(addr, word); pce_write8((uint16_t)(addr + 1), word >> 8);')
    target = dest / item.name
    if not target.exists() or target.read_text() != data:
        target.write_text(data)
PY
for source in probe/gpgx/*; do
    [ -f "$source" ] || continue
    destination=$stage/gpgx/${source##*/}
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
# Also save/restore scanline, cycles, and full PPU latch/scroll state (fixes MMC3/Wario's Woods NMI misfire and field corruption on resume).
python3 - "$nes_state" "$stage/nes_state.c.tmp" <<'PY'
import sys

src_path, dst_path = sys.argv[1], sys.argv[2]
with open(src_path, "r", encoding="utf-8") as f:
    text = f.read()

def replace_all(s, old, new):
    if old not in s:
        raise SystemExit(f"nes_state patch target not found: {old[:80]!r}")
    return s.replace(old, new)

text = replace_all(text, "uint8 buffer[600];", "uint8 buffer[600] __attribute__((aligned(4)));")
text = replace_all(text, "swap32(*((uint32*)&buffer[4]))", "(((uint32)buffer[4] << 24) | ((uint32)buffer[5] << 16) | ((uint32)buffer[6] << 8) | buffer[7])")
text = replace_all(text, "swap32(*((uint32*)&buffer[8]))", "(((uint32)buffer[8] << 24) | ((uint32)buffer[9] << 16) | ((uint32)buffer[10] << 8) | buffer[11])")
text = replace_all(text, "swap16(*((uint16*)&buffer[0x5]))", "(((uint16)buffer[0x5] << 8) | buffer[0x6])")
text = replace_all(text, "swap16(*((uint16*)&buffer[0x4]))", "(((uint16)buffer[0x4] << 8) | buffer[0x5])")
text = replace_all(text, "swap16(((uint16*)buffer)[i])", "(((uint16)buffer[(i) * 2] << 8) | buffer[(i) * 2 + 1])")
text = replace_all(text, "swap16(((uint16*)buffer)[4 + i])", "(((uint16)buffer[8 + (i) * 2] << 8) | buffer[8 + (i) * 2 + 1])")

# Save extended PPU/timing state block (EXT1, 24 bytes) before updating block count.
save_ext = """   /* Save extended PPU/timing state so resume never misfires VBlank NMI or corrupts scroll */
   {
      uint32 ext[6];
      ext[0] = (uint32)machine->scanline;
      ext[1] = (uint32)machine->cycles;
      ext[2] = (uint32)machine->ppu->vaddr;
      ext[3] = (uint32)machine->ppu->vaddr_latch;
      ext[4] = ((uint32)machine->ppu->flipflop) |
               ((uint32)machine->ppu->vdata_latch << 8) |
               ((uint32)machine->ppu->latch << 16) |
               ((uint32)machine->ppu->stat << 24);
      ext[5] = ((uint32)machine->ppu->nametab_base) |
               ((uint32)(machine->ppu->strikeflag ? 1u : 0u) << 8) |
               ((uint32)machine->ppu->tile_xofs << 16);
      _fwrite("EXT1\\x00\\x00\\x00\\x01\\x00\\x00\\x00\\x18", 12);
      _fwrite(ext, sizeof(ext));
      numberOfBlocks++;
   }

   // Update number of blocks"""
text = replace_all(text, "   // Update number of blocks", save_ext)

# Load EXT1 block and always reset scanline/cycles/CPU pending flags even for older states.
load_ext = """      else if (memcmp(buffer, "EXT1", 4) == 0 && blockLength == 24)
      {
         uint32 ext[6];
         _fread(ext, sizeof(ext));
         machine->scanline = (int)ext[0];
         machine->cycles = (int)ext[1];
         machine->ppu->vaddr = (int)ext[2];
         machine->ppu->vaddr_latch = (int)ext[3];
         machine->ppu->flipflop = (uint8)(ext[4] & 0xFFu);
         machine->ppu->vdata_latch = (uint8)((ext[4] >> 8) & 0xFFu);
         machine->ppu->latch = (uint8)((ext[4] >> 16) & 0xFFu);
         machine->ppu->stat = (uint8)((ext[4] >> 24) & 0xFFu);
         machine->ppu->nametab_base = (uint8)(ext[5] & 0xFFu);
         machine->ppu->strikeflag = ((ext[5] >> 8) & 0xFFu) != 0;
         machine->ppu->tile_xofs = (uint8)((ext[5] >> 16) & 0xFFu);
      }

      else if (memcmp(buffer, "INFO", 4) == 0)"""
text = replace_all(text, '      else if (memcmp(buffer, "INFO", 4) == 0)', load_ext)

# Default scanline=0 before loading blocks (nes_reset sets scanline=241 which misfires NMI on resume).
text = replace_all(
    text,
    '   MESSAGE_INFO("state_load: file \'%s\' opened, blocks=%u.\\n", fn, numberOfBlocks);',
    '   MESSAGE_INFO("state_load: file \'%s\' opened, blocks=%u.\\n", fn, numberOfBlocks);\n   machine->scanline = 0;\n   machine->cycles = 0;',
)

text = replace_all(
    text,
    '   MESSAGE_INFO("state_load: Game restored\\n");',
    '   machine->cpu->int_pending = false;\n   machine->cpu->jammed = false;\n   machine->cpu->burn_cycles = 0;\n   MESSAGE_INFO("state_load: Game restored\\n");',
)

with open(dst_path, "w", encoding="utf-8", newline="\n") as f:
    f.write(text)
PY
if cmp -s "$stage/nes_state.c.tmp" "$stage/nes_state.c"; then
    rm "$stage/nes_state.c.tmp"
else
    mv "$stage/nes_state.c.tmp" "$stage/nes_state.c"
fi
sa1_src=$tinyusb/lib/snes9x2005/source/sa1.c
# Fix SA-1 BW-RAM bank mask (0x1f instead of 7) and 2 KiB I-RAM DMA mask (0x7ff instead of 0x3ff, no zeroing len on exact 0x800).
sed -e 's/Memory\.BWRAM = Memory\.SRAM + (byte & 7) \* 0x2000;/Memory.BWRAM = Memory.SRAM + (((uint32_t)(byte \& 0x1fu) * 0x2000u) \& 0x1ffffu);/' \
    -e 's/SA1\.BWRAM = Memory\.SRAM + (val & 7) \* 0x2000;/SA1.BWRAM = Memory.SRAM + (((uint32_t)(val \& 0x1fu) * 0x2000u) \& 0x1ffffu);/' \
    -e 's/Memory\.BWRAM = Memory\.SRAM + (Memory\.FillRAM \[0x2224\] & 7) \* 0x2000;/Memory.BWRAM = Memory.SRAM + (((uint32_t)(Memory.FillRAM[0x2224] \& 0x1fu) * 0x2000u) \& 0x1ffffu);/' \
    -e 's/SA1\.sum = (remainder << 16) | quotient;/SA1.sum = ((uint32_t)remainder << 16) | (uint16_t)quotient;/' \
    -e 's/src &= Memory\.SRAMMask;/src \&= 0x1ffffu;/' \
    -e 's/dst &= Memory\.SRAMMask;/dst \&= 0x1ffffu;/' \
    -e 's/src &= 0x3ff;/src \&= 0x7ff;/' \
    -e 's/dst &= 0x3ff;/dst \&= 0x7ff;/' \
    -e 's/len &= 0x3ff;/if (len > 0x800u) len = 0x800u;/' \
    -e 's/len &= Memory\.SRAMMask;/if (len > 0x20000u) len = 0x20000u;/' \
    "$sa1_src" > "$stage/snes_sa1.c.tmp"
if cmp -s "$stage/snes_sa1.c.tmp" "$stage/snes_sa1.c"; then
    rm "$stage/snes_sa1.c.tmp"
else
    mv "$stage/snes_sa1.c.tmp" "$stage/snes_sa1.c"
fi
# ARM926EJ-S cannot perform unaligned 16/32-bit loads/stores (BLARGG_NONPORTABLE breaks SPC700).
sed -e 's/#define BLARGG_NONPORTABLE 1/#define BLARGG_NONPORTABLE 0/' \
    "$tinyusb/lib/snes9x2005/source/blargg_endian.h" > "$stage/blargg_endian_safe.h.tmp"
if cmp -s "$stage/blargg_endian_safe.h.tmp" "$stage/blargg_endian_safe.h"; then
    rm "$stage/blargg_endian_safe.h.tmp"
else
    mv "$stage/blargg_endian_safe.h.tmp" "$stage/blargg_endian_safe.h"
fi
python3 - "$tinyusb/lib/snes9x2005/source/apu_blargg.c" "$stage/snes_apu_blargg.c.tmp" <<'PY'
import sys

src_path, dst_path = sys.argv[1], sys.argv[2]
with open(src_path, "r", encoding="utf-8") as f:
    text = f.read()

def replace_once(s, old, new):
    if old not in s:
        raise SystemExit(f"patch target not found: {old[:80]!r}")
    return s.replace(old, new, 1)

text = replace_once(text, '"blargg_endian.h"', '"blargg_endian_safe.h"')

# Fast exact READ_COUNTER without software division (ARM926 has no hardware divider).
old_counter = """#define READ_COUNTER(rate) (((uint32_t) dsp_m.counter + counter_offsets [rate]) % counter_rates [rate])"""
new_counter = """static uint32_t const counter_inv [32] =
{
   139806u,
   2097152u, 2796203u,
   3355444u, 4194304u, 5592406u,
   6710887u, 8388608u, 11184811u,
   13421773u, 16777216u, 22369622u,
   26843546u, 33554432u, 44739243u,
   53687092u, 67108864u, 89478486u,
   107374183u, 134217728u, 178956971u,
   214748365u, 268435456u, 357913942u,
   429496730u, 536870912u, 715827883u,
   858993460u, 1073741824u, 1431655766u,
   2147483648u, 0u
};

static INLINE uint32_t dsp_read_counter_nz(uint32_t rate)
{
   if (rate == 31u) return 0u;
   if (rate == 0u) return 1u;
   uint32_t x = (uint32_t)dsp_m.counter + counter_offsets[rate];
   uint32_t d = counter_rates[rate];
   uint32_t q = (uint32_t)(((uint64_t)x * (uint64_t)counter_inv[rate]) >> 32);
   return x - q * d;
}

#define READ_COUNTER(rate) dsp_read_counter_nz((uint32_t)(rate))

/* 0 = Fast (16k mono, linear, no echo), 1 = Accurate (16k mono, gauss+echo), 2 = Accurate (32k mono, gauss+echo) */
int snes_dsp_mode = 0;"""
text = replace_once(text, old_counter, new_counter)

# Accurate mode: skip interpolation when voice envelope is zero.
old_v3c_interp = """   output = dsp_interpolate( v );

   /* Noise */
   if ( dsp_m.t_non & v->vbit )
      output = (int16_t) (dsp_m.noise * 2);

   /* Apply envelope */
   dsp_m.t_output = (output * v->env) >> 11 & ~1;"""
new_v3c_interp = """   if ( v->env )
   {
      if ( dsp_m.t_non & v->vbit )
         output = (int16_t) (dsp_m.noise * 2);
      else
         output = dsp_interpolate( v );
      dsp_m.t_output = (output * v->env) >> 11 & ~1;
   }
   else
   {
      dsp_m.t_output = 0;
   }"""
text = replace_once(text, old_v3c_interp, new_v3c_interp)

# Accurate mode: skip voice output multiply/clamp when sample is zero.
old_vout = """static INLINE void dsp_voice_output( dsp_voice_t const* v, int32_t ch )
{
   int32_t amp;"""
new_vout = """static INLINE void dsp_voice_output( dsp_voice_t const* v, int32_t ch )
{
   int32_t amp;
   if ( dsp_m.t_output == 0 ) return;"""
text = replace_once(text, old_vout, new_vout)

# Fast 16 kHz mono DSP path (64 clocks = 2 output samples per iteration) when snes_fast_dsp != 0.
old_dsp_run = """static void dsp_run( int32_t clocks_remain )
{
   int32_t phase;
   if (Settings.HardDisableAudio)
\t   return;
   phase = dsp_m.phase;
   dsp_m.phase = (phase + clocks_remain) & 31;"""

new_dsp_run = """/* The echo address generator runs even when FLG disables writes.
   Advance once per native stereo sample, including both halves of a pair.
   A new ESA or an EDL wrap can make the second address non-contiguous. */
static INLINE uint32_t mono_echo_address(void)
{
   uint32_t address = (dsp_m.t_esa * 0x100u + dsp_m.echo_offset) & 0xffffu;
   dsp_m.t_esa = dsp_m.regs[R_ESA];
   if (!dsp_m.echo_offset)
      dsp_m.echo_length = (dsp_m.regs[R_EDL] & 15) * 0x800;
   dsp_m.echo_offset += 4;
   if (dsp_m.echo_offset >= dsp_m.echo_length)
      dsp_m.echo_offset = 0;
   return address;
}

static INLINE int32_t dsp_echo_mono_step(int32_t echo_m, int32_t step_bytes, int active)
{
   int32_t echo_in = 0;
   uint32_t ptr = mono_echo_address();
   uint32_t ptr2 = step_bytes == 8 ? mono_echo_address() : ptr;
   int32_t s;
   if (!active) return 0;

   if (++dsp_m.echo_hist_pos >= &dsp_m.echo_hist[ECHO_HIST_SIZE])
      dsp_m.echo_hist_pos = dsp_m.echo_hist;

   if (ptr >= 0xffc0u && dsp_m.rom_enabled)
      s = (GET_LE16SA(&dsp_m.hi_ram[ptr - 0xffc0u]) + GET_LE16SA(&dsp_m.hi_ram[ptr + 2u - 0xffc0u])) >> 2;
   else
      s = (GET_LE16SA(&dsp_m.ram[ptr]) + GET_LE16SA(&dsp_m.ram[(ptr + 2u) & 0xFFFFu])) >> 2;

   dsp_m.echo_hist_pos[0][0] = dsp_m.echo_hist_pos[8][0] = s;

   echo_in  = (dsp_m.echo_hist_pos[1][0] * (int8_t)dsp_m.regs[R_FIR + 0x00]) >> 6;
   echo_in += (dsp_m.echo_hist_pos[2][0] * (int8_t)dsp_m.regs[R_FIR + 0x10]) >> 6;
   echo_in += (dsp_m.echo_hist_pos[3][0] * (int8_t)dsp_m.regs[R_FIR + 0x20]) >> 6;
   echo_in += (dsp_m.echo_hist_pos[4][0] * (int8_t)dsp_m.regs[R_FIR + 0x30]) >> 6;
   echo_in += (dsp_m.echo_hist_pos[5][0] * (int8_t)dsp_m.regs[R_FIR + 0x40]) >> 6;
   echo_in += (dsp_m.echo_hist_pos[6][0] * (int8_t)dsp_m.regs[R_FIR + 0x50]) >> 6;
   echo_in += (dsp_m.echo_hist_pos[7][0] * (int8_t)dsp_m.regs[R_FIR + 0x60]) >> 6;
   echo_in  = (int16_t)echo_in;
   echo_in += (int16_t)((dsp_m.echo_hist_pos[8][0] * (int8_t)dsp_m.regs[R_FIR + 0x70]) >> 6);
   CLAMP16(echo_in);
   echo_in &= ~1;

   {
      int32_t fb = echo_m + (int16_t)((echo_in * (int8_t)dsp_m.regs[R_EFB]) >> 7);
      CLAMP16(fb);
      fb &= ~1;
      if (!(dsp_m.regs[R_FLG] & 0x20))
      {
         SET_LE16A(&dsp_m.ram[ptr], fb);
         SET_LE16A(&dsp_m.ram[(ptr + 2u) & 0xFFFFu], fb);
         if (ptr >= 0xffc0u)
         {
            SET_LE16A(&dsp_m.hi_ram[ptr - 0xffc0u], fb);
            SET_LE16A(&dsp_m.hi_ram[ptr + 2u - 0xffc0u], fb);
            if (dsp_m.rom_enabled)
            {
               SET_LE16A(&dsp_m.ram[ptr], GET_LE16A(&dsp_m.rom[ptr - 0xffc0u]));
               SET_LE16A(&dsp_m.ram[(ptr + 2u) & 0xFFFFu], GET_LE16A(&dsp_m.rom[ptr + 2u - 0xffc0u]));
            }
         }
         if (step_bytes == 8)
         {
            SET_LE16A(&dsp_m.ram[ptr2], fb);
            SET_LE16A(&dsp_m.ram[(ptr2 + 2u) & 0xFFFFu], fb);
            if (ptr2 >= 0xffc0u)
            {
               SET_LE16A(&dsp_m.hi_ram[ptr2 - 0xffc0u], fb);
               SET_LE16A(&dsp_m.hi_ram[ptr2 + 2u - 0xffc0u], fb);
               if (dsp_m.rom_enabled)
               {
                  SET_LE16A(&dsp_m.ram[ptr2], GET_LE16A(&dsp_m.rom[ptr2 - 0xffc0u]));
                  SET_LE16A(&dsp_m.ram[(ptr2 + 2u) & 0xFFFFu], GET_LE16A(&dsp_m.rom[ptr2 + 2u - 0xffc0u]));
               }
            }
         }
      }
   }

   return echo_in;
}

static void dsp_run_mono_16k_pair(int use_accurate)
{
   int32_t main_m = 0;
   int32_t echo_m = 0;
   int32_t prev_out = 0;
   int32_t i;
   int16_t *out;
   int echo_active = use_accurate && ((dsp_m.regs[R_EVOLL] | dsp_m.regs[R_EVOLR]) != 0 || !(dsp_m.regs[R_FLG] & 0x20));

   dsp_m.t_pmon = dsp_m.regs[R_PMON] & 0xFE;
   dsp_m.t_non  = dsp_m.regs[R_NON];
   dsp_m.t_eon  = dsp_m.regs[R_EON];
   dsp_m.t_dir  = dsp_m.regs[R_DIR];
   dsp_m.kon    = dsp_m.new_kon;
   dsp_m.new_kon = 0;
   dsp_m.t_koff = dsp_m.regs[R_KOFF];

   RUN_COUNTERS();
   if ( !READ_COUNTER( dsp_m.regs[R_FLG] & 0x1F ) )
   {
      int32_t feedback = (dsp_m.noise << 13) ^ (dsp_m.noise << 14);
      dsp_m.noise = (feedback & 0x4000) ^ (dsp_m.noise >> 1);
   }

   for ( i = 0; i < VOICE_COUNT; ++i )
   {
      dsp_voice_t *v = &dsp_m.voices[i];
      uint8_t *vr = v->regs;
      int32_t vbit = v->vbit;

      if ( dsp_m.t_koff & vbit )
         v->env_mode = ENV_RELEASE;

      if ( dsp_m.kon & vbit )
      {
         v->kon_delay = 5;
         v->env_mode  = ENV_ATTACK;
      }

      if ( v->kon_delay )
      {
         if ( v->kon_delay == 5 )
         {
            uint32_t dir_addr = (uint32_t)dsp_m.t_dir * 0x100u + (uint32_t)vr[V_SRCN] * 4u;
            v->brr_addr   = GET_LE16( &dsp_m.ram[dir_addr & 0xFFFFu] );
            v->brr_offset = 1;
            v->buf_pos    = 0;
            dsp_m.regs[R_ENDX] &= ~vbit;
         }
         v->env        = 0;
         v->hidden_env = 0;
         v->interp_pos = 0;
         if ( v->kon_delay <= 2 )
         {
            v->kon_delay = 0;
            dsp_m.t_brr_header = dsp_m.ram[v->brr_addr];
            dsp_m.t_brr_byte   = dsp_m.ram[(v->brr_addr + v->brr_offset) & 0xFFFF];
            dsp_decode_brr( v );
            if ( (v->brr_offset += 2) >= BRR_BLOCK_SIZE )
               v->brr_offset = 1;
         }
         else
         {
            v->kon_delay -= 2;
         }
         vr[V_OUTX] = 0;
         vr[V_ENVX] = 0;
         prev_out   = 0;
         continue;
      }

      if ( v->env == 0 && v->env_mode == ENV_RELEASE )
      {
         vr[V_OUTX] = 0;
         vr[V_ENVX] = 0;
         prev_out   = 0;
         continue;
      }

      {
         int32_t pitch = vr[V_PITCHL] | ((vr[V_PITCHH] & 0x3F) << 8);
         int32_t output, vout, step;

         if ( dsp_m.t_pmon & vbit )
            pitch += ((prev_out >> 5) * pitch) >> 10;

         if ( v->env )
         {
            if ( dsp_m.t_non & vbit )
            {
               output = (int16_t)(dsp_m.noise * 2);
            }
            else if ( use_accurate )
            {
               output = dsp_interpolate( v );
            }
            else
            {
               int32_t *in = &v->buf[(v->interp_pos >> 12) + v->buf_pos];
               int32_t frac = (v->interp_pos >> 4) & 0xFF;
               output = in[1] + (((in[2] - in[1]) * frac) >> 8);
            }
            vout = (output * v->env) >> 11 & ~1;
            prev_out = vout;
            {
               int32_t vol = (int8_t)vr[V_VOLL] + (int8_t)vr[V_VOLR];
               int32_t amp = (vout * vol) >> 8;
               main_m += amp;
               if ( echo_active && (dsp_m.t_eon & vbit) )
                  echo_m += amp;
            }
         }
         else
         {
            vout = 0;
            prev_out = 0;
         }

         vr[V_OUTX] = (uint8_t)(vout >> 8);
         vr[V_ENVX] = (uint8_t)(v->env >> 4);

         step = pitch << 1;
         if ( step > 0x7FFF ) step = 0x7FFF;
         v->interp_pos += step;
         while ( v->interp_pos >= 0x4000 )
         {
            v->interp_pos -= 0x4000;
            dsp_m.t_brr_header = dsp_m.ram[v->brr_addr];
            dsp_m.t_brr_byte   = dsp_m.ram[(v->brr_addr + v->brr_offset) & 0xFFFF];
            dsp_decode_brr( v );
            if ( (v->brr_offset += 2) >= BRR_BLOCK_SIZE )
            {
               v->brr_addr = (v->brr_addr + BRR_BLOCK_SIZE) & 0xFFFF;
               if ( dsp_m.t_brr_header & 1 )
               {
                  uint32_t dir_addr = (uint32_t)dsp_m.t_dir * 0x100u + (uint32_t)vr[V_SRCN] * 4u + 2u;
                  v->brr_addr = GET_LE16( &dsp_m.ram[dir_addr & 0xFFFFu] );
                  dsp_m.regs[R_ENDX] |= vbit;
                  if ( !(dsp_m.t_brr_header & 2) )
                  {
                     v->env_mode = ENV_RELEASE;
                     v->env = 0;
                     v->brr_offset = 1;
                     break;
                  }
               }
               v->brr_offset = 1;
            }
         }

         if ( dsp_m.regs[R_FLG] & 0x80 )
         {
            v->env_mode = ENV_RELEASE;
            v->env = 0;
         }
         else if ( v->env_mode == ENV_RELEASE )
         {
            int32_t env = v->env - 16;
            v->env = env < 0 ? 0 : env;
         }
         else
         {
            dsp_m.t_adsr0 = vr[V_ADSR0];
            dsp_run_envelope( v );
         }
      }
   }

   RUN_COUNTERS();
   if ( !READ_COUNTER( dsp_m.regs[R_FLG] & 0x1F ) )
   {
      int32_t feedback = (dsp_m.noise << 13) ^ (dsp_m.noise << 14);
      dsp_m.noise = (feedback & 0x4000) ^ (dsp_m.noise >> 1);
   }
   for ( i = 0; i < VOICE_COUNT; ++i )
   {
      dsp_voice_t *v = &dsp_m.voices[i];
      if ( !v->kon_delay && v->env_mode != ENV_RELEASE )
      {
         dsp_m.t_adsr0 = v->regs[V_ADSR0];
         dsp_run_envelope( v );
      }
   }

   CLAMP16( main_m );
   {
      int32_t mvol = (int8_t)dsp_m.regs[R_MVOLL] + (int8_t)dsp_m.regs[R_MVOLR];
      int32_t sample = (main_m * mvol) >> 8;
      {
         int32_t evol = (int8_t)dsp_m.regs[R_EVOLL] + (int8_t)dsp_m.regs[R_EVOLR];
         int32_t echo_in;
         CLAMP16( echo_m );
         echo_in = dsp_echo_mono_step( echo_m, 8, echo_active );
         sample += (echo_in * evol) >> 8;
      }
      CLAMP16( sample );
      if ( dsp_m.regs[R_FLG] & 0x40 )
         sample = 0;
      out = dsp_m.out;
      WRITE_SAMPLES( sample, sample, out );
      WRITE_SAMPLES( sample, sample, out );
      dsp_m.out = out;
   }
}

static void dsp_run_mono_32k_sample(void)
{
   int32_t main_m = 0;
   int32_t echo_m = 0;
   int32_t prev_out = 0;
   int32_t i;
   int16_t *out;
   int echo_active = ((dsp_m.regs[R_EVOLL] | dsp_m.regs[R_EVOLR]) != 0 || !(dsp_m.regs[R_FLG] & 0x20));

   dsp_m.t_pmon = dsp_m.regs[R_PMON] & 0xFE;
   dsp_m.t_non  = dsp_m.regs[R_NON];
   dsp_m.t_eon  = dsp_m.regs[R_EON];
   dsp_m.t_dir  = dsp_m.regs[R_DIR];
   if ( (dsp_m.every_other_sample ^= 1) != 0 )
   {
      dsp_m.new_kon &= ~dsp_m.kon;
      dsp_m.kon    = dsp_m.new_kon;
      dsp_m.t_koff = dsp_m.regs[R_KOFF];
   }

   RUN_COUNTERS();
   if ( !READ_COUNTER( dsp_m.regs[R_FLG] & 0x1F ) )
   {
      int32_t feedback = (dsp_m.noise << 13) ^ (dsp_m.noise << 14);
      dsp_m.noise = (feedback & 0x4000) ^ (dsp_m.noise >> 1);
   }

   for ( i = 0; i < VOICE_COUNT; ++i )
   {
      dsp_voice_t *v = &dsp_m.voices[i];
      uint8_t *vr = v->regs;
      int32_t vbit = v->vbit;

      if ( dsp_m.every_other_sample )
      {
         if ( dsp_m.t_koff & vbit )
            v->env_mode = ENV_RELEASE;
         if ( dsp_m.kon & vbit )
         {
            v->kon_delay = 5;
            v->env_mode  = ENV_ATTACK;
         }
      }

      if ( v->kon_delay )
      {
         if ( v->kon_delay == 5 )
         {
            uint32_t dir_addr = (uint32_t)dsp_m.t_dir * 0x100u + (uint32_t)vr[V_SRCN] * 4u;
            v->brr_addr   = GET_LE16( &dsp_m.ram[dir_addr & 0xFFFFu] );
            v->brr_offset = 1;
            v->buf_pos    = 0;
            dsp_m.regs[R_ENDX] &= ~vbit;
         }
         v->env        = 0;
         v->hidden_env = 0;
         v->interp_pos = 0;
         if ( --v->kon_delay & 3 )
         {
            dsp_m.t_brr_header = dsp_m.ram[v->brr_addr];
            dsp_m.t_brr_byte   = dsp_m.ram[(v->brr_addr + v->brr_offset) & 0xFFFF];
            dsp_decode_brr( v );
            if ( (v->brr_offset += 2) >= BRR_BLOCK_SIZE )
               v->brr_offset = 1;
         }
         vr[V_OUTX] = 0;
         vr[V_ENVX] = 0;
         prev_out   = 0;
         continue;
      }

      if ( v->env == 0 && v->env_mode == ENV_RELEASE )
      {
         vr[V_OUTX] = 0;
         vr[V_ENVX] = 0;
         prev_out   = 0;
         continue;
      }

      {
         int32_t pitch = vr[V_PITCHL] | ((vr[V_PITCHH] & 0x3F) << 8);
         int32_t output, vout;

         if ( dsp_m.t_pmon & vbit )
            pitch += ((prev_out >> 5) * pitch) >> 10;

         if ( v->env )
         {
            if ( dsp_m.t_non & vbit )
               output = (int16_t)(dsp_m.noise * 2);
            else
               output = dsp_interpolate( v );
            vout = (output * v->env) >> 11 & ~1;
            prev_out = vout;
            {
               int32_t vol = (int8_t)vr[V_VOLL] + (int8_t)vr[V_VOLR];
               int32_t amp = (vout * vol) >> 8;
               main_m += amp;
               if ( echo_active && (dsp_m.t_eon & vbit) )
                  echo_m += amp;
            }
         }
         else
         {
            vout = 0;
            prev_out = 0;
         }

         vr[V_OUTX] = (uint8_t)(vout >> 8);
         vr[V_ENVX] = (uint8_t)(v->env >> 4);

         v->interp_pos += pitch;
         if ( v->interp_pos > 0x7FFF ) v->interp_pos = 0x7FFF;
         if ( v->interp_pos >= 0x4000 )
         {
            v->interp_pos -= 0x4000;
            dsp_m.t_brr_header = dsp_m.ram[v->brr_addr];
            dsp_m.t_brr_byte   = dsp_m.ram[(v->brr_addr + v->brr_offset) & 0xFFFF];
            dsp_decode_brr( v );
            if ( (v->brr_offset += 2) >= BRR_BLOCK_SIZE )
            {
               v->brr_addr = (v->brr_addr + BRR_BLOCK_SIZE) & 0xFFFF;
               if ( dsp_m.t_brr_header & 1 )
               {
                  uint32_t dir_addr = (uint32_t)dsp_m.t_dir * 0x100u + (uint32_t)vr[V_SRCN] * 4u + 2u;
                  v->brr_addr = GET_LE16( &dsp_m.ram[dir_addr & 0xFFFFu] );
                  dsp_m.regs[R_ENDX] |= vbit;
                  if ( !(dsp_m.t_brr_header & 2) )
                  {
                     v->env_mode = ENV_RELEASE;
                     v->env = 0;
                  }
               }
               v->brr_offset = 1;
            }
         }

         if ( dsp_m.regs[R_FLG] & 0x80 )
         {
            v->env_mode = ENV_RELEASE;
            v->env = 0;
         }
         else if ( v->env_mode == ENV_RELEASE )
         {
            int32_t env = v->env - 8;
            v->env = env < 0 ? 0 : env;
         }
         else
         {
            dsp_m.t_adsr0 = vr[V_ADSR0];
            dsp_run_envelope( v );
         }
      }
   }

   CLAMP16( main_m );
   {
      int32_t mvol = (int8_t)dsp_m.regs[R_MVOLL] + (int8_t)dsp_m.regs[R_MVOLR];
      int32_t sample = (main_m * mvol) >> 8;
      {
         int32_t evol = (int8_t)dsp_m.regs[R_EVOLL] + (int8_t)dsp_m.regs[R_EVOLR];
         int32_t echo_in;
         CLAMP16( echo_m );
         echo_in = dsp_echo_mono_step( echo_m, 4, echo_active );
         sample += (echo_in * evol) >> 8;
      }
      CLAMP16( sample );
      if ( dsp_m.regs[R_FLG] & 0x40 )
         sample = 0;
      out = dsp_m.out;
      WRITE_SAMPLES( sample, sample, out );
      dsp_m.out = out;
   }
}

static void dsp_run_exact( int32_t clocks_remain );

static void dsp_run( int32_t clocks_remain )
{
   if (Settings.HardDisableAudio)
\t   return;
   if (snes_dsp_mode <= 1 && clocks_remain >= 64)
   {
      int use_acc = (snes_dsp_mode == 1);
      if (dsp_m.phase != 0)
      {
         int32_t align = 32 - dsp_m.phase;
         dsp_run_exact(align);
         clocks_remain -= align;
      }
      while (clocks_remain >= 64)
      {
         dsp_run_mono_16k_pair(use_acc);
         clocks_remain -= 64;
      }
      if (clocks_remain == 0)
         return;
   }
   else if (snes_dsp_mode == 2 && clocks_remain >= 32)
   {
      if (dsp_m.phase != 0)
      {
         int32_t align = 32 - dsp_m.phase;
         dsp_run_exact(align);
         clocks_remain -= align;
      }
      while (clocks_remain >= 32)
      {
         dsp_run_mono_32k_sample();
         clocks_remain -= 32;
      }
      if (clocks_remain == 0)
         return;
   }
   dsp_run_exact(clocks_remain);
}

static void dsp_run_exact( int32_t clocks_remain )
{
   int32_t phase;
   phase = dsp_m.phase;
   dsp_m.phase = (phase + clocks_remain) & 31;"""
text = replace_once(text, old_dsp_run, new_dsp_run)

text = replace_once(
    text,
    "static int32_t\t\treference_time;\nstatic uint32_t\t\tspc_remainder;",
    "static int32_t\t\treference_time;\nstatic uint32_t\t\tspc_remainder;\nstatic int32_t\t\tapu_pending_cycles = 0;",
)

text = replace_once(
    text,
    "void S9xFinalizeSamples(void)\n{\n",
    "static void apu_flush_pending(int32_t cur_cycles);\n\nvoid S9xFinalizeSamples(void)\n{\n   apu_flush_pending(CPU.Cycles);\n",
)

old_exec = """uint8_t S9xAPUReadPort (int32_t port)\t{ return ((uint8_t) spc_run_until_(S9X_APU_GET_CLOCK(CPU.Cycles))[port]); }

/* Emulated port write at specified time */

void S9xAPUWritePort (int32_t port, uint8_t byte)
{
   spc_run_until_( S9X_APU_GET_CLOCK(CPU.Cycles) ) [0x10 + port] = byte;
   m.ram.ram [0xF4 + port] = byte;
}

void S9xAPUSetReferenceTime (int32_t cpucycles)
{
   reference_time = cpucycles;
}

void S9xAPUExecute()
{
   /* Accumulate partial APU cycles */
   spc_end_frame(S9X_APU_GET_CLOCK(CPU.Cycles));

   spc_remainder = S9X_APU_GET_CLOCK_REMAINDER(CPU.Cycles);
   reference_time = CPU.Cycles;

   if (SPC_SAMPLE_COUNT() >= APU_MINIMUM_SAMPLE_BLOCK || !sound_in_sync)
      sa_callback();
}"""

new_exec = """static void apu_flush_pending(int32_t cur_cycles)
{
   int32_t total = apu_pending_cycles + (cur_cycles - reference_time);
   apu_pending_cycles = 0;
   reference_time = cur_cycles;
   if (total > 0)
   {
      uint32_t num = ratio_numerator * (uint32_t)total + spc_remainder;
      int32_t clk = (int32_t)(num / ratio_denominator);
      spc_remainder = num % ratio_denominator;
      if (clk > 0)
         spc_end_frame(clk);
   }
}

uint8_t S9xAPUReadPort (int32_t port)
{
   apu_flush_pending(CPU.Cycles);
   return ((uint8_t) spc_run_until_(0)[port]);
}

/* Emulated port write at specified time */

void S9xAPUWritePort (int32_t port, uint8_t byte)
{
   apu_flush_pending(CPU.Cycles);
   spc_run_until_(0)[0x10 + port] = byte;
   m.ram.ram [0xF4 + port] = byte;
}

void S9xAPUSetReferenceTime (int32_t cpucycles)
{
   reference_time = cpucycles;
}

void S9xAPUExecute()
{
   apu_pending_cycles += CPU.Cycles - reference_time;
   reference_time = CPU.Cycles;
   if (apu_pending_cycles >= (32 * 1364))
   {
      apu_flush_pending(CPU.Cycles);
      if (SPC_SAMPLE_COUNT() >= APU_MINIMUM_SAMPLE_BLOCK || !sound_in_sync)
         sa_callback();
   }
}"""

text = replace_once(text, old_exec, new_exec)

text = replace_once(
    text,
    "void S9xResetAPU()\n{\n   reference_time = 0;",
    "void S9xResetAPU()\n{\n   apu_pending_cycles = 0;\n   reference_time = 0;",
)
text = replace_once(
    text,
    "void S9xSoftResetAPU()\n{\n   reference_time = 0;",
    "void S9xSoftResetAPU()\n{\n   apu_pending_cycles = 0;\n   reference_time = 0;",
)
text = replace_once(
    text,
    "void S9xAPUSaveState (uint8_t *block)\n#endif\n{\n   uint8_t *ptr;",
    "void S9xAPUSaveState (uint8_t *block)\n#endif\n{\n   uint8_t *ptr;\n   apu_flush_pending(CPU.Cycles);",
)
text = replace_once(
    text,
    "   S9xResetAPU();\n\n   spc_copy_state(&ptr, to_apu_from_state);",
    "   S9xResetAPU();\n   apu_pending_cycles = 0;\n\n   spc_copy_state(&ptr, to_apu_from_state);",
)

spc_player_api = """
static int spc_saved_dsp_mode = -1;

bool S9xAPULoadSPC(const uint8_t *spc, size_t size)
{
   int32_t i;
   if (!spc || size < 0x10180u)
      return false;
   if (memcmp(spc, "SNES-SPC700 Sound File Data", 27) != 0)
      return false;

   if (spc_saved_dsp_mode < 0)
      spc_saved_dsp_mode = snes_dsp_mode;
   snes_dsp_mode = 3; // Full stereo 32 kHz Gaussian + Echo

   Settings.HardDisableAudio = false;
   apu_pending_cycles = 0;
   reference_time = 0;
   spc_remainder = 0;
   memset(&dsp_m, 0, sizeof(dsp_m));
   S9xInitAPU();
   spc_enable_rom(0);

   memcpy(m.ram.ram, spc + 0x100, 0x10000);
   if (size >= 0x10200u)
      memcpy(m.hi_ram, spc + 0x101C0, ROM_SIZE);
   else
      memcpy(m.hi_ram, m.ram.ram + ROM_ADDR, ROM_SIZE);

   memcpy(m.smp_regs[0], &m.ram.ram[0xF0], REG_COUNT);
   memcpy(m.smp_regs[1], m.smp_regs[0], REG_COUNT);
   m.smp_regs[1][R_TEST    ] = 0;
   m.smp_regs[1][R_CONTROL ] = 0;
   m.smp_regs[1][R_T0TARGET] = 0;
   m.smp_regs[1][R_T1TARGET] = 0;
   m.smp_regs[1][R_T2TARGET] = 0;
   m.smp_regs[0][R_TEST    ] = 0x0A;
   m.smp_regs[0][R_CONTROL ] &= 0x87;

   m.cpu_regs.pc  = (int32_t)(spc[0x25] | ((uint32_t)spc[0x26] << 8));
   m.cpu_regs.a   = spc[0x27];
   m.cpu_regs.x   = spc[0x28];
   m.cpu_regs.y   = spc[0x29];
   m.cpu_regs.psw = spc[0x2A];
   m.cpu_regs.sp  = spc[0x2B];

   m.spc_time     = 0;
   m.dsp_time     = CLOCKS_PER_SAMPLE + 1;
   m.extra_clocks = 0;
   m.tempo        = TEMPO_UNIT;
   spc_set_tempo(m.tempo);

   for (i = 0; i < TIMER_COUNT; i++)
   {
      Timer *t = &m.timers[i];
      t->next_time = 1;
      t->divider   = 0;
      t->period    = IF_0_THEN_256(m.smp_regs[0][R_T0TARGET + i]);
      t->enabled   = (m.smp_regs[0][R_CONTROL] >> i) & 1;
      t->counter   = m.smp_regs[1][R_T0OUT + i] & 0x0F;
   }
   spc_enable_rom(m.smp_regs[0][R_CONTROL] & 0x80);
   spc_reset_buffer();

   memcpy(dsp_m.regs, spc + 0x10100, REGISTER_COUNT);
   dsp_m.regs[R_ENDX] = 0;
   for (i = VOICE_COUNT; --i >= 0; )
   {
      dsp_voice_t *v = &dsp_m.voices[i];
      v->brr_offset = 1;
      v->vbit       = 1 << i;
      v->regs       = &dsp_m.regs[i * 0x10];
   }
   dsp_m.new_kon = dsp_m.regs[R_KON];
   dsp_m.t_dir   = dsp_m.regs[R_DIR];
   dsp_m.t_esa   = dsp_m.regs[R_ESA];
   dsp_soft_reset_common();
   dsp_m.regs[R_FLG] = spc[0x10100 + R_FLG] & ~0x80;
   return true;
}

void S9xAPUGenerateSPC(int16_t *stereo_out, unsigned frame_count)
{
   if (!stereo_out || !frame_count)
      return;
   spc_set_output(stereo_out, (int32_t)(frame_count * 2u));
   spc_end_frame((int32_t)(frame_count * CLOCKS_PER_SAMPLE));
   m.extra_clocks &= CLOCKS_PER_SAMPLE - 1;
}

void S9xAPUUnloadSPC(void)
{
   if (spc_saved_dsp_mode >= 0)
   {
      snes_dsp_mode = spc_saved_dsp_mode;
      spc_saved_dsp_mode = -1;
   }
   memset(&dsp_m, 0, sizeof(dsp_m));
   S9xDeinitAPU();
}
"""
end_idx = text.rfind("\n#endif")
if end_idx < 0:
    raise SystemExit("final #endif not found in snes_apu_blargg.c")
text = text[:end_idx] + spc_player_api + text[end_idx:]

with open(dst_path, "w", encoding="utf-8", newline="\n") as f:
    f.write(text)
PY
if cmp -s "$stage/snes_apu_blargg.c.tmp" "$stage/snes_apu_blargg.c"; then
    rm "$stage/snes_apu_blargg.c.tmp"
else
    mv "$stage/snes_apu_blargg.c.tmp" "$stage/snes_apu_blargg.c"
fi
# ARM926EJ-S cannot do unaligned 32-bit access on stack char extension[4] in loadrom.c.
sed -e 's/\*(uint32 \*)(extension) &= 0xdfdfdfdf;/extension[0] \&= 0xdf; extension[1] \&= 0xdf; extension[2] \&= 0xdf; extension[3] \&= 0xdf;/' \
    "$tinyusb/lib/genplusgx/core/loadrom.c" > "$stage/gpgx_loadrom.c.tmp"
if cmp -s "$stage/gpgx_loadrom.c.tmp" "$stage/gpgx_loadrom.c"; then
    rm "$stage/gpgx_loadrom.c.tmp"
else
    mv "$stage/gpgx_loadrom.c.tmp" "$stage/gpgx_loadrom.c"
fi
# Stage sexypsf with FatFs file I/O, miniz zlib inflate, and non-blocking chunk execution.
python3 - "$tinyusb/lib/sexypsf" "$stage/sexypsf" <<'PY'
from pathlib import Path
import sys

src, dst = map(Path, sys.argv[1:])
(dst / "spu").mkdir(parents=True, exist_ok=True)

def write_if_changed(path: Path, data: str):
    if not path.exists() or path.read_text(encoding="utf-8", errors="ignore") != data:
        path.write_text(data, encoding="utf-8", newline="\n")

for sub in ["", "spu"]:
    sdir = src / sub if sub else src
    ddir = dst / sub if sub else dst
    for item in sdir.glob("*.[ch]"):
        text = item.read_text(encoding="utf-8", errors="ignore")
        if sub == "" and item.name == "PsxCommon.h":
            text = text.replace("#include <zlib.h>", '#include "miniz.h"\n#define uncompress mz_uncompress\ntypedef mz_ulong uLongf;')
        elif sub == "" and item.name == "PsxMem.h":
            text = text.replace("#define __PSXMEMORY_H__", '#define __PSXMEMORY_H__\n#include "types.h"')
        elif sub == "" and item.name == "PsxMem.c":
            text = text.replace("(u32)&psxP", "(char *)&psxP").replace("(u32)&psxH", "(char *)&psxH").replace("(u32)&psxR", "(char *)&psxR")
            old_shut = """void psxMemShutdown() {
\tfree(psxM);
\tfree(psxP);
\tfree(psxH);
\tfree(psxR);
\tfree(psxMemLUT);
}"""
            new_shut = """void psxMemShutdown() {
\tif (psxM) { free(psxM); psxM = NULL; }
\tif (psxP) { free(psxP); psxP = NULL; }
\tif (psxH) { free(psxH); psxH = NULL; }
\tif (psxR) { free(psxR); psxR = NULL; }
\tif (psxMemLUT) { free(psxMemLUT); psxMemLUT = NULL; }
}"""
            assert old_shut in text, "PsxMemShutdown pattern not found"
            text = text.replace(old_shut, new_shut)
        elif sub == "" and item.name == "PsxInterpreter.c":
            chunk_fn = """
extern volatile int sexy_chunk_ready;
int sexy_run_chunk(void) {
\tsexy_chunk_ready = 0;
\tunsigned guard = 0;
\twhile (!sexy_chunk_ready && guard++ < 500000u) {
\t\tif (!CounterSPURun()) {
\t\t\treturn 0;
\t\t}
\t\tSPUendflush();
\t\texecI();
\t}
\treturn 1;
}
"""
            text = text + chunk_fn
        elif sub == "" and item.name == "Misc.c":
            fatfs_shim = """#include "ff.h"
typedef struct { FIL f; } PSF_FILE;
static PSF_FILE *psf_fopen(const char *path) {
    PSF_FILE *pf = (PSF_FILE *)malloc(sizeof(PSF_FILE));
    if (!pf) return NULL;
    if (f_open(&pf->f, path, FA_READ) != FR_OK) { free(pf); return NULL; }
    return pf;
}
static size_t psf_fread(void *buf, size_t sz, size_t cnt, PSF_FILE *pf) {
    UINT rd = 0;
    if (!pf || sz == 0 || cnt == 0) return 0;
    if (f_read(&pf->f, buf, (UINT)(sz * cnt), &rd) != FR_OK) return 0;
    return rd / sz;
}
static int psf_fseek(PSF_FILE *pf, long off, int whence) {
    if (!pf) return -1;
    FSIZE_t cur = (whence == SEEK_CUR) ? f_tell(&pf->f) : (whence == SEEK_END ? f_size(&pf->f) : 0);
    int64_t dst = (int64_t)cur + (int64_t)off;
    if (dst < 0) dst = 0;
    return f_lseek(&pf->f, (FSIZE_t)dst) == FR_OK ? 0 : -1;
}
static char *psf_fgets(char *buf, int maxn, PSF_FILE *pf) {
    if (!pf || maxn <= 1) return NULL;
    int i = 0;
    while (i + 1 < maxn) {
        char c = 0;
        UINT rd = 0;
        if (f_read(&pf->f, &c, 1, &rd) != FR_OK || rd == 0) break;
        buf[i++] = c;
        if (c == '\\n') break;
    }
    if (i == 0) return NULL;
    buf[i] = '\\0';
    return buf;
}
static void psf_fclose(PSF_FILE *pf) {
    if (pf) { f_close(&pf->f); free(pf); }
}
"""
            text = text.replace("FILE *fp;", "PSF_FILE *fp;")
            text = text.replace('fopen(path,"rb")', "psf_fopen(path)")
            text = text.replace("fread(", "psf_fread(")
            text = text.replace("fseek(", "psf_fseek(")
            text = text.replace("fgets(", "psf_fgets(")
            text = text.replace("fclose(", "psf_fclose(")
            text = text.replace('#include "driver.h"', '#include "driver.h"\n' + fatfs_shim)
            text = text.replace("outlen=1024*1024*2;", "outlen=1024*1024*2+0x800;")
            text = text.replace('if(memcmp(head,"PSF\\x01",4)) return(0);', 'if(memcmp(head,"PSF\\x01",4)) { psf_fclose(fp); return(0); }')
            text = text.replace("FreeTags(tmpi->tags);\n\t   free(tmpi);", "if(tmpi) { FreeTags(tmpi->tags); free(tmpi); }")
            text = text.replace('fprintf(stderr, "Unable to load psflib: %s\\n", tmpfn);', "(void)tmpfn;")
            text += "\nvoid sexy_shutdown(void) { psxShutdown(); }\n"
        write_if_changed(ddir / item.name, text)
PY
make -C "$stage" -j "${JOBS:-4}"
cp "$stage/_build/f1c100s/model-s-probe.bin" build/
cp "$stage/_build/f1c100s/model-s-probe.elf" build/
