#!/bin/sh
# Run in a throwaway Debian bookworm container, not on the build host.
set -eu
test -f /.dockerenv && test -d /player/lib/liblcf || exit 1
dpkg --add-architecture armel
apt-get update
apt-get install -y --no-install-recommends cmake python3 ninja-build g++-arm-linux-gnueabi pkg-config
mkdir -p /pkgs /lib/arm-linux-gnueabi
cd /pkgs
apt-get download libicu-dev:armel libicu72:armel libexpat1-dev:armel libexpat1:armel \
    libfmt-dev:armel libfmt9:armel libpng-dev:armel libpng16-16:armel libpixman-1-dev:armel \
    libpixman-1-0:armel zlib1g-dev:armel zlib1g:armel libvorbis-dev:armel libvorbis0a:armel \
    libvorbisfile3:armel libogg-dev:armel libogg0:armel libmpg123-dev:armel libmpg123-0:armel \
    libsdl1.2-dev:armel libspeexdsp-dev:armel libspeexdsp1:armel libinih-dev:armel libinih1:armel
for deb in *.deb; do dpkg-deb -x "$deb" /sysroot; done
cp -a /sysroot/lib/arm-linux-gnueabi/* /lib/arm-linux-gnueabi/
cd /sysroot/usr/lib/arm-linux-gnueabi
cp /port/libSDL-1.2.so.0 libSDL.so.0
ln -sf libSDL.so.0 libSDL.so
cd /player
# Model S uses SDL Space for A and LCtrl for B. X cancels on desktop.
sed -i 's/SDLK_LCTRL.*return Input::Keys::LCTRL;/SDLK_LCTRL: return Input::Keys::X;/' src/platform/sdl/sdl_ui.cpp
python3 /port/model-s-ui.py
# Link the handheld shared SDL, without Debian desktop SDL's X11/PulseAudio deps.
sed -i 's/list(REMOVE_ITEM SDLPC_STATIC_LIBRARIES SDLmain SDL)/set(SDLPC_STATIC_LIBRARIES pthread)/' builds/cmake/Modules/FindSDL1.cmake
export PKG_CONFIG_SYSROOT_DIR=/sysroot PKG_CONFIG_LIBDIR=/sysroot/usr/lib/arm-linux-gnueabi/pkgconfig
cmake -S . -B /out2 -GNinja -DCMAKE_CXX_COMPILER=arm-linux-gnueabi-g++ \
    -DCMAKE_SYSTEM_NAME=Linux -DCMAKE_SYSTEM_PROCESSOR=arm -DCMAKE_FIND_ROOT_PATH=/sysroot \
    -DCMAKE_FIND_ROOT_PATH_MODE_LIBRARY=ONLY -DCMAKE_FIND_ROOT_PATH_MODE_INCLUDE=ONLY \
    -DCMAKE_PREFIX_PATH=/sysroot/usr -DCMAKE_BUILD_TYPE=MinSizeRel -DPLAYER_BUILD_LIBLCF=ON \
    -DPLAYER_ENABLE_TESTS=OFF -DPLAYER_TARGET_PLATFORM=SDL1 -DPLAYER_AUDIO_BACKEND=SDL1 \
    -DPLAYER_WITH_FREETYPE=OFF -DPLAYER_ENABLE_FMMIDI=ON -DPLAYER_WITH_NATIVE_MIDI=OFF \
    -DCMAKE_EXE_LINKER_FLAGS=-Wl,-rpath-link,/sysroot/usr/lib/arm-linux-gnueabi
ninja -C /out2 -j8
sh /port/package.sh
