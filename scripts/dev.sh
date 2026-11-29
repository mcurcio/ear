#!/usr/bin/env bash
# scripts/dev.sh <command> [args...]
#
# Runs a command in EAR's build image (docker/Dockerfile), in this checkout, as the calling
# user, and exits with the command's status. EAR builds and is tested only on Linux; this is
# how a Mac (or any Linux host without the packages) builds it, and CI runs its build the same
# way. For example:
#
#   scripts/dev.sh make test
#   scripts/dev.sh make test CMAKE_ARGS=-DFETCHCONTENT_SOURCE_DIR_BOOST=/path/to/boost-src
#   scripts/dev.sh make web-test
#   EAR_DEV_PUBLISH=5173:5173 scripts/dev.sh bash -c 'cd web && npm run dev -- --host 0.0.0.0'
#
# Mounts: the main checkout (the parent of git's common directory) at the same path inside the
# container, so every worktree under it, its .cache/ and the absolute paths CMake records in
# out/ are the same inside and out. A worktree outside the main checkout is mounted too.
#
# Image: docker/Dockerfile's dev target, built on every run and tagged ear-dev (Docker's layer cache
# makes an unchanged Dockerfile a no-op), so the image always matches the checkout. CI builds
# the image itself (with its own cache) and names it in EAR_DEV_IMAGE, which skips the build.
#
# ccache: CCACHE_DIR is the main checkout's .cache/ccache (gitignored), shared by every
# worktree and cached by CI. npm's cache (npm_config_cache) is the main checkout's .cache/npm
# the same way.
#
# git: every repository counts as safe (GIT_CONFIG_*), because Docker Desktop's mount can show a clone FetchContent
# made as another user's, which git otherwise refuses.
#
# Ports: EAR_DEV_PUBLISH, when set, is passed to docker run as --publish (for example 5173:5173
# for the editor's dev server, or 7777:7777 for ear's control port).
#
# More docker run arguments: EAR_DEV_DOCKER_ARGS, when set, is split on spaces and passed to docker
# run before the image (scripts/cloud-dev.sh passes the host's network and a proxy this way).
#
# The container's lifetime is the client's. The command runs under --init (Docker's tini as PID 1),
# and, without a terminal, under a guard that ends it when the docker client goes away. Without
# them a killed client left its container building into out/ beside the next build (two builds in
# one out/ race on ranlib and corrupt a library), for two reasons:
#
# - A signal can be passed on only by a client that is alive to catch it: docker run forwards
#   SIGTERM and SIGINT to the container (--sig-proxy, the default), but a client killed by SIGKILL
#   forwards nothing, and --rm removes a container only once it exits, so it ran on to the end.
# - The command was the container's PID 1. make takes SIGTERM by stopping its recipe and raising
#   the signal again at its default action, which the kernel ignores for a PID namespace's init:
#   make then stays, with no children, spinning a core, until the container is killed. Under tini
#   make is not PID 1 and dies as it means to.
#
# The guard (no terminal; the usual case for scripts, agents and CI): docker run gets --interactive
# and, as its standard input, a FIFO it alone holds open for both reading and writing, which never
# yields data or an end of file while the client lives. When the client dies, however it dies, the
# daemon closes the container's standard input (docker run -i attaches it once), and the guard
# (scripts/dev-guard.sh, which started the command and reads that input) sends the command SIGTERM,
# gives it 10 s and exits, and the kernel kills whatever is left in the container with its PID 1. A signal
# docker stop or the client passes on reaches the command as SIGTERM through the guard. The
# command's own standard input is /dev/null, as it was before the guard (without a terminal,
# scripts/dev.sh never passed its standard input on). With a terminal (scripts/dev.sh bash) the
# command has the terminal and no guard; closing the terminal is the operator's business.
#
# One make per checkout: a command that is make (scripts/dev.sh make test, and any other make
# target) owns out/, so its container is named for the checkout, ear-dev-<folder>-<cksum of the
# checkout's path>, and a second one while it runs is refused, naming the running container and how
# to stop it (docker stop <name>), before anything starts. Docker's container names are unique, so
# two that start at once cannot both run: the second fails with docker's name conflict. A container
# of that name that is not running (left by a daemon that died) is removed first. Other commands
# (bash, ctest, a test binary) may run beside a build and are not named. EAR_DEV_EXCLUSIVE=1 names
# any command (one that writes out/ by another route), EAR_DEV_EXCLUSIVE=0 names none. Every
# container carries the label ear.dev.checkout=<checkout path>, so
#
#   docker ps --filter label=ear.dev.checkout=$PWD
#
# lists this checkout's; the label ear.dev.command holds the command as given.
set -euo pipefail

if [[ $# -eq 0 ]]; then
	echo "usage: $0 <command> [args...]" >&2
	exit 2
fi

checkout=$(cd "$(dirname "${BASH_SOURCE[0]}")/.." && pwd -P)
main_checkout=$(dirname "$(git -C "$checkout" rev-parse --path-format=absolute --git-common-dir)")

mounts=(--volume "$main_checkout:$main_checkout")
case "$checkout/" in
	"$main_checkout"/*) ;;
	*) mounts+=(--volume "$checkout:$checkout") ;;
esac

image=${EAR_DEV_IMAGE:-}
if [[ -z $image ]]; then
	image=ear-dev
	docker build --quiet --target dev --tag "$image" --file "$checkout/docker/Dockerfile" "$checkout" >/dev/null
fi

# An interactive terminal gets one inside too (for a shell: scripts/dev.sh bash).
tty=()
if [[ -t 0 && -t 1 ]]; then
	tty=(--interactive --tty)
fi

publish=()
if [[ -n ${EAR_DEV_PUBLISH:-} ]]; then
	publish=(--publish "$EAR_DEV_PUBLISH")
fi

more=()
if [[ -n ${EAR_DEV_DOCKER_ARGS:-} ]]; then
	read -r -a more <<<"$EAR_DEV_DOCKER_ARGS"
fi

# The command as given, for the label that a refusal below shows.
given=$*

# One make per checkout (the header).
exclusive=${EAR_DEV_EXCLUSIVE:-}
if [[ -z $exclusive ]]; then
	exclusive=0
	[[ $1 == make ]] && exclusive=1
fi
name=()
if [[ $exclusive == 1 ]]; then
	folder=$(basename "$checkout")
	folder=${folder//[^a-zA-Z0-9_.-]/-}
	container=ear-dev-$folder-$(printf %s "$checkout" | cksum | cut -d ' ' -f 1)
	running=$(docker ps --filter "name=^$container\$" --format '{{.Label "ear.dev.command"}}, started {{.RunningFor}}')
	if [[ -n $running ]]; then
		echo "$0: a build is already running in this checkout, in container $container ($running)." >&2
		echo "$0: two builds in one out/ corrupt it. Wait for that one, or stop it: docker stop $container" >&2
		exit 1
	fi
	docker rm "$container" >/dev/null 2>&1 || true # not running: left by a daemon that died
	name=(--name "$container")
fi

# The guard (the header): without a terminal, the container ends when the client does.
guard=()
if [[ ${#tty[@]} -eq 0 ]]; then
	fifo=$(mktemp -d)
	mkfifo "$fifo/stdin"
	exec 0<>"$fifo/stdin"
	rm -r "$fifo"
	guard=(--interactive)
	set -- bash "$checkout/scripts/dev-guard.sh" "$@"
fi

mkdir -p "$main_checkout/.cache/ccache" "$main_checkout/.cache/npm"
exec docker run --rm --init ${tty[@]+"${tty[@]}"} ${guard[@]+"${guard[@]}"} ${name[@]+"${name[@]}"} \
	--label "ear.dev.checkout=$checkout" --label "ear.dev.command=$given" \
	${publish[@]+"${publish[@]}"} "${mounts[@]}" \
	${more[@]+"${more[@]}"} \
	--user "$(id -u):$(id -g)" \
	--env HOME=/tmp \
	--env CCACHE_DIR="$main_checkout/.cache/ccache" \
	--env npm_config_cache="$main_checkout/.cache/npm" \
	--env GIT_CONFIG_COUNT=1 \
	--env GIT_CONFIG_KEY_0=safe.directory \
	--env 'GIT_CONFIG_VALUE_0=*' \
	--workdir "$checkout" \
	"$image" "$@"
