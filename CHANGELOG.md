## [5.11.0](https://github.com/mcurcio/ear/compare/v5.10.1...v5.11.0) (2026-12-07)

### Features

* name nodes and ports with titles and labels ([47bdf53](https://github.com/mcurcio/ear/commit/47bdf53ec5776987472339920fa97b361e498821))

### Bug Fixes

* **config:** refuse a label with an empty port, as the control port does ([e271a0b](https://github.com/mcurcio/ear/commit/e271a0b8b8e8f570a0bb3e03e12e4428474bff1e))
* **web:** clear a title of only spaces, keep patchbay's title face ([d06858d](https://github.com/mcurcio/ear/commit/d06858d2cb4df5fa1ff7867ac9e24960097de6ca))

### Dependencies

* **deps:** upgrade patchbay to 0.17.0 ([367e7ba](https://github.com/mcurcio/ear/commit/367e7ba151c6835d3cd262178419f348a1bcf196))

## [5.10.1](https://github.com/mcurcio/ear/compare/v5.10.0...v5.10.1) (2026-12-04)

### Bug Fixes

* **core:** hold a recovery attempt until the data loop answers ([0a09acb](https://github.com/mcurcio/ear/commit/0a09acb6b06c35bc06629d37e0049e16eeebab27))

## [5.10.0](https://github.com/mcurcio/ear/compare/v5.9.0...v5.10.0) (2026-12-04)

### Features

* **control:** recovery on the wire (slice 8) ([6109667](https://github.com/mcurcio/ear/commit/6109667b6d7e79284cd9e8360839e8b29bfead67))
* **core:** a failed node tries again by itself, with a backoff (slice 8) ([c501e73](https://github.com/mcurcio/ear/commit/c501e736581efc161ebf3ba8cdd022eb9524ea1d))
* **core:** the recovering phase and its transitions in the lifecycle machine (slice 8) ([30687f8](https://github.com/mcurcio/ear/commit/30687f89b04e04560a154863a20fabc4f18e168c))
* **editor:** a recovering node counts down to its next attempt (slice 8) ([20ab3c0](https://github.com/mcurcio/ear/commit/20ab3c07970bfac44199e8d0b3d1811413d1720d))
* **rtp:** receiving, the first status a companion writes (slice 8) ([d0fb222](https://github.com/mcurcio/ear/commit/d0fb222ddeb9b0e5ce5f5a903c5b8422e692495a))

### Bug Fixes

* **control:** forget a replaced node's failure time, and date a failure at or before its since ([6c83580](https://github.com/mcurcio/ear/commit/6c835802657c03791f3539b41c5ad691d62f6de4))
* **control:** retryInMs is what is left of the wait, a spent cap says it waits for Start (slice 8) ([c2a05f0](https://github.com/mcurcio/ear/commit/c2a05f09ecf58a9fb2d87d1bad01a8432085e084))
* **core:** a companion's status field never shows a replaced companion's word (slice 8) ([e9c2f04](https://github.com/mcurcio/ear/commit/e9c2f04188871f9f180f804b14bd79deb4da7d40))
* **core:** apply a stop's held fault on start, and wait by whether the node rested before it ([42580b3](https://github.com/mcurcio/ear/commit/42580b3b6a1ec63535f71e47e32fd3873057c170))
* **core:** recovery's waits and diagnostics, from the review (slice 8) ([ba4ace5](https://github.com/mcurcio/ear/commit/ba4ace54d5d1b51f3c8c6feb9885c31982f9a8a2))
* **core:** the type harness gives a node its type's recovery policy (slice 8) ([30a2873](https://github.com/mcurcio/ear/commit/30a28739ac827b173fdd9ec7703f45c29459ca0e))
* **editor:** keep a recovering node's countdown across unrelated messages, and word its health by waitsForStart ([7b39965](https://github.com/mcurcio/ear/commit/7b399659169631d7e7ac4139223a49753482a1d1))
* **file:** a failed file node stays failed rather than retrying ([d67bec6](https://github.com/mcurcio/ear/commit/d67bec650742f5d59467b13b647ffcfb4937d89a))

## [5.9.0](https://github.com/mcurcio/ear/compare/v5.8.0...v5.9.0) (2026-12-04)

### Features

* **editor:** add a node from a form made from its type's schema ([d9cf9fc](https://github.com/mcurcio/ear/commit/d9cf9fc7eaf83d557c95ab26db06a22bc5583464))

## [5.8.0](https://github.com/mcurcio/ear/compare/v5.7.0...v5.8.0) (2026-12-03)

### Features

* add the player node type, playing audio files from a media folder ([b77091e](https://github.com/mcurcio/ear/commit/b77091e96e77324c04f1571bdf4ff07b9868b9ec))
* **player:** stereo outputs, out.left and out.right, each track downmixed by its speakers ([8bbe50d](https://github.com/mcurcio/ear/commit/8bbe50d80cd739d594da3cd38e8b8fe227d4cdfa))

### Bug Fixes

* **player:** take the rate's number only at FFmpeg's edge, and list the type in types.json ([ebc2f70](https://github.com/mcurcio/ear/commit/ebc2f70532950ceb8d810971a3926ece2e56cce2))

## [5.7.0](https://github.com/mcurcio/ear/compare/v5.6.0...v5.7.0) (2026-12-03)

### Features

* **airplay:** shairport-sync follows the sender's volume ([47f3aa6](https://github.com/mcurcio/ear/commit/47f3aa6577a68914ad2863268ebf80a94dc4aaa2))

## [5.6.0](https://github.com/mcurcio/ear/compare/v5.5.3...v5.6.0) (2026-12-02)

### Features

* **image:** publish nqptp as ghcr.io/mcurcio/ear-nqptp beside ear ([f29b37c](https://github.com/mcurcio/ear/commit/f29b37c89772404a3ca9b3a53a5a1fae18a6db0c))
* **mdns:** --mdns-interface names the interface ear announces on ([f44dd3c](https://github.com/mcurcio/ear/commit/f44dd3c9251c6aaf380d861955ae9dd327a99d48))

## [5.5.3](https://github.com/mcurcio/ear/compare/v5.5.2...v5.5.3) (2026-12-01)

### Bug Fixes

* **editor:** a node with no activity no longer crashes the page when dragged ([dfd6328](https://github.com/mcurcio/ear/commit/dfd63283e75e72e891d98557231897f2260d1628))
* **folder:** save the graph file on NFS, which refuses the swap ([5bb4cbb](https://github.com/mcurcio/ear/commit/5bb4cbb3e5415226d7133fac8c191bc921db8ade))
* **folder:** say where replaceIf is unguarded, and test its NFS fallback's branches ([1845578](https://github.com/mcurcio/ear/commit/1845578208fe7d7557b4e0550b2b0c50b1b2c2f8))

## [5.5.2](https://github.com/mcurcio/ear/compare/v5.5.1...v5.5.2) (2026-12-01)

### Bug Fixes

* **pipewire:** give card converters room to resample, ending follower resyncs ([8437197](https://github.com/mcurcio/ear/commit/843719729324b6f9b3b2ec47739133065ff35ca1))

## [5.5.1](https://github.com/mcurcio/ear/compare/v5.5.0...v5.5.1) (2026-12-01)

### Bug Fixes

* **pipewire:** honor PIPEWIRE_DEBUG in ear's engine log ([397c208](https://github.com/mcurcio/ear/commit/397c2083e719e6efccf5213fedcce189e78d2050))

## [5.5.0](https://github.com/mcurcio/ear/compare/v5.4.0...v5.5.0) (2026-11-30)

### Features

* **control:** ear's logs and ear-wide diagnostics on the control port, and the editor's view of them ([cce61ee](https://github.com/mcurcio/ear/commit/cce61eef412908a5ae91b4294712588294fc2b03))

## [5.4.0](https://github.com/mcurcio/ear/compare/v5.3.0...v5.4.0) (2026-11-30)

### Features

* **editor:** draw the type meters with patchbay's ReductionMeter, Lamp and MeterRow ([c78f482](https://github.com/mcurcio/ear/commit/c78f482bd2f4ef3d9f9b9c25e59bf1d4ac999014))
* **editor:** live controls on patchbay's Fader, Knob, NumberStepper and Switch ([cba28d8](https://github.com/mcurcio/ear/commit/cba28d8979703fb5318cd88f170e6e242b31c5ce))
* **editor:** the inspector's tables, lists and links on patchbay's parts ([6f16c6e](https://github.com/mcurcio/ear/commit/6f16c6e568cead54a23f4955175c345016e1d58c))

### Bug Fixes

* **editor:** a refused tick, status units and a node gone's dropped frames ([db48ace](https://github.com/mcurcio/ear/commit/db48acef660ceea9cc4ff88a4d63c37cd967fe0f))

### Dependencies

* **deps:** upgrade patchbay to 0.15.0 ([3cd6de4](https://github.com/mcurcio/ear/commit/3cd6de4a2c4381c60cfdeff66da8a922c600afd8))
* **deps:** upgrade patchbay to 0.16.0 ([9a54c27](https://github.com/mcurcio/ear/commit/9a54c27111b6dc27155f048282e8ea6564e1ad0b))

## [5.3.0](https://github.com/mcurcio/ear/compare/v5.2.0...v5.3.0) (2026-11-30)

### Features

* **control:** the sound cards ear can see, soundCards.get and the editor's card pick ([4f9f043](https://github.com/mcurcio/ear/commit/4f9f043950b3bdd9032ee0a0c834a1aad7b89d2e))

## [5.2.0](https://github.com/mcurcio/ear/compare/v5.1.0...v5.2.0) (2026-11-29)

### Features

* **airplay:** AirPlay status and events on the wire ([b14302c](https://github.com/mcurcio/ear/commit/b14302c2e60b9813bf8e0d0ff59349dff25ad931))

### Bug Fixes

* **scripts:** end dev.sh's container with its client, one make per checkout ([aadb2e0](https://github.com/mcurcio/ear/commit/aadb2e076d4b517aa22528bde7a6731502545e7b))

## [5.1.0](https://github.com/mcurcio/ear/compare/v5.0.0...v5.1.0) (2026-11-29)

### Features

* **compressor:** a feed-forward compressor that ducks from its key input, every adjustment live but channels and key, which reshape it in place, and its reduction meter ([b279529](https://github.com/mcurcio/ear/commit/b27952923e1ee0b3373a4901e9f27ee9efef4c8f))
* **config:** the reach index of each version of ear.conf, and the related-change rule ([d7ce0b9](https://github.com/mcurcio/ear/commit/d7ce0b9062dcb14ee3e552fd325afc6a24635033))
* **control:** gestures, a drag of a live ramped decimal moving the audio at each tick and committed at its end ([76ab852](https://github.com/mcurcio/ear/commit/76ab852febe773e537f8fb4b2520c1a50f27b3f2)), closes [docs/control-port.md#gestures](https://github.com/docs/control-port.md/issues/gestures)
* **control:** read ahead into a FIFO of 16 per connection, run in order ([6a2725c](https://github.com/mcurcio/ear/commit/6a2725cbf63fa69e975f78bcb89ede4e056348a7))
* **control:** type meters, a reduction and a light a type's code writes every block, carried with the levels ([00d4005](https://github.com/mcurcio/ear/commit/00d4005ea57bdd031103500b61a4792b100ae023))
* **crossover:** a Linkwitz-Riley split of every channel into low and high, its frequency and slope live ([af0c58d](https://github.com/mcurcio/ear/commit/af0c58dd7522289c864911fe98ffb50dca28fdd6))
* **delay:** every channel delayed by its own whole frames, each delay a change in place that crossfades over 20 ms ([8546591](https://github.com/mcurcio/ear/commit/85465913d8bce973280b1da51f1847357e5d00d2))
* **dsp:** ear_dsp's dynamics blocks, a gain computer with a soft knee, a peak follower on a gain reduction and a sliding minimum ([b9d21cc](https://github.com/mcurcio/ear/commit/b9d21cca6ca59e8f404394ef17385041649f628a))
* **dsp:** ear_dsp's filters, a TPT state-variable filter with the cookbook's eight responses, and Linkwitz-Riley ([b25653e](https://github.com/mcurcio/ear/commit/b25653ec6c5fbc797ecec13bed0661c859c83d8e))
* **dsp:** ear_dsp's first blocks, and the state a type keeps across a change and a start ([7f7fa41](https://github.com/mcurcio/ear/commit/7f7fa41fab1fc926cea431010cd6f2ab441bcd97)), closes [architecture.md#packages](https://github.com/mcurcio/architecture.md/issues/packages)
* **editor:** faders, knobs and live numbers, a drag of a live ramped decimal moving the audio as a gesture ([a2cccd6](https://github.com/mcurcio/ear/commit/a2cccd60c5691f70f2c46a3c498c4939b336605f))
* **editor:** families that share a count row drawn as one table, a column per family and a row per member ([9cbd0c9](https://github.com/mcurcio/ear/commit/9cbd0c9957bc4bb8537433e07d3bef47355f0c8e))
* **editor:** live switches and selects commit at once, naming the other nodes they moved ([8b312a7](https://github.com/mcurcio/ear/commit/8b312a75b9fcca698c58486106d897cfbba2ed2d))
* **editor:** the db taper on a range that ends at 0 dB, and from -60 exactly ([a91959e](https://github.com/mcurcio/ear/commit/a91959eef95c37f721b9620372d92ba504776021))
* **eq:** a parametric equaliser of 1 to 8 bands in series, every band's type, frequency, gain and Q live ([1f0de3f](https://github.com/mcurcio/ear/commit/1f0de3f5423c5c2b2e39685aadd37b750f167138))
* **gate:** a noise gate on a 20 ms peak hold that opens from its key input, with hysteresis and hold, every adjustment live but channels and key, which reshape it in place, and its reduction and open meters ([09a7bf4](https://github.com/mcurcio/ear/commit/09a7bf40366fa3ca6b7be354c6d4ad12a9b8bb89))
* **limiter:** a brickwall ceiling with lookahead, its ceiling, release and link live, its lookahead in place, and its reduction meter ([c904285](https://github.com/mcurcio/ear/commit/c904285c366aefb5cb0a5839e58cfac37390b215))
* **mix:** a console of up to 8 inputs, each with a live level and mute, and a live master ([30855a7](https://github.com/mcurcio/ear/commit/30855a75cc1406a02133d07c501601c8acaa8796)), closes [docs/writing-a-node-type.md#decimal-rows](https://github.com/docs/writing-a-node-type.md/issues/decimal-rows)
* **node-types:** choice settings, kind choice on the wire ([7a4c945](https://github.com/mcurcio/ear/commit/7a4c9459f3586eeb779d7b23420c50d017c14ff8))
* **node-types:** decimal rows and typed defaults ([bb7a4da](https://github.com/mcurcio/ear/commit/bb7a4da3e07bf0461962f03643163a0f733fdf2a))
* **node-types:** gestures on the main loop, their ticks judged with every hand in place and released when silent ([edb3bba](https://github.com/mcurcio/ear/commit/edb3bbab95b383557d4e3a9ba94f65920c52df9e))
* **node-types:** indexed families of settings ([7f74cb9](https://github.com/mcurcio/ear/commit/7f74cb92bc62a99c29efd3a9d4b11a46fe63dc3d))
* **node-types:** live rows, their slots, ramps and steps, read through io.param ([7f1ad11](https://github.com/mcurcio/ear/commit/7f1ad116d478b84eabf85b73db386a44c335388e))
* **node-types:** one change mark per row, and a restart says why ([bdde794](https://github.com/mcurcio/ear/commit/bdde794f811ea981edb0bc2dd1d97b2882b2516d))
* **node-types:** retunes, a change of live keys moving the slots with no hook called ([e22ff71](https://github.com/mcurcio/ear/commit/e22ff710524c18dd836bb8038d5450ec633555f1))
* **node-types:** the gain type, a gain per channel with every adjustment live but its channel count ([e0afcad](https://github.com/mcurcio/ear/commit/e0afcad61a91292ea3484a9a34f8915f0594b1a2))
* **select:** a source selector of up to 8 inputs that crossfades at equal power, input and fadeMs live ([500c890](https://github.com/mcurcio/ear/commit/500c890a024f391610202bee1668f40d6158d8fb))
* **tone:** a sine on every channel, its frequency gliding on its logarithm and its level live, its channels a reshape in place, and the worked example its own files ([1264b7b](https://github.com/mcurcio/ear/commit/1264b7bc9d91345a677a7c95e8e56f33abae8bfc))

### Bug Fixes

* **config:** a gesture on a member already inactive is not aborted key-removed by an unrelated change ([12d7f68](https://github.com/mcurcio/ear/commit/12d7f6824b7297d5c41bc407f4f2e42201f32b11))
* **control:** a gesture aborted while its end waits commits nothing, its end unknown-gesture ([aee70ab](https://github.com/mcurcio/ear/commit/aee70abc078ac930ec70afdf0ac44d9b887e01ec))
* **control:** no pair a check refuses plays when a hand leaves or a retune lands beside one ([3a68b6d](https://github.com/mcurcio/ear/commit/3a68b6de2070c86e81873fbeb6e9a82ab273573e))
* **control:** the gateway forgets a gesture id once its end or cancel is answered ([c59358e](https://github.com/mcurcio/ear/commit/c59358ec524a226fff4dc42a803d578787233998))
* **core:** a hand a related change aborts counts at its committed value in that change's crossing check ([b877839](https://github.com/mcurcio/ear/commit/b877839d241b5b042464de45e233f01241ff21cc)), closes [docs/architecture.md#gestures](https://github.com/docs/architecture.md/issues/gestures)
* **dsp:** read a level of plus infinity as no reduction, so one infinite sample never leaves a compressor NaN ([59784ab](https://github.com/mcurcio/ear/commit/59784ab1192e9424bc6f2bb426f653ab89d491eb))
* **editor:** a flag defaulted to true can be set false, and a half-typed count keeps the node's ([2004af0](https://github.com/mcurcio/ear/commit/2004af02a3213915078acdc74a280c4658464f43))
* **editor:** a gesture another session ended by its id lets go of its control ([d89ab39](https://github.com/mcurcio/ear/commit/d89ab3963267c99238a6b37210aece346e8ea366))
* **gain:** declare the latency path from in to out and keep the clip latch in the instance ([5d73c94](https://github.com/mcurcio/ear/commit/5d73c945a8de22e51b9072ee3ac466490f5ab897)), closes [node-types.md#gain](https://github.com/mcurcio/node-types.md/issues/gain) [writing-a-node-type.md#latency](https://github.com/mcurcio/writing-a-node-type.md/issues/latency)
* **node-types:** a channel a reshape makes active plays its value from its first sample, moved in the same edit too ([fd186f0](https://github.com/mcurcio/ear/commit/fd186f0def675ff64368daf63a29e2b34f005bce))
* **node-types:** a text row takes no default whatever its parse returns ([eb762df](https://github.com/mcurcio/ear/commit/eb762df3056b4ffbf1c95c4ecb790bccbd4d8414))
* **web:** a gesture's Set again toast also shows its node ([5ec6d77](https://github.com/mcurcio/ear/commit/5ec6d77995bf213ad4facfbccc6f7ef2f2c3a7c5))

## [5.0.0](https://github.com/mcurcio/ear/compare/v4.4.0...v5.0.0) (2026-11-29)

### ⚠ BREAKING CHANGES

* **sendspin:** the sendspin node no longer writes `note` records (`node
<n> says <text>`) on standard output. What it said is now its status
fields, written as `status` records (`node <n> <field> <from> -> <to>`,
with `node`, `field`, `from` and `to`), and its events, written as `event`
records (with `code` and `args`): `id` is `clientId`; `dialling <url>`,
`listening <port> as <instance>`, `connected "<name>" paired|unpaired` and
`disconnected` are `connection` (`dialling`, `listening`, `connected`),
`url`, `listenPort`, `instance`, `serverName` and `paired`; `pairing-code
<code>` and `pairing-code-cleared` are `pairingCode` (`""` when none);
`pairing-held` is `pairingHeld`; `stream <codec> <rate> <channels> <bits>`
and `stream-ended` are `stream` (`none`, `flac`, `pcm`, `opus`),
`streamRate`, `streamChannels` and `streamBits`; `sending <rate> 2 24` and
`sending-stopped` are `sending` and `sendingRate`; `paired <server>`,
`pairing-failed <reason>`, `key-write-failed <detail>`, `advertise-failed
<detail>` and `renamed <asked> to <published>` are events of the codes
`paired`, `pairing-failed`, `key-write-failed`, `advertise-failed` and
`renamed`; `notes-dropped` is gone (the framework's `ear.events-dropped`
and `ear.records-dropped`). To read the pairing code, replace `grep 'says
pairing-code'` with `jq -r 'select(.kind=="status" and
.field=="pairingCode" and .to!="") | "\(.node) \(.to)"'`. The `file` and
`airplay` nodes' notes are unchanged.

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01MtEdSTZQ33xJQxMMGagptk

### Features

* **control:** node status, events and diagnostics on the wire (feature status) ([e2519a9](https://github.com/mcurcio/ear/commit/e2519a988677ab456377a8bfd2d003f000e12dd4))
* **control:** node.invoke and type actions (feature actions) ([e6c6e8c](https://github.com/mcurcio/ear/commit/e6c6e8c4de01193993ff9b2ebcd27c16b6660461))
* **control:** status and event records on standard output ([130b877](https://github.com/mcurcio/ear/commit/130b8779413ba8c0bbf0b244ad3cde21c688f700))
* **control:** types.get and the Graph's typeSchemaHash, and invalid-settings' key and detail ([06b605f](https://github.com/mcurcio/ear/commit/06b605f71b0053813f2578fe849d95546ecd42a3)), closes [docs/control-port.md#type-schemas](https://github.com/docs/control-port.md/issues/type-schemas)
* **core:** node diagnostics kept per code and subject, with active and count ([f5f1920](https://github.com/mcurcio/ear/commit/f5f1920fb401c2ac0e0e10606ae1c472ac9e6408))
* **core:** Report, the node's queue, the status tick and its paces ([2743824](https://github.com/mcurcio/ear/commit/2743824b5b20be2806baea5d4e6bd01a24bdd17e))
* **core:** rt status fields, events and log codes from process ([d79dbff](https://github.com/mcurcio/ear/commit/d79dbff8face03323f7fdb34c573f06105e201f1))
* **core:** status fields, events and log codes in the type spec ([0c7b6c8](https://github.com/mcurcio/ear/commit/0c7b6c8791df9f9acfcdc88a3f6b56fa6b43a71e))
* **core:** the type schema from each type's settings table, and the key a settings refusal names ([e35f20f](https://github.com/mcurcio/ear/commit/e35f20f903ef1ab55a7e7fa859c2353e52c51b0f)), closes [docs/writing-a-node-type.md#the-type-schema](https://github.com/docs/writing-a-node-type.md/issues/the-type-schema)
* **core:** type actions: triggers into the code and calls into a loop ([dceebee](https://github.com/mcurcio/ear/commit/dceebee77bf86df53ba99d117ca197dd6eaf8052))
* **pipewire:** the realtime bell on the main loop ([6c9934c](https://github.com/mcurcio/ear/commit/6c9934c4a1334d00e9293e0f44f2b60b384543e0))
* **scripts:** rpc-call.mjs --follow prints every notification ([70e9462](https://github.com/mcurcio/ear/commit/70e946201f516a325de52403f1fb9bba6a289249))
* **sendspin:** status fields and events in place of notes ([3ebe166](https://github.com/mcurcio/ear/commit/3ebe1664f31d6764f6725b6f6c114f3ef1db116b)), closes [docs/node-types.md#status-and-events](https://github.com/docs/node-types.md/issues/status-and-events)
* **web:** a node's action buttons ([43fb2a6](https://github.com/mcurcio/ear/commit/43fb2a619be02b240204ccd6adcabd11d891163e))
* **web:** a node's status, events and diagnostics ([65eb550](https://github.com/mcurcio/ear/commit/65eb550d2ae1e8bfacc61e1810091f1078863fb7))
* **web:** the settings form from the type schema, with Apply asking first ([5fd5c63](https://github.com/mcurcio/ear/commit/5fd5c63c8710c714678c464803807177ab743a6f)), closes [docs/editor.md#the-settings-form](https://github.com/docs/editor.md/issues/the-settings-form)

### Bug Fixes

* **core:** a configuration that failed to start resets the status once ([9acbe28](https://github.com/mcurcio/ear/commit/9acbe281347d31e6f36c2a46c83c4f38bd91863d))
* **core:** a queued call holds the configuration it was checked against ([8ef6cad](https://github.com/mcurcio/ear/commit/8ef6caddd81a65dbd17831cc0539e2ea1870f3ed))
* **core:** a write the drain misses always rings the bell ([9dcb78c](https://github.com/mcurcio/ear/commit/9dcb78cc4967ba1bc321c132426c0ad6071b76a0))
* **sendspin:** a server URL is at most 512 bytes, so `url` shows it whole ([277ac5e](https://github.com/mcurcio/ear/commit/277ac5e923a33d1990d90406101c316b87024482))
* **sendspin:** instance names only a listing that was announced ([a3be6a7](https://github.com/mcurcio/ear/commit/a3be6a7181f96549b05ab0bcc9be681736856743))
* **web:** show an action's flag argument's help and problem under it ([40f7b0b](https://github.com/mcurcio/ear/commit/40f7b0b9363fb5be3cc72bf989e8bd749aa3c2eb))

## [4.4.0](https://github.com/mcurcio/ear/compare/v4.3.0...v4.4.0) (2026-11-29)

### Features

* **web:** a Connect to choice per port in the inspector ([52249d2](https://github.com/mcurcio/ear/commit/52249d239405a2f05a4a05601b17f22c81f0fe9c))
* **web:** a drag refuses a route that already exists ([af181e3](https://github.com/mcurcio/ear/commit/af181e3e023274990adbca17dd30ab5c4ddd493a))
* **web:** a ghost node where a quick add will land while it is on its way ([a2436ad](https://github.com/mcurcio/ear/commit/a2436ad13ec517aba53dcff6a75e410c4a948f06))
* **web:** the canvas's connect status line and empty-canvas hint ([bc475bf](https://github.com/mcurcio/ear/commit/bc475bf8c35b62874db7b927389a6f47101299a5))
* **web:** the palette at a point on a right-click or a long-press ([aeac8f0](https://github.com/mcurcio/ear/commit/aeac8f09b51d53c583dbda2d3abaadacac70ac93))
* **web:** theme choice through patchbay ([efadd74](https://github.com/mcurcio/ear/commit/efadd747328e0fe0efa4f52c5d59b69ab760787f))

### Bug Fixes

* **web:** keep patchbay's WarnMark for the recent marks ([f66e116](https://github.com/mcurcio/ear/commit/f66e1163c2e45336014d4fe2df092347700b4067))

### Dependencies

* **deps:** add @mcurcio/patchbay and load its tokens ([5e4f4e3](https://github.com/mcurcio/ear/commit/5e4f4e367d9555a532cc3d6b83a6128798c46a60))
* **deps:** upgrade @mcurcio/patchbay to 0.10.0 ([3eae25a](https://github.com/mcurcio/ear/commit/3eae25a94bfcc0e1e3a9877b9613e9299687821f))
* **deps:** upgrade @mcurcio/patchbay to 0.11.0 ([d71a72f](https://github.com/mcurcio/ear/commit/d71a72f004bb8dfdf590f48f4270d28c9b8832ec))
* **deps:** upgrade @mcurcio/patchbay to 0.12.0 ([96efc80](https://github.com/mcurcio/ear/commit/96efc805183c739da1d613ea116d1810e98d1739))
* **deps:** upgrade @mcurcio/patchbay to 0.12.1 ([0e9e891](https://github.com/mcurcio/ear/commit/0e9e89120d3ab287ac1be7563afc8f24a1ce5098))
* **deps:** upgrade @mcurcio/patchbay to 0.13.0 ([693e0b2](https://github.com/mcurcio/ear/commit/693e0b26fec534167f42d891bb3dc234a606ae80))
* **deps:** upgrade @mcurcio/patchbay to 0.14.0 ([72164ce](https://github.com/mcurcio/ear/commit/72164ce379907698d20ea97b6e6c65ab0dfa89ef))
* **deps:** upgrade @mcurcio/patchbay to 0.7.0 ([4f4974e](https://github.com/mcurcio/ear/commit/4f4974e97c05b9df0fb3addf46c24186264c1cc4))
* **deps:** upgrade @mcurcio/patchbay to 0.8.0 ([ed239bb](https://github.com/mcurcio/ear/commit/ed239bbe93bc831bcc726da7475c200e6761c767))
* **deps:** upgrade @mcurcio/patchbay to 0.9.0 ([ce868b0](https://github.com/mcurcio/ear/commit/ce868b07db58b8b607f95b91d5cb6c149effa40d))

## [4.3.0](https://github.com/mcurcio/ear/compare/v4.2.0...v4.3.0) (2026-11-25)

### Features

* **control:** node.set merges a node's settings and answers what it applied, with dry runs ([c87d44c](https://github.com/mcurcio/ear/commit/c87d44c2efb9102e25e9079d5388633d5fbb311e)), closes [docs/control-port.md#nodeset-and-dry-runs](https://github.com/docs/control-port.md/issues/nodeset-and-dry-runs)
* **control:** reconfiguring and reconfigure on the wire ([a252463](https://github.com/mcurcio/ear/commit/a252463ef06a00bf3a099f9790dcd71c21598cb4))
* **control:** send a change of ports as the same node, with ports-in-use and dropRoutes ([534eefe](https://github.com/mcurcio/ear/commit/534eefe48cb2c9021f1b3722841a333e2944690f)), closes [docs/control-port.md#changes-of-ports](https://github.com/docs/control-port.md/issues/changes-of-ports)
* **core:** .inPlace() setting rows and the reconfigure outcome ([cabbcb5](https://github.com/mcurcio/ear/commit/cabbcb5a52fd5c04be809acbd21365be77c35bee))
* **core:** Changed, ChangeOf and the change version's seam ([2dfc142](https://github.com/mcurcio/ear/commit/2dfc142b1227cacb9c58c953e646baf9ff5a658a))
* **core:** changes in place in NodeHost, with an engine companion replaced break-first ([390079c](https://github.com/mcurcio/ear/commit/390079ca2e1064799dca25e07f1eef3449674e0e))
* **core:** claim and unclaim ports in a change in place ([0667021](https://github.com/mcurcio/ear/commit/0667021e78da1e8eea264b7eb55c2ad73c920e68))
* **core:** holds, code swaps and their acknowledgement in the port block ([2d13080](https://github.com/mcurcio/ear/commit/2d13080670b155e8358eeacbf501a6caecdfab1b))
* **core:** make a replacement companion before breaking the old one ([3ed5769](https://github.com/mcurcio/ear/commit/3ed5769e7fb4fddbdb163cad7721c0b8abb47467))
* **core:** pause a sink's consumer while the type swaps what it writes into ([fb45474](https://github.com/mcurcio/ear/commit/fb45474d894bc0647dfc0b7a50e4944553917a62))
* **core:** replace sinks, sources, sound cards and recordings in a change in place ([4a6c3c0](https://github.com/mcurcio/ear/commit/4a6c3c0751351b40496a4e0dad3f512640d41824))
* **core:** reshape a node's block when its ports change, in place or between configurations ([fa07a41](https://github.com/mcurcio/ear/commit/fa07a4103bb1c7354c385a7c2bcffadaf32c2247)), closes [docs/engine.md#the-one-data-loop-and-invokes](https://github.com/docs/engine.md/issues/the-one-data-loop-and-invokes)
* **core:** the configuration machine's change states ([6b90902](https://github.com/mcurcio/ear/commit/6b909024cd3abcc48c33bb3ee4e5f82c2b112000))
* **core:** the node aggregate's change in place ([d7786df](https://github.com/mcurcio/ear/commit/d7786df6c77ece5f78462ac5af1bd252c4d0aabd))
* **core:** whenReady and ConfigureDone, a change's one later answer ([9ad55c0](https://github.com/mcurcio/ear/commit/9ad55c02e50d704892aa516c36ec880d716b9e76))
* **rtp:** change address, port, format, rate and latency in place ([9c21465](https://github.com/mcurcio/ear/commit/9c21465731d903c64b84c07cc877b0f622d51feb))
* **sendspin:** change name, port and server in place by swapping the client ([3c70105](https://github.com/mcurcio/ear/commit/3c7010537056e486546959b25404f16aa83e5793))
* **web:** redraw a reshaped node in place, say what a change in place's buttons end, and toast its fallback ([febecb2](https://github.com/mcurcio/ear/commit/febecb2210bb2d97cd8d49827c56ef8bab40cf5f))

### Bug Fixes

* **core:** a replacement's flush item makes nothing once a newer break asked for another ([d14aa4f](https://github.com/mcurcio/ear/commit/d14aa4f7b880d5acaa93279695a13afa28ffe22b))
* **core:** a start() that throws in the batch that began a change in place fails the node ([6791cea](https://github.com/mcurcio/ear/commit/6791ceae1694bb9936d4935f9a92da845515e800))

## [4.2.0](https://github.com/mcurcio/ear/compare/v4.1.1...v4.2.0) (2026-11-25)

### Features

* **web:** colour tokens and a dark theme ([6521653](https://github.com/mcurcio/ear/commit/65216530086e95015839f9f484294ec71a57a695))
* **web:** command palette, shortcuts, canvas adding and kept places ([f4f6636](https://github.com/mcurcio/ear/commit/f4f6636c25c57adfdc3c26c059f1b68e43e8ebda))
* **web:** fit phones and touch screens, a foldable's two screens included ([b3a7f1c](https://github.com/mcurcio/ear/commit/b3a7f1cf98677fed80879bc6c64f18bfd71d69e5))
* **web:** in-flight feedback, toasts and the ear.conf gutter ([53160d6](https://github.com/mcurcio/ear/commit/53160d61633430d578c0b1895f351c394f24f9a2))
* **web:** restyle node boxes, wires and meters ([98de119](https://github.com/mcurcio/ear/commit/98de11953cf1912002adac2cdbeb3095156b6bb1))
* **web:** top bar, inspector and ear.conf drawer ([69b0541](https://github.com/mcurcio/ear/commit/69b054111442c95c0413d0cdda0ebe7b308b5f63))

### Bug Fixes

* **web:** fit the view once laid out, a segmented lifecycle bar, the palette's long hints and the phone-width top bar ([a983322](https://github.com/mcurcio/ear/commit/a9833225cb4eb923ae72a1cf99a0b08a246cf7c8))

## [4.1.1](https://github.com/mcurcio/ear/compare/v4.1.0...v4.1.1) (2026-11-22)

### Bug Fixes

* **core:** a close that completed is never judged overdue ([e35a683](https://github.com/mcurcio/ear/commit/e35a6836516c884f9d47ade8af923144e10ddbd9))
* **core:** a configuration freed with its node is freed in teardown's order ([c9adf16](https://github.com/mcurcio/ear/commit/c9adf16d9a499a08dfe71e9ef4d03e149bb8e853))
* **core:** ear.close-overdue no longer counts a loop that never started as open ([d99d143](https://github.com/mcurcio/ear/commit/d99d143b4e35c8eab967d55a387766eb80eafab3))
* **core:** ear.close-overdue says its close was under way when nothing is left open (review) ([623ccc9](https://github.com/mcurcio/ear/commit/623ccc927fab7b8b33dddd80854c727e489f1898))
* **sendspin:** what is sent to the server is dated by the capture latency upstream (slice 3c) ([b0c4ddd](https://github.com/mcurcio/ear/commit/b0c4dddb4ebf44c2fe48485385107862e1565f0e))

## [4.1.0](https://github.com/mcurcio/ear/compare/v4.0.0...v4.1.0) (2026-11-15)

### Features

* **airplay:** an airplay node type on AirPlay 1, with shairport-sync in the images (slice 9) ([da29b42](https://github.com/mcurcio/ear/commit/da29b429770dab7c7d25d2a90aa25f657b97a97f))
* **airplay:** the airplay2 setting, nqptp run by the operator, a listing per service, nqptp in the dev image for tests (slice 9) ([7f86408](https://github.com/mcurcio/ear/commit/7f864089df56780cd623d17752673433cef8fd96))
* **core:** pipe receivers, programs and any-port claims in the node framework (slice 9) ([ed9093e](https://github.com/mcurcio/ear/commit/ed9093e5a75c785b2dbce951bdfd633422180840))
* **core:** programs that need shared memory, ready once it exists and ended when it goes, and boolean setting rows (slice 9) ([a7f3145](https://github.com/mcurcio/ear/commit/a7f3145f8e5a4bc27b9092430a95bcfcab671c29))
* **mdns:** listings probed and renamed on a clash, two airplay nodes of one name told apart (slice 9) ([2290f42](https://github.com/mcurcio/ear/commit/2290f421d7606ae0b0416f53138761e2f950da24))
* **runtime:** programs run by ear and pipe receivers on PipeWire's pipe module (slice 9) ([ee971ce](https://github.com/mcurcio/ear/commit/ee971ce171675bd4f98a80847db8151dc97225c4))

### Bug Fixes

* **airplay:** ear's own runtime folder every boot, a program's whole group ended, host labels that are DNS labels (slice 9 review) ([57aa06a](https://github.com/mcurcio/ear/commit/57aa06a34c723e4cc65e45753f9d5547abfa1120))

## [4.0.0](https://github.com/mcurcio/ear/compare/v3.0.0...v4.0.0) (2026-11-15)

### ⚠ BREAKING CHANGES

* **config:** ear.conf's top-level graph_frequency and block_size are
refused (ear/unknown-directive) with what to write instead, from the file's
own values: "graph_frequency is no longer a directive: graph settings moved:
write graph { rate 44.1khz; block_size 512; }". A bare-number rate, the graph
rate's or an rtp node's, is refused (ear/bad-rate: "48000 has no unit: write
48000hz or 48khz"). --graph-frequency is refused, saying to write --rate
with a unit. No compatibility is kept: rewrite ear.conf with a graph { }
block and units on every rate.

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01MtEdSSMnWMDCszQdw5TZut

### Features

* **config:** rates are written with units, in a graph { } block ([39c0f45](https://github.com/mcurcio/ear/commit/39c0f45c99dc07471138acc80541978d07306891))
* **control:** a node's own knobly text, read and replaced (node-text) ([3e9a2c6](https://github.com/mcurcio/ear/commit/3e9a2c657e7c641707d9e9fa05c3688103884f5b))
* **control:** ear.sink-dropped and ear.source-shortfall on standard output ([371c4e5](https://github.com/mcurcio/ear/commit/371c4e5f6a944808a13615fef68914450f5a24c5))
* **control:** node.addText appends a new node's knobly statement (node-text) ([7e852f1](https://github.com/mcurcio/ear/commit/7e852f1059d07595991249e2891df316e44b90fc))
* **control:** the companions feature: each node's companion list on the wire and node.companionsChanged ([4230a3c](https://github.com/mcurcio/ear/commit/4230a3cd591654321796b1e60f7714e6ed5f3914))
* **control:** the counters feature and counters.changed, and the two counter records (cycle facts D2) ([ced7c08](https://github.com/mcurcio/ear/commit/ced7c08d18cd39e1797872434fb9f51a4110fb1b))
* **core:** a node's companion list, told by NodeHost and its counters paced by CounterWatch ([84026c3](https://github.com/mcurcio/ear/commit/84026c375de3cc74be3a68d5c7979f79c711583f))
* **core:** claims, so a second rtp node on one UDP port is refused held by node <first> (slice 3c) ([7b5a1ff](https://github.com/mcurcio/ear/commit/7b5a1ff6331045b93c57413f15d7d66abfb4ad87)), closes [writing-a-node-type.md#claims](https://github.com/mcurcio/writing-a-node-type.md/issues/claims) [engine.md#rtp-receivers](https://github.com/mcurcio/engine.md/issues/rtp-receivers) [#readiness-deadlines](https://github.com/mcurcio/ear/issues/readiness-deadlines) [node-types.md#rtp](https://github.com/mcurcio/node-types.md/issues/rtp)
* **core:** cycle counters per graph and per node (cycle facts D1) ([b24bfbf](https://github.com/mcurcio/ear/commit/b24bfbf87498d23db3d9bbba5049a95d918dd2db))
* **core:** cycle facts and the one rule that states them (cycle facts C1) ([6874285](https://github.com/mcurcio/ear/commit/68742852bebdb09f63822a02d6617c7e515dd850))
* **core:** GraphCycle::ranRawNs, when the block really began a cycle ([910279b](https://github.com/mcurcio/ear/commit/910279bb02c162b36b69aa8e866418c1888d48e3))
* **core:** one latency model, series and parallel kept apart (root classes R1) ([8d11cd7](https://github.com/mcurcio/ear/commit/8d11cd7aab7fffed97d00dee03b4f6d4f0d28a5a))
* **core:** readiness deadlines for companions and the quantum guard (slice 3b.4) ([55601e2](https://github.com/mcurcio/ear/commit/55601e274837d5415f7669223cfa04613089973d))
* **core:** recordings, so a second file node on one path is refused held by node <first> (slice 3c) ([5a3396d](https://github.com/mcurcio/ear/commit/5a3396d67c9abbd7259a16a898a3c4e61d4afb20)), closes [writing-a-node-type.md#recordings](https://github.com/mcurcio/writing-a-node-type.md/issues/recordings) [#claims](https://github.com/mcurcio/ear/issues/claims) [#file](https://github.com/mcurcio/ear/issues/file) [engine.md#readiness-deadlines](https://github.com/mcurcio/engine.md/issues/readiness-deadlines)
* **core:** SampleRate and FrameClock(SampleRate) (cycle facts C6a) ([0d16b07](https://github.com/mcurcio/ear/commit/0d16b07e06ef2e08754c87caf3b65f2871f7d687))
* **core:** sinks stamp their upstream latency and count their drops (slice 3b.1) ([51410af](https://github.com/mcurcio/ear/commit/51410af26b88316af6df6127740fbafc2bc261c2)), closes [docs/engine.md#sinks](https://github.com/docs/engine.md/issues/sinks) [docs/engine.md#latency-per-bank-pair](https://github.com/docs/engine.md/issues/latency-per-bank-pair) [docs/writing-a-node-type.md#sinks](https://github.com/docs/writing-a-node-type.md/issues/sinks)
* **core:** sources keep in step with the clock on cycle facts, and sinks' chunks carry them (cycle facts C4b) ([75a64c1](https://github.com/mcurcio/ear/commit/75a64c1f7c34e814134719abd905be5a272aef26))
* **core:** sources, played by their block before its code (slice 3b.2) ([cbe6cf7](https://github.com/mcurcio/ear/commit/cbe6cf7f261ea49fbdb9395d17155853a01556d3))
* faults split by owner, an adapter's bug reported as ear.internal-error (root classes R4b) ([49a3047](https://github.com/mcurcio/ear/commit/49a3047fbe38315b659b3130594003e218ccc607)), closes [docs/architecture.md#faults-by-owner](https://github.com/docs/architecture.md/issues/faults-by-owner)
* **pipewire:** the engine states every cycle's facts (cycle facts C2) ([5e214ba](https://github.com/mcurcio/ear/commit/5e214ba0acfacf7bccc00a2e7bdb4b352b0fe048))
* **sendspin:** one owner of the played timeline, the source's clock (slice 3c) ([31285ed](https://github.com/mcurcio/ear/commit/31285edb700b9e61b219c798f383f2cfe82be445))
* **sendspin:** sendspin on the type's class, and a stopped node stays connected (slice 3c) ([9ad571a](https://github.com/mcurcio/ear/commit/9ad571a98e021d47cb89ae89bca2e0f03d4015bc))
* **sendspin:** skip every catch-up the cycle facts state, however long (cycle facts C4a) ([339149b](https://github.com/mcurcio/ear/commit/339149bf53c1212d63db30c16e6eab75a90f2874))
* **web:** companion badges on each node ([ddedf1f](https://github.com/mcurcio/ear/commit/ddedf1f6886fee0a61b038ca4212a43febd63f09))
* **web:** knobly syntax highlighting from knobly v1.0.0 ([feb45dc](https://github.com/mcurcio/ear/commit/feb45dc770f95fb4de9df86d9fa2c2b44f17223c))
* **web:** the add-node form takes knobly ([fece90f](https://github.com/mcurcio/ear/commit/fece90f84098977bb4459f55f5d7b49157fa5f82))
* **web:** the counters panel and recent marks (cycle facts D3) ([f3d5971](https://github.com/mcurcio/ear/commit/f3d5971ab1a72c9d0649568816801f138911499e))
* **web:** the engine facts show the graph's rate in kHz ([d9c8c9e](https://github.com/mcurcio/ear/commit/d9c8c9e51bbad3b1492654292a6d79b07218d1c7))
* **web:** the node box edits knobly ([d4a7fac](https://github.com/mcurcio/ear/commit/d4a7faceb6f770a54f068efbd7407dce862a693b))

### Bug Fixes

* a stop ends with ear: stopped, and the keeper's watch goes as it begins ([d5b08d0](https://github.com/mcurcio/ear/commit/d5b08d0ef85457957d7e4144e9d619e340b1c151)), closes [docs/node-types.md#failures](https://github.com/docs/node-types.md/issues/failures)
* an idle writer owes nothing, and a stall past the feed is proven back in sync (cycle facts C4 review) ([1a6bad8](https://github.com/mcurcio/ear/commit/1a6bad80b22bf09fb3bea1bec41ccbc0bf849793)), closes [docs/node-types.md#clock](https://github.com/docs/node-types.md/issues/clock)
* **control:** a node's text ends where it ends, in the file's line ending ([7f7aeff](https://github.com/mcurcio/ear/commit/7f7aeff9804c48ff0a8ebbfbc4b391d8c53d192a))
* **control:** companion lists only for nodes a client holds ([70c621a](https://github.com/mcurcio/ear/commit/70c621a61da45a5c4743f204a7d1d2f72fd6b27c))
* **core:** a declared delay is a latency path, a misfit plan fails configure (root classes R2 review) ([884f8c9](https://github.com/mcurcio/ear/commit/884f8c9a6ca68908e64c4a482e47bf76983df8f3))
* **core:** a declared delay names its path, and the path must exist (root classes R2) ([26e75ff](https://github.com/mcurcio/ear/commit/26e75fffdedb8bc60708eb53af767b6af4028f4b))
* **core:** a leaked configuration's store writes dropped, its record freed after its late close, checked on the real engine (slice 3c) ([7879852](https://github.com/mcurcio/ear/commit/78798528fcd5d2cc455a3b659f827fa9eb48e7ae))
* **core:** a left source never runs on a state that is gone, replaced strand workers joined (slice 3c) ([e302d49](https://github.com/mcurcio/ear/commit/e302d496e7b1a0a572fe3abd5548f7cf43459b21)), closes [writing-a-node-type.md#loops](https://github.com/mcurcio/writing-a-node-type.md/issues/loops)
* **core:** a multicast rtp node shares its port with a program that binds it by SO_REUSEADDR, and a wedged leak's refusal says so (slice 3c) ([4edb09d](https://github.com/mcurcio/ear/commit/4edb09dec3742cbf87009c2962f7998870acbec8)), closes [writing-a-node-type.md#claims](https://github.com/mcurcio/writing-a-node-type.md/issues/claims) [engine.md#rtp-receivers](https://github.com/mcurcio/engine.md/issues/rtp-receivers) [node-types.md#rtp](https://github.com/mcurcio/node-types.md/issues/rtp)
* **core:** a node whose only outputs are sinks' banks is silenced with no fade (slice 3c) ([874dce9](https://github.com/mcurcio/ear/commit/874dce905fe7732378997b9042f87ebe0695ff87)), closes [architecture.md#fades](https://github.com/mcurcio/architecture.md/issues/fades) [writing-a-node-type.md#sinks](https://github.com/mcurcio/writing-a-node-type.md/issues/sinks)
* **core:** a stall lasts while the graph is behind, not while cuts are adjacent ([7a1b4fe](https://github.com/mcurcio/ear/commit/7a1b4fe58f60049b59bd280674981237f5ab1114))
* **core:** a superseded node's counts reach the records, its span open until it is gone ([c82e5be](https://github.com/mcurcio/ear/commit/c82e5be3f63d8af846c2f1511ea97baa4a7aa0d6)), closes [docs/engine.md#counters](https://github.com/docs/engine.md/issues/counters)
* **core:** a type's throw at parse refuses the edit, and none goes unrecorded (root classes R4c review) ([d98ed47](https://github.com/mcurcio/ear/commit/d98ed476533c12ef539b677a403528e4f6c16d88))
* **core:** a type's throw is a fact about its node (root classes R4c) ([e598251](https://github.com/mcurcio/ear/commit/e598251e6233a28baf5569eb3834ebe1d01329ea))
* **core:** add a companion's latency in series beyond its bank's peers, and cover the companion rules (slice 3b.3 review) ([40be60a](https://github.com/mcurcio/ear/commit/40be60af040988a9c12899dd27e26d2f630acc2c))
* **core:** cuts counted for any span, not only the ring's (cycle facts C1 review) ([c27c109](https://github.com/mcurcio/ear/commit/c27c109460225b165f139a1c4d641c74362c4175))
* **core:** date a source by its paired outputs' declared latency, keep time exactly, and harden its waits (slice 3b.2 review) ([6c1299b](https://github.com/mcurcio/ear/commit/6c1299b5567f580e3258fedf87f4f3bf2e84eba9))
* **core:** date a split chunk's second call by its own first frame, and harden the block's latency (slice 3b.1 review) ([e4b72cf](https://github.com/mcurcio/ear/commit/e4b72cf66190e972e428e27613a6b45f715f9f05))
* **core:** keep a card's ALSA buffer, pin the quantum floor, and judge late or unmade deadlines fairly (slice 3b.4 review) ([f7a4295](https://github.com/mcurcio/ear/commit/f7a4295c3d029e5b0401bf25ae2b0944c4689456))
* **core:** stores refuse a blocking write on the main loop, tell an unconfirmed write apart, read and narrow on one descriptor (slice 3c) ([2e3888e](https://github.com/mcurcio/ear/commit/2e3888e86fa87a4092675d05ff81a3098e2a3976))
* **core:** teardown step 5 destroys a never-started loop's state before the instance (slice 3c) ([5fe3bf4](https://github.com/mcurcio/ear/commit/5fe3bf4a91955eae3308e677f83a6f907895ff01)), closes [docs/architecture.md#teardown-by-dependency](https://github.com/docs/architecture.md/issues/teardown-by-dependency) [writing-a-node-type.md#loops](https://github.com/mcurcio/writing-a-node-type.md/issues/loops)
* **core:** teardown step 5 frees the sinks before the instance (slice 3c) ([97d1c5e](https://github.com/mcurcio/ear/commit/97d1c5e8cbcaf6edb0eafb35255ad6ebb3d4d8ff)), closes [docs/architecture.md#teardown-by-dependency](https://github.com/docs/architecture.md/issues/teardown-by-dependency) [writing-a-node-type.md#sinks](https://github.com/mcurcio/writing-a-node-type.md/issues/sinks)
* **core:** the node machine says what it drops, and every dropped type fault is logged (root classes R4c) ([9756961](https://github.com/mcurcio/ear/commit/9756961572e76a6e39a07259eda10f8f0bd319e4))
* **core:** the recording path rule is core's, and a leaked recording closes before its path is free (slice 3c) ([ee8d4e8](https://github.com/mcurcio/ear/commit/ee8d4e83b2aed04089822f03f0bac27f662d1274)), closes [writing-a-node-type.md#recordings](https://github.com/mcurcio/writing-a-node-type.md/issues/recordings)
* no blocking invoke into a wedged data loop, from any path (root classes R4b) ([b9ab3db](https://github.com/mcurcio/ear/commit/b9ab3db61029b2cc98f7b9c00691f9b68f7f58f6))
* owned faults leave nothing registered and refusals survive nesting (root classes R4b review) ([10b4337](https://github.com/mcurcio/ear/commit/10b4337fc7d92c14e4c35a0cd3f769cba6bedbc7))
* **pipewire:** a lost cut fails, and a left listener keeps itself (cycle facts C2 review) ([a119aea](https://github.com/mcurcio/ear/commit/a119aea89a6b9fb647cfbe33f4f7e26dfe104eca))
* **pipewire:** no route around the property table (root classes R6 review) ([f7067aa](https://github.com/mcurcio/ear/commit/f7067aadfd3a5622748890bc12e18cbdc18463af))
* **sendspin:** a debt is paid from everything readable, skipping again what the writer adds while it is owed ([a3bbd37](https://github.com/mcurcio/ear/commit/a3bbd377781ccf300ce0382d2652edf685043b44))
* **sendspin:** a debt's payment skips in two passes at most, so the data thread's work is bounded ([d26e833](https://github.com/mcurcio/ear/commit/d26e833725ea973efebcc17b3046438521f5b206))
* **sendspin:** a node stopped while the server streams stays connected (slice 3c) ([66e0bb0](https://github.com/mcurcio/ear/commit/66e0bb06f42975d90dbd13c2da11aa862cda059a)), closes [node-types.md#sendspin](https://github.com/mcurcio/node-types.md/issues/sendspin)
* **sendspin:** a pending drop timeline skips a jump, the judge models it from the code's own facts, and S3c.6c owns one timeline (slice 3c) ([40a4fad](https://github.com/mcurcio/ear/commit/40a4fad7d64f144b215e7946e445c60a8e523625))
* **sendspin:** a stall's unskipped remainder is paid before the library is told (cycle facts C4) ([5affeb3](https://github.com/mcurcio/ear/commit/5affeb38c5a3751a3453917a11fc862fe0e46599))
* **sendspin:** a stop's drop is told, each owner reports in its own box, no report outlives its stream (slice 3c) ([9c45f6e](https://github.com/mcurcio/ear/commit/9c45f6e56965d4052cad311a465c62116f1e2f3c))
* **sendspin:** a stop's first tick ends what the clock kept about the ring (slice 3c) ([b561df6](https://github.com/mcurcio/ear/commit/b561df61530b4b741813931a8bd46a9b976d99c7))
* **sendspin:** count only open sockets in the transport's room, and end a connection closed under it while open ([e22f998](https://github.com/mcurcio/ear/commit/e22f99893bf76a4eaeb1872fea5381fe1b888fea))
* **sendspin:** ear owes lost time only while the library cannot realign itself (cycle facts C4) ([7632a62](https://github.com/mcurcio/ear/commit/7632a62e33ca5c2f59d24089195834b36b1933fe)), closes [docs/node-types.md#clock](https://github.com/docs/node-types.md/issues/clock)
* **sendspin:** one hand-over and one timeline between the code and the feed's writer (slice 3c) ([4514e1c](https://github.com/mcurcio/ear/commit/4514e1cb63f6d4dcae5616ac0cd166851866963c))
* **sendspin:** tell the library nothing from a cycle dated behind raw time, and pay a debt in one step with the read ([01b54dd](https://github.com/mcurcio/ear/commit/01b54dd731a45e65068ce3496bfd581368a6fbb1))
* **sendspin:** the drop's timeline skips a catch-up once, and expires after a feed's worth of cycles (slice 3c) ([5527d57](https://github.com/mcurcio/ear/commit/5527d576a195372f8b2de40129882daa0baa38b3))
* **sendspin:** the dropped feed's finish never runs ahead, and its bound is derived (slice 3c) ([73a3bf8](https://github.com/mcurcio/ear/commit/73a3bf88b9dcad84dacb79145251785335e7dd38))
* **sendspin:** the library floors its playtime only when starved, so a stall's catch-up stays in sync (cycle facts C4) ([b8e3596](https://github.com/mcurcio/ear/commit/b8e359689e25082522407a21fd20478836ce0685))
* **sendspin:** the library is told after untoldBound even under constant loss, and its underrun recovery is tested (cycle facts C4) ([a96f841](https://github.com/mcurcio/ear/commit/a96f8417506a0d5159a1e25df39df9158ce24338)), closes [docs/node-types.md#clock](https://github.com/docs/node-types.md/issues/clock)
* **sendspin:** the node keeps its own time as an honest sink with a local skip ([f599d4f](https://github.com/mcurcio/ear/commit/f599d4ff420b2c4de9a42806bf4d06dcb71aa1fd))
* the keeper's watch and descriptor go as the stop begins, and a stop is bounded by ear's own word ([582c55a](https://github.com/mcurcio/ear/commit/582c55a48b450c4a3de3abda6075808f5f8137eb))
* **web:** a node's mark lasts across a port-caused replace, and rows say how much in text ([ca5a4b5](https://github.com/mcurcio/ear/commit/ca5a4b570b046c6bd2f1f9e9e6e18b545ceca545))
* **web:** a reconnect's snapshot never marks companion drops as recent ([3bc87ab](https://github.com/mcurcio/ear/commit/3bc87ab8a43c329046441ec8a69aee18b275e19a))
* **web:** the knobly boxes in forced colours, at 4.5:1, light only ([3d3f230](https://github.com/mcurcio/ear/commit/3d3f2300305a6f1535be10dbdbf41156043ad295)), closes [#f1f3f5](https://github.com/mcurcio/ear/issues/f1f3f5) [#212529](https://github.com/mcurcio/ear/issues/212529) [#1864ab](https://github.com/mcurcio/ear/issues/1864ab) [#1c7ed6](https://github.com/mcurcio/ear/issues/1c7ed6) [#a35200](https://github.com/mcurcio/ear/issues/a35200) [#8a6100](https://github.com/mcurcio/ear/issues/8a6100) [#2b7a3a](https://github.com/mcurcio/ear/issues/2b7a3a) [#2b8a3e](https://github.com/mcurcio/ear/issues/2b8a3e) [#a61e1e](https://github.com/mcurcio/ear/issues/a61e1e) [#666](https://github.com/mcurcio/ear/issues/666) [#777](https://github.com/mcurcio/ear/issues/777) [#495057](https://github.com/mcurcio/ear/issues/495057) [#c92a2a](https://github.com/mcurcio/ear/issues/c92a2a) [#e03131](https://github.com/mcurcio/ear/issues/e03131) [docs/editor.md#highlighting](https://github.com/docs/editor.md/issues/highlighting)

### Dependencies

* **deps:** knobly's pin holds its URL templates, and a bump checks SHA256SUMS and is all or nothing ([50fbae5](https://github.com/mcurcio/ear/commit/50fbae59be7576f7e9d7e7e680a7a56845bfb82e))
* **deps:** upgrade knobly to 1.0.0, one pin for C++ and JS ([53a19f7](https://github.com/mcurcio/ear/commit/53a19f7307205837a194104a3128e9baaf67f660))

## [3.0.0](https://github.com/mcurcio/ear/compare/v2.0.0...v3.0.0) (2026-11-09)

### ⚠ BREAKING CHANGES

* **core:** standard output's node records change. A removal's
line is `node <n> removed dropped=<frames>` ("state":"stopping",
"phase":"removed") in place of `node <n> stopped dropped=<frames>`.
Every node record carries "phase". New lines:
`node <n> stopping: <cause>` (stop, disabling, removing, or
`restarting (settings changed: <keys>)` / `restarting (restart
invoked)`, with a "cause" object), `node <n> starting: <cause>` for a
node configuring after a restart, retry or enable, `node <n> stopped`,
`node <n> disabled` and `node <n> still <phase> after <s>s: waiting for
<what>` (with "waitingFor"). A restart now says stopping, not starting.
A node that fails after it ran says `failed lost: <detail>`, not
start-failed. The log record's never-emitted "run" field is gone. The
wire's node.state can now carry the states stopped and disabled, and
stopping for a restart.

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01MtEdSSMnWMDCszQdw5TZut
* **pipewire:** a sound card no longer drives the graph's clock. ear's internal clock always does,
and every linked card follows it, resampled to it, so no card output is bit-perfect; a card's loss
no longer moves the clock.

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01MtEdSSMnWMDCszQdw5TZut
* **output:** standard output is one JSON record a line instead of plain
status lines; a reader matching lines matches each record's msg.

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>
Claude-Session: https://claude.ai/code/session_01MtEdSSMnWMDCszQdw5TZut

### Features

* **config:** disabled true; as a reserved node setting (slice 3a L-5) ([f3ff27a](https://github.com/mcurcio/ear/commit/f3ff27aa570ad75415873aaf26ead58f29fdef0b))
* **control:** the lifecycle on the wire: node.start/stop/restart/disable/enable, health on every node.state, protocol 1 (slice 3a L-6) ([1757efa](https://github.com/mcurcio/ear/commit/1757efa6a0af73a56135c5404efa95c761998025))
* **core:** acquire resources through a registry, start runs in two phases, tear them down by dependency ([acd8873](https://github.com/mcurcio/ear/commit/acd88731e0619573f1c511cf8e8393070f537332))
* **core:** fades, bounds and the wedged data loop (slice 3a L-3c) ([4050e76](https://github.com/mcurcio/ear/commit/4050e768eb737b8f82a782c27eb386b740745c67))
* **core:** node lifecycle machines for slice 3a, pure and tested by table ([454cee2](https://github.com/mcurcio/ear/commit/454cee2ecdef447fab096e25fa234d521e1d55df))
* **core:** NodeHost honours disabled, tells every lifecycle phase, and stdout gets its new node records (slice 3a L-3d) ([4417171](https://github.com/mcurcio/ear/commit/44171712707123a64f5f57bad53bd544a63e9971))
* **core:** the interim sink and file on the node's class (slice 3a L-4b) ([fea3700](https://github.com/mcurcio/ear/commit/fea37002878a719e19bab51cca60ed7374d8cede))
* **core:** the node type's class, configure and its contexts (slice 3a L-4a) ([a0194f6](https://github.com/mcurcio/ear/commit/a0194f60c324172f8b4801e7400fef48602a3d36))
* **core:** write node types as a spec and a behaviour, with Io by bank and a harness ([eb661cf](https://github.com/mcurcio/ear/commit/eb661cf1bc47fddfdd37931e84eaa9128703859c))
* **output:** a main-loop stall watchdog (slice 3a L-7) ([7037dde](https://github.com/mcurcio/ear/commit/7037ddee03a028b9742435401fbaf9caf2c2bbb8))
* **output:** add the output thread, descriptor capture and ear's own pw_log ([42d05a2](https://github.com/mcurcio/ear/commit/42d05a27b38113f0e3b6e88b97fb674ee238ff47))
* **output:** write every standard output line as one JSON record ([fb91f20](https://github.com/mcurcio/ear/commit/fb91f2001f2e486ae40f32af0afe4ef64b559636))
* **pipewire:** asynchronous drive and fade on port blocks for slice 3a ([571cebf](https://github.com/mcurcio/ear/commit/571cebf247a54fd93c7dc7a2fa8ce53557e337df))
* **pipewire:** ear's internal clock always drives, cards follow, with latency per bank pair ([da0ef2e](https://github.com/mcurcio/ear/commit/da0ef2e4360defcaeee68d2bd010c9c3abe1913f))

### Bug Fixes

* **control:** pace log records per node or source, so a flooding library cannot push out states and notes ([179bff3](https://github.com/mcurcio/ear/commit/179bff3b90cf005280b580158b04dcf973df50f7))
* **control:** snapshots stamped at the read, a disabled add's first node.state, the editor's own clock (slice 3a L-6 review) ([04afc31](https://github.com/mcurcio/ear/commit/04afc314047f0f9e3415079df3672c9671da1874))
* **core:** a port-caused replace is gone only after its older node, and stdout keeps superseded nodes apart (slice 3a L-3d review) ([bc87a66](https://github.com/mcurcio/ear/commit/bc87a66e3d1e1de585098cbfb6578dba6d0dea2d))
* **core:** close the lifetime gaps around a run's teardown and leak ([c75bd3e](https://github.com/mcurcio/ear/commit/c75bd3efcc00f3571d3023b6b4ea79b85214d6e2))
* **core:** faults during a restart's drive, input queue, record order and driveNow (slice 3a L-3a review) ([6871832](https://github.com/mcurcio/ear/commit/6871832c597f3ff38d540be2aae6ce42f7110421))
* **core:** key node types on named namespaces, and test real types through TypeHarness ([54b20c2](https://github.com/mcurcio/ear/commit/54b20c2bed2c11f26613035ff31621e078f400d7))
* **core:** members found by name, broken rules recorded, nothing a type does thrown out (slice 3a L-4a review) ([07929a1](https://github.com/mcurcio/ear/commit/07929a184d1316f94cf98348047597087b4a24c4))
* **core:** the sink ramp held exact, no throw on the drive path, file's open guarded (slice 3a L-4b review) ([0c8a0ae](https://github.com/mcurcio/ear/commit/0c8a0aecd396566a84b1686981cf93f7d6f72350))
* **core:** the wedge reaches the engine's adapters, bounds get a grace (slice 3a L-3c review) ([db6dd28](https://github.com/mcurcio/ear/commit/db6dd280e78dfbdbd7d8745966216175027af628))
* **output:** keep a crash's last words, and end the capture past a surviving duplicate ([0d25b28](https://github.com/mcurcio/ear/commit/0d25b28a62201dcdacb71cd3dcdf61173c13a24a))
* **output:** the stall's length measured by the beat, honest bounds (slice 3a L-7 review) ([3013d9f](https://github.com/mcurcio/ear/commit/3013d9fa789e5b2a1ae8572ce39df48958c1e3fa))
* **pipewire:** a data-thread stall never resets the internal clock off the raw clock ([c1bb9d2](https://github.com/mcurcio/ear/commit/c1bb9d246b2f83c1858f5f487e47e09938695bf2))
* **pipewire:** flush denormals only on the data thread, and combine only routed ports' latency ([442dad9](https://github.com/mcurcio/ear/commit/442dad96e5510acebb850b70e51cb46d7cfacc4e))
* **pipewire:** reset the engine log's bell with an exchange, so no wakeup is lost ([5506d0b](https://github.com/mcurcio/ear/commit/5506d0bf01fbd386abe77a98b63596b0b8663d90))
* **sendspin:** an address's share at the transport counts only sockets its peer has not closed ([43266e9](https://github.com/mcurcio/ear/commit/43266e921640c5b75bb7f8e1d7c214f8ddd02f63))
* **sendspin:** poll each transport socket once an admission, and pin the share and the clock's limits ([f1d6eec](https://github.com/mcurcio/ear/commit/f1d6eecf30e1ba9e28e065512f43f47ec95f0366))
* **sendspin:** require the boot log, so a key file it cannot narrow is never dropped ([be66fd3](https://github.com/mcurcio/ear/commit/be66fd391b7b4ec4458c6e1519cf08c95cc31fac))

## [2.0.0](https://github.com/mcurcio/ear/compare/v1.0.0...v2.0.0) (2026-11-06)

### ⚠ BREAKING CHANGES

* **nodes:** every route in ear.conf changes. white: MONO is noise.mono.
file: FL, FR are record.left, record.right. card: playback_N is play.N and
capture_N is capture.N. rtp: channel_N is stream.N. sendspin: from_server_FL,
from_server_FR are from.left, from.right and to_server_FL, to_server_FR are
to.left, to.right. An old name is refused as unknown-port.

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>

### Features

* **nodes:** a port is <bank>.<member>, declared in named banks ([dca7be3](https://github.com/mcurcio/ear/commit/dca7be31b3bd385f0dd85d468b4fa898d2dcad11))
* **sendspin:** listen and advertise over mDNS, per node ([611ac9e](https://github.com/mcurcio/ear/commit/611ac9e15501c568a3cce49320e1b7d84877d85a))
* **sendspin:** play Music Assistant's audio through a sendspin node ([bb27b57](https://github.com/mcurcio/ear/commit/bb27b577960ec5fb8f58619649bca79839dd2aef))
* **sendspin:** send routed audio to Music Assistant, paired by a code ([1083128](https://github.com/mcurcio/ear/commit/1083128e71866b027405e5f3691dd609afd1fd48))

### Bug Fixes

* **core:** a name added back waits until its old node has gone ([a2cd221](https://github.com/mcurcio/ear/commit/a2cd221a177ebfe37d0a02a66885d4fd15f6eb0a))
* **sendspin:** answer mDNS as RFC 6762 says, and reflect nothing ([25fd286](https://github.com/mcurcio/ear/commit/25fd286984b482d4b51ee83874844bacf9993693))
* **sendspin:** configure asks for the whole carried patch, and a flood's cost is stated ([f84a3e4](https://github.com/mcurcio/ear/commit/f84a3e41bfbcd95196d906b1726b1c71290f4397))
* **sendspin:** hold one format, report what still plays, and date audio at the device ([7ec1f88](https://github.com/mcurcio/ear/commit/7ec1f884965d88f2b596082e39bca71ce4b6bb37))
* **sendspin:** keep every key file at 0600, not only a live node's ([2b2511e](https://github.com/mcurcio/ear/commit/2b2511ee3e2916a7657070cd652bacd246cb71d3))
* **sendspin:** limit what a peer that proved nothing can cost the transport ([eaf717c](https://github.com/mcurcio/ear/commit/eaf717c29926a57de9976614b1e81f1446765089))
* **sendspin:** sockets that prove nothing give way, so holding them keeps no server out ([016bd10](https://github.com/mcurcio/ear/commit/016bd100f8e6b3a81b0552e7e500d5876b2cb014))
* **test:** take the last `;` out of a test name ([18edd06](https://github.com/mcurcio/ear/commit/18edd06e85b7050099a174ef12fcf471c35ce8a5))

## [1.0.0](https://github.com/mcurcio/ear/compare/v0.0.0...v1.0.0) (2026-11-01)

### ⚠ BREAKING CHANGES

* --config and ear.json are gone; ear reads ear.conf
(knobly) from --config-dir. A route to an undeclared port at boot no
longer exits 1.

Co-Authored-By: Claude Opus 5.5 <noreply@anthropic.com>

### Features

* add milestone 1 packages with their frozen interfaces (slice 0) ([70d30b3](https://github.com/mcurcio/ear/commit/70d30b331eab7f60063f1e4ab1355fc80051c8df))
* batch 2 interfaces as compiling stubs (slice s0) ([859459b](https://github.com/mcurcio/ear/commit/859459b2c8d38f5f8c5d0ce6233624146e713324))
* **config:** edits at the source; graphFile wire vocabulary and status lines ([8e4bd41](https://github.com/mcurcio/ear/commit/8e4bd41224e22440e7317df63fd79695a11a1bd8))
* **config:** graph file keeper on one background thread ([2f729bf](https://github.com/mcurcio/ear/commit/2f729bf79d879ee9f29eba7ea373c22115b3707e))
* **config:** knobly in the build; graph file model and desired graph plans ([512d27d](https://github.com/mcurcio/ear/commit/512d27d953b5d22e59befc6127b3a2dd9cd8e733))
* **control:** boot ear from the graph file, print status lines, and add the owner's white-to-file system tests (slice S6) ([15c329a](https://github.com/mcurcio/ear/commit/15c329a665224cc112c93e33452102903ac708bb))
* **control:** graph JSON, JSON-RPC envelope, commands, events, main-loop gateway and sessions (slice R1) ([68fe260](https://github.com/mcurcio/ear/commit/68fe260163c99821d80ffb24fb60865e82eb6c91))
* **core:** desired graph, node catalogue, node lifecycle and node host (slice S2) ([20cddf6](https://github.com/mcurcio/ear/commit/20cddf62d94d356d8a7468347485c6dbc4f99684))
* **core:** graph edits, observers first, close(), block-first node framework with restart, removal and sound cards, graph read and card ids (slice C1) ([9883c77](https://github.com/mcurcio/ear/commit/9883c77c64be1212a818d64136e87d50d17fbc94))
* **core:** reconcile route links from live ports and link events (slice S3) ([f74d005](https://github.com/mcurcio/ear/commit/f74d005dd6923a0964aeb37b2f5a29f533352e3e))
* ear runs from a knobly graph file kept live by the control port ([251a5cd](https://github.com/mcurcio/ear/commit/251a5cd5186fa84744a5f0267b5781df9ca7fd20))
* **folder:** confined folder shared by recordings and the graph file ([cc15cb0](https://github.com/mcurcio/ear/commit/cc15cb0ccd86d4356e04ff018a09af439824f474))
* **join:** main.cpp wiring and flags, system tests through out/ear, image smoke; stop waits for every close handshake; the level bell rings once per window (slice J) ([39e44fb](https://github.com/mcurcio/ear/commit/39e44fb951e730a6e5e6e275f7e4d51873e16a2d))
* **nodes:** add the white and file node types (slice S5) ([a7cd986](https://github.com/mcurcio/ear/commit/a7cd9861e6ddf15579cef454aadd289d41b759cb))
* **nodes:** rtp node receives network audio (tracer) ([92900ee](https://github.com/mcurcio/ear/commit/92900ee2ae6cfbb9869186f12411d6fee37bdb10))
* **nodes:** the card node type and builtinNodeTypes white, file and card (slice E2b) ([fc864f3](https://github.com/mcurcio/ear/commit/fc864f33c79d508de99ece220f97356975c069ba))
* **pipewire:** ALSA sound cards with their own links, loss teardown and the test ALSA card (slice E2a) ([43b3260](https://github.com/mcurcio/ear/commit/43b32600e5ff2189d543f1bd186f81c1f767ccd3))
* **pipewire:** drive barrier, graph group, clock-aligned levels, main-loop executor and scheduling report (slice E1) ([3d76e9b](https://github.com/mcurcio/ear/commit/3d76e9bb81aecb605f6533686027f2a076e809fd))
* **pipewire:** hand realtime frames to an ordinary thread through a ring (slice S4) ([31b5009](https://github.com/mcurcio/ear/commit/31b500941d38ccfe1f22067e0f4d5b65d9cf01c5))
* **pipewire:** run PipeWire in-process with port blocks, live ports and links (slice S1) ([61e37fa](https://github.com/mcurcio/ear/commit/61e37fac67e870526988bf88b5c44b73cf86e7f0))
* **server:** control thread, port 7777 with files, Host and Origin checks, /rpc, bounded queues, level bell and stop (slice R2) ([d60b2cf](https://github.com/mcurcio/ear/commit/d60b2cfc20580323ef6cfc275053cbd0e28a6d37))
* **skills:** add JUCE API reference generator and JUCE skills ([3405873](https://github.com/mcurcio/ear/commit/3405873d8fd5ddcfcdabf05fb22373399c955dde))
* **web:** ear.conf text pane with diagnostics and save ([0fea379](https://github.com/mcurcio/ear/commit/0fea37991806b9f60459c5fb2bd9f87d9918c248))
* **web:** graph editor with live levels, reconnecting rpc client and fixture-tested reducer (slice W1) ([7a25a55](https://github.com/mcurcio/ear/commit/7a25a551fd2ed4e2ecf1fa520aaa30cfd5e04ef4))

### Bug Fixes

* **config:** refuse unwritable and oversized edits; run every test ([bafbb7e](https://github.com/mcurcio/ear/commit/bafbb7e5a8dbf7db61c5e58bbd6b86f2dffffa89))
* **nodes:** file paths stay inside the recordings folder ([5350308](https://github.com/mcurcio/ear/commit/53503080a4d9967a07c12924c5d4163b4f8feb13))
* **rtp:** end review: probes that bite, a failed sync fails the receiver, shared outside-node plumbing ([155702b](https://github.com/mcurcio/ear/commit/155702b2e92b20ba8560736b027aaa9ab7f45be5))
* **server:** a full descriptor table no longer spins the control port; steady J(5) and E2(3) tests; block-first lifecycle in AGENTS.md; review errata ([889ccc5](https://github.com/mcurcio/ear/commit/889ccc50e57de70178fb3b93708a1cb7010bb696))
