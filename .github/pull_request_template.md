<!-- Title this pull request as a Conventional Commit (fix(rtp): ..., feat(eq): ...): it becomes the
release note when the pull request is squash-merged. CONTRIBUTING.md says how to send a change. -->

## What and why

## How it was tested

## Checklist

- [ ] One change, with its tests (they wait on events and never skip: docs/testing.md)
- [ ] The docs page that describes what changed is updated in this pull request
- [ ] A wire change updates docs/control-port.md, test/protocol/, src/control/ and web/src/protocol.ts together
- [ ] `make format` and `make docs-check` pass
