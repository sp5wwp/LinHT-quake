# LinHT-quake

Quake 3 (ioquake3 + OpenArena) on the [LinHT](https://wiki.m17foundation.org/index.php?title=LinHT) handheld:
software-rendered with Mesa llvmpipe on the i.MX93's two Cortex-A55 cores, video/audio/input
to a PC over USB (pictures and input over its network, sound card, webcam as a fallback). ~30 fps at 320x240 in the
OpenArena benchmark demo (stock llvmpipe setup: 9.3 fps).

<p>
<img src="pics/1.png" width="49%" alt="OpenArena on the LinHT, frag message, viewed in linht-view">
<img src="pics/2.png" width="49%" alt="OpenArena on the LinHT, shotgun in a lit corridor, viewed in linht-view">
</p>

Rendered on the LinHT at 320x240, upscaled on the PC by `linht-view` (Lanczos + CAS).

## What's here

| Path | |
|---|---|
| `ioq3`, `mesa` | submodules, pinned (ioq3 `52088b9`, Mesa `25.2.8`) |
| `patches/ioq3-linht.patch` | frame pipelining, zero-copy frame export, UDP input, sky-after-world, one-pass multi-stage shaders, faster bytecode interpreter, NEON vertex and sound code |
| `patches/mesa-llvmpipe-neon-rast.patch` | NEON triangle rasterizer for llvmpipe on AArch64 |
| `patches/mesa-llvmpipe-a55.patch` | llvmpipe on AArch64: state changes copy 1 KB, not 32, saturating NEON packs and NEON texel blending in the generated code, NEON triangle setup, cheaper shader calls |
| `linht/` | runs on the LinHT: `linht-video` (pictures over the USB network), `linht-uvc` (the same as a webcam, stops at times under load), USB gadget, launcher, thermal watchdog, benchmark |
| `pc/` | runs on the PC: `linht-view` (video window with GPU upscaling, keyboard/mouse), `play.sh` |
| `build/` | Docker cross-build environment, and `mesa-profile.tar.xz`: what Mesa does in the benchmark demo, for GCC's profile-guided optimization |

## Build and install (on a Linux PC with Docker)

```sh
git clone --recursive https://github.com/sp5wwp/LinHT-quake && cd LinHT-quake
./fetch.sh            # arm64 libraries (Ubuntu 24.04) + OpenArena 0.8.8 into cache/
./build.sh            # cross-builds everything into out/q3
./deploy.sh linht     # copies to /home/q3 on the LinHT (any ssh target)
make -C pc            # PC viewer (needs the SDL2 runtime only)
```

`/home` has the room (about 600 MB are needed) and is kept when the LinHT is updated over its web
interface, `/root` is not.

## Run

On the LinHT (stock image, as root):

```sh
systemctl stop linht-menu linht-zmq-proxy   # free the CPU, both are back after a restart
systemd-run --unit=thermwatch /home/q3/bin/thermwatch.sh  # no thermal throttling on this SoC
systemd-run --unit=gadget /home/q3/bin/linht-gadget.sh up # audio+webcam+network USB gadget,
/home/q3/bin/linht-gadget.sh keep                        #   confirm within 180 s or it reverts
/home/q3/bin/q3.sh start
```

On the PC: `pc/play.sh`. Click to grab the mouse, Right Ctrl releases it, F9 cycles the upscaler.
`/home/q3/bin/bench.sh` runs the timedemo benchmark.

Nothing here touches the radio.

## Licence

GPLv2 or later (`LICENSE`), like ioquake3. Mesa is MIT. The CAS sharpening in `pc/linht-view.c`
follows AMD FidelityFX CAS (MIT). OpenArena data is downloaded separately under its own licences.
