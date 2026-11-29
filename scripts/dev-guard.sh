#!/usr/bin/env bash
# scripts/dev-guard.sh <command> [args...]
#
# scripts/dev.sh's guard, run inside its container when there is no terminal: it runs the command
# (standard input /dev/null) and ends it when the docker client goes away, which it learns from
# the end of its own standard input. scripts/dev.sh's header says why and how; this is not meant to
# be run by hand.
set -uo pipefail

exec 3<&0
"$@" </dev/null 3<&- &
command=$!
# Through 3: an asynchronous command's own standard input is /dev/null in a script.
cat <&3 >/dev/null &
client=$!
exec 3<&-

# docker stop, or a signal the client passes on, reaches tini, which passes it here.
trap 'kill -s TERM "$command" 2>/dev/null' TERM INT HUP

while :; do
	ended=
	wait -n -p ended "$command" "$client"
	status=$?
	[[ -n ${ended-} ]] && break # else a trapped signal cut the wait short
done
if [[ $ended == "$command" ]]; then
	kill "$client" 2>/dev/null
	exit "$status"
fi

echo "scripts/dev-guard.sh: the docker client went away; stopping $1" >&2
kill -s TERM "$command" 2>/dev/null
sleep 10 &
wait -n "$command" $!
exit 143 # and the kernel kills what is left with the container's PID 1
