#!/bin/sh
# Full timedemo benchmark with the q3.sh settings (no USB/audio needed).
#   bench.sh [extra ioq3 args]   -> prints "frames seconds fps min/avg/max/sd ms"
Q3=${Q3:-/root/q3}
MESA=${MESA:-$Q3/mesa-neon}
cd $Q3/a55 || exit 1
env LD_LIBRARY_PATH=$MESA/lib:$Q3/mesa/lib __EGL_VENDOR_LIBRARY_FILENAMES=$MESA/50_mesa.json \
	GALLIUM_DRIVER=llvmpipe LP_NUM_THREADS=2 SDL_VIDEODRIVER=offscreen SDL_AUDIODRIVER=dummy \
	timeout -s KILL 900 ./ioquake3 +set fs_basepath $Q3/data +set fs_homepath $Q3/home +set com_basegame baseoa \
	+set cl_renderer opengl1 +set r_mode -1 +set r_customwidth 320 +set r_customheight 240 +set r_fullscreen 0 \
	+set com_hunkmegs 128 +set r_finish 0 +set r_frameSync 1 +set r_uvcOut 4 +set r_skyLast 1 +set r_collapse 1 \
	+set r_textureMode GL_LINEAR_MIPMAP_NEAREST +set vm_cgame 2 +set vm_ui 2 +set vm_game 2 \
	"$@" +set timedemo 1 +set nextdemo quit +demo demo088-test1 2>&1 | grep -E "frames.*seconds.*fps"
