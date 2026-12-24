#!/bin/sh
# WSL from the repository root. All firmware and ROM files stay local.
set -eu
test -s build/stock-factory/rootfs.ext
test -s build/stock-kernel.raw
test -s .deps/MinUI-20210806-0.zip
if [ ! -d .deps/easyrpg ]; then
    git clone --depth 1 -b 0.8.1.1 https://github.com/EasyRPG/Player.git .deps/easyrpg
fi
if [ ! -f .deps/easyrpg/lib/liblcf/CMakeLists.txt ]; then
    mkdir -p .deps/easyrpg/lib
    git clone --depth 1 -b 0.8.1 https://github.com/EasyRPG/liblcf.git .deps/easyrpg/lib/liblcf
fi
python3 - <<'END'
from pathlib import Path
import zipfile,io
with zipfile.ZipFile(".deps/MinUI-20210806-0.zip") as outer:
    z=zipfile.ZipFile(io.BytesIO(outer.read("TrimuiUpdate_MinUI.zip")))
    for name in z.namelist():
        if name.startswith("System/res/") and not name.endswith("/"):
            z.extract(name,"build/rg-card")
        if name.startswith("System/lib/") or name=="Emus/PlayStation.pak/pcsx":
            z.extract(name,"build/minui")
END
c=rg-easy-build-$$
export RG_BUILD_CONTAINER="$c"
docker run --name "$c" -d debian:bookworm sleep infinity
trap 'docker stop "$c" >/dev/null; docker rm "$c" >/dev/null' EXIT
docker cp .deps/easyrpg "$c:/player"
docker cp linux-apps "$c:/port"
docker cp build/minui/System/lib/libSDL-1.2.so.0 "$c:/port/"
docker exec "$c" sh /port/build-player.sh
mkdir -p build/RGApps
docker cp "$c:/pkg/." build/RGApps/
cp build/minui/System/lib/* build/RGApps/stock/
cp build/minui/Emus/PlayStation.pak/pcsx build/RGApps/psx/
sh linux-apps/runtime.sh
cd build/rg-card
mkdir -p usr/lib dev proc sys mnt tmp lib .minui RGApps/easy RGApps/psx/bios RGApps/psx/.pcsx/memcards RGApps/psx/.pcsx/sstates
for name in init board.dtb boot.crc Image gpio_keys_polled.ko ld-linux.so.3 lib stock psx easyrpg-player; do
    cp -r "../RGApps/$name" RGApps/
done
cd RGApps
qemu-arm -cpu arm926 ./ld-linux.so.3 --library-path ./lib ./easyrpg-player --version
