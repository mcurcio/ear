# Writing a node type

A node type is what a `node <type> <name> { ... }` line in `ear.conf` names: the built-in
ones, from `white` to `airplay`, are in [node-types.md](node-types.md). This page is
the type API as a library: how a type is laid out and registered, what it declares, the class the
framework makes once per configuration, the rules the framework holds it to, and how it is tested.
It ends with a complete worked example, the built-in `tone` type's own files.

The framework owns everything around a type: the node's port block, its state, fades, barriers,
teardown, failures and timing. A type declares its settings and ports, acquires resources, and
gives the code that runs on the realtime thread. It never calls PipeWire, never writes to standard
output, never reads a clock, and never sets the node's state.

## Layout and registration

A folder registers its type: nothing else names it, not `main.cpp`, not `src/nodes/CMakeLists.txt`,
not a list. Configure looks for folders again on every build and prints `Node types: ...`.

```
src/nodes/<type>/
  CMakeLists.txt                       ear_node_type(SOURCES <type>.cpp TESTS tests/<type>_test.cpp)
  include/ear/nodes/<type>.hpp         one function: std::unique_ptr<const NodeType> make<Type>NodeType();
  <type>_spec.hpp                      the spec and the class, private to the type and its tests
  <type>.cpp                           make<Type>NodeType() and anything needing a library only it links
  tests/<type>_test.cpp                its tests, through TypeHarness
```

- The folder's name is a lower-case letter, then lower-case letters and digits; it is the type's
  name, its library `ear_node_<type>` and its factory `make<Type>NodeType()` (first letter upper).
  **A type's name is 1 or more of `[a-z0-9]`**, never a `-`, so a [store](#stores)'s file,
  `<type>-<node>.<suffix>`, is one type's and one node's alone (`send-spin` with node `x` and `send`
  with node `spin-x` would share one). The catalogue checks it at startup, with two types of one
  name: either ends ear with exit 1, naming the type.
- `ear_node_type()` (`cmake/NodeType.cmake`) makes the library (with a header set checked on its
  own, linking `ear_core`) and, under `BUILD_TESTS`, the test program `ear_node_<type>_tests`
  linking the type harness. A folder without the call, without `SOURCES` and `TESTS`, without its
  public header, or a stray file beside the folders in `src/nodes/`, stops configure.
- Plain CMake after the call adds any outside library the type needs, `PRIVATE`, so no other
  target sees it (`target_link_libraries(ear_node_file PRIVATE PkgConfig::SNDFILE)`).
- **No type links another, nor a package only `main.cpp` links** (`ear_runtime`, `ear_pipewire`,
  `ear_control`, `ear_config`, `ear_server`): configure refuses it once the whole project is read,
  through a helper library, an alias or a generator expression too. A type reaches the engine and
  the framework's threads only through `ear_core`'s interfaces; its test program may link what it
  needs.
- **No type writes to standard output or error**: a CTest test refuses any file under `src/nodes/`
  that names `std::cout`, `std::cerr`, `stdout`, `stderr`, `printf`, `std::print` or writes to
  descriptor 1 or 2. A type speaks through notes (`say`) and failures (`lost`); see
  [output-records.md](output-records.md).
- The generated list (`out/src/all_node_types/all_node_types.cpp`) calls each factory with no
  argument.
- **No type starts a thread**: a CTest test refuses any file under `src/nodes/` (but those in a
  `tests` folder) that names `std::thread`, `std::jthread` or `std::async`, or calls
  `pthread_create` or `fork`. A type's own work runs on its [loops](#loops); a library it links
  may start threads of its own, which its loop's state joins.
- **No type reaches the erased layer** beneath its context: a CTest test refuses any file under
  `src/nodes/` (but those in a `tests` folder) that names `ErasedInstance`, `ErasedLoopState`,
  `CreateContext`, `Configured::erased`, `NodeCode::passThrough`, the tests' FIFO maker (`fifoOn`,
  `FifoMaker`) or a header of `ear/testing/`. A type answers its `configure` through
  [`cx.applied`](#configure-and-createof), which holds it to its spec; the erased layer checks
  nothing at compile time. The compiler refuses most of these already (below); the guard refuses
  the ways round it.

## The spec

In the type's private header, inside its own named namespace `ear::nodes::<type>` (never an
unnamed one), every constant `inline constexpr`. A `TypeSpec`'s members come in this order, and
designated initialisers follow it: `.settings`, `.banks`, `.stores`, `.loops`, `.lifecycle`,
`.status`, `.events`, `.actions`, `.logCodes`, `.meters`. Only the first two are required; a spec gives any of the rest it
uses, in that order, and deduces the others empty. The header includes `ear/core/lifecycle.hpp`,
which brings in `type_spec.hpp` and `settings_table.hpp`.

*Why a named namespace:* GCC 14 gives a template instantiated on a reference to an object external
linkage even when the object is in an unnamed namespace, so two files' same-named rows or specs
would silently share one table or one `Io`. `SettingsTable`, `Io`, `Members`, `NodeOf`, `CreateOf`
and `makeNodeType` refuse an unnamed namespace at compile time.

### Settings: one table of typed rows

```cpp
inline constexpr auto cardRow = setting::required("card", setting::text<CardId::parse>("an ALSA card id, ..."))
                                   .restarts("card has no change in place yet");
inline constexpr auto playbackRow = setting::defaulted("playback", setting::number(0, 64, "channels"), 0)
                                       .shapesPorts()
                                       .restarts("a companion on a resized bank cannot be replaced in place yet");
inline constexpr auto rateRow =
	setting::optional("rate", setting::rate(SampleRate::fixed<8'000>(), SampleRate::fixed<192'000>())).inPlace();
inline constexpr auto portRow = setting::optional("port", setting::number(1, 65535)).onlyWithout(serverRow).inPlace();
```

| Row | Reads as | When absent |
|---|---|---|
| `setting::required(key, rule)` | the value | `<key>: missing` |
| `setting::optional(key, rule)` | `std::optional` of the value | empty |
| `setting::defaulted(key, rule, default)` | the value | the default, of the rule's kind: a whole number, a [decimal](#decimal-rows), a boolean or a [choice](#choice-rows)'s enumerator. A default outside the range, an enumerator the choice does not name, or a default on a text or rate row, does not compile. The default is not deduced, so `defaulted("playback", number(0, 64), 0)` takes the literal `0` as the rule's value |
| `setting::indexed(key, countRow, rule, default)` | each member by its number: `s.get<row>(i)` | the default, as `defaulted`'s ([below](#indexed-families)) |

| Rule | A good value | Refused with |
|---|---|---|
| `setting::number(low, high, unit = {})` | a JSON integer in [low, high] (not a float, bool or string) | `<key>: must be a whole number[ of <unit>], <low>-<high>` |
| `setting::rate(low, high)` | a JSON integer of hertz in [low, high], read as a `SampleRate`; in `ear.conf` written with its unit (`44.1khz`, [graph-file.md](graph-file.md#rates)) | `<key>: must be a rate from <low> to <high> (on the control port, a whole number of Hz)`, the ends as ear writes them (`8khz`) |
| `setting::decimal(low, high, unit = {}, hints = {})` | a finite JSON number in [low, high], an integer taken, read as `double`; in `ear.conf` a number word (`-3.5`, `0.25`, `1e3`) ([below](#decimal-rows)) | `<key>: must be a number[ of <unit>] from <low> to <high>`, the ends as ear writes a decimal (`-90`, `0.25`) |
| `setting::choice<E>({{"peak", E::peak}, ...})` | a JSON string equal to one of its names, read as the enumeration `E`; in `ear.conf` a word or a quoted string ([below](#choice-rows)) | `<key>: must be one of "peak", "lowShelf" and "highShelf"` |
| `setting::boolean()` | JSON `true` or `false` (not a string, number or null), read as `bool`; in `ear.conf` the bare word `true` or `false`, or a variable ([graph-file.md](graph-file.md#settings-and-their-kinds)) | `<key>: must be true or false` |
| `setting::text<Parse>(mustBe)` | a JSON string `Parse` accepts; `Parse` is `std::optional<T>(std::string_view)`, and `T` (what the row reads) must own what it holds | `<key>: must be <mustBe>` |

- `.onlyWithout(above)` refuses the key given together with a row above it: `<key>: only without
  "<above>"`. Neither row may be required.
- `.inPlace()` and `.restarts(why)` are a row's change mark ([below](#change-marks)): every row of
  a spec's settings has exactly one.
- `.shapesPorts()` marks a key whose value may change the node's ports (`card`'s `playback` and
  `capture`, `rtp`'s `channels`). The plan never reads it (it compares the ports themselves); the
  all-type tests hold it to the type's `ports()` both ways: a row that changes the ports for a value
  they try must be marked, and a marked row must change them for one ([below](#what-every-type-must-also-pass)).
- `.defaultFrom(setting::DefaultFrom::graphFrequency)` or `(...::nodeName)` says where an optional
  row's value comes from when `ear.conf` gives none (`rtp`'s `rate` the graph's frequency; `sendspin`'s
  and `airplay`'s `name` the node's name). It is documentation for controls: the type's code still
  reads the row as absent and applies the default itself. On a required or defaulted row it does not
  compile.
- `setting::text<Parse>(mustBe, {.values, .pattern, .maxLength, .valuesFrom})` gives a text row hints for
  controls: every value it takes (a select: `rtp`'s `format`), an ECMAScript pattern every good value
  matches, its most bytes, and where a control may read picks at run time
  (`setting::ValuesFrom::soundCards`: the cards `soundCards.get` lists, `card`'s `card`,
  [control-port.md](control-port.md#sound-cards)), which is not every value the row takes, so a control keeps free
  text beside it. They are hints: `Parse` stays the judge. The all-type tests check that
  each offered value parses and that every valid setting they hold matches the pattern and fits. An
  empty value among `values` does not compile.
- `.help("<one line>")` is what a control shows beside the row: what an absent optional row means
  when it has neither a default nor `defaultFrom` (`sendspin`'s `server`: "absent: ear listens on port
  for the server to dial it"), which the all-type tests require, or anything `mustBe` does not say.
- Each key once; `disabled`, `title` and `label` (the framework's keys,
  [graph-file.md](graph-file.md#titles-and-labels)) cannot be declared; a table's name must be its
  folder's. Each is a compile error. A plain row spelt as a family's member (`trimDb.2` beside the
  family `trimDb`) does not compile either.
- The table is `SettingsTable<row1, row2, ...>{"<type>"}` (`SettingsTable<>{"white"}` for none).
  It gives the type's name, its settings' kinds (text, whole number, rate, boolean, decimal or choice, which is
  how `ear.conf` is read and written: `NodeType::kindOf(key)`) and the whole check, so the graph file reader cannot disagree with `parse`.
- A parsed value is parsed once: a text row reads as what its parse function made (a `CardId`, an
  `RtpAddress`, a path).

#### Decimal rows

```cpp
inline constexpr auto levelRow =
	setting::defaulted("levelDb", setting::decimal(-90.0, 24.0, "dB", {.decimals = 1, .taper = setting::Taper::db,
	                                                                   .minIsSilence = true}), 0.0)
		.inPlace();
inline constexpr auto cutoffRow =
	setting::required("cutoffHz", setting::decimal(20, 20'000, "Hz", {.decimals = 0, .taper = setting::Taper::log}))
		.inPlace();
```

A decimal row reads as `double`. Its range is two finite bounds, low not above high, and its hints
(`setting::DecimalHints`) are for controls only, never for the walk:

| Hint | Default | What |
|---|---|---|
| `decimals` | 2 | the places a control shows |
| `taper` | `linear` | how a control maps its travel to the value: `linear`; `log`, on the value's logarithm (a frequency), which needs a low above 0; `db`, a level, which needs a range from -60 dB or lower to 0 dB or higher |
| `minIsSilence` | `false` | the row's low end means silence: a control shows -inf there, and the code plays exact zeros there; on a family, each member silences its own share (`mix`'s `levelDb.N`, its input), so the family is silent with every member at its low end. A row whose low end silences only in some state is not marked (`gate`'s `rangeDb`, its closed gain: an open gate plays its input) |

A bound that is not finite, low above high, a log taper with a low of 0 or less, a dB taper that
does not reach from -60 to 0, and a default outside the range each do not compile. The walk takes
any JSON number in the range, an integer too (`-6` is `-6.0`), and never a string or a boolean; it
does not round, so a value with more places than `decimals` is taken as given. In `ear.conf` a
decimal is written as the shortest text that reads back the same, in fixed notation
([graph-file.md](graph-file.md#settings-and-their-kinds)).

#### Choice rows

```cpp
enum class Shape { peak, lowShelf, highShelf };
inline constexpr auto shapeRow =
	setting::defaulted("shape",
	                   setting::choice<Shape>({{"peak", Shape::peak}, {"lowShelf", Shape::lowShelf},
	                                           {"highShelf", Shape::highShelf}}),
	                   Shape::peak)
		.inPlace();
// in check, ports or configure:
if (s.get<shapeRow>() == Shape::lowShelf) ...
```

A choice is a closed set of names, each paired with the enumerator it reads as, so a row reads as
the enumeration itself (`Shape`, or `std::optional<Shape>` for an optional row), never as text. A
name's index is its place in the list; the enumerators need not be in order nor start at 0. The
walk takes a JSON string equal to one of the names exactly (no case folding, no trimming, never an
index or a number) and refuses anything else `<key>: must be one of "peak", "lowShelf" and
"highShelf"`, every name in declaration order. On the wire it is kind `choice` with its names as
`values` and its default by name ([control-port.md](control-port.md#type-schemas)), so a client
tells it from a text row's hints; in `ear.conf` it is a word or a quoted string
([graph-file.md](graph-file.md#settings-and-their-kinds)). A choice can be an [indexed
family](#indexed-families)'s rule and an action's argument.

`E` must be an enumeration, and the set is checked at compile time: an empty set, more than 32
names, a name given twice, one enumerator under two names (it would read back as two values), a
name that is empty or holds a control character, and a default the set does not name each do not
compile. The names are kept in the rule itself (`ChoiceRule`), so a row made from a braced list
owns them; the walk keeps a value as its index (`ChoiceIndex`), which `get` maps back to its
enumerator.

#### Indexed families

```cpp
inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 64, "channels"), 2).shapesPorts().inPlace();
inline constexpr auto trimRow =
	setting::indexed("trimDb", channelsRow, setting::decimal(-24.0, 24.0, "dB", {.decimals = 1}), 0.0).inPlace();
// in ports(), configure or check:
for (std::uint32_t c = 0; c < s.count<trimRow>(); ++c) apply(c, s.get<trimRow>(c));
```

A family is one row declaring the members `<key>.1` to `<key>.<n>`, `n` the value of its **count
row**: a required or defaulted whole-number row above it in the table (an optional count row, one of
another kind, one whose high is 0, and one below the family or not in its table do not compile).
Several families may share one count row. Each member is read by the family's rule and reads the
family's default when absent, so a family always reads a value; it takes `.inPlace()` or
`.restarts(why)` and `.help()`, its mark every member's, and never `.shapesPorts()` or
`.onlyWithout()`.

- **One spelling per member.** A member's key is `<key>.<n>`, `n` written in decimal from 1 with no
  sign and no leading zero (`trimDb.1`, `trimDb.12`): the one grammar, `setting::memberNumber`, by
  which the walk, `NodeType::kindOf` and `NodeType::changeOf` find a key's row
  (`AnySettingsTable::rowOf`). Every other spelling (`trimDb.0`, `trimDb.01`, `trimDb.+1`,
  `trimDb.1.5`) is no member and is refused `unknown key <key>`, so one member has one spelling in
  a JSON object and in `ear.conf`, where it is one directive name
  ([graph-file.md](graph-file.md#settings-and-their-kinds)).
- **Members up to the count row's maximum are taken**, whatever the count is now. One above the
  current count is kept, inactive: the code does not use it, the editor greys it, and it is active
  again when the count rises, so lowering a count never refuses a file that holds `trimDb.3`. One
  above the maximum is refused `trimDb.65: no such member (channels is at most 64)`. An inactive
  member is no graph-file warning.
- **Reading.** `s.get<family>(i)` gives member `i` from 0 (key `<key>.<i+1>`), the file's value or
  the default, active or not; `s.count<family>()` gives the active members, the count row's value.
  `s.get<family>()` and `s.get<row>(i)` of a plain row do not compile; a member at or above the
  maximum throws `std::out_of_range`, a type bug.
- **The walk** checks a family in its place in the table, member by member in number order (not the
  object's sorted order, which puts `trimDb.10` before `trimDb.2`); each refusal names the member's
  full key, as `data.key` too.
- **The plan** judges a member's change by its family's mark: a change of `trimDb.2` alone in an
  in-place family is a `reconfigure`, in a restart family a `restart`.
- The type schema's `indexed` says it is a family ([control-port.md](control-port.md#type-schemas)),
  and the editor draws a field per member ([editor.md](editor.md#the-settings-form)). A call's
  arguments ([actions](#actions)) are a fixed set of keys: a family among them does not compile.

#### Live rows

```cpp
inline constexpr auto gainRow =
	setting::defaulted("gainDb", setting::decimal(-90.0, 24.0, "dB", {.taper = setting::Taper::db}), 0.0)
		.live(setting::ramp(20));
inline constexpr auto muteRow = setting::defaulted("mute", setting::boolean(), false).live(setting::ramp(10));
inline constexpr auto inputRow = setting::defaulted("input", setting::number(1, 8), 1u).live(setting::step);
// in process:
const Smoothed gain = io.param<gainRow>();        // dB, ramped by the framework: gain[i] for frame i
const Smoothed mute = io.param<muteRow>();        // a weight from 0 to 1, ramped
const Stepped<std::uint32_t> input = io.param<inputRow>(); // value(), changed(), before(), framesSince()
```

A **live** row is one only the realtime code uses and that can move between two blocks without
touching anything else. Its value is a **slot** in the configuration's realtime channels
([architecture.md](architecture.md#the-realtime-channels)), and the code reads it through
`io.param`, never through the settings, so a value can move with no hook called and no new code.

- **The mark.** `.live(setting::ramp(ms))` (1 to 1000 ms) on a decimal or a boolean row, or
  `.live(setting::step)` on a decimal, whole number, boolean or choice row, as the row's one
  [change mark](#change-marks), on plain rows and families alike. The row must always read a
  value (required, defaulted or a family): an optional row, a text or a rate row (which name what is
  never live), a ramp on a whole number or a choice, `ramp(0)`, a live row with `.shapesPorts()`, and
  a type of more than 256 live members (each family counted at its count row's maximum) do not
  compile. A live row may be a family's count row; `ports()` reads through `get`, so it can never
  read a live row, and a live row never changes the ports.
- **A ramp** starts at the block's first frame from the value its last frame had, over
  `N = max(1, round(ms × graph rate / 1000))` frames, whatever the distance (constant time); a
  target that moves mid-ramp restarts from where it is with a whole `N`. Frame `k` of a ramp from
  `v0` to `t` is `v0 + (t − v0) × (k + 1) / N`, then `t`, computed in double and given as float.
  It is linear in the row's unit for the `linear` and `db` tapers, on `ln v` for a `log` taper, and
  a boolean ramps as a weight from 0 to 1 (so `1 − mute[i]` fades). `Smoothed` gives `steady()`
  (every frame of the block is `value()`), `value()` (the block's last frame), `operator[]` of a
  frame (O(1), from the ramp's ends: nothing is buffered) and `target()`. Worked: 48 kHz, 20 ms,
  `N = 960`, steady at -6 and moved to -3.5 before frame 0: frame 0 is -5.9973958, frame 255
  -5.3333333, frame 959 and after -3.5; at blocks of 256, blocks 0 to 3 are not steady and block 4
  is.
- **A step** is the new value for the whole of the next block. `Stepped<V>` gives `value()`,
  `changed()` (this block is the first with it), `before()` (the value before the last edge;
  `value()` when there was none) and `framesSince()` (frames since the edge, 0 in the block of the
  edge, saturating; the most there are when there was none). These live in the channels, not the
  code, so a crossfade made of (`before`, `value`, `framesSince`) and no state of the code's own
  goes on across a swap of the code: a code swapped in two blocks after an edge sees two blocks of
  `framesSince` and the same `before`. Two edges in successive blocks restart a crossfade from the
  second, `before` then being the first edge's value. A choice is stepped by its name's index and
  read back as its enumerator.
- **`forSegments(frames, piece, fn, views...)`** calls `fn(begin, end)` in pieces of at most
  `piece` frames, each ending where a view's ramp ends, and once over the rest of the block from
  where every view is steady: a code that recomputes coefficients per piece (an equaliser) pays
  for them only while something moves.
- **Families.** `io.param<family>(c)` reads member `c` from 0. Every member up to the maximum,
  active or not, has a slot, seeded; an active one ramps, while one above the count its code was
  made with is held at its value with no ramp, so a member a reshape makes active plays its value
  from its first sample (one the same edit changed too), and no count change resizes anything. `io.count<family>()` gives the
  active members this block: the count row's stepped value when it is live, else the count the code
  was made with (a change of that count gives a new code). A family whose count row is live has no
  member held: no code is made with its count, so every member ramps and steps whatever the count
  holds, and one the count later makes active plays the value its row has reached (`eq`'s bands,
  [node-types.md](node-types.md#eq)).
- **Reading elsewhere.** `s.get` of a live row, `s.count` of a family whose count row is live,
  `io.param` of a row that is not live, of a row of another spec, of a family without a member, or
  of a plain row with one, and `s.liveValue` of a row that is not live do not compile. `check`,
  `configure` and the change version read a live row by `s.liveValue<row>()` (a family's by
  `s.liveValue<family>(i)`), and a family whose count row is live by `s.liveCount<family>()`: in
  `check` at parse what was parsed, in `configure` and the change version the node's live values
  ([architecture.md](architecture.md#live-values)). A hook must not act on a live value (the slots
  already do) and a code must not copy one, which goes stale at its first move; only review catches
  that.
- **Retunes.** A change of a live key is a [retune](architecture.md#retunes): its new value
  reaches the slot at once, with no hook called, whatever the change's other keys ask (a change in
  place, a reshape or a restart), and in every phase. The change version never sees a live key
  among its changed keys, so a type's change version is written for its in-place rows alone. The
  type schema says `change: "live"` with the transition
  ([control-port.md](control-port.md#type-schemas)).
- A type with a live row has realtime channels and must answer with a code of its own, never a
  pass-through.

#### Change marks

Every row of a spec's settings says how a change to its key is taken, with exactly one mark:

| Mark | A change to the key | Schema `change` |
|---|---|---|
| `.live(setting::ramp(ms))`, `.live(setting::step)` | Moves a slot the code reads through `io.param` ([live rows](#live-rows)), a [retune](architecture.md#retunes) beside the change's other keys | `live`, with `live`'s `transition` (and a ramp's `ms`) |
| `.inPlace()` | Taken while the node runs, through the type's [change version](#the-change-version) of `configure` | `inPlace` |
| `.restarts("<why>")` | Restarts the node; `why` is one line naming what cannot change while it runs, shown beside "restarts" | `restart`, with `restartReason` |

```cpp
inline constexpr auto portRow = setting::required("port", setting::number(1, 65535)).inPlace();
inline constexpr auto nameRow = setting::optional("name", ...).restarts("shairport-sync reads it only at start");
```

Ideally every adjustment is taken without a restart, and a restart is justified: so a restart is
never a row's default, and its reason is on the wire for the operator. Choose the mark by asking,
in order:

1. **Does it change the ports?** Mark it `.shapesPorts()` and in place: a change of ports is then a
   reshape in place ([architecture.md](architecture.md#reshapes)). A configuration with a companion
   on a resized bank still restarts, which is not built in place yet
   ([architecture.md](architecture.md#not-built-yet)); such a row says so
   (`card`'s `playback` and `capture`, `rtp`'s `channels`: "a companion on a resized bank cannot be
   replaced in place yet").
2. **Does only the realtime code use it, and can it move between two blocks without touching
   anything else?** [Live](#live-rows): ramped when a jump would click and the code can use an
   in-between value, stepped otherwise.
3. **Can the type apply it while the node runs** (a new receiver, a replaced sink, a new code, a
   declared latency)? In place. A row that changes the declared latency (a delay's `ms`, a
   limiter's look-ahead) is in place even when only the code reads it: only the change version
   declares latency, and a latency that moved on every tick would carry the plan again each turn.
4. Otherwise `.restarts("<why>")`. The reason must be true: a row the framework could change in
   place but whose type has no change version for it yet says so (`file`'s `path`: "file has no
   change in place yet"; `card`'s `card`: "card has no change in place yet").

The marks are data in the table: the desired graph's plan reads them, and a change whose every
changed key is live is planned `retune`, and one whose every other changed key is marked in place is
planned `reconfigure` rather than `restart`, its live keys retuned beside it
([architecture.md](architecture.md#restarts-and-changes-of-settings)); a change of ports is a
reshape, in place only when every changed key that is not live is marked in place
([architecture.md](architecture.md#reshapes)). A settings row with no mark, a row with two (or one
twice) and a restart with an empty reason do not compile. A call's arguments
([actions](#actions)) are rows too, but never change: a mark on one does not compile.

### The type schema

`NodeType::schema()` is the type as the control port describes it: its name, its rows in the walk's
order (each with its key, rule, required, default of its kind, `onlyWithout`, its [change mark](#change-marks) and its
reason, a [family](#indexed-families)'s count row and maximum, and the marks above; `settingKinds()` names a family
by its family's key), its banks in
declaration order, its in-place deadline and its recovery policy (`.lifecycle`), its status fields and events in
declaration order ([status and events](#status-and-events)), its actions and its [meters](#meters). Everything in it views the spec's static
storage, so it is the same every call. Nothing but the table and the spec makes it: a type writes no
schema of its own.

A refusal of the walk names its key (`InvalidSettings::key`: `port` for `port: must be a whole
number, 1-65535`, the unknown key for `unknown key colour`, a family member's full key for `trimDb.2: must be a
number of dB from -24 to 24`); a refusal of the type's `check` or
`ports` names none, since a rule across settings has no one key.

### Banks: the ports

```cpp
inline constexpr auto play = bank::input<"play">;             // routable: routes name play.1, play.2, ...
inline constexpr auto capture = bank::output<"capture">;
inline constexpr auto toCard = bank::insideOutput<"to_card">;   // inside: only the node's own companions and code
inline constexpr auto fromCard = bank::insideInput<"from_card">;
inline constexpr TypeSpec spec{.settings = SettingsTable<cardRow, playbackRow, captureRow>{"card"},
                               .banks = Banks<play, capture, fromCard, toCard>{}};
```

A bank handle is only its name, direction and reach, fixed at compile time; a name is one or more
of `[A-Za-z0-9_-]`, unique in the spec. A public port's whole name is `<bank>.<member>`, made in
one place (`portName`). Members come from settings, in the class's `ports()`.

### Status and events

What a node reports about itself, declared in the spec like its rows and banks, each an `inline
constexpr` in the type's named namespace (`ear/core/status_spec.hpp`, which `lifecycle.hpp`
brings in). The rule for choosing: a fact with a value right now is a **status field**; something
that happened at an instant, with nothing to read once it passed, is an **event**; if it also
leaves a value behind, write both (`paired`, the event, and `paired = true`). Settings, health and
node diagnostics are not the type's to write.

```cpp
inline constexpr auto worker = loop::strand<"worker", WorkerState>;
inline constexpr std::string_view connections[] = {"dialling", "listening", "connected"};
inline constexpr auto connection =
	status::choice<"connection">(writer::loop(worker), connections).display(Display::box);   // starts unknown
inline constexpr auto pairingCode = status::text<"pairingCode">(writer::loop(worker), 16)
                                        .display(Display::callout).help("type it into Music Assistant to pair");
inline constexpr std::string_view reasons[] = {"attempt-timeout", "pairing-code-mismatch", "unknown"};
inline constexpr auto pairingFailed =
	event::of<"pairing-failed">(EventSeverity::warn, "pairing failed: {reason}", arg::choice<"reason">(reasons));
inline constexpr TypeSpec spec{.settings = table,
                               .banks = Banks<toServer>{},
                               .loops = Loops<worker>{},
                               .status = StatusTable<connection, pairingCode>{},
                               .events = EventTable<pairingFailed>{}};
```

#### Status fields

| Maker | Value | Starts |
|---|---|---|
| `status::flag<"name">(writer)` | `bool` | `false` |
| `status::number<"name">(writer, low, high, unit = {})` | `std::int64_t` in `[low, high]` | `0`, or the end of the range nearer it |
| `status::decimal<"name">(writer, low, high, unit = {}, decimals = 2)` | `double` in `[low, high]` | `0`, likewise |
| `status::choice<"name">(writer, values)` | one of `values` (each named once, never empty) | unknown (`null`) |
| `status::text<"name">(writer, maxBytes = 256)` | text of at most `maxBytes` bytes | `""` |

A name is camelCase (`[a-z][A-Za-z0-9]*`), unique in the spec. Every field takes
`.display(Display::panel | box | callout)` (where a client shows it: only in the node's panel, also
on its box, or as a banner while it is not at its initial value), `.help(line)`,
`.flapsAbove(transitions, windowMs)` (default 10 changes in 10 000 ms: more is
`ear.status-flapping`) and `.initially(value)` (of its kind and within its range, or
`status::unknown`). A choice's values are named once, in the field: `connection("connected")` is
consteval, so a misspelt value does not compile.

Each field has one **writer**: `writer::loop(handle)`, one of the spec's own loops (the spec does not
compile when a field names another), which writes it through `Report` from that loop's thread;
`writer::rt`, the node's code on the realtime thread (a flag, number, decimal or choice, one atomic
word each, never a text; at most 64 per type; written through `Io`,
[below](#reporting-from-the-code)); or `writer::companion(bank, fact)`, the engine companion on one
of the spec's inside banks (the spec's bank of that name must be inside and face the handle's way, or
it does not compile), whose `fact` (a `CompanionFact`) the framework copies into the field each
time the companion tells it. The field is a flag, as every fact is; neither Report nor `Io` writes it
(it does not compile). An engine companion's kind tells its facts through
`EngineCompanionEvents::told`; only the RTP receiver tells one, `receiving` (`rtp`'s field:
[node-types.md](node-types.md#rtp)), and a bank whose companion tells none leaves its field at its
initial value. The field follows the companion that holds the bank: a change in place's replacement
holds it from its making, so the field takes its initial value until the replacement tells, and a
companion that takes the bank back (a change dropped before its commit point) brings back what it last
told; what a companion says while it does not hold the bank is remembered, not copied. A library
thread with something to report posts to the loop that owns the field.

A field belongs to the configuration: the framework keeps the node's **status view**, every field at
its initial value until written, and puts it back to every initial value when a configuration
closes (a restart, a failure, a removal), while a stop, a start and a change in place keep it.

#### Events

`event::of<"code">(severity, sentence, args...)`: the code is kebab-case (`[a-z][a-z0-9-]*`, so
never one of the framework's `ear.` codes), unique in the spec; the severity `info`, `warn` or
`error`; the sentence names each argument once as `{name}`, and is both the record's `msg` and the
editor's line (a place that names no argument, or an argument with no place, does not compile).
Arguments are `arg::number<"n">(low, high)`, `arg::decimal<"n">(decimals = 2)`, `arg::flag<"n">()`,
`arg::choice<"n">(values)` and `arg::text<"n">(maxBytes = 256)`. A decimal fills its place with
`decimals` places; a flag with `true` or `false`.

#### Report

`NodeOf<spec>::report()` gives the configuration's `Report<spec>` (`ear/core/report.hpp`), which
the instance copies into the loop states that write: `report.set<field>(value)` and
`report.raise<event>(values...)` take only the spec's own handles (another spec's field or event,
a `writer::rt` field, or the wrong count of arguments, does not compile). A choice's value is
`field("value")` (checked at compile time) or its text (checked at run time); `set<field>(status::unknown)`
makes it null. Write a field from the loop it names: Report does not check the thread. A library
thread with something to report posts to that loop.

```cpp
struct WorkerState {
	ear::Report<spec> report;
	void connected(std::string_view server) {
		report.set<connection>(connection("connected"));
		report.set<serverName>(server);                     // made safe and cut at its maxBytes
		report.raise<pairingFailed>(reasonName(why));         // a text not among its values fails the node
	}
};
```

A write never blocks but on the configuration's queue's one short mutex, and goes in order with
the handle's `lost`: a status write before an event is drained before it, a `lost` after the last
status after it ([architecture.md](architecture.md#status-and-events)). A text is made safe on the
writer's thread: bytes that are not UTF-8 become U+FFFD, a tab, newline, carriage return, line
separator (U+2028) or paragraph separator (U+2029) a space and another control character (C0, DEL
and C1, U+0080 to U+009F) U+FFFD, and a text past `maxBytes` is cut at a character so that,
with `…` appended, it fits. A value that breaks its declaration (a choice's text not among its
values, a number outside its range, a decimal that is not finite) is the type's bug: the node fails
`lost` with the rule's text (`status link: "sideways" is not one of its values`), through the same
queue, and nothing is written. Writes land on the configuration that made the Report until it
closed, so a goodbye written during its teardown is heard; an older configuration's Report reaches
nothing.

#### Log codes

`log::code<"code">(level, sentence, args...)` declares a log line the realtime thread may write, in
`.logCodes`: numbers, decimals and flags only, at most four, the code kebab-case and unique in the
spec. The code writes it with `io.log<code>(values...)` ([below](#reporting-from-the-code)); it
becomes a `log` record of the node, its `source` the type, its `topic` the code, its `level` the
code's and its `text` the sentence with each place filled
([output-records.md](output-records.md#log)).

`StatusTable`, `EventTable` and `LogCodes` take references to the constants (`const auto&...`, as
`SettingsTable` does: their entries hold views, so they cannot be template arguments by value), and
each refuses one declared in an unnamed namespace. `NodeType::schema()` carries the fields and
events in declaration order, and each node's config gives them (`statusDeclared()`,
`eventsDeclared()`).

## The class

One class, not final, made by the framework **once per configuration** (each change of settings,
restart or retry makes a new one). Its members are found by name whatever their access, so each
must be public and not overloaded, with exactly the signature below; anything else does not
compile.

| Member | Required | What |
|---|---|---|
| `static Members<spec> ports(const CheckedOf<spec>&)` | yes | Every bank once, with its members: `members(n)` for `1`..`n`, or `members("left", "right")`. Pure: it runs on any thread |
| `static std::expected<void, std::string> check(const CheckedOf<spec>&)` | no | A rule across settings, run at parse after the table's walk; its error is `invalid-settings` and never reaches `ear.conf` |
| `explicit Type(NodeOf<spec>&)` or `Type()` | one of them | `NodeOf` is valid for the instance's life: `format()`, `node()`, `handle()`, and `post(loop, work)` to a [loop](#loops)'s state |
| `Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>& s)` | yes | Acquire and construct only, on the main loop, then answer with the code and the loops' states: `return cx.applied(code, states...)` |
| `void start()` | no | Called once its code is driven (the node is then `running`); work that must wait for that is posted to a loop here |
| `void stop()` | no | Called once before each silence that follows a `start()` that returned; it posts its goodbye to its loops |
| `Changed configure(ChangeOf<spec>&, const CheckedOf<spec>& old, const CheckedOf<spec>& now)` | no | The [change version](#the-change-version): a change of settings in place, on the configuration that already runs |

Settings are read by row: `s.get<playbackRow>()`. A misspelt row, a row of another table, or an
optional row read as a plain value does not compile.

### `configure` and `CreateOf`

| Call | What | Rules |
|---|---|---|
| `cx.format()`, `cx.node()` | The graph's rate (a `SampleRate`: frames and time convert through `FrameClock`, and its number, `hz()`, is for a library's edge, [engine.md](engine.md#dating)) and block size; the node's name | |
| `cx.attach(bank, shape, ...)` | A companion on an inside bank, its kind its shape's (the five rows below). **One companion per bank, and one of each name per configuration** ([engine companions](#engine-companions)): a second fails the node | Only the spec's banks, of the reach and direction the shape's rule names (`CompanionBank<Shape>`, compile time); what is no companion's shape does not compile |
| `cx.attach(bank, SoundCardShape{.card})` | A sound card, an [engine companion](#engine-companions): playback on an inside output, capture on an inside input (the bank's direction is the card's). Named `<node>.playback` or `<node>.capture`; made once the block is ready | Inside banks only |
| `cx.attach(bank, RtpReceiverShape{...})` | An RTP receiver, an [engine companion](#engine-companions), `<node>.rtp`; its `latencyMs` is latency beyond the bank | Inside input banks only |
| `part::Fifo f = cx.attach(bank, PipeReceiverShape{.format, .rate})` | A pipe receiver, an [engine companion](#engine-companions), `<node>.pipe`, reading a FIFO a program of the configuration writes; its module's fixed buffer is latency beyond the bank. It returns that FIFO, as a part of a [program](#programs)'s argument or file: attaching the receiver is the only way to one | Inside input banks only |
| `SourceWriter& w = cx.attach(bank, SourceShape{.frames = n}, clock)` | A source ([sources](#sources)): what the type's own thread writes, played into the bank before the code; `clock`, a `std::unique_ptr<SourceClock>`, its own clock ([a source's clock](#a-sources-clock)), left out for a source with none | Inside input banks only; `0 < n <= maxSourceFrames` (2^24) |
| `SinkControl& c = cx.attach(bank, SinkShape{.frames = n}, std::make_unique<Consumer>(...))` | A sink with its one consumer ([sinks](#sinks)), returning its [pause](#pausing-a-sink); or `cx.attach(bank, shape, loop, &State::member)` / `cx.attach(bank, shape, loop)`, a consumer that is part of a [loop](#loops)'s state | Inside output banks only; a loop's form names a loop of the spec, declared with a state; the member is the state's own or one it inherits, and a `SinkConsumer`; a sink given no consumer does not compile (each at compile time); a null consumer fails the node |
| `const Recording& r = cx.recording(RecordingRequest{path})` | A [recording](#recordings): a file beneath the recordings folder, claimed, then created or truncated off the main loop; give it to the sink's consumer, which reads `r.descriptor()` from `begin()` on | Nothing to answer: a refusal fails the node at its readiness step; one path asked for twice (however spelled) fails it `start-failed` |
| `MediaFolder& m = cx.media()` | The [media folder](#the-media-folder), read-only, for a loop's state to keep: list a folder and open a file beneath it | Valid for ear's life; its calls block, so make them on a dedicated loop |
| `cx.declareLatency(from, to, Latency{min, max})` | The code's own latency on the path from an input bank to an output bank, in frames: carried as a path through the block, so it counts in both banks' told latency ([latency](#latency)) | Once per path (a mixer declares each of its inputs' paths into one output); with a pass-through, one of its pairs; a plan that does not fit the ports fails the node `start-failed` |
| `auto st = cx.state(handle, args...)` | A [loop](#loops)'s state, constructed here from `args` with no I/O and no threads, for the answer (a `LoopState`, move-only) | Only a loop of the spec declared with a state type (compile time) |
| `Loop& l = cx.executor(handle)` | A loop as an executor, for a state to keep: `post`, timers and watches | Valid until the configuration is freed; what it is sent before the node is configured is staged |
| `cx.post(handle, [](State& s) { ... })` | Work on the loop with its state (`[] { ... }` for a loop with none), staged | A function of another loop's state does not compile |
| `Store& s = cx.store(handle)` | A [store](#stores), for a loop's state or a consumer to keep | Valid until the configuration is freed; readable once the node is configured; a store the spec lacks does not compile |
| `cx.claim(claim::TcpListen(p))`, `cx.claim(claim::Udp(p))` | A port the type's own thread binds, a [claim](#claims): judged at the first readiness step and probed, so a port another node or program holds fails the node before anything is opened | 1 to 65535; held until teardown step 5 |
| `GrantedPort p = cx.claim(claim::AnyTcp{})` | A listening TCP port the framework picks at the first readiness step, one nobody holds ([claims](#claims)); `p` names it in a [program](#programs)'s arguments or files (`part::Port{p}`) before it is picked | Never waits; held as a `TcpListen` of the port until teardown step 5 |
| `cx.program(ProgramShape{...})`, `cx.program(shape, loop, &State::onFeed)` | The configuration's [program](#programs), started last; the second form's report feed reaches the loop's state | One per configuration; the rules in [programs](#programs) |

Then answer:

| Answer | What | Rules |
|---|---|---|
| `return cx.applied(code, states...)` | The configuration's code, by value (a struct with `process`, or `passThrough(bankPair(in, out), ...)`), and the state of every loop the spec declares with one, each made by `cx.state` and moved in, in any order. From the answer on the framework owns the states | Each at compile time: a state missing (the error names the loop), a second for one loop, a code given as a pointer, a code written against another type's spec, a pass-through of no pair. At run time: a state or a pass-through that was moved from fails the node |
| `return Configured::failed(detail)` | What only the type can see: the node fails `start-failed: <detail>` | A detail, not empty |

*Why the answer carries them:* the code and each state are given exactly once, and an argument is
exactly that, so the compiler holds the rule and the framework keeps no count. The context makes
the answer because the check needs the spec. A state is made by `cx.state`, never passed as a
pointer, so it carries its loop in its type and is null only once moved from (a rule broken at run
time, below). Nothing in `configure` needs a state
before the answer: a post is staged, and a sink's consumer and a program's feed name a loop and a
member, never the state itself.

*Why one call for every companion:* the rule (one companion per bank) and the checks (the spec's
bank, its reach, its direction) are the same for all five kinds, and a type author need not tell an
engine companion from a sink or a source to write `configure`. Each shape states its bank once, so
a new kind is a shape, not a call. *Why companions are not declared in the spec:* whether a type
has one, and its shape, depend on settings (`card`'s directions, `rtp`'s address), and the spec is
fixed at compile time. *Why no builder, and no context that changes type with each call:* a builder
keeps the same counts the framework kept, and a chain of contexts cannot stop a moved-from one
compiling, so neither refuses anything earlier; an argument needs no count.

A `CreateOf` is valid only inside the `configure` it is handed to. What a type needs from outside
it acquires here; a type's factory takes no arguments.

Each call is served by the host's adapter of its kind (`ResourceAdapters`, one member per kind,
`node_host.hpp`). ear's host has every kind; a host without one (a test's) refuses the call as an
adapter's refusal is: the node fails `start-failed: configure threw: no <kind> in this host`
(`sinks`, `sources`, `sound cards`, `RTP receivers`, `pipe receivers`, `programs`, `loops`, `stores`), and a
host with no runtime folder refuses a pipe receiver or a program the same way (`no runtime folder in this host`); a
recording fails it `start-failed: cannot open <path>: no recordings folder`, and `cx.media()` throws `no media folder in
this host`. A host with no port probe judges a port [claim](#claims) between its nodes only.

### The change version

```cpp
Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
	cx.hold(stream);
	cx.attach(fromRtp, receiverFor(now, cx.format()));
	return cx.applied();
}
```

A type that can take some of its settings while the node runs marks their rows `.inPlace()`
([change marks](#change-marks)) and writes this second `configure`. `old` is the
settings the configuration applies, `now` the change's target. It is called for a change whose
every changed key is marked, on a node that has rested; any other change restarts the node
([architecture.md](architecture.md#changes-in-place), which says the framework's order). A new
code's `prepare` runs on the main loop while the old code still runs: it may allocate and build
its own state, and may touch nothing the old code's `process` reads.

| Call | What | Rules |
|---|---|---|
| `cx.format()`, `cx.node()` | As on creation | |
| `cx.hold(banks...)`, `cx.holdAll()`, `cx.release(banks...)` | Hold routable output banks silent: from the next cycle each fades to zero over 5 ms and stays there until the commit point, which fades it back in; `release` ends a hold sooner | Routable output banks of the spec (compile time) |
| `cx.attach(bank, RtpReceiverShape{...})`, `cx.attach(bank, SoundCardShape{...}, order)` | A replacement for the RTP receiver or the sound card on that inside bank, made before break or break-first ([make-before-break](#make-before-break)); `order` is `Order::makeFirst` (the default) or `Order::breakFirst` | The bank's rule as on creation (compile time); a pipe receiver is never replaced (it does not compile); a bank with no companion of the kind is a broken rule |
| `cx.attach(bank, SinkShape{...}, consumer)`, `cx.attach(bank, SourceShape{...}, clock)` | A replacement for the sink or the source on that inside bank, made beside it and swapped in at the commit point ([sinks and sources in a change](#sinks-and-sources-in-a-change)) | As on creation; a bank with no sink or source is a broken rule |
| `cx.recording(old, RecordingRequest{...})` | A replacement for `old`, a recording the configuration holds, opened beside it ([recordings in a change](#recordings-in-a-change)) | Its own path, or one the configuration holds, is a broken rule |
| `cx.claim(claim::TcpListen(p))`, `cx.claim(claim::Udp(p))`, `cx.unclaim(...)` | A port to bind once the change is made, judged when the change version returns; a port the configuration holds and no longer needs, released at the commit point, last ([claims in a change](#claims-in-a-change)) | `unclaim` names a port the configuration holds |
| `cx.post(handle, work)` | Work on a loop, staged until the commit point and destroyed unrun if the change is superseded or falls back | As on creation |
| `cx.declareLatency(from, to, Latency{...})` | The new configuration's latency on a path, carried from the commit point | As on creation |

Then answer `return cx.applied()` (the code stays), `return cx.whenReady(loop, work)` (the change
goes on on the node's own thread once it is ready: [whenReady](#whenready-and-configuredone)),
`return cx.applied(code)` (a new code, swapped
in at the commit point between two cycles: a discontinuity unless the type carries its state into
it; it takes no loop's state, which lives across a change; a code given is always swapped, as the
framework never compares codes, so a type with nothing new answers `cx.applied()`), or `return Changed::restart(reason)`
when the type cannot take this change in place after all, which restarts the node with the new
settings. A change version cannot refuse a change: the new settings are committed before it is
called. `ChangeOf` has no `state`, `store`, `executor` or `program`: each does not
compile. The spec's `.lifecycle = Lifecycle{.reconfigureDeadline = 30s}` (after `.loops`; 10 s
by default) is how long a change may take; outside 1 s to 60 s it does not compile. Its
`.recovery` is what the type's failed nodes do by themselves
([architecture.md](architecture.md#recovery)): `recovery::backoff()` by default, `recovery::none()`
to stay failed until asked (a type whose retries could harm the host), or `recovery::attempts(n)`, a
cap of `n` in a row; a cap of 0 does not compile.

**A change of ports in place** (a row that shapes the ports, marked `.inPlace()`:
[architecture.md](architecture.md#reshapes)): the change version runs with the new ports already
in the engine, `now`'s, while the old code keeps playing on the ports it was laid out for. It must answer `cx.applied(code)`, a code for the new ports, swapped in at the
commit point (any other answer fails the node `lost`); a hold names a bank the old code has. A
configuration with a companion takes such a change as a restart.

### whenReady and ConfigureDone

A change whose work must run on the node's own thread once its new acquisitions are ready (a
library's client swapped on its worker) answers with `cx.whenReady(loop, work)` instead of
`cx.applied()`: one call, which joins "once ready" and "on my thread", so a type writes neither a
poll nor a second hook.

```cpp
Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
	cx.claim(claim::TcpListen(now.get<portRow>()));
	cx.unclaim(claim::TcpListen(old.get<portRow>()));
	return cx.whenReady(worker, [next = settingsFrom(now)](Worker& w, ConfigureDone done) mutable {
		w.swapClient(std::move(next), std::move(done)); // done.done() or done.fail(detail), later, from any thread
	});
}
```

- **When it runs.** Once every acquisition of the change is ready (its claims granted and
  probed, its replacement companions running) and every hold acknowledged, `work(state, done)` is
  posted to the loop as the node's own work (`work(done)` for a loop with no state). The commit
  point waits for `done.done()`: then the staged posts are released, the holds fade in and what
  the change replaced is released, last.
- **Before the post** a newer change supersedes the change, and a refusal, a loss, the deadline, a
  stop, a removal or `node.restart` ends it: `work` is destroyed unrun on the main loop, with every
  post the change staged.
- **From the post on** `work` is the node's own: it runs even if a stop, a restart or a removal
  began after the post, before the goodbye `stop()` posts behind it, so a goodbye sees a whole
  state, old or new. A newer change waits for the change to end (as for the commit's invoke) and
  is then made afresh; a stop, a removal, a restart and the deadline still end the change, and its
  `done` is then ignored.
- **`ConfigureDone`** is move-only. `std::move(done).done()` or `std::move(done).fail(detail)` once,
  from any thread; `fail` falls the change back to a restart (reason `failed`, `detail` its words),
  and a token destroyed without either (dropped, or destroyed unrun with its work when the loop's
  state is gone) fails it `the change was dropped`. Once the change ended any other way both are
  ignored.
- **The rules:** `whenReady` at most once in a change, its `Changed` the one `configure` returns
  (a second call, or another answer after it, fails the node `lost`); the code stays the node's
  (a continuation swaps no code and holds no bank: those are `cx` calls, made before it).
- **In the harness** the continuation runs at `runLoops()`, as every loop's work does, so a test
  readies the change's companions, then runs the loops, and the change commits once its token
  answered.

### Make-before-break

A replacement in a change is **made before break** where it can be: the new companion is made
beside the one it replaces, both run for a moment, and the old one goes at the commit point. So
the old one's resources (an RTP receiver's port, a card's device) are held until the new one runs,
and a replacement that cannot be made costs nothing but the fallback. Every replacement is made
before break but two:

- **An RTP receiver on the same port** is break-first, whatever the type asks: two bound to one
  UDP port would split or duplicate its datagrams, so the framework decides, as only it knows how
  PipeWire binds.
- **A sound card the type orders break-first**, `cx.attach(bank, SoundCardShape{...},
  Order::breakFirst)`: only the type knows whether the new card is the ALSA device the old one
  holds (opened twice, the second open fails), so it says.

Break-first, the old one is destroyed and the new one made in one flush, once the hold below is
acknowledged; the new one's readiness is bounded by the change's deadline.

- **Held either way.** The framework holds what the bank carries before it makes or breaks
  anything: for a receiver or a capture card, the public outputs its inside input feeds (through
  the pass-through, else every routable output), so two into one inside input never mix into what
  the node sends (that two sources into one inside input mix at all relies on PipeWire's port mixer
  for a DSP client-node port loading through its `library.name` fallback, since `engine.conf` maps
  no `audio.mixer*` library: not yet tested, [testing.md](testing.md#tests-still-to-write)); for a playback card, its own inside output bank (`to_card`), so neither card
  clicks as it goes or comes. The commit point fades it back in.
- **Retiring.** The old one is listed `retiring: true` in the node's companions just before its
  replacement, which shares its name for a moment
  ([control-port.md](control-port.md#companions)); the replacement is `ready: false` until it
  runs. A retiring companion's loss is said (`ear.retiring-lost`) and never fails the node.
- **At the commit point** the old one is destroyed in the turn's flush and, last, the ports its
  replacement does not ask are released ([claims in a change](#claims-in-a-change)), so a node
  waiting for one probes it once the old one has let go.
- **A change that ends uncommitted** (superseded, stopped, fallen back) destroys the replacement
  made, or still to be made, and the old one is the bank's companion again, no longer retiring; a
  newer change judges its own replacement against it.

### The node handle

`NodeOf::handle()` gives the configuration's `NodeHandle` (`ear/core/node_handle.hpp`), the type's
one way out from its own threads. The instance, a thread it owns or its sink consumer may keep it
and call it until the configuration's teardown ended, from any of those threads but never from the
realtime thread (`process`): a call takes brief locks (the note rate's, the main loop's queue, a
log sink's) and never waits on the main loop.

| Call | What | Order and rate |
|---|---|---|
| `node()` | The node's name | |
| `say(text)` | A note, `node <n> says <text>` on standard output (a `note` record, [output-records.md](output-records.md)). Never a state. Only standard output hears it, so a new type reports [status and events](#status-and-events) instead (`sendspin` and `airplay` do; only `file` still writes notes) | Crosses to the main loop in the order said, so it is ordered with the node's states. Paced per configuration: 32 at once, then one a second; the framework says `notes-dropped <n>`, the count held back, as the configuration's own note just before the next that passes. Judged on the thread that says, so a note held back is never queued |
| `lost(detail)` | The node fails, `start-failed: <detail>` before it first rested `running` or `stopped`, `lost: <detail>` after; ignored once the configuration's teardown began | In order with notes; never held back by their rate |
| `log(entry)`, `debug(text)`, `info(text)`, `warn(text)`, `error(text)` | A `log` record ([output-records.md](output-records.md)): the framework sets its `node`, and an empty `source` becomes the type's name (a library's own lines give its name, and a `topic`) | Straight to the log sinks on the calling thread, unordered with notes and states, as captured output is; paced per node by standard output's encoder |

The handle is the configuration's: a stop and a start keep it (and its note rate), a restart, a
change of settings or a failure ends it, and the next configuration has its own. What it carries
lands only on the configuration that made it: once that configuration has ended (closed, failed
to start, or leaked), calls through it are dropped, so a thread of an old configuration that is
still finishing never reaches a newer one. One exception is narrow: a `log` that races the end
itself may still write its one line, since it checks the configuration, then writes, and the end
does not wait for it; a note or a loss that races it is dropped on the main loop. A note said during the teardown, before the
configuration ended, is still heard, so a goodbye is. NodeHost implements the handle on the
configuration's own channel, the one queue to the main loop every cross-thread report of the
configuration rides ([architecture.md](architecture.md#teardown-by-dependency)); no type keeps a
generation of its own.

## The code

```cpp
struct MyCode {
	void prepare(const AudioFormat&);                       // optional; main loop, before the first process; may allocate
	void process(Io<spec> io, const GraphCycle& cycle) noexcept;   // required; the realtime thread
	void release() noexcept;                                // optional; main loop, after the last process
};
```

- `io[bank]` is the bank's members, each a span of exactly `io.frames()` samples: an output bank's
  to write (`std::span<float>`), an input bank's to read (`std::span<const float>`). Only the spec's
  own banks compile, and writing into an input does not. An unlinked input reads zeros.
- **Write every output sample, every cycle.** The harness fills outputs with NaN first and counts
  what was left.
- **Realtime rules:** no locks, no allocation, no file or network access, no waiting, no system
  call that can block. To reach another thread, use a lock-free mailbox or ring the type owns as a
  member of its instance, made in `configure` before the code drives and freed after it.
- `GraphCycle` gives the cycle's start on `CLOCK_MONOTONIC` (`startNs`) and `CLOCK_MONOTONIC_RAW`
  (`startRawNs`), the driver's `position`, `rateDiff` and `driverId`, `nextNs`, the cycle's `facts`
  (what was lost before it and why it is a discontinuity: [below](#lost-cycles)), and
  `downstreamOf(output)`, the latency downstream of an output port. Never read a clock yourself
  ([engine.md](engine.md#graphcycle)), and never work a loss out from `position`: read the facts.
- A code written against another type's spec does not compile where `configure` answers with it.
- **The pass-through.** `passThrough(bankPair(fromBank, toBank), ...)` copies each input bank's
  ports to an output bank's, member for member, and silences every output no pair names; it takes
  one pair or more. Banks of a pair must be the same size, an output bank written once. `card` and `rtp` write no audio code
  of their own: they pass between their inside and public banks. A spec with `writer::rt` fields
  or log codes answers with a code of its own: a pass-through could never write them, so it does
  not compile.

### Reporting from the code

The code reports through `io` too, by the spec's own handles, each call into its configuration's
realtime channels ([architecture.md](architecture.md#the-realtime-channels)): it never allocates,
locks, formats or waits.

```cpp
inline constexpr auto clipping = status::flag<"clipping">(writer::rt);
inline constexpr std::string_view modes[] = {"quiet", "loud"};
inline constexpr auto modeArg = arg::choice<"mode">(modes);
inline constexpr auto clipped = event::of<"clipped">(EventSeverity::warn, "clipped {samples} samples in {mode}",
                                                     arg::number<"samples">(0, 100000), modeArg);
inline constexpr auto overrun = log::code<"overrun">(LogLevel::debug, "overrun by {frames} frames",
                                                     arg::number<"frames">(0, 1 << 20));

void process(Io<spec> io, const GraphCycle&) noexcept {
	// ... write every output ...
	io.set<clipping>(clips > 0);
	if (clips > 0) io.raise<clipped>(clips, modeArg("loud"));
	if (late > 0) io.log<overrun>(late);
}
```

| Call | What | Rules |
|---|---|---|
| `io.set<field>(value)` | A `writer::rt` field now `value`: a flag `bool`, a number a whole number, a decimal a number, a choice its `Choice` (`field("value")`) | Only the spec's own `writer::rt` fields (a loop's field, or another spec's, does not compile). One atomic word: a value that differs from the last one the code wrote (its initial value before any) is also a status record |
| `io.raise<event>(values...)` | One of the spec's events, one value per argument in order: a choice argument its `Choice`, made at compile time by the argument (`modeArg("loud")`) | At most four arguments, none a text, and the right count (each at compile time) |
| `io.log<code>(values...)` | One of the spec's log codes | The right count, at compile time |

Every record is stamped with its cycle's start (`GraphCycle::startNs`), so an event's `t` is when
its cycle began. A value outside its declaration (a number outside its range, a decimal that is
not finite or outside its range) is the type's bug, as through `Report`: the node fails `lost`
with the rule's text (`status level: 101 is outside 0 to 100`), and nothing is written. The
channels belong to the configuration: a code a change swaps in writes the same ones, so a field
keeps the value the old code last wrote, and a new configuration's fields start at their initial
values again.

### Meters

A **meter** is a value the code computes every block for a person to watch, such as a dynamics type's gain reduction
or a gate's open light. It reaches a client with the ports' levels, in the same window, 30 times a second
([control-port.md](control-port.md#levels)). It is never a status field: a field that moves every block writes a record
each time it changes, on standard output and to every client, and trips `ear.status-flapping`. A meter writes no
record, is never on standard output, and nothing latches it. A spec declares at most 8, in `.meters` (after
`.logCodes`), each a camelCase name unique in the spec with its help line:

```cpp
inline constexpr auto reduction = meter::reduction<"reduction">(40.0).help("the most gain reduction of the window");
inline constexpr auto open = meter::light<"open">().help("whether it opened in the window");
inline constexpr TypeSpec spec{.settings = table, .banks = Banks<in, out>{}, .meters = MeterTable<reduction, open>{}};

void process(Io<spec> io, const GraphCycle&) noexcept {
	// ... write every output ...
	io.meter<reduction>(mostDb); // this block's largest gain reduction, in dB
	io.meter<open>(opened);      // whether it was open in this block
}
```

| Kind | Declared | The code writes, per block | A window reads |
|---|---|---|---|
| `reduction` | `meter::reduction<"name">(maxDb)`, `maxDb` from 1 to 120 | `io.meter<m>(db)`: the block's largest reduction in dB, 0 or more | The largest written in the window, 0 to `maxDb` |
| `light` | `meter::light<"name">()` | `io.meter<m>(on)`: a `bool`, whether it was on in the block | On when it was on in any block of the window |

These rules hold:

- **A meter belongs to the node, not to a channel.** An unlinked type writes the most any channel reduced, and a
  light that is on when any channel's is.
- **Every block writes every meter.** A code writes each meter in every block it runs, as it writes every output
  sample. `TypeHarness` fails a block that left one unwritten.
- **An out-of-range value is clamped, not refused.** A meter is a display, so `io.meter` clamps a value outside its
  range before it folds, rather than failing the node as a status field's broken value does: a reduction that is not
  finite (NaN or an infinity) folds as `maxDb`, a negative one as 0, and one above `maxDb` as `maxDb`. So the fold
  only ever holds a number from 0 to `maxDb`, and a NaN never decides a max by the order of its arguments.
- **A pass-through has none.** A spec with meters answers `configure` and its change version with a code of its own:
  a pass-through never runs, so it would never write its meters, and they would read "no reading" forever. Answering
  with `passThrough(...)` does not compile.
- **The fold belongs to the configuration.** It lives in the configuration's realtime channels
  ([architecture.md](architecture.md#the-realtime-channels)), so a code that a change swaps in during a window
  carries the fold on. A restart's new configuration starts from none, and each drive (a start after a stop
  included) starts the fold afresh, so a window after a start never reads what the code wrote before the stop.
- **A stopped node has no reading.** A window has a reading only when a code is in the block at the window's end
  ([engine.md](engine.md#levels)), so a stopped node reads "no reading" from the first window that ends while it is
  silent.

Its own tests read a meter with the harness's `h.meter<m>()`: the fold since the last read (a reduction's largest dB,
a light's whether it was on in any block), or nothing when no block wrote it.

### State across a change and a start

A code a change version swaps in starts afresh unless the type carries its state into it, and its `prepare` runs
while the old code still plays, so it may not copy the old code's state ([the change version](#the-change-version)).
So a type whose code keeps signal state (filter states, envelopes, delay lines and their write positions, the weights
of a fade) keeps it in its **instance**, and each code is a view of it. Only one code plays at a time (the swap is
one invoke between two cycles), so the new code carries on from the last sample the old one wrote, and a change in
place or a reshape is no discontinuity. `gain`'s clip latch is kept the same way ([node-types.md](node-types.md#gain)),
and `tone`'s phase, a set of one block every channel shares ([the worked example](#worked-example-tone)).

`ear_dsp`'s `ChannelStates<T>` (`ear/dsp/channel_states.hpp`) holds such state, one block of `T` per channel (and a
`ChannelStates` of one block holds what the channels share, a linked detector), by these rules:

- **configure** makes the set: `View v = states.create(count, make)`, block `c` made by `make(c)`, and answers with a
  code that holds `v`. The code's `prepare` calls `v.prepare()` and its `release` `v.release()`; a view is move-only,
  so the code is too.
- **The change version** that answers with a new code builds its set with `states.change(old count, now count, make)`:
  the blocks of the channels that stay are the current set's, the added ones are made. It never replaces the current
  set: the new set is kept aside as pending with the count it was made for. The type is told of no commit, so the next
  change version's `old` tells which happened: `old`'s count equal to the pending set's means that change committed,
  and its set becomes current; anything else means it was superseded, stopped or fell back, and its set is dropped,
  the current set untouched. A change version runs while the original code still plays when a newer change supersedes
  the last before its commit point ([architecture.md](architecture.md#changes-in-place)), which is why no change
  version may free what a code reads.
- **A block lives as long as its owners**: the instance's current set and every code that views it, a count the main
  loop alone touches (a code is made, prepared, released and destroyed there). A pending set does not own its blocks:
  a superseded change's new blocks go with its code, destroyed unrun. A channel a reshape removed keeps its block until
  the old code is destroyed after its swap and the next change version learns the commit (or the configuration ends).
- **A start begins from rest.** A stop and a start keep the configuration and its instance, and the start prepares the
  code it then has again, so without a rule a restarted delay would play what it held before the stop. `prepare` is
  called both for a start and for a change while the old code plays, and only the instance can tell them apart: it
  counts its codes that are prepared and not yet released. A `prepare` that finds none prepared is a start (the first,
  one after a stop's silence released the code, or of a code a change made while stopped) and calls `reset()` on every
  block it views, which a `T` must have (`noexcept`, keeping what it allocated); one that finds another prepared is a
  change and leaves the blocks as they are.
- **A fade in flight finishes first.** A crossfade whose progress is the instance's (a delay's taps) is never cut
  short: a newer target that arrives while one runs, by a step or by a code a commit swaps in, waits until the fade
  ends and fades from there, the latest winning, so at most two taps sound at once (`TapCrossfade`, `delay`'s taps:
  [node-types.md](node-types.md#delay); `limiter`'s taps and their two envelopes:
  [node-types.md](node-types.md#limiter); `eq`'s two cores
  of a band whose type changes: [node-types.md](node-types.md#eq)). A fade whose weights are themselves the state
  (`select`'s inputs, `EqualPowerFade`: [node-types.md](node-types.md#select); `eq`'s band weights; `crossover`'s
  slope weights, [node-types.md](node-types.md#crossover); `limiter`'s link) instead turns around from where it is.
  Either way the fade's progress is the instance's, never `Stepped`'s `before` and `framesSince`, which restart on a
  second edge ([live rows](#live-rows)).

`ear_dsp`'s blocks follow the code's rules and three more: any block size from 1 frame up (none assumes a power of two
or a least length, and state carries across blocks sample for sample); no guard against denormals, which the data
thread already flushes ([engine.md](engine.md#denormals)); and allocation only in their constructors, run on the main
loop (in `configure`, a change version or a code's `prepare`), never in `process`.

### Filters

`ear_dsp`'s filters (`ear/dsp/svf.hpp`, `ear/dsp/linkwitz_riley.hpp`) hold only their state, kept in the instance as
any signal state is ([above](#state-across-a-change-and-a-start)); their coefficients are a value the code works out
and passes to every call, so a code retunes a filter whenever it likes and its state carries on.

- **Tuning.** A frequency is given as cycles per frame, `FrameClock::cyclesPerFrame(hertz)`
  ([engine.md](engine.md#dating)). One at or above half the rate is tuned to `maxCycles` (0.499, just below it) and one
  at or below 0 to `minCycles`; a Q below `minQ` (0.01) is tuned there. The filter never fails: a type that says it
  clamped compares the cycles with `maxCycles` itself.
- **`Svf`** is Simper's linear trapezoidal (TPT) state-variable filter. `svfCoefficients(response, cycles, q, gainDb)`
  tunes it to one of `Response`'s eight: `peak`, `lowShelf` and `highShelf` (which alone read the gain, the cookbook's
  A = 10^(dB/40)), `lowPass`, `highPass`, `notch`, `bandPass` (the constant 0 dB peak form, (s/Q) / (s² + s/Q + 1))
  and `allPass`. Each is the bilinear transform of the RBJ Audio EQ Cookbook's analog prototype with its frequency
  prewarped, so its magnitude and phase at every frequency are the cookbook biquad's. Every response is a mix of one
  core's input, band and low outputs, so the core's state (`SvfState`, its two integrators) is the same for every
  response at one frequency and damping: `state()` and `seed()` move it to another core as a warm start, exact where
  the two share both (two of `lowPass`, `highPass`, `notch`, `bandPass` and `allPass` at one frequency and Q), and
  `reset()` is rest.
- **`OnePole`** is a first-order TPT section, 1 / (1 + s) or s / (1 + s) (`onePoleCoefficients`), and
  **`Cascade<Section, N>`** up to N of one kind in series, running as many as it is given coefficients for.
- **`LinkwitzRiley`** splits one channel into low and high. `linkwitzRiley(slope, cycles)` tunes `lr2`, `lr4` or
  `lr8`, a first-, second- or fourth-order Butterworth squared (two first-order sections, two of Q 1/√2, four of Q
  0.541 and 1.307 per output), one set for every channel and both outputs. Low plus high is an allpass, flat at every
  frequency, at every slope: at `lr2` the high output is the high-pass negated, since a first-order Butterworth
  squared's in-phase sum, (1 + s²) / (1 + s)², notches at the frequency and only low − high, (1 − s) / (1 + s), is
  allpass; `lr4` and `lr8` are in phase. Each output is down 6 dB at the frequency.
- **Retuned per piece.** A code whose rows ramp cuts its block into pieces of at most 32 frames (`forSegments`,
  [live rows](#live-rows)) and tunes per piece from the ramped values. The TPT form stays stable however its
  coefficients move: retuned at random every piece, or every frame, a band never plays above the largest steady gain
  of its tunings, and it rings out once its input stops. A band that moves is still a time-varying filter, whose
  output is not its steady response: a sine through a band swept over its whole range of frequency, Q or gain within
  a second stays within 1 dB of the largest steady response the sweep has passed (6 dB for a notch or an all-pass of
  Q 24 swept past it, whose phase turns half a cycle or a whole one across a band 1/24 wide). A faster sweep overshoots
  more (a direct-form biquad's does too, the more for a frequency), and a damping that grows fast most of all: a Q
  falling from 24 to 0.1 within 20 ms overshoots by several dB, since the band term grows with the damping while the
  state still holds the narrow band's.
- **What a type's ramps give.** A row's ramp is 20 ms, so one edit that moves a band across its whole range is a 20 ms
  sweep, and overshoots as above before it rings out; an edit by hand (a gesture's ticks, each a ramp to where the hand
  is) is a sweep as slow as the hand. `eq` keeps its 20 ms ramps rather than slowing them to the filter: a slower ramp
  would lag every edit, and the overshoot of a fast one is the filter's, not a burst
  ([node-types.md](node-types.md#eq)).

### Dynamics

`ear_dsp`'s dynamics blocks (`ear/dsp/dynamics.hpp`) are what a limiter, a compressor and a gate share. Like the
filters, each holds only its state, kept in the instance ([above](#state-across-a-change-and-a-start)), and takes its
settings as a value with every call, so a code changes them whenever it likes and the state carries on.

- **`GainComputer`** is a compressor's static curve in dB: `reductionDb(level)` is how far a level is brought down,
  0 or more. With T the threshold, R the ratio (1 or more) and W the knee's width (0 or more), and o = level − T, it
  is 0 where 2o ≤ −W, o × (1 − 1/R) where 2o ≥ W, and (1 − 1/R) × (o + W/2)² / (2W) between: the quadratic knee
  centred on the threshold that meets both lines with their slopes, never below the hard knee's line (Giannoulis,
  Massberg and Reiss). A ratio of 1 reduces nothing; silence (minus infinity, a zero sample's `factorToDb`) reads
  0, and so do plus infinity and NaN, which are no level to read: a follower fed what the computer gives for an
  infinite sample keeps a finite value and recovers at its release.
- **`PeakFollower`** smooths a gain reduction in dB, after the gain computer: a one-pole follower whose pole is the
  attack's while what it follows is above its value and the release's otherwise (level: it stays). The poles come
  from milliseconds at the graph's rate, `peakFollower(clock, attackMs, releaseMs)`, each e^(−1 / (ms × rate /
  1000)), so frame n of a step of D from rest holds D × (1 − e^(−n / (ms × rate / 1000))): it is 1 − 1/e of the way in
  the row's milliseconds, at any rate, and 0 ms or less follows at once. Its value is a double, since a release of
  5 s at 192 kHz keeps all but a millionth of it each frame. Smoothing the reduction, not the level, is what lets a
  type's threshold, ratio, knee, hysteresis and link rows be steps: whatever moves the computed reduction, its output
  moves by at most (1 − pole) of the distance left each frame. A change of its times takes effect from the next frame
  with its value carried on. `compressor` keeps one per channel in its instance, following the linked reduction or
  the channel's own ([node-types.md](node-types.md#compressor)); `gate` one per channel on its gain's reduction, with
  the poles crossed (its reduction rises as it closes, at the release, and falls as it opens, at the attack), and
  takes it to a value at once by a frame with both poles 0, a start's closed gain and silence
  ([node-types.md](node-types.md#gate)).
- **`SlidingMin`** is the minimum of the last `window` values pushed, for any window from 1 to the length it was made
  with (frames, or a duration at the graph's rate rounded up), asked afresh each frame, so one of them serves windows
  of two lengths at once (a limiter's two taps while its lookahead fades). On −|x| it is a peak hold: the largest
  |x| over the window, which over 20 ms never falls between a 50 Hz sine's peaks (`gate`'s level,
  [node-types.md](node-types.md#gate)). It keeps, oldest first, each value
  that no later one is at or below (each pushed once and dropped once, so a push costs constant time on average and
  at most its length), and a read is a binary search for the first within the window. A reset gives it a rest value
  that every window reaching before the reset reads there.

## Actions

What a client may ask a node to do now, which nothing redoes after a restart: a request that
changes no setting (`ear/core/action_spec.hpp`, which `lifecycle.hpp` brings in). Each is an
`inline constexpr` in the type's named namespace, listed in the spec's `.actions` (after `.events`,
before `.logCodes`). A **trigger** reaches the code, wait-free and with no arguments; a **call**
reaches one loop's state, with arguments, and its handler's answer is the reply.

```cpp
struct Worker; // a loop's state, defined below: its handler names the call
inline constexpr auto worker = loop::dedicated<"worker", Worker>;
inline constexpr auto serverRow = setting::required("server", setting::number(1, 100));
inline constexpr SettingsTable<serverRow> forgetArgs{"forget-pairing"};
inline constexpr auto resetClip = action::trigger<"reset-clip">("clear the clipping flag");
inline constexpr auto forget = action::call<"forget-pairing", forgetArgs, worker>("forget one server's pairing");
inline constexpr TypeSpec spec{.settings = table,
                               .banks = Banks<in, out>{},
                               .loops = Loops<worker>{},
                               .actions = ActionTable<resetClip, forget>{}};

struct Worker {
	std::expected<void, std::string> act(Invoked<forget>, const CheckedOf<forgetArgs>& args) {
		if (!known(args.get<serverRow>())) return std::unexpected(std::string("no pairing with that server"));
		return {};
	}
};
struct Code {
	bool latched = false;
	void process(Io<spec> io, const GraphCycle&) noexcept {
		if (io.triggered<resetClip>()) latched = false;
		// ...
	}
};
```

The rules, each refused at compile time (`src/core/tests/compile_fail/action_bad.cpp`):

- An action's name is kebab-case and never `start`, `stop`, `restart`, `disable` or `enable`, the
  framework's lifecycle requests ([control-port.md](control-port.md#methods)); its help is one line.
- A call names a loop its spec lists, declared with a state, and its arguments are a
  `SettingsTable`: the same walk as settings, so a call's arguments are checked as a node's
  settings are. `CheckedOf<table>` is what that table passed. Its rows carry no
  [change mark](#change-marks): arguments never change.
- A call's handler is a member of its loop's state found by its tag, `Invoked<call>`, and held to
  exactly `std::expected<void, std::string> act(Invoked<call>, const CheckedOf<args>&)`; one per
  call, overloaded by the tag.
- `io.triggered<trigger>()` takes only the spec's triggers (a call reaches its loop, never the
  code). It is true once for every invoke since the code last saw it: several invokes before a
  block are one, and asking twice in one block is true once. A trigger is lossy by design; an action
  that must count is a call.
- A spec with a trigger answers `configure` with a code of its own, never a pass-through, as a
  spec with `rt` fields or log codes does: nothing would read it.

**What NodeHost answers** (`NodeActions::invoke`, on the main loop):

| Answer | When |
|---|---|
| done | a trigger: once its counter moved, at once; a call: when its handler answered `{}` |
| `unknownNode` | no wanted node has the name |
| `unknownAction` | the node's type has no action of the name |
| `invalidArgs` | the arguments fail the call's table (its key and the walk's text, `args:` for `settings:`), or a trigger is given any |
| `notRunning` (its phase) | a trigger while the code does not drive (any phase but `running` and `reconfiguring`); a call before the node is configured (`added`, `configuring`), while its configuration tears down, or with none (failed, disabled). A `stopped` node takes calls: its loops run on |
| `restarted` | a call queued when its configuration was torn down: teardown step 1 closes the loop to outside work and destroys it unrun, and its reply object answers from its destructor |
| `stopping` | ear is stopping: before the node is asked, or for a queued call torn down by the stop |
| `failed` | the handler answered an error: its text. A handler that throws answers `failed` (`the handler threw: <what>`) and fails the node, as any handler that throws ([loops](#loops)) |
| `timeout` | the handler did not answer within `actionDeadline` (10 s); its late answer is dropped |

A call is posted as work from outside (`NodeLoop::postFromOutside`), behind the loop's own work: a
running handler finishes and answers before the goodbye `stop()` posted behind it. A queued call
holds the configuration it was checked against, so a change in place that commits before it runs
(and drops that configuration) still runs it with that configuration's handler. The triggers'
counters live in the configuration's realtime channels
([architecture.md](architecture.md#the-realtime-channels)) with the code's last-seen value beside
each, so a code a change swaps in sees once a trigger its predecessor did not, and never one it did.

## Engine companions

An engine companion is an engine node of its own that a configuration asks for on one of its
inside banks: a sound card, an RTP receiver or a pipe receiver, each attached by its shape
(`cx.attach(bank, shape)`). The type gives the bank's handle and a shape (`ear/core/companions.hpp`), never
a direction or a port: a card on an inside output bank plays it, one on an inside input bank
captures into it, and a receiver feeds an inside input bank, one channel per port of the bank. Every member of a shape is checked by the
type's settings table first (a `CardId`, an `RtpAddress`, closed enums, ranged numbers), so nothing
unparsed reaches the engine.

```cpp
cx.attach(toCard, SoundCardShape{.card = s.get<cardRow>()});    // playback: to_card is an inside output
cx.attach(fromRtp, RtpReceiverShape{.address = s.get<addressRow>(), /* port, encoding, rate, */
                                    .latencyMs = s.get<latencyRow>()});
return cx.applied(passThrough(bankPair(play, toCard), bankPair(fromRtp, stream)));
```

- The framework makes each one once the node's block is ready, in the order asked, and joins its
  channels to the bank's ports ([engine.md](engine.md#engine-companions)). The node is `running`
  only once every companion is ready; one that is lost, before or after, fails the node
  `engine-refused: <detail>`, and the teardown removes it after the code's silence. One not ready
  within its kind's deadline (a card 10 s, an RTP or pipe receiver 5 s, from the request) fails it
  too, with the kind's text ([engine.md](engine.md#readiness-deadlines)); a type writes nothing for
  it.
- A playback card's bank fades with the public outputs; a capture card's or a receiver's input is
  never faded.
- A pipe receiver (`<node>.pipe`, kind `pipe-receiver`) reads a FIFO the framework names, the
  configuration's runtime path `<bank>.fifo` beneath ear's runtime folder (`runtimePath`,
  `ear/core/program.hpp`), which a [program](#programs) of the configuration writes: attaching the
  receiver returns it (a `part::Fifo`), the type hands that across and never names a path. Its shape is the samples' format
  (`PipeFormat::s16le` or `s32le`) and the writer's rate; it claims nothing, since its path is its
  configuration's alone. A host with no runtime folder refuses it at the call.
- An inside bank has at most one companion of any kind (an engine companion, a sink, a source), all
  attached by the one call, `cx.attach(bank, shape, ...)`, whose shape says the kind and states
  its bank's rule once (`CompanionBank<Shape>`, `ear/core/lifecycle.hpp`); a second on a bank is a
  broken rule, found at run time since which banks a type attaches to may depend on its settings
  (`card`'s directions).
- **One of each name per configuration.** Every companion is an engine object named for its node:
  an engine companion by its kind (`<node>.playback`, `<node>.capture`, `<node>.rtp`,
  `<node>.pipe`), a sink or a source by its bank (`<node>.<bank>`). So a configuration has at most
  one playback card, one capture card, one RTP receiver and one pipe receiver, on whatever banks,
  and no sink's or source's bank is named `playback`, `capture`, `rtp` or `pipe` beside that kind.
  The name is judged before the bank, so it is the rule most second companions break:
  `a second resource named <node>.<name> in one configuration` for two sinks or two sources on one
  bank, or two engine companions of one kind on any banks; `a second companion on bank <bank>` only
  for two of different kinds on one bank.
- **A replacement in a change** ([the change version](#the-change-version)): `cx.attach(bank,
  RtpReceiverShape{...})` in a change replaces the RTP receiver on that bank, and `cx.attach(bank,
  SoundCardShape{...}, order)` the card on it (a bank with none of the kind is a broken rule; a
  card goes as [make-before-break](#make-before-break) says). Its claims are judged first, with the change's own ([claims in a change](#claims-in-a-change)): a
  key the configuration already holds (the same port) is its own, granted unprobed; a new port is judged and probed
  as at the first readiness step, and one refused falls the change back (`resource-refused`) before anything is
  broken. Then the framework holds the public output banks the bank feeds through the pass-through
  (every routable output for a code of the type's own) and waits for the acknowledgement. On a new
  port the new receiver is made beside the old one ([make-before-break](#make-before-break)); on
  the same port (two receivers on one port would split its datagrams) break-first: the old receiver
  destroyed and the new one made in one flush. The old one is retiring from the attach on: its loss
  is said (`ear.retiring-lost`), never a failure.
  The new one's loss before the commit point falls the change back (`resource-lost`); the change's
  deadline bounds its readiness. At the commit point the ports the new one no longer asks are
  released, last, so a node waiting for the old port is granted it then.
- A receiver's buffer is latency beyond its bank, which the framework adds to the latency plan
  ([latency](#latency)); a type declares none for it: an RTP receiver's `latencyMs`, and a pipe
  receiver's module's fixed 8192 frames at the writer's rate, in graph frames rounded half up
  (`moduleRunDelay`: 8916 for 44.1 kHz into a 48 kHz graph). A card's latency arrives through its
  links.

## Sinks

A sink takes audio off the realtime thread. The type asks for one on an inside output bank, with
its one consumer:

```cpp
cx.attach(writer, SinkShape{.frames = static_cast<std::uint32_t>(FrameClock(cx.format().rate).frames(2s))},
          std::make_unique<WavWriter>(...));
return cx.applied(passThrough(bankPair(record, writer)));
```

- Each cycle the code ran, after the code, the block interleaves the bank's frames into the sink's
  lock-free ring with a stamp (the cycle's position, both clocks, its causes and lost frames, the
  upstream latency) beside them, and wakes the sink's own thread.
- The `SinkConsumer` is called on the sink's own thread only, one call at a time: `begin()` once,
  before the node is `configured` (open what it writes to; a failure is `handle().lost(detail)`,
  which fails the node `start-failed`; one that has not returned within 5 s of configure's return
  fails it `start-failed: the sink <bank>'s consumer did not begin within 5 s`,
  [engine.md](engine.md#readiness-deadlines)); `consume(const Chunk&)` for each chunk in order;
  `finish()` once at the teardown, after the last chunk. Each may block on I/O. A call that throws
  is a bug the framework catches on the sink's thread, a fact about the node as a hook's throw is
  ([below](#rules-the-framework-enforces)): after a `begin()` that threw nothing more is called,
  after a `consume` that threw no further chunk is handed over, and `finish()` still follows a
  `begin()` that returned.
- A sink takes exactly the cycles its code drove: a stop's silence ends them, a start begins them
  again; a stop closes nothing. `Chunk::causes` are the cycle's ([below](#lost-cycles); `discontinuity()`
  when any): `drive` on the first chunk after any drive, `catchUp` after cycles the graph lost and
  caught up, and so on. `Chunk::lostFrames` is what a catch-up lost before the chunk (its
  `jumpFrames`), 0 otherwise, so a consumer may write the loss as silence or say it; a stop's gap is
  a `drive` with nothing lost stated, and shows in `Chunk::position`. A chunk split at the ring's end
  carries its causes and lost frames on its first call only.
- `Chunk::upstreamFrames` is the most capture latency the block told on the sink's bank in the
  cycle the chunk was taken: what lies upstream of the input banks paired with it, plus what the
  configuration declared on it ([engine.md](engine.md#sinks)). So the chunk's first frame entered the
  graph at `FrameClock(rate).enteredRawNs(startRawNs, 0, {0, upstreamFrames})` (`FrameClock`, in
  `ear/core/latency.hpp`, is the one place frames become time: [engine.md](engine.md#dating)), for
  each call of a chunk split at the ring's end too (the second call's start times are its own first
  frame's). A type converts frames and time through it too. It is the most of each part,
  as PipeWire combines latencies, so an upper bound when the bank's paths differ. A consumer that
  does not date audio ignores it (`file`'s `WavWriter` does).
- The frame ring and the stamp ring drop together (no frame without its stamp); dropped frames are
  counted (readable at any time by the framework), shown in the node's companion list, said as
  `ear.sink-dropped` while they grow ([engine.md](engine.md#reporting-the-counters)) and summed into
  the node's `dropped=` at removal.
- These rules are core's `SinkRing` (`ear/core/sink_ring.hpp`, each chunk cut by `cutChunk` in
  `ear/core/sink.hpp`), which the engine's sink and the harness's both run, so a type's tests get the
  calls the engine makes, split chunks included.
- A sink's bank is never faded, so a recording keeps exact samples; a node whose only outputs are
  sinks' banks is silenced at once, with no fade before.
- The consumer is owned by its sink and freed at teardown step 5 after the code and before the
  instance, so it may keep a reference into the instance (or what the instance owns) and use it in
  `finish()` and its destructor ([architecture.md](architecture.md#teardown-by-dependency)).
- **A consumer that is part of a loop's state**: `cx.attach(bank, shape, worker, &Worker::toServer)`
  names a member of loop `worker`'s state, `cx.attach(bank, shape, worker)` the state itself (a
  `SinkConsumer`). The
  state owns it; the sink calls it, still on the sink's own thread, from its `begin()`, which comes
  only once the loop runs (loops are the readiness step before), until its `finish()` at teardown
  step 3, before the state is destroyed at step 4. So the consumer may use the rest of the state
  (`sendspin`'s `ToServer` hands its pieces to the library's client the state owns), with whatever
  lock or atomic the two threads need. The member may be one the state inherits. A loop the spec
  lacks, one declared without a state, a member of another class or one that is not a
  `SinkConsumer` does not compile.

### Pausing a sink

A consumer that writes into something its node swaps (a network library's client, a socket)
needs a moment when no `consume` runs. Attaching a sink returns its `SinkControl&`, which a
loop's state keeps (`cx.state(worker, control, ...)` after the attach), so the framework owns the
one hand-over and no type writes a lock around its target on the sink's thread.

| On a `SinkControl&` | What |
|---|---|
| `pause(loop, paused)` | From one of the node's loops. The sink's thread finishes a `consume` in flight, then discards chunks until `resume()`, counting their frames as paused, never as drops; `paused` is posted to `loop` once no `consume` can run. Until `resume()` the consumer's state is the thread's that runs `paused`: the post is the hand-over. Pausing a paused sink posts `paused` at once |
| `resume()` | From the thread that paused it, once `paused` ran: the next chunk goes to `consume` with its own position, so the consumer sees the gap (a resume before `paused` ran drops it unrun) |
| `pausedFrames()` | Any thread: the frames discarded while paused, over the sink's life |

- **Discarded, not queued**: a swap is a break in what the node sends, and the chunks' positions
  say where.
- **At teardown** a paused sink is drained by discarding, then its consumer's `finish()` is
  called: a `finish` copes with a pause it never saw resumed.
- **No lock on the ring's hot path.** The block's tap never reads the pause; the sink's thread
  reads one atomic before each chunk and takes a lock only to take a request (core's `SinkPause`,
  `ear/core/sink_ring.hpp`, which the engine's sink and the harness's both run). A request made
  while no chunk comes wakes the sink's thread, so `paused` never waits for audio. A writer at
  full rate under 10^4 pauses and resumes sees no `consume` between `paused` and `resume()`, and
  every frame consumed, paused or dropped (`sink_pause_test.cpp`).
- **In the harness** a pause is taken at once (no `consume` is ever in flight on the test's
  thread); `harness.paused(bank)` and `harness.pausedFrames(bank)` read it.

## Sources

A source brings audio onto the realtime thread from an ordinary one (a decoder, a network library's
thread). The type asks for one on an inside input bank and passes it on:

```cpp
SourceWriter& writer = cx.attach(fromServer, SourceShape{.frames = 2048});
return cx.applied(passThrough(bankPair(fromServer, from)), /* the state that keeps `writer` */);
// the type's thread, later: writer.write(interleaved, frames, 20ms); writer.idle(20ms); writer.clear();
```

The source is made at once and is ready at once (nothing to wait for). Each cycle the code runs,
before the code, the block plays the source's ring into the bank, so the code reads the bank as it
would a linked input. Its rules, all in core's `SourceRing` (`ear/core/source_ring.hpp`), which the
engine and the harness both run, so a type's tests and the engine never disagree:

- **The writer.** `write(interleaved, frames, patience)` takes what fits (whole frames, interleaved
  over the bank's members) and, with no room, waits up to `patience` for the block to play some; it
  returns the frames taken. One writing thread at a time. `idle(patience)` says the writer has
  nothing to give (an empty ring is then no shortfall) and waits `patience`; the next write ends the
  idle. `clear()` (any ordinary thread) drops what was written so far at the next cycle. A writer
  starts idle. The ring holds `frames` rounded up to a power of two (`capacityFrames()`).
- **It keeps no time.** The ring plays what it holds, in order, on each tick, and nothing else: it
  skips nothing of its own, owes nothing and counts nothing played
  ([the timing model](architecture.md#the-timing-model), rule 1). After a stall the graph caught up
  (`catchUp`), a pause, a reposition or a driver change, a source with no clock plays its ring on
  from where it was; the stall's time is time the writer did not need to fill. A source whose audio
  has a clock of its own (a server's timeline, a network sender's) gives the source that clock, and
  the clock decides what to skip ([below](#a-sources-clock)). `white` needs none: it makes its audio
  on the tick.
- **It fades at its edges, with no lookahead**, so the latency it adds stays `[0, capacity]`: audio
  that starts or comes back fades in over 5 ms; at an underrun (the ring dry) it decays from the
  last frame it played to zero over 5 ms; after `clear()` it plays the next 5 ms of what was
  written before the clear, faded to zero, drops the rest (counted dropped), and only then fades
  the new audio in. A source's bank is never faded by the drive: its fades are its own.
- **The shortfall.** Frames played as zeros (or as an underrun's decay) while the writer was not
  idle are counted, readable at any time (`Source::shortfallFrames()`), shown in the node's
  companion list and said as `ear.source-shortfall` while it grows. A skip that leaves the ring
  dry is a shortfall too, if the writer is not idle.
- **A stop** unbinds the source with the code; once the silence completed, what its ring holds is
  dropped (counted, never played), so a start never plays audio written before it. Meanwhile a
  write waits as at a full ring; the first cycle after the next start lets it go, with no shortfall
  counted for that cycle. When a stop or a teardown begins, before the type's `stop()`, the writer
  counts as idle, so a `stop()` that stops the writer's thread leaves no shortfall in the fade and
  the silence. A `stop()` must not call `write` or `idle` itself: they wait, and `stop()` runs on
  the main loop, which they would sleep.
- **Closing.** At the teardown's first step the framework closes the writer: a `write` or `idle`
  already waiting returns at once, and one that begins after the close accepts nothing and sleeps
  its whole patience (a library thread calling in a loop never spins). The writer stays valid
  until the configuration is freed, after the instance, so a thread the instance owns may hold it.
- **Latency.** The ring's capacity is latency beyond the bank, `Latency{0, capacity}`, in the
  configuration's plan, added in series to what the bank's peers report (none, for a source's bank)
  ([engine.md](engine.md#latency-per-bank-pair)), so the public bank paired with it tells it upstream.
- One companion per inside bank: a source on a bank that has a receiver or another source is a
  rule broken (`start-failed`, [engine companions](#engine-companions)), and so is a ring of no
  frames or of more than `maxSourceFrames`; a source on any other bank does not compile.
- **A skip is no drop.** What a source's clock skips ([below](#a-sources-clock)) is told to the
  clock and counted nowhere else: the node's `dropped=` and the source's `dropped` counter hold only
  what a clear or a stop dropped.

`sendspin` plays the server's audio through one, with its own clock
([node-types.md](node-types.md#clock)).

### A source's clock

A source whose audio keeps time on a clock of its own reconciles that clock with the tick inside
the node ([the timing model](architecture.md#the-timing-model), rule 3), through a `SourceClock`
(`ear/core/source.hpp`) it hands the source when it asks for it:

```cpp
auto clock = std::make_unique<ServerClock>(/* what it reports to */);
ServerClock& mine = *clock; // kept: the source frees it after the instance and its threads
SourceWriter& writer = cx.attach(fromServer, SourceShape{.frames = 2048}, std::move(clock));
```

Each tick, the one play rule (`SourceRing::play(bank, tick, clock)`, the same code in the block and
the harness) runs in this order:

1. A clear asked for is applied: the ended stream's next 5 ms queued to play faded, the rest dropped.
2. `clock.skipBefore(tick, held)` is asked how much of the current stream to drop unplayed:
   `held.frames` is what the ring holds of it, `held.clearing` whether this tick applied a clear,
   and `held.clears` how many clears the ring has applied so far (every `clear()` counts once, and
   the first tick after a stop counts those it forgot unapplied, saying no clear), so a clock that
   counts by stream knows exactly which stream `frames` and this tick's frames are of.
   `held.dropped` is what the ring dropped of that stream since the last tick without the clock
   asking: on the first tick after a stop, what the stop dropped and what a writer slipped in during
   it (never a clear's frames, which are of a stream that ended). `held.stopEnded` says this tick
   is the first after a stop, even one that dropped nothing of the stream: the ring holds nothing
   written before the stop, so a clock that keeps state about the ring's frames ends it here.
   The ring drops **min(answer, held.frames)**, and **nothing on a clearing tick** (a clear ends the
   stream: nothing of the next is skipped for the old one's lost time). Any answer is allowed; the
   clock reads the tick's facts (`tick.cycle.facts`: a `catchUp` and its `jumpFrames`,
   [lost cycles](#lost-cycles)) or its own reckoning (its network fell behind) and decides.
3. The tick's frames are played: the ended stream's faded 5 ms, the current stream's frames (faded
   in where audio came back), then an underrun's decay and zeros.
4. `clock.played(tick, played)` is told exactly what the tick did, a `SourcePlayed`: `skipped` (of
   the current stream, at the clock's word), `read` (of the current stream, played), `ended` (of a
   stream a clear ended, never the current one's) and `zeros` (zeros, a decay or a clear's fade past
   its frames); `read + ended + zeros` is the tick's frames. A clock counting what its library
   wrote counts `skipped + read` and `held.dropped`, never `ended` or `zeros`: every frame of the
   stream is then counted once, whether skipped, read or dropped by a stop.
5. If `played` returned true, the source's **clock wake** (`writer.clockWake()`) is rung, at most
   once until answered: its `descriptor()` is readable while rung, and its one watcher calls
   `answer()` before it looks. It is never rung for a source with no clock.

`SourceTick` carries the tick whole (`cycle`, its `GraphCycle`), the ring frames it plays
(`frames`), the ring's rate (`rate`, the graph frequency), and `playback`: the most playback latency
the block told on the source's bank, for each output it is paired with what lies downstream of it
(a following card's buffer) plus what the configuration declared on that output with
`declareLatency`, in graph frames. A clock dates what played from the tick's start, its frames and
that latency (`FrameClock::heardRawNs`, [engine.md](engine.md#dating)); what the date means (heard
by a device, or only passed by the graph's clock: a cycle cut short after the block loses frames it
played, and no node can see that) is the clock's to know.

Both calls run on the realtime thread, never concurrently: a clock never blocks, locks, allocates
or makes a system call. It reports to its type's threads in a lock-free mailbox it owns, and they
read it through the reference the type kept; the source owns the clock and frees it with itself at
teardown step 5, after the instance and every thread it owns, so that reference never dangles. A
source with no clock (`cx.attach(bank, shape)`) skips nothing and is never asked.

### Sinks and sources in a change

A change version may replace the sink or the source on a bank (`cx.attach(bank, shape, ...)`, with
creation's forms and rules), say to give a sink a consumer of new settings or a source a ring of a
new size:

```cpp
Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
	cx.attach(writer, SinkShape{.frames = ...}, std::make_unique<WavWriter>(/* now's */));
	return cx.applied();
}
```

- **Made beside the old one.** The replacement is made in the call (a source's writer is valid at
  once); a sink's consumer begins once the change's claims and recordings are ready, while the old
  one's goes on consuming. The commit point waits for that `begin()` (the change's deadline bounds
  it; a `lost` said in it fails the node). Until the commit point both are listed, the old one
  `retiring: true` just before its replacement, which shares its name
  ([control-port.md](control-port.md#companions)); a sink's replacement is `ready: false` until its
  consumer began.
- **Swapped in the commit's invoke.** The block takes a ring companion's binding only in an invoke
  between two cycles, so the commit point swaps the code (the new one, or the same one again) with
  the replacements' bindings in one invoke ([engine.md](engine.md#holds-and-swaps)): the old sink
  takes exactly the cycles before it and its replacement those from it, and two sources never play
  into one bank. A stopped node has nothing driven: its next drive binds the replacements. The
  framework holds nothing for it: a type that wants no step at the swap holds its outputs itself
  (`cx.hold`), as a replacement source starts empty and fades in.
- **What goes.** A replaced sink drains what its ring holds to its own consumer and finishes once
  the swap completed, on its own thread; its drops are the node's (`dropped=`); it is freed once it
  finished, so its `SinkControl&` is valid only until the commit point. A replaced source's writer
  is closed at the commit point (a write waiting returns at once, as at a teardown's), and the
  source is kept until the configuration is freed, since a thread of the instance may still call
  it. A teardown waits for a replaced sink still draining as for its own sinks, but counts it
  among none of them: `ear.close-overdue` names it among the sinks open.
- **A change that ends uncommitted** closes its replacement sinks (never tapped; a consumer that
  began is finished) and the writers of its replacement sources; the old ones stay the bank's. One
  whose [continuation](#whenready-and-configuredone) was posted may hold them, so they are then kept
  until the configuration is freed.
- **A consumer of a loop's state** (the two loop forms) may be another member of the state than
  the old sink's, never the same one: two sinks would call it at once, a broken rule (`the
  replacement for sink <bank> is consumed by the consumer it replaces`).

## Loops

A type's own threads are its loops: serial executors for its work off the realtime thread and the
main loop, declared in the spec, each with its state, alive for the node's whole configuration
(`ear/core/loop.hpp`). A loop is a **strand** on the framework's pool (its handlers never block) or
**dedicated**, on a thread of its own named `ear-<name> <node>` (cut to 15 bytes; its handlers may
block: a library's poll, a disk write, a source write with patience). A type writes no thread, poll
loop, eventfd or stop flag.

```cpp
class Worker;   // the loop's state: the library's client, its timers
inline constexpr auto worker = loop::dedicated<"worker", Worker>; // 1 to 8 of [a-z0-9-], unique in the spec
inline constexpr auto helper = loop::strand<"helper">;            // no state: an executor other states use
inline constexpr TypeSpec spec{.settings = ..., .banks = Banks<...>{}, .loops = Loops<worker, helper>{}};

Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>&) {
	auto working = cx.state(worker, node_.handle(), cx.executor(worker), cx.executor(helper)); // a Worker
	...
	return cx.applied(code, std::move(working));
}
void start() { node_.post(worker, [](Worker& w) { w.begin(); }); } // arms its timers, starts the library
void stop() { node_.post(worker, [](Worker& w) { w.end(); }); }    // the goodbye
```

| On a `Loop&` (`cx.executor(handle)`) | What |
|---|---|
| `post(work)` | Any thread; runs `work` on the loop, one handler at a time, in post order, never inside the call |
| `after(delay, due)`, `every(period, due)` | A timer (`CLOCK_MONOTONIC`); `every` keeps a fixed rate, and the ticks a slow handler missed run once |
| `onWake(wake, rung)` | `rung` each time `wake` rings (a source's clock wake, `SourceWriter::clockWake()`); the loop answers the wake just before the handler, so a ring during it runs it again, and a wake rung before it was watched runs it once |
| `onReadable(fd, readable)` | `readable` each time the descriptor (the caller's, outliving the watch) is readable |
| `inLoop()`, `kind()` | Whether the calling thread runs this loop's handler; its kind |

Each arming call returns a `std::unique_ptr<Timer>`: destroying it cancels the timer or watch, and
its handler never runs after the destructor returns. It is destroyed on its loop's thread (a state
keeps it as a member), or on the main loop while the node is not yet configured.

- **The state.** Made in `configure` by `cx.state(loop, args...)`, constructed on the main loop with no
  I/O and no threads, and given in the answer (`cx.applied(code, states...)`); from
  then on the instance holds no reference to it, and reaches it only by a post (`NodeOf::post`,
  `cx.post`), typed by the handle, so a function of another loop's state does not compile. A stop
  and a start keep it (and its loops); a restart, a change of settings or a failure destroys it.
- **Staging.** Everything sent to a loop before the node is configured (a post from `configure` or
  from a state's constructor, a timer or watch armed there) is staged on the main loop. Once the
  node is configured (its loops running, every companion ready, its code prepared) the staged items
  run on their loops in the order sent, ahead of anything sent later; a staged timer counts from
  there. If the configuration is torn down first, they are destroyed unrun. So no handler runs
  before every resource the node asked for is ready. Work that must wait for the code to drive is
  posted by `start()`. *Why released at configured, not at `start()`:* work that needs only its
  resources (a state reading its store) would otherwise wait on the engine.
- **When loops start.** Each loop is an item of the configuration's readiness list, at the step
  before its companions ([engine.md](engine.md#readiness-deadlines)): the framework starts every
  loop once configure answered applied, and makes the engine companions and begins the sinks'
  consumers only once they run, so a loop that cannot start costs nothing else. It fails the node
  `start-failed: cannot start loop <name>: <why>`; one not yet running is `waitingFor` `loop`.
- **Teardown.** At step 1 each loop refuses work from outside the node (slice 5's actions); the
  node's own posts go on. At step 4, once the sinks drained, each loop runs what was posted (the
  goodbye `stop()` posted), then destroys its state on its own thread (where its destructor may join
  the threads its library owns); once every loop has, each closes. A state whose loop never started
  is destroyed on the main loop, before the instance it may read. The close deadline (10 s) covers
  it: a loop that never drains leaks the configuration, `ear.close-overdue` counting it open
  ([architecture.md](architecture.md#teardown-by-dependency)).
- **Sources left armed.** A state destroys the timers and watches it armed, before or in its
  destructor; one armed on another loop it destroys by a post to that loop. The framework counts
  every one whose handle lives; one still armed when the loops close is a type bug: its handler
  never runs once its loop's state is gone (between the state's destruction and the close it may
  still come due, and is skipped), its loop cancels it at the close, the node says `ear.loop-source-left`, and the harness fails the call that tore the
  node down.
- **Threads.** A handler runs on its loop's thread, one at a time per loop. Nothing here is
  realtime. A strand must not block: `SourceWriter::write` and `idle` assert in debug builds that
  their caller is not a strand (`onStrand()`). A strand handler past 100 ms is `ear.loop-slow`
  (once per loop and configuration); past 1 s the pool starts a replacement thread (at most 16), so
  one stuck strand delays no other node's. A dedicated loop is never judged.
- **A throw.** A handler that throws is caught by its loop: the node fails as a hook that throws
  does, `loop <name>'s handler threw: <what>` (`start-failed`, or `lost` once rested; during a
  teardown a `log` record), and the loop runs on.

*Why loops, declared in the spec and reached only by posts.* Without them each threaded type writes
its own stop flag, wake and poll, as `sendspin` did. A loop declared as a handle is checked at
compile time, where one asked for in `configure` by a name would be checked only at run time. A hook
runs on the main loop and holds no reference to a loop's state, so a hook cannot race the node's own
thread, and a post typed for another loop's state does not compile. There is no close hook: a state
destroyed on its own loop, after the work already posted ran, needs none, and its join stays off the
main loop, inside the close deadline. And the loops are not PipeWire's (`pw_thread_loop`): a loop
has nothing to do with the engine, strands need a pool, and every threaded type's tests would start
PipeWire's loop library.

## Stores

A store is a small file that belongs to one node and outlives its configurations (a private key,
a stream's identity), declared in the spec, named by the framework, read and judged before any of
the node's loop work runs, kept no wider than its mode, and replaced only if unchanged
(`ear/core/store.hpp`).

```cpp
std::string newSsrc();                                          // the text a missing file is created with
std::optional<std::string> whyNotSsrc(std::string_view text);   // why a text is not trusted, or nothing
inline constexpr auto ssrcFile =
	store::file<"ssrc">({.mode = 0644, .maxBytes = 64, .initial = &newSsrc, .distrust = &whyNotSsrc});
inline constexpr TypeSpec spec{.settings = ..., .banks = Banks<...>{}, .stores = Stores<ssrcFile>{},
                               .loops = Loops<control>{}};

Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>&) {
	auto sending = cx.state(control, node_.handle(), cx.store(ssrcFile), cx.executor(control)); // a Sender
	...
	return cx.applied(code, std::move(sending));
}
```

| `StoreRule` | What |
|---|---|
| `mode` | The most the file's mode may be (default `0600`): a wider file is narrowed, never refused |
| `maxBytes` | Required, at most 1 MiB: a larger file is neither read nor written |
| `initial` | The text a missing file is created with; left out, a missing file stays missing (`text()` is empty). It runs on the I/O thread, in the open's job, so it may read a clock or a random source and nothing of the node's |
| `distrust` | Why a file's text is not trusted, or nothing; left out, any text is. It runs on the I/O thread, so it reads nothing but its argument |

| On a `Store&` | What |
|---|---|
| `fileName()` | `<type>-<node>.<suffix>` |
| `text()` | Any thread: what the file held when it was opened (or was created with), then the text of the last write that committed |
| `replace(text)` | Blocking, at most 5 s, so from a dedicated loop or a library's thread, never a strand (asserted in debug builds), the main loop (a `std::logic_error`, so the node fails: **a hook uses `replaceLater`**) or `process`. Its outcome is a `StoreWritten`: done, or a `StoreWriteError` of kind `refused` or `unconfirmed` (below) |
| `replaceLater(text, loop, done)` | The same without waiting, from any thread, a hook's included; `done(outcome)` runs on `loop`, one of the node's own, with the exact outcome (never `unconfirmed`), or never once that loop closed |

- **Name and place.** A store's file is `<type>-<node>.<suffix>` in the graph file folder
  (`--config-dir`): its suffix is 1 to 16 of `[a-z0-9-]`, unique in the spec. A spec gives its
  members in order, `.stores` before `.loops`, and may leave out either.
- **Open.** Every declared store, taken by `configure` or not, is an item of the configuration's
  readiness list at step `opens`, before its loops ([engine.md](engine.md#readiness-deadlines)): one
  job on the I/O thread reads the file (no symlink anywhere on the path, at most `maxBytes`) and
  narrows it to the mode on the same descriptor, **before** its text is judged (a file refused for
  its text may still hold a secret, and a file renamed over the name meanwhile is never the one
  judged while another is narrowed), then judges it by `distrust`; a missing file is created with `initial()` at exactly
  the mode. So a store that fails starts no loop. *Why the framework opens it:* opened by `configure` it would be
  I/O on the main loop, and opened by a loop's state it would be read before it is trusted. It fails the node `start-failed: <file>: <why>`
  (`distrust`'s reason, or the disk's: `rtpsend-porch.ssrc: malformed: not eight hex digits`), the file left as it
  was: a distrusted or unreadable file is never replaced by a new one. An open past 5 s fails it
  `start-failed: <file>: not opened within 5 s`; one not yet open is `waitingFor` `store`, by its
  file.
- **Reading.** The node is configured only once every store is trusted, and staged loop work runs
  only then, so a loop's handler, `start()` and a sink consumer's `begin` read it freely. Read or
  written before its open completed (in `configure`) is a `std::logic_error`: the node fails.
- **Writing.** Every write is one job on the I/O thread, in order, each against the text the one
  before committed: the file narrowed first (a mode widened since is never kept), then the new
  text swapped in (a staging file renamed over it) only if the file still holds `text()`. On a
  filesystem that refuses `renameat2`'s flags (an NFS volume) that check is unguarded, as the graph
  file's is ([graph-file.md](graph-file.md#file-safety)): the file is compared and then renamed
  over, and a write or delete landing in between is lost. A
  `refused` write did not commit and the file is as it was; its detail names the file:
  `<file>: changed by something else` (someone else's text stands), `<file>: larger than <n>
  bytes`, `<file>: not written: not begun within 5 s` (it never runs), or the disk's. An
  `unconfirmed` one was under way on the I/O thread when `replace`'s 5 s passed: it may still land,
  so it is **never** "not written"; compare `text()`, which shows it once it landed, or write with
  `replaceLater`, whose outcome is exact. A failed write fails nothing: telling it (a note) is the
  type's. *Why a blocking write at all:* a library's persistence callback answers at once on its own
  thread (sendspin-cpp's `save_blob` returns a `bool`), so `replace` waits there for the I/O thread.
- **Its life.** A stop and a start keep it; a restart, a change of settings or a failure opens it
  again in the next configuration. It is usable until teardown step 4 and freed at step 5. An open
  or a write still on the I/O thread when its configuration ended tells nothing, and what it held
  is released on the I/O thread.
- **Boot.** Before any node exists, every file in the folder that is one of a declared store's
  (`<type>-*.<suffix>`, whatever its node, so one no longer in the graph too) and each one's
  staging file a crash left is narrowed to its store's mode; what cannot be is a `log` record at
  `warn` from the type.
- **Faults.** A bug of the stores' adapter (a throw from the disk's part, on the I/O thread) fails
  the node `lost`, `internal error in StoreAdapter::<call>: <what>`, said first in an
  `ear.internal-error` record ([architecture.md](architecture.md#faults-by-owner)).

`sendspin`'s key file is a store: `store::file<"key">` with mode 0600, at most 64 KiB, created as an
empty key record and distrusted unless it is one ([node-types.md](node-types.md#the-identity-file)).
Its worker writes it with the blocking `replace` from its dedicated loop and the library's threads,
and reads an `unconfirmed` outcome by comparing `text()` with what it wrote.

## Recordings

A recording is a file beneath the recordings folder (`--recordings-dir`) that one configuration
writes, through its sink's consumer (`ear/core/recording.hpp`). `file` is its user.

```cpp
Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>& s) {
	const Recording& recording = cx.recording(RecordingRequest{s.get<pathRow>()});
	cx.attach(writer, SinkShape{.frames = ...}, std::make_unique<WavWriter>(recording, ...));
	...
}
```

| On a `Recording&` | What |
|---|---|
| `path()` | The path as asked, relative to the recordings folder |
| `descriptor()` | Any thread, once opened: the file's descriptor, the framework's (never close it: libsndfile takes it with `sf_open_fd(fd, mode, &info, SF_FALSE)`). Read before its open completed (in `configure`) is a `std::logic_error`: the node fails |

- **The path rule.** A path is relative to the recordings folder, with no `..` component: one home,
  `recordingPathRefused` (`ear/core/recording.hpp`), which `cx.recording` enforces whatever the type checked. A path
  reaches a type from its settings, so a refused one is the node's failure, not the type's bug: `start-failed: cannot
  open ../take.wav: must be relative to the recordings folder, without ".."`, at configure's return, nothing claimed or
  opened. A type whose setting is a path checks it at parse with the same function, so the edit is refused as
  `invalid-settings` before any node starts (`file`'s `path: must be relative to the recordings folder, without
  ".."`).
- **Claimed first.** Its path is a [claim](#claims), `recording:<path>` with the path's `.` and empty components
  removed (`./take//1.wav` is `recording:take/1.wav`). A symlink inside the folder is not followed, so two spellings
  that reach one file through one are two claims and the second open truncates the first one's file. Telling them
  apart would need the file's identity (`st_dev`, `st_ino`), which only an open can read: either after a truncating
  open, too late, or by an open in two phases (open, compare among the open recordings on the I/O thread, then
  truncate) that would refuse where a claim waits (a removal and an addition in one edit) and owe nothing to a leaked
  holder's late close. The recordings folder is ear's, written only by its `file` nodes, so such a symlink is the
  operator's own; ear leaves it to them. A path another node's configuration holds is refused before anything is opened, so
  the other node's file is never truncated: `start-failed: cannot open take1.wav: held by node a`; one held by a
  configuration that is closing (a removal and an addition on one path in one edit) waits for its last step. One path
  asked for twice in one configuration, however spelled, is the type's bug: `start-failed: configure threw:
  recording:take1.wav claimed twice`.
- **Opened off the main loop.** Once granted, it is an item of the readiness list at step `opens`, after the stores
  ([engine.md](engine.md#readiness-deadlines)): one job on the I/O thread creates or truncates it, beneath the folder
  only (`openat2` with `RESOLVE_BENEATH`: no `..`, no symlink out, no subfolder made). A refusal fails the node
  `start-failed: cannot open <path>: <why>` (the folder's reason); an open past 5 s, `start-failed: cannot open <path>:
  not opened within 5 s`; one not yet open is `waitingFor` `recording`, by its path. A sink's consumer begins only at
  step `companions`, after it, so `begin()` reads an open descriptor and writes its header before the node is
  configured. A host with no recordings folder fails the node at configure's return, `start-failed: cannot open
  <path>: no recordings folder`.
- **Its life.** A stop and a start keep it open; a restart, a change of settings or a failure opens it again (and so
  truncates it) in the next configuration. It is freed at teardown step 5, after the sinks that write it, the instance
  and the stores, and closed there on the I/O thread, before its claim is released; one path's close and its next
  open are jobs on that one thread in order, so the next configuration's truncation comes after the close. An open
  still on the I/O thread when its configuration ended tells nothing, and its file is closed on the I/O thread. A
  leaked configuration keeps its recordings and their claims until it closes late (its sink may still write the
  file); then each one's close is posted to the I/O thread before its claims are released, so a node its claims
  refused, started again then, opens the path after the close.
- **Faults.** A bug of the recordings' adapter (its `std::logic_error`, or no file made) fails the node `lost`,
  `internal error in RecordingAdapter::open: <what>`, said first in an `ear.internal-error` record whose `where` is
  `the I/O job open recording <path>` ([architecture.md](architecture.md#faults-by-owner)); any other throw (no
  descriptor, no memory) is a refusal, as the folder's reason is.

### Recordings in a change

`cx.recording(old, RecordingRequest{path})` in a change replaces `old`, a recording the
configuration holds, with a new file, typically with a sink whose consumer writes it:

```cpp
Changed configure(ChangeOf<spec>& cx, const Checked& old, const Checked& now) {
	const Recording& next = cx.recording(*recording_, RecordingRequest{now.get<pathRow>()});
	cx.attach(writer, SinkShape{.frames = ...}, std::make_unique<WavWriter>(next, ...));
	return cx.applied();
}
```

- **Claimed and opened beside the old one**, by the path rule above: its claim is judged with the
  change's ([claims in a change](#claims-in-a-change)), then it is opened on the I/O thread before
  any companion of the change (so a replacement sink's `begin()` reads its descriptor), and the
  commit point waits for the open. A path the rule refuses, or one the folder cannot open, falls
  the change back (`resource-refused`, `cannot open <path>: <why>`), and the restart then fails as
  creation would. `old`'s own path, or a path another recording of the configuration holds, is a
  broken rule (`recording:<path> claimed twice`).
- **The old one is closed** once the commit point completed and every sink the configuration
  replaced has finished, so a consumer may write it until its sink finished; its close is posted
  to the I/O thread before its claim is released, so a next open of its path comes after the close.
  Its `Recording&` stays valid, closed (`descriptor()` refuses), until the configuration is freed.
- **A change that ends uncommitted** closes its replacement recording and releases its claim; the
  old one stays.

## The media folder

The media folder (`--media-dir`) is where ear reads audio files from; `player` is its user (`ear/core/media.hpp`).
Unlike a [recording](#recordings) it is read-only and ear-wide: no claim, no readiness item, nothing opened for the
type before it is configured. A type asks for it in `configure` and gives it to a dedicated loop's state, which lists
and opens files as it plays.

```cpp
Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>& s) {
	auto state = cx.state(decoder, DecoderParts{.media = cx.media(), ...});
	...
}
```

| On a `MediaFolder&` | What |
|---|---|
| `list(path)` | A file: itself (`folder` false). A folder: the regular files directly in it, each as `path/name`, in no order (`folder` true) |
| `open(path)` | A file's descriptor, opened for blocking reads, the caller's to close; a folder is refused `it is a folder` |

- **The path rule.** One home, `mediaPathRefused` (`ear/core/media.hpp`): relative, non-empty, no `..` component. A
  type whose setting is a path checks it at parse with it, so a bad path is `invalid-settings`.
- **Beneath only.** Both calls resolve the path beneath the folder's descriptor, held from boot (`openat2` with
  `RESOLVE_BENEATH | RESOLVE_NO_MAGICLINKS`): `..` and any symlink that leads out are refused `it leads outside the
  folder`, and so is an absolute symlink, even one that points back inside (the kernel's rule for `RESOLVE_BENEATH`);
  a relative symlink inside is followed. A FIFO, device or socket is refused `not a regular file or a folder`, opened
  without waiting for a writer.
- **Blocking.** Both calls read the disk, so they are made on a dedicated loop, never the main loop or the realtime
  thread.
- **Beside the recordings folder.** The media folder may be the recordings folder or hold it, so recordings can be
  played back; it is kept apart from the graph file folder, the web root and the runtime folder
  ([architecture.md](architecture.md#running-it)).
- **In tests.** `TypeHarness` and `NodeHarness` hold an in-memory media folder: `presetMedia(path, bytes)` puts a file
  in it (a folder is any path a file is beneath), `failMediaOpen(path, why)` makes an open fail, and
  `{.noMediaFolder = true}` builds a host with none.

## Claims

A claim is something ear-wide that one configuration at a time may hold: a listening TCP port (one the type names, or
one the framework picks for it), a UDP port, a store's file, and a [recording](#recordings)'s path
(`ear/core/claims.hpp`). Each is
keyed by its kind and value (`tcp:8928`, `udp:5004`, `store:sendspin-kitchen.key`,
`recording:take1.wav`), and a key has one holder across every type.

```cpp
Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>& s) {
	cx.claim(claim::TcpListen(s.get<portRow>())); // a port the type's own thread will listen on
	...
}
```

- **Where claims come from.** A type claims only the ports its own threads bind: `cx.claim(claim::TcpListen(p))` or
  `cx.claim(claim::Udp(p))`, each taking a row's checked number (outside 1 to 65535 is the type's bug, a
  `std::logic_error`), or `GrantedPort p = cx.claim(claim::AnyTcp{})` for a port nobody types (below). The framework
  claims the rest: every store the spec declares (its file), every recording
  (its path), and what each engine companion holds by its shape (`claimsOf`, beside `moduleRunDelay` in `companions.hpp`): an RTP receiver its UDP
  port, a sound card and a pipe receiver nothing. So no shape's field is named outside its shape's rule.
- **Judged first.** Every claim of a configuration is an item of its readiness list at step `claims`, before any
  store is opened, loop started or companion made ([engine.md](engine.md#readiness-deadlines)). Against the key's
  holder:

  | Holder | Outcome | The node fails `start-failed:` |
  |---|---|---|
  | none | granted; a port then probed (below) | the kernel's reason: `cannot bind UDP port 5004: Address already in use` |
  | a configuration that is not going (a node configuring, running or stopped) | refused at once | `cannot bind UDP port 5004: held by node fpp`; `cannot open take1.wav: held by node rec` |
  | a configuration that is going (its teardown began: a restart's, a failure's, a removal's or a rename's old one) | waits, said once by `ear.claim-wait` and `waitingFor` `claim`; granted at that configuration's step 5 | after 15 s: `... held by node fpp, which did not let go within 15 s` |
  | a configuration leaked at the close deadline: a port | abandoned to the claimant, probed afresh | the kernel's reason, owed to the leaked configuration (below) |
  | a configuration leaked at the close deadline: a store or recording | refused, owed to the leaked configuration | `<file>: held by node porch's earlier configuration, which did not close; it starts when that closes` |
  | a configuration leaked on an overdue barrier (the data loop wedged), which never closes: a port | abandoned, probed afresh, owed to nobody | the kernel's reason |
  | the same: a store or recording | refused, owed to nobody | `<file>: held by node porch's earlier configuration, which the wedged data loop keeps; it starts once ear restarts` |

  *Why before any open:* a store's open reads, narrows or creates the very file a leaked configuration may still
  hold. *Why a registry and a probe:* a port is ear-wide whatever type asks for it, and the probe alone would lose
  `held by node <n>` and refuse a removal and an addition of one port in one edit, which the registry lets wait.

  A disabled node holds nothing (it has no configuration). A node never waits on its own old configuration, whose
  step 5 comes before its next configure; two nodes whose restarts swap ports both run. A port claimed twice in one
  configuration (by `cx.claim` twice, or by `cx.claim` and an engine companion's shape) is the type's bug: the call
  throws `std::logic_error`, and the node fails `start-failed: configure threw: udp:5004 claimed twice` even when the
  type catches it. The framework's own store claims are held once each; a recording's path asked for twice is
  refused likewise ([recordings](#recordings)).
- **The probe.** Once the registry grants a port, it is bound once by a non-blocking socket on the main loop and
  closed, as its holder will bind it. A UDP port on every address with neither `SO_REUSEADDR` nor `SO_REUSEPORT`, so
  a holder that set it (PipeWire's RTP receiver, [engine.md](engine.md#rtp-receivers)) still refuses; a UDP port on a
  multicast group (an RTP receiver's, which a `Claim` carries beside the port, never in its key) at `<group>:<port>`
  with `SO_REUSEADDR`, as the receiver binds it, so another program sharing the port that way (a monitor listening to
  the group) passes and one holding it alone refuses; a TCP port with `SO_REUSEADDR`, as a listener binds,
  so a `TIME_WAIT` passes. The probe runs behind the turn's flush, so an engine companion a teardown has just queued
  for destruction (a restarted `rtp` node's own receiver) has let go of the port first. A program taking the port just
  after the probe is not caught. A host with no probe (a test's) judges ports between its nodes only.
- **A port the framework picks** (`claim::AnyTcp`): for a port a [program](#programs) binds, found by mDNS, which no
  operator types. `cx.claim(claim::AnyTcp{})` records the claim and returns its `GrantedPort` (its index among the
  configuration's claims, in asking order), which a program's arguments or files name as `part::Port{p}`. At step
  `claims`, in order with the others, the framework picks the port: through the probe, the kernel's free one
  (`PortProbe::freeTcp`: a socket bound to port 0 with `SO_REUSEADDR`, read back and closed), asked up to 8 times
  until it offers one no claim in ear holds; with no probe (a test's host), the lowest from 49152 up that no claim
  holds, so a test's grants are known. Picked, it is held exactly as a `TcpListen` of that port (`tcp:<port>`, every
  rule above unchanged) and not probed again, since `freeTcp` was its probe. It never waits. Refused, the node fails
  `start-failed: cannot find a free TCP port: <why>`, the probe's error or `every port the kernel offered is held by a
  node` after 8 tries.
- **Held, then released.** A stop and a start keep every claim. Teardown step 1 marks them going; step 5 releases them
  last, and whoever waited is judged again in arrival order (the first granted, the next refused by it); a waiter
  torn down before its grant leaves the queue at once.
- **A leaked configuration** ([architecture.md](architecture.md#teardown-by-dependency)) abandons its ports, whose
  holder it can no longer vouch for, and keeps its stores and recordings, whose files its threads may still write. It
  lists every node its claims refuse (a store kept, or a fresh probe of an abandoned port that failed). When it closes
  late its claims are released, `ear.close-late` adds `; its claims are released`, and each node it refused is
  started again, once, as `node.restart` would, if that refusal is still what the node rests failed on.
- **Not claimed:** an mDNS name (`sendspin`'s carries its key file's client id, so two nodes cannot share one), a
  multicast group apart from its port (two `rtp` nodes on one port are refused even for two groups, until a multicast
  test exists), and a sound card's device (until a card renamed in one plan is shown on the hardware to open its device
  before the old node closed it).

`sendspin` claims its listening port with `cx.claim(claim::TcpListen(port))`, and a dialling node claims nothing.

### Claims in a change

The [change version](#the-change-version) claims a port it will bind with `cx.claim(claim::TcpListen(p))` or
`cx.claim(claim::Udp(p))`, and gives up one the configuration holds with `cx.unclaim(...)`. So a node moving from 8928
to 8929 holds both for a moment, and another node can take 8928 only once the first runs on 8929.

- **Judged when the change version returns**, before anything else the change acquires (a replacement companion's own
  claims are judged with them, and nothing is broken or made until every one is granted). A port the configuration
  already holds is its own: granted, never probed (the probe would fail against the node itself). Any other is judged
  and probed as at the first readiness step: held by a configuration that runs, it is refused and the change falls
  back (`resource-refused`, [architecture.md](architecture.md#changes-in-place)), whose restart claims it afresh;
  held by one that is closing, it waits (`ear.claim-wait`), against the change's deadline, not its own 15 s, and past
  that deadline the restart's `configure` waits afresh (so a port held by a closing node can cost a
  change its deadline and then the restart's own 15 s, about 25 s, before the node fails).
- **The registry decides at once and the change hears it in a later turn**, so the changes of one edit are judged
  together: two nodes that swap ports in one edit (`a` from 8928 to 8929, `b` the other way) each find the other's
  port held by a configuration that runs, both fall back, and each restart's claim then finds the other's old
  configuration going and waits for it, so both run on their new ports, after a restart each.
- **Released at the commit point, last**: what the configuration no longer asks (each key `cx.unclaim` named, unless
  the change claimed it again, and the ports of a replaced companion its replacement does not ask) is released after
  everything else the commit does, so a node waiting for one is granted it then.
- **A change that ends uncommitted** (superseded, stopped, fallen back) releases what it was granted and drops its
  waits; a port a replacement already made asks stays the configuration's, as that replacement does.
- **The rules:** a key claimed twice in one change, a claim of a store's or a recording's key, and an `unclaim` of a
  port the configuration does not hold are broken rules (the node fails `lost`). Claiming a key and unclaiming it in
  one change keeps it (`sendspin` renaming on the same port does both).

## Programs

A program is a process a configuration runs beside its node (`ear/core/program.hpp`): the framework starts it last,
once everything it may name exists, writes its standard output and error into the node's log, reads its report feed
for the type's loop, takes its end as the node's failure, and tears it down with the configuration. It knows no
program's protocol: the type composes its command line and files from parts the framework resolves.

```cpp
constexpr ProgramPath player{"/usr/local/bin/player"}; // a constant: nothing read at run time names it

Configured configure(CreateOf<spec>& cx, const CheckedOf<spec>& s) {
	const part::Fifo fifo =
		cx.attach(fromPlayer, PipeReceiverShape{PipeFormat::s16le, SampleRate::fixed<44100>()});
	const GrantedPort port = cx.claim(claim::AnyTcp{});
	cx.program(ProgramShape{.executable = player,
	                        .args = {"-c", {part::File{"config"}}, {part::Text{"--port="}, part::Port{port}}},
	                        .files = {ProgramFile{"config", {part::Text{"pipe = \""}, fifo,
	                                                         part::Text{"\";\nreports = \""}, part::Feed{},
	                                                         part::Text{"\";\n"}}}}},
	           sessions, &Sessions::onReport);
	return cx.applied(passThrough(bankPair(fromPlayer, out)), cx.state(sessions));
}
```

- **What a type writes.** `ProgramPath` is the executable, an absolute path of plain components (`[A-Za-z0-9._+-]`),
  checked at compile time by its `consteval` constructor, so no setting or peer's text can name what ear executes;
  its last component is the program's name (its log lines' source and its failures' subject; the program's own
  `argv[0]` is the full path, as `setpriv` executes the path). An
  argument (`ProgramArg`) is a string, one part, or a braced list of parts joined into one argument; a runtime file
  (`ProgramFile`) is a name and its parts. The parts: `part::Text` as given (an argument is never read by a shell, so
  nothing needs escaping in one; escaping text into a file's syntax is the type's), `part::Port{p}` the granted
  port's number, the `part::Fifo` that attaching the bank's pipe receiver returned its FIFO's path, `part::Feed{}` the report feed's path, and
  `part::File{name}` a runtime file's path. Its environment is `PATH` alone, its working folder ear's runtime folder,
  its standard input `/dev/null`. It runs under `setpriv --pdeathsig KILL --nnp`: it dies with ear, and with
  `no_new_privs` set it gains no privilege by executing a setuid file (a program that needs one cannot be run as a
  node's program). It runs with ear's user and can reach what ear can (the graph file folder, the recordings); no
  further confinement is applied.
- **What it needs** (`ProgramShape::needs`): POSIX shared-memory objects another process keeps (`shm_open(3)`), each
  a `SharedMemoryName`: `/` then 1 to 62 of `[A-Za-z0-9._-]`, never `/.` or `/..` (`SharedMemoryName::parse`
  refuses anything else). On Linux each is the file `/dev/shm/<name without its />`, and the adapter watches
  `/dev/shm` with inotify from before the program's files are written until it is reaped. A program is ready only
  once it started and every name it needs exists; a name it needs that it saw and that goes while it runs (and was
  not stopped) makes ear end it (`SIGTERM`, `SIGKILL` 3 s later), and its node then fails `<name> was ended: shared
  memory <removed>, which it needs, was removed` (`ProgramExit::removed`). A program that needs nothing is ready
  with its start.
- **Broken rules at the call**, each a `std::logic_error`, so the node fails `start-failed: configure threw: <text>`:
  `no programs in this host`; `no runtime folder in this host`; `a second program: one per configuration`;
  `program <name>: bad file name <n>` (not 1 to 32 of `[a-z0-9.-]`, or `feed`, or a duplicate); `program <name>:
  more than 8 files`; `program <name>: more than 4 needs`; `program <name> needs <text> twice`; `program <name> names
  its feed but has none`; `program <name> names no file <n>`; and `program
  <name> names a port this configuration was not granted` (a `GrantedPort` that is not an AnyTcp claim of this
  configuration). A program cannot name the FIFO of a bank with no pipe receiver: only attaching the receiver makes
  the part. One kept from another configuration fails the node at an applied configure's return,
  `start-failed: configure gave program <name> the FIFO of bank <bank>, which has no pipe receiver`.
- **Started last.** The program is one readiness item, waitingFor kind `program` named by the program, at step
  `programs`: after every engine companion and every sink's consumer is ready ([engine.md](engine.md#readiness-deadlines)).
  Then every part is resolved to text: a port to its number in decimal, a FIFO to its pipe receiver's path, the feed
  and each file to the configuration's runtime paths (`runtimePath(folder, node, configuration, what)`:
  `<folder>/<node>.<configuration>.<what>`, `what` being `feed` or the file's name, so no two configurations, a
  leaked one and its successor among them, share a path). The adapter (ear_runtime's) writes the files (mode 0600),
  makes the feed and holds it open for reading, then spawns the process. Its being ready (started, and every name
  it needs there) makes the item ready; one not ready within 5 s of its asking fails the node `start-failed:
  <name> did not start within 5 s`, or with needs `start-failed: <name> did not start, or find <n1>[, <n2>...],
  within 5 s` (`programOverdueDetail`); one that cannot start fails it `start-failed: cannot start <name>: <why>`,
  the kernel's words (a watch on `/dev/shm` the kernel refuses is `cannot watch /dev/shm: <why>`). One that ends
  after it started and before it was ready fails it `start-failed` with its end's words.
- **What it tells**, each crossing through the configuration's own channel, so nothing reaches a newer configuration:
  each line of its standard output (level `info`, topic `stdout`) or error (`warn`, `stderr`) is a log entry with its
  name as source and the node set ([output-records.md](output-records.md#log)), dropped once the configuration ended;
  each chunk of its report feed (at most 4096 bytes) is posted to the named loop's state, in order, staged until the
  node is configured as every post is, and dropped from teardown step 1, when the loops refuse outside work.
- **Nothing of its process group outlives it.** When the program itself is reaped, whatever is left of its process
  group is sent `SIGKILL` first (a helper it forked, one that ignored the stop's `SIGTERM`, or any once it ended on
  its own), so no straggler holds its port or its FIFO once its claims are released. A program that must leave a
  process behind cannot be a node's program. A process that leaves the group (`setsid`) is beyond this: ear only
  reaps it once it ends.
- **Its end.** A program that ends while no teardown is under way fails the node with its words (`programExitDetail`):
  `<name> exited with status <n>` or `<name> was killed by signal <n> (SIG<abbrev>)`, then `: <its last line on
  standard error>` when it has one, or, when ear ended it for a removed name, the removal's words above;
  `start-failed` before the node first rested running or stopped, `lost` after (so `lost` while stopped too). A
  stop and a start keep it running.
- **Torn down with the configuration** ([architecture.md](architecture.md#teardown-by-dependency)): at step 1, right
  after the loops close to outside work, it is told to stop (`SIGTERM` to its process group, `SIGKILL` 3 s later
  unless it was reaped, and to what is left of the group at its reaping either way); step 3 waits for its reaping
  beside the sinks' drain, under the close deadline, and its end then is no failure; at step 5 it is freed after the instance and before the claims are released, so a port it held
  is released only once it was reaped. A program still unreaped at the close deadline counts open in
  `ear.close-overdue` and the configuration is leaked; its reaping is one of the closes the leaked configuration's
  late close waits for. A program that could not start has nothing to wait for.

## Latency

A type declares only **its own** latency: how long its code holds audio between an input bank and
an output bank. The framework carries everything else, a companion's included
(an RTP receiver's buffer, a source's ring, as latency beyond its bank):
a pass-through's pair forwards what lies beyond it, each block tells its linked ports, and the code
reads the latency downstream of its outputs in `GraphCycle`
([engine.md](engine.md#latency-per-bank-pair)).

`cx.declareLatency(from, to, delay)` makes `from` to `to` a path the block carries, whether the code
is a pass-through (which must copy that pair) or the type's own, with `delay` on it both ways, once
per path (a mixer declares each of its inputs' paths into one output): what lies beyond `to` plus the
delay is what `from` tells upstream (so a source on `from` tells its clock enough playback latency), and what
lies beyond `from` plus the delay is what `to` tells downstream (so a sink on `to` stamps its chunks
early enough). The framework works the configuration's plan out at configure's return; one that
does not fit the node's ports fails it `start-failed` with `configure gave a latency plan that does
not fit: <why>`.

**A code that declares no path is a latency barrier.** A code of the type's own carries only the paths
its configuration declares, so a transform that declares none tells neither way: a sink behind it
stamps its chunks as if nothing lay upstream, and a source before it is told no playback latency.
So a type whose code passes audio from an input bank to an output bank declares that path, with
`Latency{0, 0}` when it holds no audio (`gain`: [node-types.md](node-types.md#gain)). A change
version that declares nothing keeps the configuration's paths; one that declares any replaces them
from the commit point, so it declares every path again.

## Rules the framework enforces

**At compile time**, each with its reason as the error (the cases are
`src/core/tests/compile_fail/settings_table_bad.cpp` and `type_spec_bad.cpp`): a bad row, a settings
row without its [change mark](#change-marks) or with two, a restart with no reason, a mark on a call's
argument, a key twice, a table not named for its folder, a spec or row in an unnamed namespace, a bank the spec
lacks or a misspelt one in `Io`, `ports()` or a context, a write into an input, a backwards
pass-through or one of no pair, a bad or doubled bank name, a `process` that may throw, a class that is final or has
no `ports` or `configure`, a member of the wrong signature (`configure`, `start`, `stop`, `check`,
`prepare`, `release`, the change version), a private or overloaded one, a call `CreateOf` does not offer, an answer that lacks a loop's state, gives one twice, copies one or is given anything else in a state's place, an answer made through the erased layer (`Configured::erased`, `ErasedInstance::applied`), a `LoopState` or a pass-through's pairs made by hand, a code given as a pointer or written against another type's spec, a sink given no consumer, a sink consumed by a loop the spec lacks, by a member of another state or of a loop declared without one, or by a member or a state that is no `SinkConsumer`, a sound card, RTP receiver, pipe receiver, sink or source on the wrong
bank (its reach or its direction), a shape that is no companion's given to `attach`, a `part::Fifo` made by hand, a program's executable that is not an absolute path of plain
components, a program's feed into a loop the spec lacks or one declared without a state, a loop's name that is not 1 to 8 of `[a-z0-9-]` or names two loops, a state given to a loop
declared without one, a loop the spec lacks (in a context, a post or the harness), a post of a
function of another loop's state, a store whose rule has no `maxBytes`, more than 1 MiB or a mode
beyond `0777`, a store's suffix that is not 1 to 16 of `[a-z0-9-]` or names two stores, a store
the spec lacks (in a context or the harness), the spec's members out of order (`.stores` after
`.loops`), and the harness given a bank the spec lacks.

**At run time**, a rule the type breaks fails the node `start-failed` with the rule's text, even
when the type catches the throw; none takes ear down:

| Broken | The node's detail |
|---|---|
| A pass-through the ports refuse | `configure gave a pass-through: <why>` |
| A sink given a null consumer | `configure threw: sink <bank> given no consumer`; no sink is made |
| An answer given a state, or a pass-through, that was moved from | `configure threw: applied given a state of loop <name> that was moved from`; `configure threw: applied given a pass-through that was moved from` |
| Latency declared twice for one path (`declareLatency(from, to, ...)`) | `configure threw: latency declared twice for the path <from> to <to>` |
| Latency declared on a path the pass-through does not copy | `configure declared latency on <from> to <to>, a path its pass-through does not copy` |
| A latency plan that does not fit the ports (only a framework bug makes one: each declaration is checked at its call) | `configure gave a latency plan that does not fit: <why>` |
| A second companion of one name in a configuration: two sinks or two sources on one bank, two engine companions of one kind ([engine companions](#engine-companions)) | `configure threw: a second resource named <node>.<name> in one configuration` |
| A second companion, of another kind, on an inside bank | `configure threw: a second companion on bank <bank>` |
| A source whose ring holds no frames, or more than `maxSourceFrames` | `configure threw: a source on bank <bank> holds no frames`; `... holds more than 16777216 frames` |
| A port claimed twice in one configuration, or a recording path asked for twice | `configure threw: <key> claimed twice` (`udp:5004`, `recording:<path>`; [claims](#claims), [recordings](#recordings)) |
| A recording path that cannot be opened | `cannot open <path>: <why>`, at its readiness step ([recordings](#recordings)) |
| Loops declared on a host with no loops adapter | `no loops in this host` (`configure threw: no loops in this host` at a loop call) |
| A loop that cannot start | `cannot start loop <name>: <why>` |
| A loop's handler throws | `loop <name>'s handler threw: <what>` (`start-failed`, or `lost` once rested; once the teardown began, a `log` record) |
| Stores declared on a host with no stores adapter | `no stores in this host` (`configure threw: no stores in this host` at `cx.store`) |
| A store read or written before its open completed (in `configure`) | `configure threw: store <file> was read before it was opened` (`... was written ...`) |
| A store's blocking `replace` on the main loop (a hook) | `<hook> threw: store <file>: replace waits, so never on the main loop: a hook uses replaceLater` |
| A store that cannot be opened, or whose text its `distrust` refuses | `<file>: <why>` ([stores](#stores)) |
| A program's shape that breaks a rule at the call | `configure threw: <rule>` ([programs](#programs)) |
| A program naming a FIFO that is not this configuration's (a `part::Fifo` kept from another; attaching a pipe receiver is the only way to one) | `configure gave program <name> the FIFO of bank <bank>, which has no pipe receiver` |
| A program that ends while no teardown is under way | `<name> exited with status <n>[: <line>]`, `<name> was killed by signal <n> (SIG<abbrev>)[: <line>]` (`start-failed`, or `lost` once rested) |
| A `CreateOf` call after `configure` returned | `<call> outside configure` (`attach` for any companion) |
| `Configured::failed("")` | `configure answered failed with no detail` |
| `configure` throws | `configure threw: <what>` |
| `start()` throws | `start threw: <what>` (then `start-failed`, or `lost` once rested) |
| `stop()` throws during a stop | `stop threw: <what>`; during another teardown it is a `log` record |
| The code's `prepare` throws | `prepare threw: <what>` (`start-failed`, or `lost` once rested); that code is never run again, nor released |
| A sink's consumer throws | `the sink <bank>'s consumer threw in <begin\|consume>: <what>` (`start-failed`, or `lost` once rested); in `finish()`, during a restart's, disable's or removal's fade, a second fault during a stop, or once the teardown began, a `log` record |
| A type's code throws at parse (a text row's parse function, `check`, `ports`) | the edit is refused, `invalid-settings` with `<type> threw: <what>`, as any invalid setting is |

**One catch.** Every call the framework makes into a type's code goes through one catch: the hooks
and the code's `prepare` on the main loop (each named in the main loop's
activity while it runs, so a stall inside one is placed), a sink's consumer on
that one's own thread, a loop's handlers on its thread, and the type's code run at parse. So nothing a type throws reaches PipeWire's
callbacks ([architecture.md](architecture.md#the-callback-boundary)); a rule broken while one runs
fails it first, even when the type caught the throw. A type's own `std::logic_error` is its bug like
any other throw. A bug of ear's own adapter inside a context call (a sink adapter's
`std::logic_error` inside `sink`) is not the type's: the node fails `lost`,
`internal error in <adapter call>: <what>`, said first in an `ear.internal-error` record, whether
or not the type caught it; an adapter's refusal (no thread, no eventfd) stays the node's
`start-failed` ([architecture.md](architecture.md#faults-by-owner)). An applied answer that does not hold a code and exactly its loops' states is ear's bug too
(`internal error in ErasedInstance::configure: <what>`): `cx.applied` holds a type's class to that at compile time, and the erased
answer is `ErasedInstance`'s alone to make, so only an instance
made by hand, as the framework's own tests make them, can give one (the instance interface answers
as a type does, so no check, text or test stays for a rule no type can break). What a type can still get wrong there, a state or a pass-through it moved from, `cx.applied` throws inside `configure`, so the node fails with it as the type's. A throw the node cannot take as its failure (a restart, disable or removal under
way, or a stop's fault already held) is an `ear` `log` record instead, so none goes unrecorded. A
code's `release` and `process`, and every destructor, are `noexcept`: a throw there is
`std::terminate`.

**Timing.** Each hook is timed; one that runs past 20 ms on the main loop is `ear.hook-slow` (once
per node and hook). Hooks never block: they acquire, construct and post.

## Testing a type

### Its own tests

Its tests include `<type>_spec.hpp` (`ear_node_type()` puts the folder on their include path) and
run the type through `ear::testing::TypeHarness<spec, Class>` (`ear/testing/type_harness.hpp`): a
real `NodeHost` over in-memory fakes, with no PipeWire. The test's thread stands in for the main
loop and the realtime thread both; each call returns with its transition applied as far as the
fakes allow. Banks are named by the spec's handles.

| Call | What |
|---|---|
| `TypeHarness h({.format = {48000, 256}, .node = "x"})` | Options: format, node name, `noRecordingsFolder` (a host with none: every recording refused), `autoComplete` (off: each fade-out and barrier waits for the test, or a fade-out for a cycle that ends it at zero, and a drive cancels a fade-out still waiting, as the real block does), `holdSinks` (each sink's consumer begins only at `h.ready(bank)`, not at configure's return), and `sinkRingFrames` (each sink's ring in frames instead of the size the type asked for, rounded up to a power of two as the engine's is: cycles that do not divide it make the sink split chunks at its end); for loops `holdLoops`, `refuseLoops` and `allowSourcesLeft`, for stores and recordings `holdIo` (below), and for programs `holdPrograms` and `runtimeFolder` (below) |
| `h.parse(settings)` | The type's parse: nothing, or the refusal's text |
| `h.add()`, `h.add({.disabled = true})` | Adds the node and configures it |
| `h.blockReady()` | The block becomes ready: the code drives, the node runs |
| `h.ready(bank)`, `h.lose(bank, detail)` | The companion on `bank` becomes ready (an engine companion told ready; a sink held by `holdSinks` begins its consumer; a sink that began or a source is ready already), or an engine companion is lost (a sink or a source is never lost by the framework: `std::logic_error`) |
| `h->advance(ms)` | The fake clock moves on: the framework's bounds and each companion's readiness deadline fire on it |
| `h.process(frames)` | One cycle, by the real block's own rules (`ear/core/block_rules.hpp`, `ear/core/cycle_facts.hpp`): its facts stated by `CycleAccount` ([below](#lost-cycles)), a discontinuity where they say (the first cycle, each drive's first, and where the calls below made one); each source played into its bank's input buffers first (by the same `SourceRing::play`, with its clock if it has one, its `SourceTick` carrying the playback latency its bank tells), outputs NaN-filled (a reshape's new ports, outside the code's view until the swap that brings its code, are the real block's: each output written zeros every cycle, each input never read, [engine.md](engine.md#reshapes)), the fade applied (in over 5 ms from each drive; a fade-out ramps down from the gain it has); each sink's chunk stamped with the capture latency its bank tells: what the real block works out by the same model, `workOut`, with no peer on any port ([engine.md](engine.md#latency-per-bank-pair)), and handed to its consumer at once through the same `SinkRing` |
| `h->loseCycles(n, Lost::cut)`, `h->loseCycles(n, Lost::notScheduled)`, `h->changeDriver(id)`, `h->reposition(frames)` | Before the next `process()`: `n` graph cycles start without the block (its position and time move on by that cycle's frames; past 2^32 - 1 before one `process()`, `std::logic_error`), each cut short or each run whole without it (paused); the block runs on another driver from then on; its position moves with no cycle missed and no time gone ([below](#lost-cycles)) |
| `h->facts()`, `h->cuts()` | The last cycle's `CycleFacts`, and the cut record the block's account reads |
| `h.feed(bank, interleaved)`, `h.lastPlayed(bank)`, `h.shortfall(bank)` | A source's writer, never waiting (it takes what fits and returns the frames taken); what the last `process()` did with its ring (the `SourcePlayed` its clock was told, all zero before the first); its shortfall |
| `h.input(bank, i)`, `h.output(bank, i)` | A port's buffer |
| `h.stop()`, `h.start()`, `h.restart()`, `h.change(settings)`, `h.disable()`, `h.enable()`, `h.remove()`, `h->stopAll()` | The operations; `stopAll()` is ear's stop, run to the end (what the harness's destructor does). `h.change` answers the plan's outcome by `changeOf`, `retune` among them, and retunes a change's live keys as `NodeHost` does |
| `h.live<row>(value)`, `h.live<family>(member, value)`, `h->liveValues()`, `h->liveReloads()` | A [live row](#live-rows)'s slot moved as a gesture moves it: the type's `check` with the node's live values and this move in place (`NodeConfig::checkLive`), then the node's live values and its configuration's slots at once (`NodeHost::setLive`), the next block taking it; a value outside the row's range, or one the check refuses, is a `std::logic_error` and moves nothing. The node's live values as slot bits; how many blocks the newest configuration's code loaded its slots in (a steady block loads none) |
| `h.trigger<trigger>()`, `h.invoke<call>(args)`, `h->invoke(name, args)` | The [actions](#actions): a trigger, answered at once (an `ActionReply`); a call, its handler run by `runLoops()` before it returns (an `ActionAnswer`: `answered()`, `reply()`); by name, unchecked and without running the loops, so a test can hold a call queued (behind a restart, past its deadline) |
| `h.phase()`, `h.health()`, `h.gone()`, `h.droppedFrames()`, `h.companionList()` | What the node shows; its companion list as a client will see it ([engine.md](engine.md#companions-in-a-nodes-list)), read now |
| `h->unwritten()`, `h->notes()`, `h->logs()`, `h->diagnostics()`, `h->latencyPlan()`, `h->ports()` | Through `->`, the underlying `NodeHarness`; `notes()` as the main loop heard them (after the [note rate](#the-node-handle)), `logs()` every log entry attributed to the node |
| `h.companion(bank)` | What was made on a bank (an engine companion's bank as `NodeHost` named it): its `kind` (`CompanionKind`: a card's by its bank's direction), `name`, `shape`, `made`, `ready`, `destroyed`, a pipe receiver's `fifo`, and a sink's `chunks` as its consumer got them, one per call (a chunk split at the ring's end is two) |
| `h.recordingRequests()`, `h.recordingBytes(path)`, `h.presetRecording(path, bytes)`, `h.failRecordingOpen(path, why)`, `h.pipeRecording(path)`, `h.openRecordings()`, `h->breakRecordings(what)` | The [recordings](#recordings): every one asked for; each an in-memory file by path (`./a.wav` is `a.wav`) with a real, seekable descriptor (a `memfd`), so libsndfile writes it as a file; what it holds now (nothing: never made), or before the node opens (and truncates) it; every open refused with `why` (`cannot open <path>: <why>`), or given a pipe's write end (made, but no WAV can be written to it); how many descriptors are open now; every open throwing, an adapter's bug. Each open and close is a job on the harness's I/O executor (`open recording <path>`, `close recording <path>`, `release recording <path>` for a dropped open's file, in `ioJobs()`), held by `holdIo` as a store's are |
| `h.runLoops()`, `h->advance(ms)`, `h.armed(loop)`, `h.readable(fd)`, `h.loopsReady()`, `h->loops()` | The loops ([loops](#loops)), on the test's thread with their kind kept: `runLoops()` runs what was posted and each watch rung (a source's clock wake rung by `process()`, a descriptor marked `readable(fd)`) until all are idle, never a timer; `advance` fires their timers in time order with the framework's (an `every` once per period passed: a handler takes no time); `armed(loop)` counts the sources armed on it whose handles live. Loops start when the framework asks (with `holdLoops`, at `loopsReady()`; with `refuseLoops = "<why>"`, never); a teardown turns each loop until it finished and closed; a source a state left armed fails the call that tore it down unless `allowSourcesLeft` (then only `ear.loop-source-left` in `diagnostics()`). `loops()` lists each loop made: its name, kind, and whether it closed to others, finished and closed |
| `h.presetStore(store, text, mode)`, `h.storeText(store)`, `h.storeMode(store)`, `h.failStoreOpen(store, why)`, `h.failNextWrite(store, why)`, `h.runIo()`, `h->ioJobs()`, `h->storeCalls()`, `h->breakStores(what)` | The [stores](#stores), by the spec's handle, on an in-memory disk under the framework's own store rules: a file put there before the node opens it, what it holds and its mode now, every open's read refused or the next write refused with `<file>: <why>`. Each open and write is a job on the harness's I/O executor, run as each call settles (with the option `holdIo`, only at `runIo()`); a blocking `replace` runs its job inside the call. `ioJobs()` names every job run (`open store <file>`, `write store <file>`, and `release store <file>` for a dropped open's handle), `storeCalls()` every disk call in order (`readNarrowed`, `read`, `narrow`, `replace`), `breakStores(what)` makes every disk call throw, an adapter's bug, and `overdueNextWrite(ran)` makes the next `replace`'s wait give up, after its job ran (`unconfirmed`, and it landed) or before it began (`refused`) |
| `h.programs()`, `h.programStarted(i)`, `h.programRefused(i, why)`, `h.feedProgram(i, bytes)`, `h.programSays(i, level, line)`, `h.programExited(i, exit)` | The [programs](#programs), on a fake adapter: every launch in order over every configuration (`ProgramFake`: the `ProgramLaunch` NodeHost resolved, and whether it was told started, stopped, ended and its `RunningProgram` destroyed). Each is told started at its launch, and a stopped one exited at once (killed by `SIGTERM`), unless `holdPrograms`, when the test tells each; the test's calls feed its report feed, write a line on its standard output (`info`) or error (`warn`), refuse it or end it. Every runtime path begins with `runtimeFolder` (`/ear-runtime`; empty: none, and pipe receivers and programs are refused). The harness has no probe, so `claim::AnyTcp` grants 49152, 49153 and so on |
| `h.status<field>()`, `h.status()`, `h.statusRecord()`, `h.events()`, `h.drain()`, `h.realtimeRings()`, `h->reported()` | Its [status and events](#report), from its loops and [from its code](#reporting-from-the-code): a field's value and the whole view after the last drain; standard output's status records in order (`SeenStatus`: `field`, `from`, `to`, `heldBack`, and each `reset`); its events past the node's pace (`SeenEvent`: `code`, `severity`, `args`, `msg`, and `at`, its writer's stamp, or its cycle's start when raised from `process`); the tick now; how often the code rang the realtime bell (a `process()` whose code wrote rings it, at most once until the next drain; NodeHost hears it at once, and `process()` settles). Log codes' lines are among `h->logs()`, each with its code as `topic`. Each call settles with the tick run (with the option `holdStatus`, only at `drain()` and as `advance` reaches its timer). `reported()` is what the wire would hear, in order with the node's phases: `changed <field>=<value> ...`, `reset ...`, `event <code>: <msg>`, `node <phase>`; `clearReported()` empties it and the two lists |
| `h->internalErrors()` | Every adapter bug told about the node (the `ear.internal-error` record's callback, node, where and what), in order |

The harness does not see a class's `start()` and `stop()`; their pairing is tested in
`node_host_test.cpp`.

### Lost cycles

Each cycle the block runs states what happened since its last: `CycleFacts`
(`ear/core/cycle_facts.hpp`), worked out by one pure rule, `CycleAccount`, from the driver's tick
(its id, the graph cycle's number, the position, the frames and the raw start) and a `CutRecord`
of which graph cycles the driver cut short. A code reads them in `GraphCycle::facts`; the engine
numbers its cycles and records its cuts from the internal clock's own events
([engine.md](engine.md#graphcycle)).

| Fact | Meaning |
|---|---|
| `graphCycle` | The graph cycle it ran in, counted from 1; 0 off the clock that numbers them |
| `missed`, `missedCut` | Graph cycles started on the same driver since the block last ran one, and how many of them the driver cut short; `confirmed()` when every one was |
| `lastCut` | The cycle the block last ran was cut short after it, so nodes after it may not have heard it: `false` on the block's first cycle, none where nothing can answer (no record, the last cycle unnumbered, or the one undecided case below) |
| `jumpFrames`, `lostRawNs` | The position against where the last cycle ended (exact for any jump under 2^63 frames), and the raw time from that end to this start, on the same driver (0 otherwise) |
| `causes` | Why it is a discontinuity, a set: `start` (the block's first), `drive` (a new code's first), `driverChange`, `catchUp` (missed cycles, all cut, the position moved forward by exactly that many of this cycle's frames), `absent` (as `catchUp`, but some not cut: the block was not scheduled), `oversized` (after a cycle too large for the block), `reposition` (any other move: back, or not whole cycles, or cycles missed with no move). `whole()` is none, `discontinuity()` any |

Off the numbered clock the missed cycles come from the position alone (a forward jump of whole
cycles of this one's frames) and none is confirmed, so there a loss is always `absent` and a
reposition by whole cycles reads as that many missed. ear forces one quantum
([engine.md](engine.md#the-quantum-guard)), so a loss's cycles have this cycle's frames; were the
quantum to change across one, the rule fails toward `reposition`, never toward an excused
`catchUp`. The cuts are counted for any span, with no reach: a record keeps two running counts
(`cutsSoFar`, every cut once, and `newestWhole`, the newest cycle that ran whole), and the account
takes their difference since the last cycle's entry, so a stall of any length is `catchUp` with
every cycle counted. Only its ring of `cutRecordCycles` (2^16) slots, which answers which cycle
was cut (`cut(cycle)`), has a reach, and it is asked only when some missed cycle was not cut:
past its reach, with some but not all of the cuts since the last cycle, whether that cycle was one
of them stays undecided (`lastCut` none, `missedCut` one fewer than it may be). The facts are the
one home of what was lost: a source's clock reads them in its tick and a sink's stamp carries them from `GraphCycle`
([engine.md](engine.md#graphcycle)), and no consumer works a loss out from `position`.

The harness's fake block runs `CycleAccount` over its own `HarnessCuts`
(`ear/testing/harness_cuts.hpp`), the engine's own record (`CutRing`), told as the engine's driver
tells: a cycle starts, then may be marked cut. It keeps `CutRecord`'s contract for readers on other threads (the header says how), so
a test may read it while cycles run. `loseCycles`, `changeDriver` and `reposition` make the facts
a type must survive (`catchUp` and a pure `reposition` on the harness's own, numbered clock only;
after `changeDriver`, as above), and
`facts()` is what the last `process()` stated (its code's `GraphCycle::facts`), so a type's tests
can lose a cycle and check what its code does with the facts the engine would hand it. The rows every runner of the rule
must agree on are `test/support/cycle_table.hpp`'s ([testing.md](testing.md#what-each-test-program-proves)).

The facts also feed ear's diagnostics counters ([engine.md](engine.md#counters)), which a type
never writes: the framework counts them. In the harness `counts()` is the node's, as `NodeHost`
gives them, counted by the fake block as the real block counts: `loseCycles(n, Lost::notScheduled)`
moves `missedCycles` by n, `reposition` and `changeDriver` move `repositions` and `driverChanges`,
and a code whose `process()` takes longer than its cycle (timed on the real clock) moves
`overruns`. `Lost::cut` moves no node's counter, only the graph's: `graphCounts()` counts the
harness's own record, its cycles, cut cycles and stalls.

### What every type must also pass

- **Valid settings.** Add an entry to `validSettings` in `test/nodes/all_types.hpp`: one or more
  settings objects that together give every key the type declares. The all-type tests (which list
  no type: they take them from `allNodeTypes()`) fail naming the type without it. They run every
  type through the harness: added, configured, running once every engine companion is ready, every
  output sample written, then stopped, started, restarted, disabled, enabled and removed. The
  harness runs no loop's work and fires no timer unless a test asks (`runLoops`, `advance`), so a
  type whose loops start a network library (`sendspin`) is run with no network. A family's key is
  given by any of its members (`trimDb.1`).
- **Live rows.** Every type with a [live row](#live-rows) is swept through the harness
  (`test/nodes/live_rows_test.cpp`), from its valid settings: each live row (a family's first
  member and its last active one) moved to its minimum and its maximum is a retune that leaves the
  ports, the node's phase and its code as they were (no health told, no swap), every output sample
  written; each ramped row ramps from its default to its maximum with every output sample written,
  in blocks that end inside the ramp; and each decimal row whose minimum is silence (`minIsSilence`)
  gives exact zeros on every output at its minimum (a family with every member there), whatever
  the other live rows hold (every one at its minimum, at its maximum, or as the valid settings
  give it), parsed there and moved there live. A sweep that finds no live row in any type fails, so the guard never checks nothing.
- **Refusals.** Add a test case to `test/nodes/settings_refusals_test.cpp` giving each refusal's
  exact text and which of several problems is told first.
- **The schema.** The same valid settings hold the type's schema to the type
  (`test/nodes/node_types_test.cpp`): each row is changed alone to its range's ends and middle, its
  offered values, the value every other valid object gives it, and absence; a change that changes
  the public ports needs `.shapesPorts()` on the row, and a marked row must change them once. The
  routable banks are the ones `ports()` makes, the text hints hold, and every optional row without a
  default has `defaultFrom` or `help` ([above](#settings-one-table-of-typed-rows)).

### Removing a type

Delete its folder and its entry in `validSettings`, its cases in
`settings_refusals_test.cpp` (a case left there fails naming the type) and its name in
`test/nodes/node_types_test.cpp`.

## Worked example: `tone`

The built-in `tone` type ([node-types.md](node-types.md#tone)), its files as they are: the same sine on every channel
at `freqHz` and `levelDb`, both [live](#live-rows) with 20 ms ramps (the frequency's on its logarithm, its `log`
taper), and `channels`, which changes the ports, a [reshape in place](architecture.md#reshapes). What it shows:

- **Live rows read through `io.param`**, never the settings, so a change of either is a retune with no hook called
  and no new code; `process` reads them per frame only while one ramps.
- **The change version** answers a change of `channels` (its one row that is not live) with a new code on the same
  state, so a reshape never stops it.
- **State in the instance** ([state across a change and a start](#state-across-a-change-and-a-start)): the phase is
  one block of a `ChannelStates` that every code views, so the sine plays on sample for sample across a swap and a
  start begins at phase 0.
- **A setting the type cannot honour is clamped, never refused.** Parse cannot judge a frequency against the graph
  rate, which it does not know, and failing at configure would fail a file that a faster rate plays: a frequency at
  or above half the rate plays just below it, and the status field `clamped` the code writes says so
  ([reporting from the code](#reporting-from-the-code)).
- **Rates through `FrameClock`**, never the rate's number by hand.
- **Its tests read the audio**, frame for frame against a model of the documented sine, through `TypeHarness`
  ([testing a type](#testing-a-type)).

The page and the folder cannot drift: `ear_doc_example_extract` takes each file from a level-3 heading naming its path
under `src/nodes/tone/` and the one fenced block under it, and fails unless each equals its file byte for byte and
every file of the folder is shown. Keep that shape when you change the type, and change the page with it.

### `src/nodes/tone/CMakeLists.txt`

```cmake
# ear_node_tone: the "tone" node type, the same sine on every output channel, its frequency and level live, its channel
# count a reshape in place (docs/node-types.md#tone).
ear_node_type(SOURCES tone.cpp TESTS tests/tone_test.cpp)
# ear_dsp: its dB to factor conversion, the highest frequency a type plays and the phase the instance keeps across a
# change and a start, in tone_spec.hpp.
target_link_libraries(ear_node_tone PUBLIC ear_dsp)
```

### `src/nodes/tone/include/ear/nodes/tone.hpp`

```cpp
#pragma once
#include <memory>
#include "ear/core/node_type.hpp"
namespace ear::nodes {
/// "tone": outputs out.1..out.N, the same sine on each; settings {freqHz?, levelDb?, channels?}, `freqHz` and `levelDb`
/// live, `channels` a reshape in place; status `clamped` (docs/node-types.md#tone).
std::unique_ptr<const NodeType> makeToneNodeType();
} // namespace ear::nodes
```

### `src/nodes/tone/tone_spec.hpp`

```cpp
// The "tone" node type's spec and class (docs/node-types.md#tone; docs/writing-a-node-type.md#the-class): the same sine
// on every output channel, its frequency and level live, its channel count a reshape in place. Private to the type,
// shared by tone.cpp and its tests, which run it through ear::testing::TypeHarness<spec, Tone> by the same handles. In
// the type's own named namespace, never an unnamed one (type_spec.hpp says why).
#pragma once
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <span>
#include <utility>

#include "ear/core/latency.hpp"
#include "ear/core/lifecycle.hpp"
#include "ear/dsp/channel_states.hpp"
#include "ear/dsp/level.hpp"
#include "ear/dsp/svf.hpp"

namespace ear::nodes::tone {

// A log taper ramps on the logarithm, so a change of frequency glides by equal musical steps
// (docs/writing-a-node-type.md#live-rows).
inline constexpr auto freqRow =
	setting::defaulted("freqHz", setting::decimal(10.0, 24000.0, "Hz", {.decimals = 0, .taper = setting::Taper::log}),
                       1000.0)
		.live(setting::ramp(20))
		.help("the sine's frequency, a change gliding over 20 ms; at or above half the graph rate it plays just below "
              "it");
inline constexpr auto levelRow =
	setting::defaulted(
		"levelDb",
		setting::decimal(-90.0, 0.0, "dB", {.decimals = 1, .taper = setting::Taper::db, .minIsSilence = true}), -20.0)
		.live(setting::ramp(20))
		.help("the sine's peak in dB of full scale; -90 is silence");
inline constexpr auto channelsRow =
	setting::defaulted("channels", setting::number(1, 64, "channels"), 1u).shapesPorts().inPlace();

inline constexpr auto out = bank::output<"out">;

inline constexpr auto clamped =
	status::flag<"clamped">(writer::rt).help("the frequency is at or above half the graph rate: it plays below it");

inline constexpr TypeSpec spec{.settings = SettingsTable<freqRow, levelRow, channelsRow>{"tone"},
                               .banks = Banks<out>{},
                               .status = StatusTable<clamped>{}};
using Checked = CheckedOf<spec>;

/// Where the sine is, in cycles from 0 up to 1: one block, every channel's, kept by the instance and viewed by each
/// code, so a code a reshape swaps in carries the sine on sample for sample
/// (docs/writing-a-node-type.md#state-across-a-change-and-a-start). A start brings it to 0.
struct Phase {
	double cycles = 0.0;
	void reset() noexcept { cycles = 0.0; }
};

/// The most a frame moves the sine: just below half the graph rate, where it still has a frequency, as a filter's is
/// (docs/writing-a-node-type.md#filters).
inline double stepOf(const FrameClock& clock, double hertz) noexcept {
	return std::min(clock.cyclesPerFrame(hertz), dsp::maxCycles);
}

/// The frequency plays above dsp::maxCycles of the rate: it plays just below half the rate instead.
inline bool clampedAt(const FrameClock& clock, double hertz) noexcept {
	return clock.cyclesPerFrame(hertz) > dsp::maxCycles;
}

/// levelDb's minimum is silence (its row's minIsSilence): exact zeros, never 10^(-90/20).
inline float levelToFactor(float db) noexcept { return dsp::dbToFactorOrSilence(db, -90.0F); }

/// Runs on the realtime thread: reads no clock, allocates nothing, writes every output sample.
class ToneCode {
public:
	ToneCode(dsp::ChannelStates<Phase>::View phase, FrameClock clock) noexcept
		: phase_(std::move(phase)), clock_(clock) {}

	void prepare(const AudioFormat&) noexcept { phase_.prepare(); }
	void release() noexcept { phase_.release(); }

	void process(Io<spec> io, const GraphCycle&) noexcept {
		const Smoothed freq = io.param<freqRow>();
		const Smoothed level = io.param<levelRow>();
		// From the row's target, never its ramped frames, so it changes only when a value set crosses the bound.
		io.set<clamped>(clampedAt(clock_, freq.target()));
		const auto outs = io[out];
		const std::span<float> first = outs[0];
		double& at = phase_[0].cycles;
		const bool steady = freq.steady() && level.steady();
		const double steadyStep = stepOf(clock_, freq.value());
		const float steadyFactor = levelToFactor(level.value());
		for (std::uint32_t i = 0; i < io.frames(); ++i) {
			const float factor = steady ? steadyFactor : levelToFactor(level[i]);
			first[i] = factor * static_cast<float>(std::sin(2.0 * std::numbers::pi * at));
			at += steady ? steadyStep : stepOf(clock_, freq[i]);
			if (at >= 1.0) at -= 1.0;
		}
		for (std::size_t c = 1; c < outs.size(); ++c) std::ranges::copy(first, outs[c].begin());
	}

private:
	dsp::ChannelStates<Phase>::View phase_;
	FrameClock clock_;
};

struct Tone {
	/// One block, what every channel shares: the sine's phase.
	dsp::ChannelStates<Phase> phase;

	static Members<spec> ports(const Checked& s) { return {out(members(s.get<channelsRow>()))}; }

	/// It has no input, so it declares no latency path (docs/writing-a-node-type.md#latency).
	Configured configure(CreateOf<spec>& cx, const Checked&) {
		return cx.applied(ToneCode(phase.create(1, [](std::size_t) { return Phase{}; }), FrameClock(cx.format().rate)));
	}
	/// Called only for a change of channels, its one row that is not live: a code for the new ports on the same phase,
	/// so the sine carries on across the swap and an added channel plays it from its first sample in step with the
	/// others. The live rows' slots stay with the configuration, so a glide in flight goes on.
	Changed configure(ChangeOf<spec>& cx, const Checked&, const Checked&) {
		return cx.applied(
			ToneCode(phase.change(1, 1, [](std::size_t) { return Phase{}; }), FrameClock(cx.format().rate)));
	}
};

} // namespace ear::nodes::tone
```

### `src/nodes/tone/tone.cpp`

```cpp
// The "tone" node type: the same sine on every output channel (docs/node-types.md#tone, ear/nodes/tone.hpp; written
// against its spec, tone_spec.hpp, docs/writing-a-node-type.md#the-spec).
#include <memory>

#include "ear/nodes/tone.hpp"
#include "tone_spec.hpp"

namespace ear::nodes {

std::unique_ptr<const NodeType> makeToneNodeType() { return makeNodeType<tone::spec, tone::Tone>(); }

} // namespace ear::nodes
```

### `src/nodes/tone/tests/tone_test.cpp`

```cpp
// The "tone" node type through its type harness, by the handles its spec declares (tone_spec.hpp;
// docs/writing-a-node-type.md#testing-a-type: its class, run over a real NodeHost). Every claim is read from the audio
// its code writes, frame for frame against a model of the sine docs/node-types.md#tone says it plays, its glides with
// no click as a bounded step from one frame to the next. What holds for every type together is test/nodes/'s.
#include <algorithm>
#include <cmath>
#include <cstddef>
#include <cstdint>
#include <numbers>
#include <vector>

#include "catch2/catch.hpp"
#include "ear/nodes/tone.hpp"
#include "ear/testing/type_harness.hpp"
#include "tone_spec.hpp"

namespace {
namespace tone = ear::nodes::tone;
using Harness = ear::testing::TypeHarness<tone::spec, tone::Tone>;
using ear::NodeSettings;
using Frames = std::vector<std::vector<float>>;

constexpr double pi = std::numbers::pi;
constexpr ear::AudioFormat format{.rate = ear::SampleRate::fixed<48000>(), .maxBlock = 256};
/// 20 ms at 48 kHz: a glide of either row.
constexpr std::uint32_t glide = 960;
/// The frames a running node has played before a test reads it: two blocks of 256, past the start's 5 ms fade-in.
constexpr std::uint32_t settled = 512;

/// A running node with `settings`, past the start's fade-in.
void running(Harness& h, const NodeSettings& settings) {
	REQUIRE_FALSE(h.parse(settings));
	h.add();
	h.blockReady();
	if (h.phase() != "running") h->completeBarrier(); // autoComplete off: the start's drive
	REQUIRE(h.phase() == "running");
	h.process(256);
	h.process(256);
	REQUIRE(h.lastFadeGain(tone::out) == 1.0F);
}

/// Every output channel's next `total` frames, in blocks of `block`.
Frames play(Harness& h, std::uint32_t total, std::uint32_t block = 120) {
	Frames frames(h->ports().outputs().size());
	for (std::uint32_t done = 0; done < total; done += block) {
		const std::uint32_t size = std::min(block, total - done);
		h.process(size);
		for (std::size_t c = 0; c < frames.size(); ++c) {
			const auto part = h.output(tone::out, c);
			frames[c].insert(frames[c].end(), part.begin(), part.begin() + size);
		}
	}
	return frames;
}

/// The sine as docs/node-types.md#tone says it plays: its phase from 0 at the start, moved each frame by that frame's
/// frequency over the rate (at most 0.499 cycles), each frame its level's factor times the sine of its phase.
class Model {
public:
	explicit Model(double rate) : rate_(rate) {}
	float next(float hertz, float levelDb) {
		const float sample = tone::levelToFactor(levelDb) * static_cast<float>(std::sin(2.0 * pi * cycles_));
		cycles_ += std::min(static_cast<double>(hertz) / rate_, 0.499);
		if (cycles_ >= 1.0) cycles_ -= 1.0;
		return sample;
	}
	/// `frames` steady frames.
	std::vector<float> steady(std::uint32_t frames, float hertz, float levelDb) {
		std::vector<float> out(frames);
		for (float& y : out) y = next(hertz, levelDb);
		return out;
	}

private:
	double rate_;
	double cycles_ = 0.0;
};

/// Frame k of a 20 ms ramp from `from` to `to` (docs/writing-a-node-type.md#live-rows): on the logarithm for a log
/// taper, else in the row's unit, computed in double and given as float.
float ramped(double from, double to, std::uint32_t k, bool log) {
	const double t = std::min(1.0, static_cast<double>(k + 1) / glide);
	if (log) return static_cast<float>(std::exp(std::log(from) + (std::log(to) - std::log(from)) * t));
	return static_cast<float>(from + (to - from) * t);
}

/// Frames `got` equal `want` within `margin`, frame by frame.
void requireEqual(const std::vector<float>& got, const std::vector<float>& want, float margin = 1e-6F) {
	REQUIRE(got.size() == want.size());
	for (std::size_t i = 0; i < got.size(); ++i) {
		INFO("frame " << i);
		REQUIRE(std::abs(got[i] - want[i]) <= margin);
	}
}

/// The largest step from one frame to the next.
float largestStep(const std::vector<float>& frames) {
	float largest = 0.0F;
	for (std::size_t i = 1; i < frames.size(); ++i) largest = std::max(largest, std::abs(frames[i] - frames[i - 1]));
	return largest;
}

/// The largest magnitude of any frame.
float largestMagnitude(const std::vector<float>& frames) {
	float largest = 0.0F;
	for (const float y : frames) largest = std::max(largest, std::abs(y));
	return largest;
}

/// The most a sine of peak `amplitude` at `hz` steps in a frame at 48 kHz.
double sineStep(double hz, double amplitude) { return 2.0 * std::sin(pi * hz / 48000.0) * amplitude; }

bool told(Harness& h, ear::NodePhase phase) {
	return std::ranges::any_of(h->healths(), [&](const ear::NodeHealth& one) { return one.phase == phase; });
}

bool clampedNow(const Harness& h) { return std::get<bool>(h.status<tone::clamped>()); }

std::size_t clampedChanges(const Harness& h) {
	return static_cast<std::size_t>(std::ranges::count_if(
		h.statusRecord(), [](const ear::testing::SeenStatus& seen) { return seen.field == "clamped" && !seen.reset; }));
}

} // namespace

TEST_CASE("Tone declares out.1 to out.N by channels, one by default, no inputs and no latency path", "[tone]") {
	CHECK(ear::nodes::makeToneNodeType()->name() == "tone");
	Harness h;
	REQUIRE_FALSE(h.parse(NodeSettings::object())); // {} would be JSON null, which tone refuses
	CHECK(h->ports().inputs().empty());
	CHECK(h->ports().outputs() == std::vector<ear::PortName>{"out.1"});
	REQUIRE_FALSE(h.parse({{"channels", 64}}));
	CHECK(h->ports().outputs().size() == 64);

	const auto type = ear::nodes::makeToneNodeType();
	CHECK(type->changeOf("freqHz") == ear::setting::Change::live);
	CHECK(type->changeOf("levelDb") == ear::setting::Change::live);
	CHECK(type->changeOf("channels") == ear::setting::Change::inPlace);

	Harness node({.format = format});
	running(node, NodeSettings::object());
	CHECK(node->latencyPlan().pairs.empty());
}

TEST_CASE("Tone plays a sine at freqHz and levelDb from phase 0, the same on every channel", "[tone]") {
	for (const double hz : {10.0, 440.0, 1000.0, 15000.0, 23900.0}) {
		for (const double db : {-20.0, -6.0, 0.0}) {
			INFO(hz << " Hz at " << db << " dB");
			Harness h({.format = format});
			running(h, {{"freqHz", hz}, {"levelDb", db}, {"channels", 2}});
			Model model(48000.0);
			model.steady(settled, static_cast<float>(hz), static_cast<float>(db));
			const Frames frames = play(h, 4800);
			CHECK(h.unwritten() == 0);
			requireEqual(frames[0], model.steady(4800, static_cast<float>(hz), static_cast<float>(db)));
			CHECK(frames[1] == frames[0]);
			// Its peak is the level: a sine of 10^(db/20), never above it.
			const float peak = largestMagnitude(frames[0]);
			CHECK(peak <= static_cast<float>(std::pow(10.0, db / 20.0)) * (1.0F + 1e-6F));
			if (hz <= 1000.0) CHECK(peak >= static_cast<float>(std::pow(10.0, db / 20.0)) * 0.999F);
		}
	}
	// At 44.1 kHz too: the step is the frequency over that rate.
	Harness h({.format = {.rate = ear::SampleRate::fixed<44100>(), .maxBlock = 256}});
	running(h, NodeSettings::object());
	Model model(44100.0);
	model.steady(settled, 1000.0F, -20.0F);
	requireEqual(play(h, 4410)[0], model.steady(4410, 1000.0F, -20.0F));
}

TEST_CASE("Tone at levelDb -90 is exact zeros, and a level ramped down to it is exact zeros once it lands", "[tone]") {
	Harness silent({.format = format});
	running(silent, {{"levelDb", -90.0}});
	const Frames zeros = play(silent, 4800);
	CHECK(std::ranges::all_of(zeros[0], [](float y) { return y == 0.0F; }));

	Harness h({.format = format});
	running(h, NodeSettings::object());
	h.live<tone::levelRow>(-90.0);
	const std::vector<float> down = play(h, glide + 4800)[0];
	CHECK(std::ranges::any_of(down.begin(), down.begin() + glide - 1, [](float y) { return y != 0.0F; }));
	CHECK(std::ranges::all_of(down.begin() + glide - 1, down.end(), [](float y) { return y == 0.0F; }));
}

TEST_CASE("A change of freqHz glides on its logarithm over 20 ms with no jump of the phase", "[tone]") {
	Harness h({.format = format});
	running(h, {{"levelDb", -6.0}});
	Model model(48000.0);
	model.steady(settled, 1000.0F, -6.0F);
	requireEqual(play(h, 480)[0], model.steady(480, 1000.0F, -6.0F));

	h.live<tone::freqRow>(4000.0);
	const std::vector<float> up = play(h, glide + 960)[0];
	std::vector<float> want;
	Model linear = model; // the same sine glided in Hz rather than on the logarithm, to tell the two apart
	float apart = 0.0F;
	for (std::uint32_t k = 0; k < glide + 960; ++k) {
		want.push_back(model.next(ramped(1000.0, 4000.0, k, true), -6.0F));
		apart = std::max(apart, std::abs(want.back() - linear.next(ramped(1000.0, 4000.0, k, false), -6.0F)));
	}
	requireEqual(up, want);
	CHECK(apart > 0.1F); // the frames above tell a glide on the logarithm from one in Hz
	// No click: no step larger than the fastest sine's own.
	CHECK(largestStep(up) <= sineStep(4000.0, 0.5012) * 1.0001);
	// Halfway in time it is halfway in pitch: at frame 479 the step is that of 2 kHz.
	CHECK(std::abs(ramped(1000.0, 4000.0, glide / 2 - 1, true) - 2000.0F) <= 0.01F);

	// A change mid-glide restarts from where the frequency is, with a whole 20 ms.
	h.live<tone::freqRow>(250.0);
	const std::vector<float> partway = play(h, 240)[0];
	std::vector<float> partwayWant;
	for (std::uint32_t k = 0; k < 240; ++k) partwayWant.push_back(model.next(ramped(4000.0, 250.0, k, true), -6.0F));
	requireEqual(partway, partwayWant);
	const float reached = ramped(4000.0, 250.0, 239, true);
	h.live<tone::freqRow>(8000.0);
	const std::vector<float> turned = play(h, glide + 480)[0];
	std::vector<float> turnedWant;
	for (std::uint32_t k = 0; k < glide + 480; ++k)
		turnedWant.push_back(model.next(ramped(reached, 8000.0, k, true), -6.0F));
	requireEqual(turned, turnedWant);
	CHECK(largestStep(turned) <= sineStep(8000.0, 0.5012) * 1.0001);
}

TEST_CASE("A change of levelDb ramps in dB over 20 ms, every step bounded", "[tone]") {
	Harness h({.format = format});
	running(h, {{"freqHz", 440.0}});
	Model model(48000.0);
	model.steady(settled, 440.0F, -20.0F);
	play(h, 480);
	model.steady(480, 440.0F, -20.0F);

	h.live<tone::levelRow>(0.0);
	const std::vector<float> up = play(h, glide + 480)[0];
	std::vector<float> want;
	float levelStep = 0.0F;
	for (std::uint32_t k = 0; k < glide + 480; ++k) {
		want.push_back(model.next(440.0F, ramped(-20.0, 0.0, k, false)));
		levelStep = std::max(levelStep, tone::levelToFactor(ramped(-20.0, 0.0, k, false)) -
		                                    tone::levelToFactor(ramped(-20.0, 0.0, k == 0 ? 0 : k - 1, false)));
	}
	requireEqual(up, want);
	CHECK(levelStep < 0.0025F); // 0.9 over 960 frames, steepest at the top
	CHECK(largestStep(up) <= sineStep(440.0, 1.0) + levelStep + 1e-6);
	CHECK(std::ranges::all_of(up, [](float y) { return std::abs(y) <= 1.0F; }));
}

TEST_CASE("clamped changes once as a set frequency crosses half the graph rate, never during a glide, and a clamped "
          "tone plays just below it",
          "[tone]") {
	Harness h({.format = format});
	running(h, {{"freqHz", 20000.0}});
	Model model(48000.0);
	model.steady(settled, 20000.0F, -20.0F);
	CHECK_FALSE(clampedNow(h));
	const std::size_t changes = clampedChanges(h);

	h.live<tone::freqRow>(24000.0); // half the rate: told from the change's block, once, while the glide runs on
	const std::vector<float> high = play(h, glide + 4800)[0];
	CHECK(clampedNow(h));
	CHECK(clampedChanges(h) == changes + 1);
	std::vector<float> want;
	for (std::uint32_t k = 0; k < glide + 4800; ++k)
		want.push_back(model.next(ramped(20000.0, 24000.0, k, true), -20.0F));
	requireEqual(high, want);
	// At 0.499 cycles a frame it is a sine of 23952 Hz, its level held: never silent, never above it.
	const std::vector<float> tail(high.end() - 4800, high.end());
	CHECK(largestMagnitude(tail) >= 0.099F);
	CHECK(largestMagnitude(tail) <= tone::levelToFactor(-20.0F));

	h.live<tone::freqRow>(23000.0);
	play(h, 120);
	CHECK_FALSE(clampedNow(h));
	play(h, 4800);
	CHECK(clampedChanges(h) == changes + 2);

	// At 44.1 kHz the bound is 0.499 of 44.1 kHz.
	Harness cd({.format = {.rate = ear::SampleRate::fixed<44100>(), .maxBlock = 256}});
	running(cd, {{"freqHz", 22000.0}});
	CHECK_FALSE(clampedNow(cd));
	cd.live<tone::freqRow>(22050.0);
	play(cd, 120);
	CHECK(clampedNow(cd));
}

TEST_CASE("A change of freqHz and levelDb is a retune: no hook, no restart, no swap", "[tone]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	const std::size_t healths = h->healths().size();
	CHECK(h.change({{"freqHz", 220.0}, {"levelDb", -3.0}}) == ear::NodeOutcome::retune);
	h.process();
	CHECK(h->healths().size() == healths);
	CHECK(h.swaps() == 0);
}

TEST_CASE("A reshape of channels mid-glide plays the sine on sample for sample, an added channel in step from its "
          "first frame, never stopping",
          "[tone][reshape]") {
	Harness plain({.format = format});
	Harness shaped({.format = format, .autoComplete = false});
	running(plain, NodeSettings::object());
	running(shaped, NodeSettings::object());
	REQUIRE(play(shaped, 480) == play(plain, 480));
	plain.live<tone::freqRow>(3000.0);
	shaped.live<tone::freqRow>(3000.0);
	REQUIRE(play(shaped, 240) == play(plain, 240));

	CHECK(shaped.change({{"channels", 3}, {"freqHz", 3000.0}}) == ear::NodeOutcome::reshape);
	CHECK(shaped.phase() == "reconfiguring");
	Frames reshaped = play(shaped, 120);
	shaped->completeBarrier();
	CHECK(shaped.phase() == "running");
	const Frames more = play(shaped, glide + 480);
	const Frames expected = play(plain, glide + 600);
	REQUIRE(reshaped.size() == 3);
	for (std::size_t c = 0; c < 3; ++c) {
		reshaped[c].insert(reshaped[c].end(), more[c].begin(), more[c].end());
		INFO(c);
		CHECK(reshaped[c] == expected[0]);
	}
	CHECK(shaped.swaps() == 1);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));

	CHECK(shaped.change({{"channels", 1}, {"freqHz", 3000.0}}) == ear::NodeOutcome::reshape);
	shaped->completeBarrier();
	CHECK(play(shaped, 2400)[0] == play(plain, 2400)[0]);
	CHECK_FALSE(told(shaped, ear::NodePhase::stopping));
}

TEST_CASE("A start after a stop plays from phase 0, as a new node does, with a value changed while stopped", "[tone]") {
	Harness h({.format = format});
	running(h, NodeSettings::object());
	play(h, 1000);
	h.live<tone::freqRow>(2000.0); // a glide in flight when it stops
	play(h, 240);
	REQUIRE(h.stop().has_value());
	REQUIRE(h.phase() == "stopped");
	h.live<tone::freqRow>(500.0);
	h.live<tone::levelRow>(-12.0);
	REQUIRE(h.start().has_value());
	if (h.phase() != "running") h->completeBarrier();
	REQUIRE(h.phase() == "running");

	Harness fresh({.format = format});
	REQUIRE_FALSE(fresh.parse({{"freqHz", 500.0}, {"levelDb", -12.0}}));
	fresh.add();
	fresh.blockReady();
	if (fresh.phase() != "running") fresh->completeBarrier();
	REQUIRE(fresh.phase() == "running");
	CHECK(play(h, 4800) == play(fresh, 4800));
}

TEST_CASE("Tone writes every output of 64 channels while both rows glide", "[tone]") {
	Harness h({.format = format});
	running(h, {{"channels", 64}});
	h.live<tone::freqRow>(5000.0);
	h.live<tone::levelRow>(-3.0);
	const Frames frames = play(h, 256 * 8, 256);
	CHECK(h.unwritten() == 0);
	for (const std::vector<float>& channel : frames) {
		CHECK(std::ranges::all_of(channel, [](float y) { return std::isfinite(y) && std::abs(y) <= 1.0F; }));
		CHECK(channel == frames[0]);
	}
}
```

### Outside the folder

In `test/nodes/all_types.hpp`'s `validSettings`:

```cpp
{"tone", {{{"freqHz", 440.0}, {"levelDb", -12.0}, {"channels", 2}}}},
```

Its name in `test/nodes/node_types_test.cpp`'s list and its declared kinds there, and in
`test/nodes/settings_refusals_test.cpp` its refusals, in order:

```cpp
TEST_CASE("Tone's refusals, in order", "[nodes][settings]") {
	constexpr std::string_view freqText = "freqHz: must be a number of Hz from 10 to 24000";
	CHECK(says("tone", "3") == R"(settings: must be an object with optional "freqHz", "levelDb" and "channels")");
	CHECK(says("tone", R"({"gain":1})") == "unknown key gain");
	CHECK(says("tone", with("freqHz", "9.5")) == freqText);
	CHECK(says("tone", with("levelDb", "0.1")) == "levelDb: must be a number of dB from -90 to 0");
	CHECK(says("tone", with("channels", "65")) == "channels: must be a whole number of channels, 1-64");
	CHECK(says("tone", R"({"channels":0,"freqHz":1})") == freqText); // the first in the table's order
	CHECK(says("tone", "{}") == accepted);
}
```

(an extract: the file's case tries every bound). `ear.conf` takes:

```conf
node tone beep { freqHz 1000; levelDb -20; channels 2; }
route beep:out.1 desk:play.1;
```
