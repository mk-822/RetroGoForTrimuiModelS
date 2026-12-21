#!/bin/sh
set -eu
stage=build/sd-boot
kit=.deps/tinyusb/hw/mcu/allwinner/f1c100s
cc -O2 -fPIC -shared -Iprobe sd-boot/unpack.c -o "$stage/check-lz4.so"
python3 - <<'PY'
import ctypes as c
import ctypes.util
from pathlib import Path

stage = Path("build/sd-boot")
raw = Path("build/model-s-probe.bin").read_bytes()
if not 0 < len(raw) <= 8*1024*1024:
    raise SystemExit("Invalid application length")
name = c.util.find_library("lz4")
if not name:
    raise SystemExit("Install liblz4-1 or build with LZ4=0")
lib = c.CDLL(name)
buf = c.create_string_buffer(lib.LZ4_compressBound(len(raw)))
n = lib.LZ4_compress_HC(raw, buf, len(raw), len(buf), 12)
decoder = c.CDLL(str(stage / "check-lz4.so")).decode_block
decoder.restype = c.c_bool
decoded = c.create_string_buffer(len(raw))
if n <= 0 or not decoder(buf, n, decoded, len(raw)) or decoded.raw != raw:
    raise SystemExit("Failed LZ4 round trip")
(stage / "app.lz4").write_bytes(buf.raw[:n])
print("LZ4 verified:", len(raw), "->", n)
PY
arm-none-eabi-gcc -mcpu=arm926ej-s -marm -O3 -ffreestanding -nostdlib \
    -D__ARM32_ARCH__=5 -D__ARM926EJS__ -DAPP_BYTES="$(wc -c < build/model-s-probe.bin)" \
    -Iprobe -I"$kit/include" -Wl,--build-id=none -T sd-boot/unpack.ld \
    sd-boot/unpack.S sd-boot/unpack.c probe/model_s_mmu.c probe/fel.S \
    -lgcc -o "$stage/unpack.elf"
arm-none-eabi-objcopy -O binary "$stage/unpack.elf" "$stage/packed.bin"
