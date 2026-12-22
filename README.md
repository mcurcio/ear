<p align="center">
  <img src="docs/assets/logo.svg" alt="ear" width="520">
</p>

<p align="center">
  <b>Einstein Audio Router</b>: a live audio graph for Linux, built on PipeWire.<br>
  <a href="https://github.com/mcurcio/ear/actions/workflows/test.yml"><img src="https://github.com/mcurcio/ear/actions/workflows/test.yml/badge.svg?branch=master" alt="CI"></a>
  <a href="https://github.com/mcurcio/ear/releases"><img src="https://img.shields.io/github/v/release/mcurcio/ear" alt="Release"></a>
  <a href="LICENSE"><img src="https://img.shields.io/github/license/mcurcio/ear" alt="MIT licence"></a>
</p>

ear is one Linux process that runs PipeWire's audio engine inside itself and builds an audio graph
from a small text file, `ear.conf`. It starts the nodes the file names (sound cards, network
streams, AirPlay and Music Assistant players, test sources, recorders and DSP), links their ports as
the file's routes say, and keeps the file live:

- **Edit in the browser.** Port 7777 serves a graph editor and a JSON-RPC API. Edits apply to the
  running graph and are written back into `ear.conf`.
- **Edit by hand.** Saving `ear.conf` applies the change. The editor shows it.
- **Read the log as data.** Every change is one JSON line on standard output.
- **No daemon to manage.** There is no PipeWire daemon, socket or session manager. ear owns the
  engine, and its own clock always drives the graph, so unplugging a card never stalls anything else.

It is made for installations that run unattended: a house, a show, a shop, a stage. Typical jobs are
taking an RTP stream from a lighting controller to a multichannel USB interface, giving each room an
AirPlay or Music Assistant speaker, or putting EQ, crossovers and limiters in front of amplifiers.

## A first graph

```conf
# ear.conf
graph {
    rate 48khz;
    block_size 256;
}

node airplay kitchen { name "Kitchen"; }          # phones and Macs see a speaker called Kitchen
node eq room;                                      # two channels; tune its bands in the editor
node card amp { card USB2; playback 2; }           # the ALSA card id from /proc/asound/cards

route kitchen:out.1 room:in.1;
route kitchen:out.2 room:in.2;
route room:out.1 amp:play.1;
route room:out.2 amp:play.2;
```

## Run it

The image is published at `ghcr.io/mcurcio/ear` (amd64), tagged `master` for the newest release and
`<version>` for each one. Put `ear.conf` in a folder that user
10001 can write, then:

```bash
docker run --rm --network host --device /dev/snd --cap-add SYS_NICE \
  -v /path/to/ear-config:/var/lib/ear/config \
  -v /path/to/recordings:/var/lib/ear/recordings \
  ghcr.io/mcurcio/ear:master
```

Open `http://<host>:7777/` for the editor. Host networking lets AirPlay and Sendspin advertise over
mDNS and lets RTP receive multicast; `SYS_NICE` makes the audio thread realtime. The image, its
volumes and its flags are described in
[docs/architecture.md](docs/architecture.md#the-container-image).

Scripts drive the same API the editor uses:

```bash
node scripts/rpc-call.mjs ws://127.0.0.1:7777/rpc graph.get
```

## Node types

| Kind | Types |
|---|---|
| Sources | `white` noise, `tone` |
| Hardware and network | `card` (ALSA), `rtp` (RTP/L16, L24, unicast or multicast), `airplay` (AirPlay 1 and 2, via shairport-sync), `sendspin` (Music Assistant) |
| Processing | `gain`, `mix`, `select`, `eq`, `crossover`, `delay`, `limiter`, `compressor`, `gate` |
| Recording | `file` (WAV) |

Settings, ports and failure behaviour for each are in [docs/node-types.md](docs/node-types.md).
Adding a type is one folder under `src/nodes/`:
[docs/writing-a-node-type.md](docs/writing-a-node-type.md).

## Build from source

ear builds and runs on Linux only. The supported build runs inside the project's dev image, so the
only host requirement is Docker (this is also how you build on a Mac):

```bash
scripts/dev.sh make test      # build everything and run the tests
scripts/dev.sh make release   # build out/ear
scripts/dev.sh make web       # build the graph editor into web/dist
./out/ear --web-root web/dist # reads ./config/ear.conf
```

The toolchain, every make target and the pinned dependencies are in [AGENTS.md](AGENTS.md#build-run-and-test).

## Documentation

[docs/README.md](docs/README.md) is the index and reading order:

- [Architecture](docs/architecture.md): the parts, threads, timing model and node lifecycle
- [The graph file](docs/graph-file.md): `ear.conf`'s syntax
- [Node types](docs/node-types.md): every type's settings and ports
- [Control port](docs/control-port.md): the JSON-RPC API
- [Output records](docs/output-records.md): the JSON log
- [Engine](docs/engine.md): PipeWire, the clock, latency and sound cards

## Contributing

Issues and pull requests are welcome; [CONTRIBUTING.md](CONTRIBUTING.md) says how to build, test
and send a change, and everyone follows the [code of conduct](CODE_OF_CONDUCT.md).

## Security

ear has no login: anyone who can reach port 7777, or a network source's port, can change the audio.
Run it on a trusted network. Report a vulnerability privately, as [SECURITY.md](SECURITY.md) says.

## Licence

ear is released under the [MIT licence](LICENSE). Vendored and fetched dependencies keep their own
licences; the container image carries them under `/opt/ear/licenses/`.
