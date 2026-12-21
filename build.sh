#!/bin/sh
# Cross-build everything for the LinHT into out/q3 (= /home/q3 on the device). Run ./fetch.sh first.
set -e
cd "$(dirname "$0")"
PATCHES="ioq3:patches/ioq3-linht.patch mesa:patches/mesa-llvmpipe-neon-rast.patch mesa:patches/mesa-llvmpipe-a55.patch"
unpatch() {	# leave the submodules clean, also on failure
	for p in $(printf "%s\n" $PATCHES | tac); do	# the last one first
		git -C ${p%%:*} apply --reverse --check "$PWD/${p#*:}" 2>/dev/null && git -C ${p%%:*} apply --reverse "$PWD/${p#*:}"
	done
	return 0
}
trap unpatch EXIT
unpatch
for p in $PATCHES; do git -C ${p%%:*} apply "$PWD/${p#*:}"; done
docker build -q -t linht-quake-build build >/dev/null
docker run --rm --user "$(id -u):$(id -g)" -v "$PWD:/w" -w /w linht-quake-build sh -ec '
O=/w/out/q3; B=/w/out/build
# Empty git SHA keeps the llvmpipe driver id plain "llvmpipe", which r_uvcOut 4
# relies on (memfd header uuid). Must be set for every ninja run, incl. install.
export MESA_GIT_SHA1_OVERRIDE=
mkdir -p $O/a55 $O/bin $O/mesa-neon/lib $O/mesa/lib $B

# ioq3 (client + renderers), tuned for the Cortex-A55
cmake -S ioq3 -B $B/ioq3 -G Ninja -DCMAKE_TOOLCHAIN_FILE=/w/build/aarch64.cmake -DSDL2_DIR=/w/build \
	-DCMAKE_BUILD_TYPE=Release -DCMAKE_C_FLAGS_RELEASE="-O3 -mcpu=cortex-a55 -DNDEBUG" \
	-DCMAKE_EXE_LINKER_FLAGS=-Wl,--allow-shlib-undefined -DCMAKE_SHARED_LINKER_FLAGS=-Wl,--allow-shlib-undefined \
	-DUSE_OPENAL=OFF -DUSE_HTTP=OFF -DUSE_VOIP=OFF -DUSE_MUMBLE=OFF -DUSE_INTERNAL_SDL=OFF \
	-DBUILD_GAME_QVMS=OFF -DBUILD_GAME_LIBRARIES=OFF -DBUILD_SERVER=OFF >/dev/null
cmake --build $B/ioq3
cp $B/ioq3/Release/ioquake3 $B/ioq3/Release/renderer_opengl1.so $B/ioq3/Release/renderer_opengl2.so $O/a55/

# Mesa: llvmpipe only, EGL via glvnd
[ -f $B/mesa-lto/build.ninja ] || { PKG_CONFIG_SYSROOT_DIR=/w/cache/sysroot meson setup $B/mesa-lto mesa \
	--cross-file /w/build/cross-arm64.ini --prefix=/usr --libdir=lib --buildtype=release -Db_ndebug=true -Db_pgo=use -Db_lto=true \
	-Dgallium-drivers=llvmpipe -Dvulkan-drivers= -Dplatforms= -Dglx=disabled -Degl=enabled -Dglvnd=enabled \
	-Dgbm=disabled -Dgles1=disabled -Dgles2=enabled -Dopengl=true -Dllvm=enabled -Dshared-llvm=enabled \
	-Dlibunwind=disabled -Dlmsensors=disabled -Dvalgrind=disabled -Dzstd=enabled -Dexpat=enabled \
	-Dgallium-va=disabled -Dvideo-codecs= -Dgallium-rusticl=false -Dmicrosoft-clc=disabled -Dteflon=false \
	-Dbuild-tests=false -Dtools= >/dev/null
	# what the benchmark demo runs, recorded on the LinHT with -Db_pgo=generate
	python3 -c "import tarfile; tarfile.open(\"/w/build/mesa-profile.tar.xz\").extractall(\"$B/mesa-lto\")"; }
ninja -C $B/mesa-lto
DESTDIR=$B/mesa-inst meson install -C $B/mesa-lto --quiet
cp -a $B/mesa-inst/usr/lib/libgallium-*.so $B/mesa-inst/usr/lib/libEGL_mesa.so.0* $O/mesa-neon/lib/
printf "{\"file_format_version\":\"1.0.0\",\"ICD\":{\"library_path\":\"/home/q3/mesa-neon/lib/libEGL_mesa.so.0\"}}\n" > $O/mesa-neon/50_mesa.json

# webcam streamer + scripts
aarch64-linux-gnu-gcc -O2 -mcpu=cortex-a55 -Wall -o $O/bin/linht-uvc linht/linht-uvc.c
aarch64-linux-gnu-gcc -O2 -mcpu=cortex-a55 -Wall -o $O/bin/linht-video linht/linht-video.c
cp linht/*.sh $O/bin/
'
cp -a cache/runtime/lib/. out/q3/mesa/lib/	# glvnd + LLVM 20 runtime for our Mesa
echo "build done: out/q3"
