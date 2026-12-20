#!/bin/sh
# linht-gadget.sh: switch the LinHT USB port between the built-in g_ether
# (legacy, CONFIG_USB_ETH=y) and a configfs composite gadget:
#   UVC webcam (game video) + UAC2 (game audio) + NCM (network, same MAC/IP).
#
#   linht-gadget.sh up [SECS]   switch to composite; auto-revert to g_ether
#                               after SECS (default 120) unless confirmed
#   linht-gadget.sh keep        confirm (cancel the auto-revert)
#   linht-gadget.sh down        back to g_ether
#   linht-gadget.sh status
#
# Run "up" detached (systemd-run), because the SSH session over usb0 drops
# while the USB device re-enumerates.
#
# Newer LinHT images have no g_ether: linht-usb-gadget.service makes a configfs
# gadget "linht" with NCM (usb0). Then "up" adds UVC and UAC2 to that gadget
# and "down" takes them out again, usb0 and its address stay as they are.

set -u
G=/sys/kernel/config/usb_gadget/linht
UDC=ci_hdrc.0
LEGACY=/sys/bus/gadget/drivers/g_ether
KEEP=/run/linht-gadget.keep
LOG=/run/linht-gadget.log

W=${UVC_W:-320}
H=${UVC_H:-240}
FPS=${UVC_FPS:-30}
DEV_MAC=${DEV_MAC:-ca:c7:52:79:90:99}    # LinHT side, same as g_ether -> same fe80:: address
HOST_MAC=${HOST_MAC:-c6:42:e3:9c:4f:9b}  # laptop side, same as before

log() { echo "$(date +%T) $*" >> $LOG; }

w() { echo "$2" > "$1" || log "write failed: $1 <- $2"; }

composite_create() {
	mkdir -p $G || return 1
	cd $G
	w idVendor 0x1d6b           # Linux Foundation
	w idProduct 0x0104          # Multifunction Composite Gadget
	w bcdDevice 0x0100
	w bcdUSB 0x0200
	w bDeviceClass 0xEF         # misc / IAD
	w bDeviceSubClass 0x02
	w bDeviceProtocol 0x01
	mkdir -p strings/0x409
	w strings/0x409/manufacturer "M17 Project"
	w strings/0x409/product "LinHT Q3"
	w strings/0x409/serialnumber "$(cat /etc/machine-id 2>/dev/null | cut -c1-16)"
	mkdir -p configs/c.1/strings/0x409
	w configs/c.1/strings/0x409/configuration "UVC+UAC2+NCM"
	w configs/c.1/MaxPower 100

	# --- UVC (must be first: linht-uvc assumes VC interface = 0) ---
	F=functions/uvc.0
	mkdir -p $F/control/header/h
	ln -sf $G/$F/control/header/h $F/control/class/fs/h
	ln -sf $G/$F/control/header/h $F/control/class/ss/h
	[ -f $F/control/terminal/camera/default/bmControls ] && w $F/control/terminal/camera/default/bmControls 0
	[ -f $F/control/processing/default/bmControls ] && w $F/control/processing/default/bmControls 0
	FR=$F/streaming/uncompressed/u/f1
	mkdir -p $FR
	w $FR/wWidth $W
	w $FR/wHeight $H
	w $FR/dwMaxVideoFrameBufferSize $((W * H * 2))
	w $FR/dwDefaultFrameInterval $((10000000 / FPS))
	w $FR/dwFrameInterval $((10000000 / FPS))
	w $FR/dwMinBitRate $((W * H * 16 * FPS))
	w $FR/dwMaxBitRate $((W * H * 16 * FPS))
	mkdir -p $F/streaming/header/h
	ln -sf $G/$F/streaming/uncompressed/u $F/streaming/header/h/u
	ln -sf $G/$F/streaming/header/h $F/streaming/class/fs/h
	ln -sf $G/$F/streaming/header/h $F/streaming/class/hs/h
	ln -sf $G/$F/streaming/header/h $F/streaming/class/ss/h
	w $F/streaming_maxpacket 3072
	[ -f $F/function_name ] && w $F/function_name "LinHT Q3"

	# --- UAC2: LinHT plays (p_*) -> host records. No host->LinHT audio. ---
	F=functions/uac2.0
	mkdir -p $F
	w $F/p_chmask 3
	w $F/p_srate 48000
	w $F/p_ssize 2
	w $F/c_chmask 0
	[ -f $F/function_name ] && w $F/function_name "LinHT Q3 Audio"

	# --- NCM ---
	F=functions/ncm.0
	mkdir -p $F
	w $F/dev_addr $DEV_MAC
	w $F/host_addr $HOST_MAC

	ln -sf $G/functions/uvc.0 configs/c.1/
	ln -sf $G/functions/uac2.0 configs/c.1/
	ln -sf $G/functions/ncm.0 configs/c.1/
	cd /
}

composite_remove() {
	[ -d $G ] || return 0
	cd $G
	[ -n "$(cat UDC 2>/dev/null)" ] && echo "" > UDC
	rm -f configs/c.1/uvc.0 configs/c.1/uac2.0 configs/c.1/ncm.0
	rmdir configs/c.1/strings/0x409 configs/c.1 2>/dev/null
	F=functions/uvc.0
	if [ -d $F ]; then
		rm -f $F/streaming/class/fs/h $F/streaming/class/hs/h $F/streaming/class/ss/h
		rm -f $F/streaming/header/h/u
		rmdir $F/streaming/header/h $F/streaming/uncompressed/u/f1 $F/streaming/uncompressed/u 2>/dev/null
		rm -f $F/control/class/fs/h $F/control/class/ss/h
		rmdir $F/control/header/h 2>/dev/null
		rmdir $F
	fi
	rmdir functions/uac2.0 functions/ncm.0 2>/dev/null
	rmdir strings/0x409 2>/dev/null
	cd /
	rmdir $G
}

legacy_bound() { [ -e $LEGACY/gadget.0 ]; }

# the gadget of linht-usb-gadget.service, with its NCM function
stock() { [ -d $G/functions/ncm.usb0 ]; }

stock_uvc_uac2() {	# add UVC + UAC2 in front of ncm.usb0 (UVC must be interface 0)
	cd $G
	w bDeviceClass 0xEF; w bDeviceSubClass 0x02; w bDeviceProtocol 0x01
	F=functions/uvc.0
	mkdir -p $F/control/header/h
	ln -sf $G/$F/control/header/h $F/control/class/fs/h
	ln -sf $G/$F/control/header/h $F/control/class/ss/h
	[ -f $F/control/terminal/camera/default/bmControls ] && w $F/control/terminal/camera/default/bmControls 0
	[ -f $F/control/processing/default/bmControls ] && w $F/control/processing/default/bmControls 0
	FR=$F/streaming/uncompressed/u/f1
	mkdir -p $FR
	w $FR/wWidth $W
	w $FR/wHeight $H
	w $FR/dwMaxVideoFrameBufferSize $((W * H * 2))
	w $FR/dwDefaultFrameInterval $((10000000 / FPS))
	w $FR/dwFrameInterval $((10000000 / FPS))
	w $FR/dwMinBitRate $((W * H * 16 * FPS))
	w $FR/dwMaxBitRate $((W * H * 16 * FPS))
	mkdir -p $F/streaming/header/h
	ln -sf $G/$F/streaming/uncompressed/u $F/streaming/header/h/u
	ln -sf $G/$F/streaming/header/h $F/streaming/class/fs/h
	ln -sf $G/$F/streaming/header/h $F/streaming/class/hs/h
	ln -sf $G/$F/streaming/header/h $F/streaming/class/ss/h
	w $F/streaming_maxpacket 3072
	[ -f $F/function_name ] && w $F/function_name "LinHT Q3"
	F=functions/uac2.0
	mkdir -p $F
	w $F/p_chmask 3
	w $F/p_srate 48000
	w $F/p_ssize 2
	w $F/c_chmask 0
	[ -f $F/function_name ] && w $F/function_name "LinHT Q3 Audio"
	rm -f configs/c.1/ncm.usb0
	ln -s $G/functions/uvc.0 configs/c.1/ || log "link uvc.0 failed"
	ln -s $G/functions/uac2.0 configs/c.1/ || log "link uac2.0 failed"
	ln -s $G/functions/ncm.usb0 configs/c.1/ || log "link ncm.usb0 failed"
	cd /
}

stock_down() {
	log "down: NCM only again"
	systemctl stop linht-uvc 2>/dev/null
	echo "" > $G/UDC 2>/dev/null
	cd $G
	rm -f configs/c.1/uvc.0 configs/c.1/uac2.0
	F=functions/uvc.0
	if [ -d $F ]; then
		rm -f $F/streaming/class/fs/h $F/streaming/class/hs/h $F/streaming/class/ss/h
		rm -f $F/streaming/header/h/u
		rmdir $F/streaming/header/h $F/streaming/uncompressed/u/f1 $F/streaming/uncompressed/u 2>/dev/null
		rm -f $F/control/class/fs/h $F/control/class/ss/h
		rmdir $F/control/header/h 2>/dev/null
		rmdir $F || log "rmdir uvc.0 failed"
	fi
	rmdir functions/uac2.0 2>/dev/null
	w bDeviceClass 0x00; w bDeviceSubClass 0x00; w bDeviceProtocol 0x00
	[ -e configs/c.1/ncm.usb0 ] || ln -s $G/functions/ncm.usb0 configs/c.1/
	cd /
	echo $UDC > $G/UDC || log "down: bind failed"
	log "down: done ($(ip -br addr show usb0 2>/dev/null))"
}

stock_up() {
	echo "" > $G/UDC || { log "up: unbind failed"; return 1; }
	stock_uvc_uac2
	# f_uvc keeps the gadget invisible to the host until linht-uvc opens the video node
	if ! echo $UDC > $G/UDC; then log "up: bind failed, reverting"; stock_down; return 1; fi
	systemctl reset-failed linht-uvc 2>/dev/null
	systemd-run --unit=linht-uvc --collect -p Restart=on-failure /home/q3/bin/linht-uvc -W $W -H $H -f $FPS >> $LOG 2>&1
	sleep 3
	log "up: linht-uvc $(systemctl is-active linht-uvc), udc state $(cat /sys/class/udc/$UDC/state), $(ip -br addr show usb0 2>/dev/null)"
}

replug() {
	SC=/sys/class/udc/$UDC/soft_connect
	[ -w $SC ] || { log "no soft_connect for $UDC"; return; }
	echo disconnect > $SC; sleep 1; echo connect > $SC
	log "replug: forced USB disconnect/connect"
}

do_down() {
	stock && { stock_down; return; }
	log "down: restoring g_ether"
	systemctl stop linht-uvc 2>/dev/null
	composite_remove
	legacy_bound || echo gadget.0 > $LEGACY/bind
	sleep 2
	networkctl reload 2>/dev/null; networkctl reconfigure usb0 2>/dev/null
	log "down: done ($(ip -br addr show usb0 2>/dev/null))"
}

do_up() {
	SECS=${1:-120}
	rm -f $KEEP
	log "up: switching to composite (revert in ${SECS}s unless '$0 keep')"
	if stock; then
		stock_up || return 1
	else
	if legacy_bound; then echo gadget.0 > $LEGACY/unbind || { log "unbind failed"; return 1; }; fi
	if ! composite_create || ! echo $UDC > $G/UDC; then
		log "up: composite bind failed, reverting"
		do_down; return 1
	fi
	# f_uvc keeps the whole gadget deactivated (no pull-up, invisible to the
	# host) until userspace opens the UVC video node. Start the streamer now.
	systemctl reset-failed linht-uvc 2>/dev/null
	systemd-run --unit=linht-uvc --collect -p Restart=on-failure /home/q3/bin/linht-uvc -W $W -H $H -f $FPS >> $LOG 2>&1
	sleep 1
	log "up: linht-uvc $(systemctl is-active linht-uvc), udc state $(cat /sys/class/udc/$UDC/state)"
	# Unbinding the built-in g_ether may leave the pull-up on, so the host never
	# sees a disconnect. Force a re-enumeration.
	replug
	sleep 1
	log "up: udc state after replug $(cat /sys/class/udc/$UDC/state)"
	sleep 2
	networkctl reload 2>/dev/null; networkctl reconfigure usb0 2>/dev/null
	log "up: bound ($(ip -br addr show usb0 2>/dev/null)); ncm ifname=$(cat $G/functions/ncm.0/ifname 2>/dev/null)"
	fi
	ls /dev/video* >> $LOG 2>&1; grep -i uac2 /proc/asound/cards >> $LOG 2>&1
	# auto-revert watchdog
	i=0
	while [ $i -lt $SECS ]; do
		[ -f $KEEP ] && { log "up: confirmed, keeping composite"; return 0; }
		sleep 1; i=$((i + 1))
	done
	log "up: not confirmed within ${SECS}s"
	do_down
}

case "${1:-status}" in
	up) do_up "${2:-120}" ;;
	down) do_down ;;
	keep) touch $KEEP; echo kept ;;
	status)
		echo "legacy g_ether bound: $(legacy_bound && echo yes || echo no), image gadget: $(stock && echo yes || echo no)"
		echo "composite UDC: $(cat $G/UDC 2>/dev/null || echo none)"
		ip -br addr show usb0 2>/dev/null
		ls /dev/video* 2>/dev/null
		tail -5 $LOG 2>/dev/null ;;
	*) echo "usage: $0 up [secs]|keep|down|status"; exit 2 ;;
esac
