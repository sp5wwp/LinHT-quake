#!/bin/sh
# LinHT has no cooling device on its only thermal zone (passive trip 95 C does
# nothing, critical 100 C powers off). Log CPU temperature every 2 s and pause
# the game (SIGSTOP) at >= 85 C, resume at <= 75 C.
LOG=${LOG:-/root/q3/temp.log}
P="ioquake3 cc1 cc1plus"
paused=0
while :; do
	c=$(( $(cat /sys/class/thermal/thermal_zone0/temp 2>/dev/null || echo 0) / 1000 ))
	echo "$(date +%T) $c $(cut -d' ' -f1 /proc/loadavg) paused=$paused" >> $LOG
	if [ $c -ge 85 ] && [ $paused = 0 ]; then
		for p in $P; do pkill -STOP -x $p; done; paused=1; logger -t thermwatch "paused at ${c} C"
	elif [ $c -le 75 ] && [ $paused = 1 ]; then
		for p in $P; do pkill -CONT -x $p; done; paused=0; logger -t thermwatch "resumed at ${c} C"
	fi
	sleep 2
done
