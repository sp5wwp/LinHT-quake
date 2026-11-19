#!/bin/sh
# Laptop side: LinHT game audio -> speakers (PipeWire loopback) + video/input window.
# Run from a graphical session: ~/Desktop/quake/linht-view/play.sh [linht-view args]
DIR=$(dirname "$(readlink -f "$0")")
SRC=$(pactl list short sources | awk '/LinHT_Q3/ && /alsa_input/ {print $2; exit}')
if [ -n "$SRC" ]; then
	pw-loopback --capture-props="target.object=$SRC node.description=LinHT-Q3-in" \
	            --playback-props="node.description=LinHT-Q3-out" &
	LOOP=$!
	trap 'kill $LOOP 2>/dev/null' EXIT INT TERM
	echo "audio: $SRC -> default output"
else
	echo "audio: LinHT Q3 source not found (gadget down?), video only"
fi
"$DIR/linht-view" "$@"
