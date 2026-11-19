# LinHT-quake

Quake 3 (ioquake3 + OpenArena) on the [LinHT](https://wiki.m17foundation.org/index.php?title=LinHT) handheld:
software-rendered with Mesa llvmpipe on the i.MX93's two Cortex-A55 cores, video/audio/input
to a PC over USB (webcam + sound card + network gadget). ~19 fps at 320x240 in the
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
| `patches/ioq3-linht.patch` | frame pipelining, zero-copy frame export, UDP input, sky-after-world, one-pass multi-stage shaders |
| `patches/mesa-llvmpipe-neon-rast.patch` | NEON triangle rasterizer for llvmpipe on AArch64 |
| `linht/` | runs on the LinHT: `linht-uvc` (webcam streamer), USB gadget, launcher, thermal watchdog, benchmark |
| `pc/` | runs on the PC: `linht-view` (video window with GPU upscaling, keyboard/mouse), `play.sh` |
| `build/` | Docker cross-build environment |

## Build and install (on a Linux PC with Docker)

```sh
git clone --recursive https://github.com/sp5wwp/LinHT-quake && cd LinHT-quake
./fetch.sh            # arm64 libraries (Ubuntu 24.04) + OpenArena 0.8.8 into cache/
./build.sh            # cross-builds everything into out/q3
./deploy.sh linht     # copies to /root/q3 on the LinHT (any ssh target)
make -C pc            # PC viewer (needs the SDL2 runtime only)
```

## Run

On the LinHT (stock image, as root):

```sh
systemctl disable --now linht-gui-test linht-zmq-proxy   # free the CPU (the GUI also runs the M17 PTT app)
systemd-run --unit=thermwatch /root/q3/bin/thermwatch.sh  # no thermal throttling on this SoC
systemd-run --unit=gadget /root/q3/bin/linht-gadget.sh up # webcam+audio+network USB gadget,
/root/q3/bin/linht-gadget.sh keep                        #   confirm within 180 s or it reverts
/root/q3/bin/q3.sh start
```

On the PC: `pc/play.sh`. Click to grab the mouse, Right Ctrl releases it, F9 cycles the upscaler.
`/root/q3/bin/bench.sh` runs the timedemo benchmark.

Nothing here touches the radio.

## Licence

GPLv2 or later (`LICENSE`), like ioquake3. Mesa is MIT. The CAS sharpening in `pc/linht-view.c`
follows AMD FidelityFX CAS (MIT). OpenArena data is downloaded separately under its own licences.
