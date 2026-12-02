#!/usr/bin/env bash
# scripts/nqptp-image-smoke.sh <image>
#
# Checks an nqptp image (docker/Dockerfile's run-nqptp target, published as ghcr.io/mcurcio/ear-nqptp) the way it
# ships, and exits non-zero on the first check that fails. CI runs it on the image it builds
# (.github/workflows/test.yml):
#
#   docker build --target run-nqptp --tag ear-nqptp:ci --file docker/Dockerfile . && scripts/nqptp-image-smoke.sh ear-nqptp:ci
#
# As the image's own user (no --user): the user is uid 10001 (ear's); nqptp's licence is in /opt/ear/licenses/nqptp;
# nqptp -V names shared-memory version 11, the one the run image's shairport-sync reads. Then nqptp itself, with every
# capability dropped but NET_BIND_SERVICE and ports below 1024 privileged (Docker's own default lets any user bind
# them, which would prove nothing): it is up once its control port (localhost UDP 9000, opened after PTP's 319 and
# 320, whose bind failing ends nqptp) makes the channel a control message asks for, /dev/shm/ear-smoke. The message
# is sent again until then, as test/system/nqptp.hpp does: nothing says when nqptp starts listening. A deadline only
# fails the check.
set -euo pipefail

image=${1:?usage: $0 <image>}

fail() {
	echo "nqptp-image-smoke: $*" >&2
	exit 1
}

user=$(docker run --rm --entrypoint id "$image" -u)
[[ $user == 10001 ]] || fail "the image's user is $user, not 10001"

docker run --rm --entrypoint test "$image" -s /opt/ear/licenses/nqptp/LICENSE ||
	fail "no licence at /opt/ear/licenses/nqptp/LICENSE"

version=$(docker run --rm "$image" -V)
echo "nqptp -V: $version"
[[ $version == *smi11* ]] || fail "nqptp -V does not name shared-memory version 11 (smi11)"

container=$(docker run --detach --cap-drop ALL --cap-add NET_BIND_SERVICE \
	--sysctl net.ipv4.ip_unprivileged_port_start=1024 "$image")
trap 'docker rm --force "$container" >/dev/null' EXIT
docker exec "$container" bash -c '
	deadline=$((SECONDS + 30))
	until [[ -e /dev/shm/ear-smoke ]]; do
		((SECONDS < deadline)) || { echo "nqptp made no channel in 30 s" >&2; exit 1; }
		printf "/ear-smoke T" >/dev/udp/127.0.0.1/9000 2>/dev/null || true
		sleep 0.1
	done' || fail "nqptp did not come up: $(docker logs "$container" 2>&1)"
ports=$(docker exec "$container" cat /proc/net/udp)
for port in 013F 0140; do # 319 and 320
	grep -q ":$port 00000000:0000 07" <<<"$ports" || fail "nqptp holds no UDP port $((16#$port)): $ports"
done
echo "nqptp-image-smoke: $image passes"
