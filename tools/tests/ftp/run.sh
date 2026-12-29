#!/usr/bin/env bash
# Pi4000 v1.99 (issue #71): FTP in the old "active" way through the Amiga's router.
# Real programs of Linux on both sides: curl and a client with one connection for
# many PORT lines (client.py), pyftpdlib as the server, router.c = bm_anet.c between.
# Needs root, /dev/net/tun, curl, python3 with pyftpdlib. usage: run.sh
set -u
cd "$(dirname "$0")"
A=../../../machine/arm; T=$(mktemp -d); U=unshare
sed 's/__asm__ volatile(/ASMSTUB(/' $A/bm_anet.c > "$T/bm_anet_host.c"
gcc -O1 -g -w -DBM_ANET_HOST_TEST '-DASMSTUB(...)=((void)0)' -I../net -I$A -o "$T/router" router.c "$T/bm_anet_host.c" || exit 1
mkdir "$T/srv"; head -c 3000000 /dev/urandom > "$T/srv/big.bin"; for i in $(seq 1 40); do echo "file $i" > "$T/srv/f$i.txt"; done; mkdir "$T/srv/up"
cat > "$T/inside.sh" <<'I'
T=$1; LOSS=$2; export LOSS
ip link set lo up
$T/router > $T/router.log 2>&1 & R=$!
for i in $(seq 1 50); do grep -q ready $T/router.log && break; sleep .1; done
unshare -n sleep 200 & S=$!; sleep .3                 # the Amiga: a network of its own
ip link set amiga netns $S
ip link set wlan address 02:00:00:00:00:99; ip addr add 10.88.0.1/24 dev wlan; ip link set wlan up
nsenter -t $S -n sh -c 'ip link set lo up; ip addr add 10.0.2.15/24 dev amiga; ip link set amiga up; ip route add default via 10.0.2.2; sysctl -qw net.ipv4.ip_local_port_range="1024 1999"'
python3 server.py $T/srv > $T/server.log 2>&1 & V=$!
sleep 1
nsenter -t $S -n python3 client.py $T; RC=$?
kill $V $R $S 2>/dev/null
exit $RC
I
bad=0
for loss in 0 40; do
  echo "== every ${loss}th packet lost"; rm -f "$T"/srv/up/*
  unshare -n -m bash "$T/inside.sh" "$T" $loss || bad=1
done
grep "ANET\] FTP" "$T/router.log" | head -2
rm -rf "$T"
[ $bad = 0 ] && echo PASS || { echo FAILED; exit 1; }
