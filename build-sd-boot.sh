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
    -e 's/FF_USE_MKFS 1/FF_USE_MKFS 0/' -e 's/FF_MULTI_PARTITION 1/FF_MULTI_PARTITION 0/' \
    probe/ffconf.h > "$stage/ffconf.h"

arm-none-eabi-gcc -mcpu=arm926ej-s -marm -Os -ffreestanding -ffunction-sections -fdata-sections \
    -D__ARM32_ARCH__=5 -D__ARM926EJS__ -DSD_BOOT_BUILD \
    -Iprobe -I"$fat" -I"$kit/include" -include "$stage/ffconf.h" \
    -T sd-boot/loader.ld -Wl,--gc-sections,--build-id=none -nostartfiles --specs=nano.specs --specs=nosys.specs \
    sd-boot/start.S sd-boot/loader.c probe/model_s_sd.c probe/fel.S \
    "$kit/machine/sys-clock.c" "$kit/machine/sys-dram.c" "$fat/ff.c" \
    -o "$stage/model-s-spl.elf"
arm-none-eabi-objcopy -O binary "$stage/model-s-spl.elf" "$stage/model-s-spl.bin"

payload=build/model-s-probe.bin
if [ "${LZ4:-1}" = 1 ]; then
    sh sd-boot/pack.sh
    payload="$stage/packed.bin"
fi
python3 - "$stage" "$payload" <<'PY'
import pathlib
import struct
import sys
import zipfile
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

image = pathlib.Path(sys.argv[2]).read_bytes()
if not 0 < len(image) <= 8 * 1024 * 1024:
    raise SystemExit("Retro-Go payload does not fit in DRAM image region")
retrogo_bin = struct.pack("<4sII", b"RTGO", len(image), zlib.crc32(image)) + image
(stage / "RETROGO.BIN").write_bytes(retrogo_bin)

# Build a flashable 16 MiB raw SD image (MBR + 8 KiB SPL + FAT16 partition at LBA 2048)
# with RGEXPAND.FLG so the first boot on TRIMUI MODEL S expands to full card capacity.
SECTOR_SIZE = 512
IMG_SECTORS = 32768            # 16 MiB
PART_START = 2048              # 1 MiB (safely past 8 KiB SPL)
PART_SECTORS = IMG_SECTORS - PART_START  # 30720 sectors (15 MiB)
SEC_PER_CLUS = 4               # 2 KiB clusters (~7650 clusters -> standard FAT16)
CLUSTER_SIZE = SECTOR_SIZE * SEC_PER_CLUS
RESERVED_SEC = 4
NUM_FATS = 2
ROOT_ENTRIES = 512
ROOT_DIR_SEC = (ROOT_ENTRIES * 32) // SECTOR_SIZE  # 32 sectors
FAT_SECTORS = 32               # covers up to 16384 FAT16 entries
DATA_START_REL = RESERVED_SEC + NUM_FATS * FAT_SECTORS + ROOT_DIR_SEC
DATA_SECTORS = PART_SECTORS - DATA_START_REL
TOTAL_CLUSTERS = DATA_SECTORS // SEC_PER_CLUS
assert 4085 <= TOTAL_CLUSTERS < 65525, f"Unexpected cluster count: {TOTAL_CLUSTERS}"

img = bytearray(IMG_SECTORS * SECTOR_SIZE)

# 1. MBR at LBA 0
struct.pack_into("<I", img, 440, 0x52474D53)  # Disk signature "RGMS"
# Partition 1 entry at offset 446: FAT16 LBA-safe type 0x06
struct.pack_into(
    "<BBBBBBBBII",
    img,
    446,
    0x00, 0xFE, 0xFF, 0xFF,  # status, start CHS
    0x06, 0xFE, 0xFF, 0xFF,  # type FAT16, end CHS
    PART_START,
    PART_SECTORS,
)
img[510] = 0x55
img[511] = 0xAA

# 2. Boot ROM SPL at 8 KiB (LBA 16)
img[8192 : 8192 + len(spl)] = spl

# 3. FAT16 Boot Sector (VBR) at LBA 2048
part_off = PART_START * SECTOR_SIZE
vbr = bytearray(SECTOR_SIZE)
vbr[0:3] = b"\xEB\x3C\x90"
vbr[3:11] = b"MSDOS5.0"
struct.pack_into("<HBHBHHBHHHII", vbr, 11,
    SECTOR_SIZE,     # BytsPerSec
    SEC_PER_CLUS,    # SecPerClus
    RESERVED_SEC,    # RsvdSecCnt
    NUM_FATS,        # NumFATs
    ROOT_ENTRIES,    # RootEntCnt
    PART_SECTORS if PART_SECTORS < 65536 else 0,  # TotSec16
    0xF8,            # Media
    FAT_SECTORS,     # FATSz16
    63,              # SecPerTrk
    255,             # NumHeads
    PART_START,      # HiddSec
    0 if PART_SECTORS < 65536 else PART_SECTORS,  # TotSec32
)
vbr[36] = 0x80       # DrvNum
vbr[38] = 0x29       # BootSig
struct.pack_into("<I", vbr, 39, 0x20261212)  # VolID
vbr[43:54] = b"RETROGO    "
vbr[54:62] = b"FAT16   "
vbr[510] = 0x55
vbr[511] = 0xAA
img[part_off : part_off + SECTOR_SIZE] = vbr

# 4. FAT16 allocator and directory builder
fat = [0] * (FAT_SECTORS * SECTOR_SIZE // 2)
fat[0] = 0xFFF8
fat[1] = 0xFFFF
next_clus = 2

def clus_offset(c: int) -> int:
    return part_off + (DATA_START_REL + (c - 2) * SEC_PER_CLUS) * SECTOR_SIZE

def alloc_chain(data: bytes) -> int:
    global next_clus
    if not data:
        return 0
    need = (len(data) + CLUSTER_SIZE - 1) // CLUSTER_SIZE
    first = next_clus
    for i in range(need):
        c = first + i
        fat[c] = (c + 1) if (i + 1 < need) else 0xFFFF
        chunk = data[i * CLUSTER_SIZE : (i + 1) * CLUSTER_SIZE]
        off = clus_offset(c)
        img[off : off + len(chunk)] = chunk
    next_clus += need
    return first

def make_dirent(name83: bytes, attr: int, first_clus: int, size: int) -> bytes:
    assert len(name83) == 11
    # Date 2026-12-12, Time 00:00:00
    fdate = ((2026 - 1980) << 9) | (12 << 5) | 12
    return struct.pack(
        "<11sBBBHHHHHHHI",
        name83, attr, 0, 0, 0, fdate, fdate, 0, 0, fdate, first_clus, size
    )

def make_dir_cluster(parent_clus: int, entries: list) -> int:
    global next_clus
    c = next_clus
    next_clus += 1
    fat[c] = 0xFFFF
    buf = bytearray(CLUSTER_SIZE)
    all_ents = [
        make_dirent(b".          ", 0x10, c, 0),
        make_dirent(b"..         ", 0x10, parent_clus, 0),
    ] + entries
    for idx, ent in enumerate(all_ents):
        buf[idx * 32 : (idx + 1) * 32] = ent
    off = clus_offset(c)
    img[off : off + CLUSTER_SIZE] = buf
    return c

# Build /ROMS and /BIOS subdirectories
roms_clus = next_clus
next_clus += 1
fat[roms_clus] = 0xFFFF
sub_entries = []
for sub in (b"NES        ", b"GB         ", b"GBC        ", b"SNES       ", b"GBA        ", b"PCE        "):
    sc = make_dir_cluster(roms_clus, [])
    sub_entries.append(make_dirent(sub, 0x10, sc, 0))
roms_buf = bytearray(CLUSTER_SIZE)
for idx, ent in enumerate(
    [make_dirent(b".          ", 0x10, roms_clus, 0), make_dirent(b"..         ", 0x10, 0, 0)]
    + sub_entries
):
    roms_buf[idx * 32 : (idx + 1) * 32] = ent
img[clus_offset(roms_clus) : clus_offset(roms_clus) + CLUSTER_SIZE] = roms_buf

bios_clus = make_dir_cluster(0, [])
payload_clus = alloc_chain(retrogo_bin)
flag_bytes = b"EXPAND\n"
flag_clus = alloc_chain(flag_bytes)

# Write Root Directory
root_off = part_off + (RESERVED_SEC + NUM_FATS * FAT_SECTORS) * SECTOR_SIZE
root_entries = [
    make_dirent(b"RETROGO    ", 0x08, 0, 0),
    make_dirent(b"RETROGO BIN", 0x20, payload_clus, len(retrogo_bin)),
    make_dirent(b"RGEXPANDFLG", 0x20, flag_clus, len(flag_bytes)),
    make_dirent(b"ROMS       ", 0x10, roms_clus, 0),
    make_dirent(b"BIOS       ", 0x10, bios_clus, 0),
]
for idx, ent in enumerate(root_entries):
    img[root_off + idx * 32 : root_off + (idx + 1) * 32] = ent

# Write both FAT copies
fat_bytes = struct.pack(f"<{len(fat)}H", *fat)
for fidx in range(NUM_FATS):
    foff = part_off + (RESERVED_SEC + fidx * FAT_SECTORS) * SECTOR_SIZE
    img[foff : foff + len(fat_bytes)] = fat_bytes

img_path = stage / "retro-go-model-s.img"
img_path.write_bytes(img)
zip_path = stage / "retro-go-model-s.img.zip"
with zipfile.ZipFile(zip_path, "w", compression=zipfile.ZIP_DEFLATED, compresslevel=9) as zf:
    zf.write(img_path, arcname="retro-go-model-s.img")

print(f"SD loader: {len(spl)} bytes at 8 KiB. Retro-Go payload: {len(image)} bytes.")
print(f"Flashable SD image: {img_path} ({len(img)} bytes), zip: {zip_path} ({zip_path.stat().st_size} bytes).")
PY
