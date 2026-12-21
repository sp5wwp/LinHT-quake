#!/bin/sh
# q3.sh: run ioquake3/OpenArena on the LinHT, video -> TCP on usb0 (linht-video) and
# UVC gadget, audio -> UAC2 gadget, input <- linht-view (UDP on usb0).
#   q3.sh start [extra ioq3 args...]   (runs as systemd unit "q3")
#   q3.sh stop | status | log
Q3=/home/q3
UNIT=q3
# Mesa: our llvmpipe build (A55, NEON rasterizer patch) in $Q3/mesa-neon;
# runtime libraries it needs (glvnd, LLVM 20, newer libstdc++) in $Q3/mesa/lib
MESA=${MESA:-$Q3/mesa-neon}

case "${1:-start}" in
start)
	shift
	systemctl stop $UNIT 2>/dev/null; systemctl reset-failed $UNIT 2>/dev/null
	systemctl -q is-active $UNIT-video || systemd-run -q --unit=$UNIT-video --collect $Q3/bin/linht-video
	exec systemd-run --unit=$UNIT --collect -p WorkingDirectory=$Q3/a55 \
		-E LD_LIBRARY_PATH=$MESA/lib:$Q3/mesa/lib \
		-E __EGL_VENDOR_LIBRARY_FILENAMES=$MESA/50_mesa.json \
		-E GALLIUM_DRIVER=llvmpipe \
		-E LP_NUM_THREADS=2 \
		-E SDL_VIDEODRIVER=offscreen \
		-E SDL_AUDIODRIVER=alsa \
		-E AUDIODEV=plughw:UAC2Gadget \
		$Q3/a55/ioquake3 \
		+set fs_basepath $Q3/data +set fs_homepath $Q3/home +set com_basegame baseoa \
		+set cl_renderer opengl1 +set r_mode -1 +set r_customwidth 320 +set r_customheight 240 \
		+set r_fullscreen 0 +set com_hunkmegs 128 \
		+set r_finish 0 +set r_frameSync 1 +set r_uvcOut 4 \
		+set r_textureMode GL_LINEAR_MIPMAP_NEAREST +set vm_cgame 2 +set vm_ui 2 +set vm_game 2 \
		+set r_skyLast 1 +set r_collapse 1 \
		+set cl_motd 0 +set s_sdlSpeed 48000 +set in_udpDev usb0 \
		"$@"
	;;
stop) systemctl stop $UNIT $UNIT-video ;;
status) systemctl status $UNIT --no-pager | head -5 ;;
log) journalctl -u $UNIT --no-pager -n ${2:-40} ;;
*) echo "usage: $0 start [args]|stop|status|log [n]"; exit 2 ;;
esac
