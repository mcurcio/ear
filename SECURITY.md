# Security policy

## Reporting a vulnerability

Please do not put the details of a security problem in a public issue.

Report it privately through GitHub: on the repository's **Security** tab, choose **Report a
vulnerability** ([direct link](https://github.com/mcurcio/ear/security/advisories/new)). Only the
maintainer sees the report. Please include:

- the image tag or commit you ran;
- what an attacker can do, and from where (the same host, the LAN, the internet);
- the smallest `ear.conf` and the requests or packets that show it.

You will get a reply within a week. A confirmed problem is fixed on `master`, which releases it,
and is then published as a GitHub security advisory crediting you, unless you ask not to be named.

## What ear trusts

ear is made for a trusted network, and several of its doors have no login by design. These are
documented behaviour, not vulnerabilities:

- **The control port (7777)**: anyone who reaches it can read and edit the graph and rewrite
  `ear.conf`. Its Host and Origin checks keep other web sites' pages out
  ([docs/control-port.md](docs/control-port.md#who-may-connect)); they do not keep out a client on
  the network.
- **Network sources**: an `rtp` receiver, a listening `sendspin` node and an `airplay` node accept
  audio from whoever reaches their ports. What each lets a peer do is in
  [docs/node-types.md](docs/node-types.md) (for `rtp`, its "On an untrusted network" paragraph;
  for `sendspin`, [On an untrusted network](docs/node-types.md#on-an-untrusted-network)).

Run ear only where the people who can reach those ports may change the audio, or filter them.

## What is in scope

- Anything that lets a peer do more than those pages say: run code, read or write files outside
  ear's config, recordings and runtime folders, get past the Host or Origin check, or crash or
  stall ear with less than the flood those pages already describe.
- The published images, `ghcr.io/mcurcio/ear` and `ghcr.io/mcurcio/ear-nqptp`, including a
  vulnerable package they carry.

Bugs in shairport-sync, nqptp, PipeWire or another dependency are best reported upstream too; tell
us as well when ear's use of it makes the problem reachable.

## Supported versions

Only the newest release is supported. Fixes are released from `master`; older releases are not
patched.
