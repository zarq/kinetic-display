#!/bin/sh
# Tries a change on a running frame, without a card or flashing: compiles
# zandtafel.c for the frame (armv7 musl, in Docker), checks it still draws
# what the page draws, copies it over SSH and restarts the service.
#
#   frame/deploy.sh 192.168.3.125     build, check, copy, restart
#   frame/deploy.sh --build           build and check only, into frame/out/
#
# Only the program: its service, its font and the rest of the frame come with
# the card image (vphoto-frame-linux, branch pixstar). That image takes the
# commit of this repository it pins as a submodule, not this working copy:
# push, then bump the submodule there to keep a change. Extra ssh options:
# FRAME_SSH_OPTS.
set -eu
here=$(cd "$(dirname "$0")" && pwd)
host=${1:?usage: frame/deploy.sh ADDRESS | --build}
version=$(git -C "$here" describe --always --dirty 2>/dev/null || echo unknown)

docker build -q --platform linux/arm/v7 -t kinetic-display-frame-cc "$here" >/dev/null
docker run --rm --platform linux/arm/v7 -v "$here:/src" kinetic-display-frame-cc sh -euc "
	make -s -B -C /src OUT=/src/out VERSION=$version
	/src/check.sh /src/out/zandtafel"
echo "built $version: $(wc -c < "$here/out/zandtafel" | tr -d ' ') bytes"
[ "$host" = --build ] && exit 0

ssh_() { ssh ${FRAME_SSH_OPTS:-} -o BatchMode=yes "root@$host" "$@"; }
ssh_ 'cat > /usr/bin/zandtafel.new && chmod 755 /usr/bin/zandtafel.new' < "$here/out/zandtafel"
ssh_ 'rc-service zandtafel stop >/dev/null 2>&1; mv /usr/bin/zandtafel.new /usr/bin/zandtafel && sync &&
	rc-service zandtafel start; sleep 2; grep zandtafel /var/log/messages | tail -n 3'
