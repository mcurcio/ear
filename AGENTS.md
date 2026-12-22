# AGENTS.md

This file guides coding agents working in this repository. It says how to build, test and change
ear, and where everything else is written down; it does not describe ear itself, which the library
docs in `docs/` do.

## What this is

EAR ("Einstein Audio Router") is a C++23 program for Linux that runs PipeWire's audio engine inside
its own process and builds an audio graph from its graph file, `ear.conf` (written in the knobly
language, mcurcio/knobly). It starts the nodes the file names, of the built-in types that
[`docs/node-types.md`](docs/node-types.md) lists (sources, cards, streams and recorders such as `white`, `tone`, `card`,
`rtp`, `sendspin`, `airplay`, `file` and `player`, and processing such as `gain`, `mix`, `eq`, `limiter` and `compressor`),
links their ports as the file's routes say, prints a JSON record for every change, and
keeps the file live: edits made through its control port (7777: a graph editor and JSON-RPC) are
applied and written back into `ear.conf`, and hand edits are applied and shown in the editor. It
ships as a container image published from GitHub Actions.

## Where things are documented

| What | Where |
|---|---|
| How ear works, as built: architecture, the graph file, node types, writing a node type, the control port, standard output's records, the engine, the editor, testing | `docs/` ([`docs/README.md`](docs/README.md) is the index and reading order) |
| The timing model: one tick at one graph rate, clocks and rate conversion only in edge nodes | [`docs/architecture.md#the-timing-model`](docs/architecture.md#the-timing-model) (as built, and where the code still departs); its unbuilt part, the converter's set and tracked modes, is in [`docs/design/slice-3c-remainder.md`](docs/design/slice-3c-remainder.md) |
| Designs for work not built yet (what slices 3c, 5 and 6 left, cards and the clock) | [`docs/design/`](docs/design/README.md) |
| Working guides for specific jobs | Optional guides for coding agents, in `.claude/skills/`: `pipewire-engine` (changing `src/pipewire/` or `engine.conf`, engine traps), `control-port` (talking to port 7777), `sendspin` (pairing and operating a `sendspin` node, the protocol library), `ear-on-talos` (the image on Talos with the MOTU 24Ao, FPP's RTP stream, `sendspin` and `airplay` nodes in a pod) |
| Research notes | `docs/research/` (`motu-24ao-drivers/`: MOTU's macOS driver against `snd-usb-motu`, and the 24Ao's USB descriptors) |

Rules for the docs:

- **Every fact has one home.** The library docs describe ear as built; a change to the code
  changes the page that describes it in the same commit. Point at a page (by heading anchor, as
  `docs/engine.md#drive-and-fade`) rather than repeat it.
- **Design docs are for unbuilt work only.** When a slice is built, its design page is deleted in
  the same change and what lasts of it (how it works, why) moves into the library docs. Code
  comments never cite a design page's section numbers or decision ids for built work; they say the
  reason plainly or point at a library doc.
- **The wire changes in one commit with its description**: `docs/control-port.md`, the fixtures in
  `test/protocol/`, `src/control/` and `web/src/protocol.ts` together
  ([`docs/control-port.md#changing-the-wire`](docs/control-port.md#changing-the-wire)).

## Build, run and test

EAR builds and runs on Linux only (it links PipeWire); configure stops on any other platform. Build
and test in the project's image, `docker/Dockerfile` (Debian 13 "trixie": PipeWire 1.4.2, GCC 14,
CMake 3.31), through `scripts/dev.sh`, which builds the image when the Dockerfile changed, mounts
the checkout at the same path and runs the command as you (its header says how). Its container ends
with its docker client, however the client dies, and a second `make` in one checkout is refused while
one runs, naming the container to stop (the header says why). On a Mac this is
the only way to build; it needs Docker.

```bash
scripts/dev.sh make test          # configure Debug with -DBUILD_TESTS=ON, build everything, run ctest
scripts/dev.sh make debug         # configure Debug with -DBUILD_TESTS=OFF and build ear
scripts/dev.sh make release       # same with Release
scripts/dev.sh make JOBS=4 test   # JOBS sets build and ctest parallelism (default: the CPU count)
scripts/dev.sh make clean         # rm -rf out
scripts/dev.sh make test CMAKE_ARGS=-DFETCHCONTENT_SOURCE_DIR_BOOST=<path>/.cache/deps/boost-src
scripts/dev.sh make web           # npm ci, then build the graph editor into web/dist
scripts/dev.sh make web-test      # npm ci, typecheck, vitest, build
scripts/dev.sh make format        # clang-format -i over the tracked C++ under src/ and test/
scripts/dev.sh make format-check  # the same, failing on any file it would change (CI's format job)
scripts/dev.sh make docs-check    # every link into the docs resolves (CI's format job; needs only python3 and git)
scripts/dev.sh bash               # a shell in the image

scripts/dev.sh ctest --test-dir out -R "lands on left" --output-on-failure   # one test, by name regex
scripts/dev.sh out/src/nodes/white/ear_node_white_tests "[white]"          # one suite, by Catch tag

./out/ear                                                  # ./config/ear.conf; file nodes write into ./recordings
./out/ear --config-dir ~/ear-config --web-root web/dist    # another graph file folder; the editor built by make web
./out/ear --runtime-dir /run/ear                           # programs' and pipe receivers' FIFOs and files in your folder
node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc graph.get   # one control-port call from a script
```

**In a Claude Code cloud session** use `scripts/cloud-dev.sh` wherever this page says
`scripts/dev.sh` (`scripts/cloud-dev.sh make test`). The session reaches the network only through
an HTTPS proxy with its own CA, so plain `scripts/dev.sh` cannot build the image, and configure
cannot download one dependency's archive; the script's header says what it does about each (it
starts the Docker daemon, builds `ear-dev` from a copy of the Dockerfile that trusts the proxy,
and fetches mdns by git). The first run builds the image and fetches every dependency, about 15
minutes; `make test` then takes about 15 more on the session's four cores.

`ear --help` lists the flags; [`docs/architecture.md#boot-and-stop`](docs/architecture.md#boot-and-stop)
says what each does and how ear boots and stops. `ear` reads `engine.conf` from beside its own
binary.

Toolchain notes:

- CMake 3.28 or newer (the `$<COMPILE_ONLY:...>` link and `FetchContent`'s `EXCLUDE_FROM_ALL`),
  pkg-config, `libpipewire-0.3`, `libspa-0.2` and their run-time modules, `sndfile`, FFmpeg's `libavformat`, `libavcodec`,
  `libavutil` and `libswresample` (the `player` node decodes and resamples with them), and `git` (it
  clones the `sendspin` node's dependencies); the Dockerfile's comments say why each package is
  there. Configure names every pkg-config package it did not find.
- Build output goes to `out/` (gitignored). A post-build step copies the binary to `out/ear`, and
  configure copies `src/pipewire/engine.conf` beside it to `out/engine.conf`.
- `JOBS`, not `make -jN`, sets the build's parallelism, and configure runs only when
  `out/CMakeCache.txt` lacks the target's build type and `BUILD_TESTS` value or `CMAKE_ARGS` is
  given (the `Makefile` says why).
- Boost 1.92.0 (pinned by SHA-256): `program_options` is its only compiled library, and Beast and
  Asio (header-only) serve the control port; configure fails naming Beast if it is not there. Its
  source tree is kept in `.cache/deps/boost-src/` (about 800 MB, gitignored), which `make clean`
  keeps; `cmake/KeptFetchContent.cmake` says when a kept tree is reused and when it is fetched
  again. Each checkout keeps its own: a worktree with no `CMAKE_ARGS` fetches and keeps its own
  copy, so point `CMAKE_ARGS` at a tree another checkout already keeps (as above); the main
  checkout may have none. Bump Boost by changing `boost_url` and `boost_sha256` in
  `CMakeLists.txt` together.
- knobly has one pin for C++ and JS, `cmake/knobly.json`: its `version` (the one constant), the
  URL templates of the C++ release asset, the npm tarball and the release's `SHA256SUMS`
  (`cppUrl`, `jsUrl`, `sumsUrl`: knobly's release naming, `{version}` replaced by the version),
  the SHA-256 of the C++ asset (`cppSha256`) and the SHA-512 integrity of the npm tarball
  (`jsIntegrity`). Configure reads it
  and fetches `knobly-cpp-<version>.tar.gz` (`CMakeLists.txt` and `include/` with the generated
  headers) by URL and SHA-256, kept in `.cache/deps/knobly-src/` as Boost's is, and copies its
  licence to `out/licenses/`; ear adds it as a subproject in compiled mode
  (`src/config/knobly_implementation.cpp`), and only `ear_config` links it.
  `CMAKE_ARGS=-DFETCHCONTENT_SOURCE_DIR_KNOBLY=<path>` names another tree, which must stamp the
  same version. npm cannot read the pin, so `web/package.json` and `web/package-lock.json` repeat
  the URL and integrity, and two checks hold them to it: configure stops naming each mismatch, and
  `node scripts/knobly-pin.mjs --check` (first in `make web-test`) does the same. Bump knobly with
  `scripts/dev.sh node scripts/knobly-pin.mjs <version>`, which downloads both assets, checks them
  against the release's `SHA256SUMS`, runs `npm install` of the tarball in `web/` and only then
  rewrites the pin, putting all three files back on any failure; the script's header says the rest.
- The `sendspin` node's fetched dependencies are in `cmake/SendspinDeps.cmake`, each at a full
  commit or by SHA-256: sendspin-cpp (with `cmake/sendspin-listener.patch`,
  `sendspin-starved-floor.patch` and `sendspin-late-chunk.patch`; a failed apply, or a tree without
  one, stops configure), ArduinoJson, IXWebSocket (likewise,
  `cmake/ixwebsocket-limits.patch`), micro-flac and noise-c. Each is kept in `.cache/deps/` as
  Boost's is, and `ear_node_sendspin` is the only library that sees them. mjansson/mdns (one
  header) is `ear_mdns`'s, in `cmake/MdnsDeps.cmake` by SHA-256 and kept the same way, and only
  `ear_mdns` sees it. Configure copies all their licences to `out/licenses/`. With
  `BUILD_TESTS=ON` configure stops naming `EAR_SENDSPIN_SERVER_PYTHON` when the image's
  `/opt/sendspin-server/bin/python` (the real Sendspin server the tests run against,
  `test/sendspin/requirements.txt`) is missing.
- The `airplay` node runs shairport-sync, which no Debian release carries at the version it needs:
  `docker/Dockerfile`'s throwaway `shairport-sync` stage builds it from source at
  `SHAIRPORT_SYNC_COMMIT` (the pin's one home; its comment says how to bump it, with the same
  `build(deps)` message), and the `dev` and `run` images copy in its binary as
  `/usr/local/bin/shairport-sync` (built with AirPlay 2), with its run-time libraries (and in `run`,
  its licences under `/opt/ear/licenses/shairport-sync/`). The throwaway `nqptp` stage builds nqptp at
  `NQPTP_COMMIT` (the pin's one home; bump it with shairport-sync, to a tag speaking the shared-memory
  version that shairport-sync reads), and only `dev` copies it in, as `/usr/local/bin/nqptp`, for the
  AirPlay 2 tests. The `dev` image also holds `/opt/airplay-sender`, the
  scripted AirPlay 1 sender's venv (`test/airplay/requirements.txt`, pinned by hash for both
  architectures, wheels only; `test/airplay/requirements.in` and its header say how to regenerate
  it). With `BUILD_TESTS=ON` configure stops naming `EAR_AIRPLAY_SENDER_PYTHON`,
  `EAR_SHAIRPORT_SYNC` or `EAR_NQPTP` when one is missing.
- ccache is the image's compiler launcher; `scripts/dev.sh` points `CCACHE_DIR` at the main
  checkout's `.cache/ccache`, shared by every worktree.
- The graph editor (`web/`) builds with the image's Node.js 24 (`web/.nvmrc`);
  `web/package-lock.json` pins its packages and `npm ci` installs exactly those. npm's cache is the
  main checkout's `.cache/npm`. Every package comes from the npm registry but one: knobly (its
  highlighter), which `web/package.json` names by its GitHub Release tarball's URL and the lock by
  its SHA-512, since GitHub Packages wants a token even to read; both follow `cmake/knobly.json`,
  the C++ side's pin too ([`docs/editor.md`](docs/editor.md#highlighting)). Developing it with hot reload: [`docs/editor.md`](docs/editor.md#developing-it).

## Repository layout

| Path | Holds |
|---|---|
| `src/<package>/` | One C++ package each (`core`, `runtime`, `folder`, `pipewire`, `output`, `mdns`, `dsp`, `control`, `config`, `server`, `all_node_types`), with its own `CMakeLists.txt`, public headers in `include/ear/<package>/` and tests in `tests/` |
| `src/nodes/<type>/` | One node type each, its own library; a folder here registers its type and nothing else names it ([`docs/writing-a-node-type.md`](docs/writing-a-node-type.md) is how to add or remove one) |
| `src/main.cpp` | The composition root: wiring, boot and stop order, glue |
| `web/` | The graph editor; shares no code with the C++, only the wire format and `test/protocol/` |
| `test/` | `protocol/` (the wire's fixtures), `system/` (end-to-end tests through `out/ear`), `nodes/` (what holds for every type), `support/` |
| `cmake/`, `scripts/`, `docker/` | Build helpers and pins, dev and CI scripts, the images |
| `vendor/` | Vendored code (below) |

The packages, what each owns and must never do, and the dependency rules are in
[`docs/architecture.md#packages`](docs/architecture.md#packages); keep them: dependencies point
one way, an interface lives with the package that consumes it, no node type links another, nor
a package only `main.cpp` links (configure refuses each), and no Boost, knobly or sendspin-cpp type
appears in a public header.

## Conventions

- **Style.** `.clang-format` (tabs for indent, 120 columns) over the tracked C++ under `src/` and
  `test/`; run `make format` before committing, as CI's `format` job fails on any file it would
  change. There is no lint config.
- **Tests.** Tests are event-gated: they wait for the
  event they need, and a deadline only fails a test. Nothing is skipped: a test that cannot run
  fails naming why. Verify audio in the tests, never on real hardware. A timing test that fails on
  a loaded host is rerun alone before the code is suspected. The rules and what each suite proves:
  [`docs/testing.md`](docs/testing.md).
- **Links.** `make docs-check` (`scripts/check-doc-links.py`) fails on a Markdown link, an anchor
  or a comment's `docs/<page>.md#<anchor>` citation whose page or heading is gone. Run it after
  renaming a heading or deleting a page; CI's `format` job runs it.
- **Comments** say why, and cite the library doc that holds the rule (by heading anchor), never a
  review record, a step or a decision id.

### Commits, CI and releases

- **Conventional Commits.** Releases are automatic: merging a pull request to `master` is the
  release. A squash-merge counts only its title, so the title must be a Conventional Commit.
  After the checks pass on that push, `test.yml`'s `release` job runs semantic-release
  (`.releaserc.json`, its tooling pinned in the root `package.json` and `package-lock.json`,
  under `web/.nvmrc`'s Node): the commits since the last `v*` tag decide the bump (`fix` a patch,
  `feat` a minor, `build(deps)` a patch, `!` or `BREAKING CHANGE:` a major, other types none; the
  notes list Features, Bug Fixes, Performance, Reverts and Dependencies and hide every other
  type). It appends the notes to `CHANGELOG.md`, commits that as `chore(release): <version> [skip
  ci]`, tags it `v<version>` and makes the GitHub Release. The version is the tag; no file holds
  it. Never tag or version by hand, with one exception: if the release job fails after it pushed
  the `CHANGELOG.md` commit and tag (making the GitHub Release failed), a rerun finds `master`
  ahead and releases nothing, and nothing reruns from the new head; make that GitHub Release by
  hand from its `CHANGELOG.md` section (`gh release create v<version> --verify-tag`). That
  version's image is then not published.
- **CI** (`.github/workflows/test.yml`) runs on every pull request and every push to `master`, four
  `ubuntu-24.04` jobs in parallel: `test` (builds the dev image with buildx, layers in GitHub's
  cache, restores the fetched trees and ccache, runs `scripts/dev.sh make test` with
  `EAR_DEV_IMAGE=ear-dev`, and uploads ctest's logs as `ctest-output` on failure), `web` (`make
  web-test`), `format` (`make format-check` and `make docs-check`) and `image` (checks `scripts/version-tags.sh`, builds
  the run image and runs `scripts/image-smoke.sh` on it, then the nqptp image and
  `scripts/nqptp-image-smoke.sh`). On a push to `master`, once all four
  pass, `release` and then `publish` run: `publish` pushes the run image to
  `ghcr.io/mcurcio/ear`, built from the release's tag (else the merged commit) and tagged
  `master`, `sha-<merged commit>` and one version per `v*` tag on it (`scripts/version-tags.sh`), and the
  nqptp image to `ghcr.io/mcurcio/ear-nqptp` under the same tags.
  A newer push cancels a pull request's run, never a `master` run. The workflow's comments give
  the reasons for each step and cache.
- **Dependabot** (`.github/dependabot.yml`) opens weekly, grouped updates for `web/`'s and the root's
  npm packages, the Dockerfile's base images and the workflow's actions, with `build(deps)`,
  `build(deps-dev)` or `ci` titles so they release as the rules above say; the file's header names
  the pins it leaves to their own bump scripts.
- **Community files**: `SECURITY.md` (private reporting, and what ear trusts), `CODE_OF_CONDUCT.md`,
  the issue forms in `.github/ISSUE_TEMPLATE/` and `.github/pull_request_template.md`. A change to
  what CONTRIBUTING.md asks of a change updates the PR template's checklist with it.
- **The images.** `docker/Dockerfile` has four targets, `dev` (the build and test image),
  `build` (`make release` and the editor's build), `run` (what ships) and `run-nqptp` (nqptp alone,
  AirPlay 2's timing service, which the operator runs beside ear and which ships beside `run` at the
  same tags: both [`docs/architecture.md#the-container-image`](docs/architecture.md#the-container-image)),
  and two throwaway stages, `shairport-sync` and `nqptp` (copied into `dev`, for the tests, so `build`
  inherits it, and into `run-nqptp`; `run` never has it). To check the images locally:

  ```bash
  docker build --target run --tag ear:local --file docker/Dockerfile .
  scripts/image-smoke.sh ear:local   # what CI checks: user, no compiler, files, ear.conf, graph.get, graphFile.get, types.get
  docker build --target run-nqptp --tag ear-nqptp:local --file docker/Dockerfile .
  scripts/nqptp-image-smoke.sh ear-nqptp:local   # user, licence, nqptp -V says smi11, 319 and 320 bound
  ```

### Vendored and fetched code

`vendor/json` (nlohmann) and `vendor/catch` (Catch 2.12.2) are used; `vendor/jsonrpccxx`,
`vendor/jsonrpc` and `vendor/libjsonrpc` are not built (the control port has its own JSON-RPC code
in `ear_control`; removing them is deferred). All were added with `git subtree`; leave them alone
unless you are updating a dependency. Update one with `git subtree pull --prefix vendor/<x> <repo>
<ref> --squash -m "build(deps): upgrade <X> to <a.b.c>"`: with `--squash` the upstream commits
never enter ear's history, so the release notes get only the merge commit's message (one
Dependencies line and a patch release); the squash commit's own message is not a Conventional
Commit, so it is ignored. Bumps of the fetched dependencies (Boost's `boost_url` and
`boost_sha256`, knobly's `cmake/knobly.json` through `scripts/knobly-pin.mjs`, those in
`cmake/SendspinDeps.cmake` and `cmake/MdnsDeps.cmake`, and `SHAIRPORT_SYNC_COMMIT` in `docker/Dockerfile`) use the same message: `build(deps): upgrade knobly to <x>`. The
subtrees were first added without `--squash`, so their upstream histories are in ear's history;
the baseline tag `v0.0.0` on cb6d71f64c (the last `git subtree add`, 2020-05-27) ends them, since
semantic-release reads only the commits after the last `v*` tag. PipeWire, alsa-lib and libsndfile
come from the image's Debian packages. Bumping PipeWire: the `pipewire-engine` skill.
