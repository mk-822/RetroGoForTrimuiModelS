#!/bin/sh
set -eu
cd "$(dirname "$0")"

sh ./build-probe.sh
kit=.deps/tinyusb/hw/mcu/allwinner/f1c100s
fat=.deps/tinyusb/lib/fatfs/source
stage=build/sd-boot
mkdir -p "$stage"
sed -e 's/FF_USE_LFN 2/FF_USE_LFN 0/' -e 's/FF_FS_MINIMIZE 0/FF_FS_MINIMIZE 3/' \
    -e 's/FF_FS_READONLY 0/FF_FS_READONLY 1/' \
    probe/ffconf.h > "$stage/ffconf.h"

arm-none-eabi-gcc -mcpu=arm926ej-s -marm -Os -ffreestanding -ffunction-sections -fdata-sections \
    -D__ARM32_ARCH__=5 -D__ARM926EJS__ -DSD_BOOT_BUILD \
    -Iprobe -I"$fat" -I"$kit/include" -include "$stage/ffconf.h" \
    -T sd-boot/loader.ld -Wl,--gc-sections,--build-id=none -nostartfiles --specs=nano.specs --specs=nosys.specs \
    sd-boot/start.S sd-boot/loader.c probe/model_s_sd.c probe/fel.S \
    "$kit/machine/sys-clock.c" "$kit/machine/sys-dram.c" "$fat/ff.c" \
    -o "$stage/model-s-spl.elf"
arm-none-eabi-objcopy -O binary "$stage/model-s-spl.elf" "$stage/model-s-spl.bin"

python3 - "$stage" <<'PY'
import pathlib
import struct
import sys
import zlib

stage = pathlib.Path(sys.argv[1])
spl_path = stage / "model-s-spl.bin"
spl = bytearray(spl_path.read_bytes())
spl.extend(bytes(-len(spl) % 512))
if spl[4:12] != b"eGON.BT0" or len(spl) > 16 * 1024:
    raise SystemExit("Invalid Boot ROM loader")
struct.pack_into("<II", spl, 12, 0x5F0A6C39, len(spl))
checksum = sum(word for (word,) in struct.iter_unpack("<I", spl)) & 0xFFFFFFFF
struct.pack_into("<I", spl, 12, checksum)
spl_path.write_bytes(spl)

image = pathlib.Path("build/model-s-probe.bin").read_bytes()
if not 0 < len(image) <= 8 * 1024 * 1024:
    raise SystemExit("Retro-Go payload does not fit in DRAM image region")
(stage / "RETROGO.BIN").write_bytes(struct.pack("<4sII", b"RTGO", len(image), zlib.crc32(image)) + image)
print(f"SD loader: {len(spl)} bytes at 8 KiB. Retro-Go payload: {len(image)} bytes.")
PY
