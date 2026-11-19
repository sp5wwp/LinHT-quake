#!/bin/sh
# Download everything the build needs into cache/ (needs git, docker, curl).
set -e
cd "$(dirname "$0")"
git submodule update --init

# arm64 packages from Ubuntu 24.04 (glibc 2.39, matches the LinHT image)
#  sysroot: headers/libs to build Mesa (LLVM 20) and link ioq3 (SDL2)
#  runtime: what our Mesa needs on the LinHT (glvnd, LLVM 20, newer libstdc++)
SYSROOT_PKGS="llvm-20-dev libllvm20 libdrm-dev libexpat1-dev zlib1g-dev libzstd-dev libglvnd-dev
  libegl-dev libgl-dev libgles-dev libglx-dev libopengl-dev libsdl2-2.0-0"
RUNTIME_PKGS="libllvm20 libegl1 libgl1 libopengl0 libgles2"
mkdir -p cache
docker run --rm -v "$PWD/cache:/out" ubuntu:24.04 sh -c "
set -e
sed -i 's/^Types: deb/Types: deb\nArchitectures: amd64/' /etc/apt/sources.list.d/ubuntu.sources
printf 'Types: deb\nURIs: http://ports.ubuntu.com/ubuntu-ports\nSuites: noble noble-updates\nComponents: main universe\nArchitectures: arm64\nSigned-By: /usr/share/keyrings/ubuntu-archive-keyring.gpg\n' > /etc/apt/sources.list.d/arm64.sources
dpkg --add-architecture arm64; apt-get update -qq
dl() { rm -rf /var/cache/apt/archives/*.deb; apt-get install -y -qq --download-only --no-install-recommends \$1 >/dev/null; mkdir -p \$2; cp /var/cache/apt/archives/*.deb \$2/; }
dl \"$(echo $SYSROOT_PKGS | sed 's/\([^ ]*\)/\1:arm64/g') libglvnd-core-dev\" /out/debs-sysroot
dl \"$(echo $RUNTIME_PKGS | sed 's/\([^ ]*\)/\1:arm64/g')\" /out/debs-runtime
chmod -R a+rw /out"

# sysroot: skip libc/libgcc/libstdc++ (the cross toolchain brings matching ones)
rm -rf cache/sysroot cache/runtime && mkdir -p cache/sysroot cache/runtime/lib
for d in cache/debs-sysroot/*.deb; do
	case "$d" in *libc6_*|*libc6-dev_*|*linux-libc-dev_*|*libgcc-s1_*|*libstdc++6_*|*gcc-14-base*) continue;; esac
	dpkg-deb -x "$d" cache/sysroot
done
find cache/sysroot -type l | while read -r l; do	# absolute symlinks -> relative inside the sysroot
	t=$(readlink "$l"); case "$t" in /*) ln -sfn "$(realpath -m --relative-to="$(dirname "$l")" "cache/sysroot$t")" "$l";; esac
done
# runtime: flatten the arm64 libraries (everything except glibc itself)
mkdir -p cache/rt
for d in cache/debs-runtime/*.deb; do
	case "$d" in *libc6_*|*gcc-14-base*) continue;; esac
	dpkg-deb -x "$d" cache/rt
done
cp -a cache/rt/usr/lib/aarch64-linux-gnu/. cache/runtime/lib/
[ -d cache/rt/lib/aarch64-linux-gnu ] && cp -a cache/rt/lib/aarch64-linux-gnu/. cache/runtime/lib/
rm -rf cache/rt
# drop Ubuntu's own Mesa driver: our build (out/q3/mesa-neon) replaces it
rm -rf cache/runtime/lib/libgallium-* cache/runtime/lib/libEGL_mesa* cache/runtime/lib/libGLX_mesa* \
	cache/runtime/lib/libgbm* cache/runtime/lib/dri cache/runtime/lib/gbm cache/runtime/lib/libvulkan*

# OpenArena 0.8.8 game data
OA=cache/openarena-0.8.8.zip
[ -f $OA ] || curl -fL -o $OA https://download.tuxfamily.org/openarena/rel/088/openarena-0.8.8.zip
echo "5a8faf7f5b51f351b0a1618c06b6b98a5f1a6758f1d39818de2c87df2a0bac4a  $OA" | sha256sum -c -
echo "fetch done"
