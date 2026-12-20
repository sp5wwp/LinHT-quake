#!/bin/sh
# Copy out/q3 and the OpenArena data to /home/q3 on the LinHT.
#   ./deploy.sh [ssh-target]      (default: linht)
set -e
cd "$(dirname "$0")"
T=${1:-linht}
tar -C out/q3 -cf - . | ssh "$T" 'mkdir -p /home/q3/home/baseoa /home/q3/data && tar -C /home/q3 -xf -'
if ! ssh "$T" 'ls /home/q3/data/baseoa/pak0.pk3' >/dev/null 2>&1; then
	tmp=$(mktemp -d)
	unzip -q cache/openarena-0.8.8.zip 'openarena-0.8.8/baseoa/*.pk3' -d "$tmp"
	tar -C "$tmp/openarena-0.8.8" -cf - baseoa | ssh "$T" 'tar -C /home/q3/data -xf -'
	rm -rf "$tmp"
fi
echo "deployed to $T:/home/q3"
