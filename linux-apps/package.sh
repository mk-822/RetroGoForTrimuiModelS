#!/bin/sh
# Run inside the cross-build container after building the SDL1 player.
set -eu
cd /port
mkdir -p /pkg/lib /pkg/stock /pkg/psx
libs=/sysroot/usr/lib/arm-linux-gnueabi
runtime=/usr/arm-linux-gnueabi/lib
cp "$runtime/ld-linux.so.3" /pkg/
cp /out2/easyrpg-player /pkg/
arm-linux-gnueabi-strip /pkg/easyrpg-player
cp "$libs/libSDL.so.0" /pkg/lib/libSDL-1.2.so.0
for f in libc.so.6 libgcc_s.so.1 libstdc++.so.6 libm.so.6 libdl.so.2 libpthread.so.0 librt.so.1; do
    cp -L "$runtime/$f" /pkg/lib/
done
for f in libinih.so.1 libicuuc.so.72 libicudata.so.72 libicui18n.so.72 libfmt.so.9 libpng16.so.16 libpixman-1.so.0 libspeexdsp.so.1 libmpg123.so.0 libvorbisfile.so.3 libvorbis.so.0 libogg.so.0; do
    cp -L "$libs/$f" /pkg/lib/
done
cp -L /lib/arm-linux-gnueabi/libexpat.so.1 /lib/arm-linux-gnueabi/libz.so.1 /pkg/lib/
