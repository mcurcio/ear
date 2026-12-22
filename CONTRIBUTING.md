# Contributing to ear

Thanks for helping. Bug reports, node types, docs fixes and questions are all welcome.

## Reporting a bug

Open an issue with the bug report form. It asks for:

- the image tag or commit you ran;
- the `ear.conf` that shows it, cut down as far as it still fails;
- the JSON records ear printed around the failure.

Replace your own host names and addresses with placeholders (`example.com`, `192.0.2.x`) before
posting. A security problem is reported privately instead, as [SECURITY.md](SECURITY.md) says.

To propose a feature or a node type, use the feature form: say what would change in `ear.conf`,
the control port and the output records before any code is written.

## Building and testing

Everything builds in the project's dev image through `scripts/dev.sh`, so Docker is the only thing
to install:

```bash
scripts/dev.sh make test        # the C++ build and its tests
scripts/dev.sh make web-test    # the graph editor's typecheck and tests
scripts/dev.sh make format      # clang-format the C++ you changed
scripts/dev.sh make docs-check  # every link into docs/ resolves
```

[AGENTS.md](AGENTS.md) is the full guide to the build, the repository layout and the conventions.
It is written for coding agents and works as well for people.

## Sending a change

1. Fork, branch from `master`, and keep each pull request to one change.
2. Add or change tests with the code. Tests wait on events, never on sleeps, and never skip
   ([docs/testing.md](docs/testing.md)).
3. Change the docs page that describes what you changed, in the same pull request. Every fact has
   one home in `docs/`; link to it instead of repeating it.
4. A change to the control port's wire changes `docs/control-port.md`, the fixtures in
   `test/protocol/`, `src/control/` and `web/src/protocol.ts` together.
5. Title the pull request as a [Conventional Commit](https://www.conventionalcommits.org/)
   (`fix(rtp): ...`, `feat(eq): ...`). Pull requests are squash-merged and the title becomes the
   release note: `fix` makes a patch release, `feat` a minor one, `!` a major one.

CI runs the full test suite, the editor's tests, the format and link checks and an image smoke
test on every pull request.

## Adding a node type

A node type is one folder under `src/nodes/<type>/` and nothing else names it.
[docs/writing-a-node-type.md](docs/writing-a-node-type.md) walks through the contract, the test
harness and the docs a new type needs.

## Conduct

Everyone taking part follows the [code of conduct](CODE_OF_CONDUCT.md).

## Licence

By contributing you agree that your contribution is released under the project's
[MIT licence](LICENSE).
