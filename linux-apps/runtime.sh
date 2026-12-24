#!/bin/sh
# Local board files from the owner's Model S kernel and matching V0.108 image.
set -eu
dir=build/RGApps
f=build/stock-factory/rootfs.ext
cp build/stock-kernel.raw "$dir/Image"
python3 - <<'END'
import pathlib,struct
data=next(pathlib.Path('build/stock-factory').glob('*V0.108.img')).read_bytes()
start=data.index(bytes.fromhex('d00dfeed'))
size=struct.unpack_from('>I',data,start+4)[0]
assert size==0xb273
pathlib.Path('build/RGApps/board.dtb').write_bytes(data[start:start+size])
END
dt=$dir/board.dtb
fdtput -t x "$dt" /memory@80000000 reg 0 80000000 0 4000000
fdtput -t s "$dt" /soc/spinand@01c05000 status disabled
fdtput -t s "$dt" /chosen bootargs "console=ttyS1,115200 loglevel=5 root=179:1 rootfstype=vfat rootflags=utf8,shortname=mixed rootwait rw init=/RGApps/init cma=8M fb_base=0x83f00000 boot_type=1 panic=12"
python3 - <<'END'
import pathlib,struct,zlib
d=pathlib.Path("build/RGApps")
(d/"boot.crc").write_bytes(struct.pack('<II',*[zlib.crc32((d/n).read_bytes()) for n in ['Image','board.dtb']]))
END
c=${RG_BUILD_CONTAINER:-rg-easy-build}
docker cp linux-apps/init.c "$c:/port/init.c"
docker exec "$c" arm-linux-gnueabi-gcc -Os -static -s /port/init.c -o /port/init
docker cp "$c:/port/init" "$dir/init"
extract() {
    /usr/sbin/debugfs -R "dump $1 $dir/$2" "$f" 2>/dev/null
    test -s "$dir/$2" || { echo "Missing $1"; exit 1; }
}
extract /lib/modules/3.10.65/gpio_keys_polled.ko gpio_keys_polled.ko
extract /lib/ld-2.23.so stock/ld-linux.so.3
for n in c m dl pthread rt; do
    case $n in c|m) v=6;; dl) v=2;; *) v=0;; esac
    extract /lib/lib$n-2.23.so stock/lib$n.so.$v
done
extract /lib/libgcc_s.so.1 stock/libgcc_s.so.1
for n in libstdc++.so.6.0.22 libpng12.so.0.56.0 libjpeg.so.9.1.0 libz.so.1.2.8 libfreetype.so.6.11.4 libbz2.so.1.0.6 libasound.so.2.0.0; do
    short=$(echo "$n" | cut -d. -f1-3)
    extract "/usr/lib/$n" "stock/$short"
done
extract /usr/trimui/lib/libSDL_ttf-2.0.so.0.10.1 stock/libSDL_ttf-2.0.so.0
extract /usr/trimui/lib/libSDL_image-1.2.so.0.8.4 stock/libSDL_image-1.2.so.0
cd "$dir"
cp stock/libbz2.so.1 stock/libbz2.so.1.0
check=$(mktemp -d)
ln -s "$PWD/stock" "$check/lib"
qemu-arm -cpu arm926 -L "$check" -E LD_TRACE_LOADED_OBJECTS=1 ./psx/pcsx
