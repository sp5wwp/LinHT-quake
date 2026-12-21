#!/bin/sh
# Laptop side: LinHT game audio -> speakers (PipeWire loopback) + video/input window.
# Run from a graphical session: ~/Desktop/quake/linht-view/play.sh [linht-view args]
DIR=$(dirname "$(readlink -f "$0")")
SRC=$(pactl list short sources | awk '/LinHT/ && /alsa_input/ {print $2; exit}')
if [ -n "$SRC" ]; then
	pw-loopback --capture-props="target.object=$SRC node.description=LinHT-Q3-in" \
	            --playback-props="node.description=LinHT-Q3-out" &
	LOOP=$!
	trap 'kill $LOOP 2>/dev/null' EXIT INT TERM
	echo "audio: $SRC -> default output"
else
	echo "audio: LinHT Q3 source not found (gadget down?), video only"
fi
# the pictures over the USB network when the LinHT offers them, else from the webcam
case " $* " in
*" -n "* | *" -d "*) ;;
*) python3 -c "import socket; socket.create_connection(('10.17.17.17', 27962), 2)" 2>/dev/null && set -- -n 10.17.17.17 "$@" ;;
esac
"$DIR/linht-view" "$@"
