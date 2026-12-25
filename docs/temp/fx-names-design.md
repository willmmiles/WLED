# Effect identity by name: design and staging

Working notes for the `fx-names` branch. It is rebuilt from upstream `main` and borrows code from `fx-management-v2`; it is not a patch of that branch.

## Goals

- Saved effect state (`/json/state`, presets) stays valid across firmware builds. If a preset is saved with usermod effect "My Cool Effect", it still loads after usermod ordinals change.
- Internal code refers to effects through `EffectRef` and the `Effects` library functions. Numeric ordinals are only for interfaces that need a number.
- The effect count is limited only by flash.

Non-goal: surviving effect renames. A rename breaks saved state that refers to the effect, and there is no alias table.

## Identity

- Every effect has a **name** and an **ordinal**.
- Names are unique and matched case-sensitively. Whitespace is an ordinary character.
- Ordinals 0-254 are core effects and stable across builds. **255 is reserved and never names an effect**: today it already means "no effect" (`addEffect()` returns it on failure, [FX.cpp:11606-11623](../../wled00/FX.cpp#L11606-L11623)), and byte-wide interfaces use it as "not a core effect". Ordinals 256 and up belong to usermod effects; they are unique within one firmware build only.
- Ordinals are not stored in `Effect`. They come from where the effect is stored:
  - core: index in the core table
  - static usermod effects (commit 10): 256 + position in the usermod `dynarray`
  - runtime effects (`Effects::addEffect()`): the next ordinals, by position in the runtime list
- The width of the ordinal type is deliberately left open; use a typedef (`ordinal_t` below). Every API that accepts a number parses the full ordinal width, as long as that doesn't break its parser.

### Ordinal rule

Used by JSON numbers, the `N` expression, and `EffectRef`'s construction from an ordinal:

- 0-254 naming a missing core effect (a gap, or a trimmed trailing slot): the next existing **core** effect; Solid if there is none. This matches today's `setMode()` ([FX_fcn.cpp:723-724](../../wled00/FX_fcn.cpp#L723-L724)) without crossing into the build-dependent usermod range.
- 255, or a usermod ordinal beyond the highest: Solid.

### Naming rule

A name must not be an effect expression: `EffectChange::fromExpression(name)` must not match (see its spec below). The rule is defined by that function, not by a separate list. Only whole-string matches are reserved: `r`, `12`, `~`, `w~-`, `~12`, `4~10r` and `1~17w~-3` are not valid names, while `~Cool`, `5~Cool`, `r2d2` and `random` are.

Names may start with `~` or with a lowercase letter; out-of-tree usermods do both. `Effects::addEffect()` enforces the rule and uniqueness. A compile-time check of core names is wanted: if `fromExpression()` can be `constexpr`, the same function drives it (see commit 5).

Previously undocumented inputs may change behaviour. For example, `"fx":"random"`, or any other string starting with `r`, was random only because the code checks `str[0] == 'r'`.

## Storage

- **Core:** the explicit `constexpr` table in FX.cpp (upstream already builds one, `createBuiltinFXTable()`, [FX.cpp:11304-11571](../../wled00/FX.cpp#L11304-L11571), as separate `data`/`fn` arrays; it becomes one array of `Effect`), padded to `MODE_COUNT` with empty slots (`data == nullptr`) and indexed by ordinal. Removing `Effect::id` saves more flash than the empty slots cost, about 900 B compared with `fx-management-v2`. Trailing empty slots can be trimmed at compile time. The table becomes `extern` (today it is file-local `static`), so `EffectRef` can name Solid in a `constexpr` initializer.
- **Runtime list:** a RAM `std::vector<const Effect*>` for `Effects::addEffect()`, as in the donor branch. It holds pointers, not `Effect` values, so growing it never invalidates an `EffectRef` (including those in transition copies of old segments). It stays, because some effects are registered conditionally (Temperature only registers when it finds a sensor).
- **Static usermod effects:** see "Static usermod effect registration" below.
- `addEffect()` no longer fills gaps in the core table; runtime effects always follow the table. This changes usermod effect ordinals (see "Release notes").

Name lookup compares in place: reject on the first character, compare the rest of the name, then require the next byte of `data` to be `@` or NUL. It does not find the `@` first. On ESP8266 every byte read from flash goes through `NON32XFER_HANDLER`, and a lookup scans all effects (~290), once per segment when a preset is applied.

## JSON API

- **Output:** written through the `EffectRef` JSON converter (see "JSON converters"), so every writer agrees. `"fx"` is always the effect **name**, in `/json/state` and in presets alike. This is a breaking change for clients that read `"fx"` as an integer. It is accepted for 17.0. The change is loud and consistent: there is no case where `"fx"` is a number for some effects and a string for others.
- **Input to `"fx"`:**
  - number ≥ 0: an ordinal, full width (the ordinal rule above). Usermod ordinals are valid for the current firmware.
  - non-empty string: an exact name lookup first. If no name matches, an effect expression. If neither matches, Solid.
  - array of names: a random effect from the set. Unknown names are skipped.
  - object `{"from":name,"to":name,"pick":"r"|"~"|"~-"}`: pick within an ordinal range. A missing end means the end of the registry.
  - **no change** (and no playlist unload, as today at [json.cpp:289-290](../../wled00/json.cpp#L289-L290)): missing key, null, negative numbers, `""`, and any other JSON type (float, bool).
- Steps, random and ranges work over existing effects, including usermod ones (see `EffectChange`), not through `getVal()` byte arithmetic followed by `setMode()` skipping gaps forward. With the gap between the last core ordinal and 256, the old arithmetic would trap `"~-"` and bias `"r"`.
- `/json/effects`, `/json/fxdata` and `fxcount` keep their current meaning (an array indexed by ordinal, gaps shown as `RSVD`). They are kept as redundant compatibility APIs.
- `/json/fxmap`: an object keyed by name, `{"<name>":{"info":"<data>","id":<ordinal>}}`, with no gaps. The UI uses it.

## Other interfaces

- **UDP sync:** byte-wide. Send uses `coreOrdinal()`: effects that are not core effects are sent as 255. Receive uses `EffectRef::fromCoreOrdinal()`: 255 means the receiver keeps its own effect. Today's receive path (`setMode(udpIn[11+ofs])`, [udp.cpp:358](../../wled00/udp.cpp#L358) and :410) must change; the deleted `uint8_t` constructor makes it fail to compile. Syncing usermod effects needs the new protocol, a separate work in progress.
- **DMX/E1.31:** byte-wide, through `fromCoreOrdinal()` ([e131.cpp:279-280](../../wled00/e131.cpp#L279-L280)), so it reaches core effects only.
- **HTTP `FX=`:** `updateVal()` passes a pointer into the whole query string ([util.cpp:155-161](../../wled00/util.cpp#L155-L161)); today `atoi()` stops at `&`. Whole-string matching needs the value cut at `&` first, or `FX=5&SX=10` selects Solid. The same path serves IR and remote `win&…` commands ([ir.cpp:606-614](../../wled00/ir.cpp#L606-L614)). Numbers parse to full width. HTTP gains ranges (today it never reaches the range branch). Names over HTTP: open question.
- **Preset fallback:** `applyPresetWithFallback(…, uint8_t effectID, …)` ([presets.cpp:137-141](../../wled00/presets.cpp#L137-L141)) IR `presetFallback()` ([ir.cpp:74](../../wled00/ir.cpp#L74)) and remote `presetWithFallback()` ([remote.cpp:124](../../wled00/remote.cpp#L124)) take an `EffectRef`. Keep the behaviour where a missing `"FX"` in custom commands falls back to a random effect (ir.cpp:600, remote.cpp:167).
- **XML reply `<fx>` (xml.cpp) and MQTT `/v`:** carry the full ordinal. They are not serialized state. Alexa, Hue and MQTT have no other effect-id code; playlists hold preset ids only.
- **pixelforge.htm:** reads `fx` as a number at lines 489, 491, 511 and 1308; these change in the same commit as the switch to names in output. Its numeric sends (`fx:53`, `fx:122`; lines 1204-1205, 1327, 1338) keep working.

## Effect references: `EffectRef`

Every place that holds a reference to an effect uses one type, `EffectRef` (name provisional): the global `effectCurrent`, `Segment::mode`, `SegmentCopy::mode` ([json.cpp:26](../../wled00/json.cpp#L26)), and parameters and members elsewhere. It wraps a `const Effect*`.

**Construction:**

- implicit from `ordinal_t` (so `int` literals and `FX_MODE_*` convert), with the ordinal rule
- `EffectRef(uint8_t) = delete`: a value that comes from a byte fails to compile, so every byte-wide path is found and audited. `DEFAULT_MODE` (`(uint8_t)0`, [FX.h:42](../../wled00/FX.h#L42)) changes to a plain constant.
- `static std::optional<EffectRef> fromCoreOrdinal(uint8_t)`: the one named path in from byte-wide interfaces; 255 gives no effect. Mirror of `coreOrdinal()`.
- from `const Effect*`: `explicit` (or private to `Effects`). An implicit pointer constructor would make every `FX_MODE_STATIC` use ambiguous: it is the literal `0` ([FX.h:143](../../wled00/FX.h#L143)), a null pointer constant, and converting it to `ordinal_t` and to a pointer rank the same. It also keeps the "never null" promise.
- default: `constexpr` Solid. `effectCurrent` ([wled.h:668](../../wled00/wled.h#L668)) must stay constant-initialized; the constructor from an ordinal must not read the runtime list during static initialization.

**Operators** (all `const` hidden friends, which also avoids GCC's reversed-candidate warnings under C++20):

- `==` and `!=` against an ordinal (both operand orders) and against another `EffectRef`. No overloads take a pointer, for the same `0` ambiguity.
- *Sketched, tentative:* `<`, `<=`, `>`, `>=` against an ordinal (both orders) and against another `EffectRef`, comparing ordinals. Kept to reduce churn for out-of-tree code; the only in-tree users are the two `wled06_usermod.ino` files, which have no `library.json` and are never built. Hazards:
  - `for (EffectRef e = 0; e < n; ++e)` never ends when `n` is beyond the highest effect, because `++` wraps. Supporting this loop is an open question.
  - The old range checks become partly dead: `if (effectCurrent >= MODE_COUNT) effectCurrent = 0;` after `+= 1` snaps forward steps into usermod effects back to 0, but `-= 1` from Solid wraps to the last effect (a usermod effect, if any), and the following `< 0` check never fires. So battery_keypad_controller-style code reaches usermod effects going backward only.
- `++`, `--`, `+=`, `-=`, and `ref + n`, `n + ref`, `ref - n`: step `n` effects over effects that exist, wrapping around. Old code that wrote `effectCurrent + 1` and relied on `setMode()` to skip gaps gets the same result.
- *Sketched, tentative:* `a - b` between two `EffectRef`s: the signed number of steps from `b` to `a`, without wrapping, so `b + (a - b) == a`. Step order is ordinal order, so `a < b` exactly when `a - b < 0`. Counting walks the gaps.

**Accessors:**

- `->` for the `Effect`, and an explicit `.ordinal()`: full width, valid within this build only
- `.coreOrdinal()`: `uint8_t`, 255 when the effect is not a core effect. Together with `fromCoreOrdinal()`, the only path for byte-wide interfaces (UDP, DMX), so the "255 means keep your own effect" rule lives in one place and byte-wide code never touches `.ordinal()`.

**Properties:**

- **Never null.** Construction from any ordinal yields an effect (the ordinal rule), and holders never check for null. Lookups that can genuinely fail (name lookup for the array form, the duplicate check in `addEffect()`) return `std::optional<EffectRef>`, so each fallback to Solid is a visible choice at the call site.
- **No implicit conversion to an integer.** Code that assigns, compares or steps keeps compiling. Code that stores an ordinal (`colNlT[0] = effectCurrent`, `uint8_t knownMode`), passes it where an integer is expected (`relativeChange()`), uses `%=`, or indexes an array with it fails to compile. Those are the uses that would silently truncate or misbehave above 255.
- **Trivially copyable:** `Segment` is copied with `memcpy` ([FX_fcn.cpp:60, 85, 104, 136](../../wled00/FX_fcn.cpp#L60)). `static_assert(std::is_trivially_copyable_v<EffectRef>)`.
- **Size:** a pointer (4 bytes) instead of a byte. In `Segment` it would push later fields by 4 bytes per segment and per transition copy (by hand count, not compiled); reorder fields to absorb it, and check with `sizeof`.
- **Classifying a pointer** (core table, static table, runtime list) compares against unrelated arrays; use `std::less<>` or `uintptr_t`, not raw `<`.

ESP8266 builds as C++17 (no rewritten comparison candidates) and ESP32 as C++20 or later (with them), so every mixed operator is written for both operand orders, and the set must compile unambiguously under both standards. Under C++20 a written candidate beats a rewritten one, so this holds, but build both platforms when changing them. `ref >= MODE_COUNT` converts `int` to `ordinal_t` (a standard conversion), which beats constructing an `EffectRef` from the `int` (a user-defined conversion), so mixed overloads are not ambiguous.

In core code, prefer saying what is meant: [overlay.cpp:99](../../wled00/overlay.cpp#L99) `segment.mode > 0` becomes `!= FX_MODE_STATIC`.

Varargs are not caught: GCC may accept the class in a printf argument list and print garbage. Check printf-style uses by hand (xml.cpp, `DEBUG_PRINTF` in udp.cpp).

### Iteration

`Effects::all()`, and the ranges used by the object input form, use an iterator type that is separate from `EffectRef`: it has an end, while `EffectRef` wraps. The iterator dereferences to an `EffectRef`. It hides the storage ranges (core table skipping empty slots, then, after commit 10, the static usermod table, then the runtime list).

### Names and metadata: `std::string_view`

`Effect` returns `std::string_view` for its parts, sliced from `data` at the `@`: `name()`, and accessors for the metadata such as `slider(i)`. These replace `extractModeName()`/`extractModeSlider()` and their copy-into-buffer APIs. Comparing a name with a JSON string compares lengths first, which handles embedded NULs in JSON strings and keeps matching exact and case-sensitive. All targets build as C++17 or later (ESP8266 `-std=gnu++17`, ESP32 IDF 5 `-std=gnu++2a`/`2b`), so `std::string_view` and `std::optional` are available everywhere.

## Effect selection: `EffectChange`

Every `"fx"`-style input (JSON `"fx"`, HTTP `FX=`, IR and remote custom commands, presets) is parsed once into an `EffectChange` (name provisional), then applied per segment:

- a small hand-written tagged struct (not `std::variant`): none, absolute (`EffectRef`), relative step (`±n`, with or without wrap), random, range (`X~Y~…`, `X~Yr`, the object form), set (the array form)
- **none** is the default-constructed state and means "no change": ArduinoJson default-constructs the target type before converting, and the "no change" JSON inputs map to it
- the set form needs storage for its names, or a reference into the JSON document with a lifetime that covers `apply()`; decide when implementing
- `EffectRef apply(EffectRef current) const`: relative forms are relative to each segment's own effect, as today; random forms draw per segment, as today
- parsing and applying are separate; `getVal()` no longer handles effects
- `EffectChange::fromExpression()` parses the expression forms and also defines the naming rule

### `EffectChange::fromExpression()` spec

`static std::optional<EffectChange> EffectChange::fromExpression(std::string_view str)`: recognizes the effect expressions accepted by `"fx"`. It is pure syntax: no lookups, no knowledge of which effects exist, no current-effect state. Name lookup runs before it; if neither matches, the input selects Solid.

Grammar (whole string must match; no whitespace, no sign other than shown, no trailing characters):

```
expr    := "r"                        random over all effects
         | step                       relative to the segment's current effect
         | num                        absolute ordinal
         | num "~" num "r"            random within [X, Y]
         | num "~" num step           step within [X, Y]
step    := ["w"] "~" ["-"] [num]
num     := digit { digit }            decimal, full ordinal width; overflow -> no match
```

Meaning, applied to `current` by `EffectChange::apply()` over **existing** effects in ordinal order:

| Form | Result |
|---|---|
| `r` | uniformly random existing effect |
| `~` / `~-` (also `w~` / `w~-`) | next / previous effect, wrapping at the ends |
| `~N` / `~-N` | N effects forward / back, stopping at the first / last effect |
| `w~N` / `w~-N` | as `~N` / `~-N`, but if already at the end in that direction, jump to the other end |
| `~0`, `~-0` | no change |
| `N` | ordinal N (the ordinal rule) |
| `X~Yr` | uniformly random existing effect with ordinal in [X, Y], **inclusive** |
| `X~Y` + step | the step, confined to [X, Y]: `~` and `~-` wrap within it; `~N` stops at its ends. If `current` is outside the range, `~` gives the first effect in it, `~-` the last |
| X > Y, or no existing effect in [X, Y] | no change |

Changes from today. JSON calls `getVal(elem["fx"], fx, 0, getModeCount())` ([json.cpp:289](../../wled00/json.cpp#L289)), so `maxv` is one past the last ordinal; HTTP calls `updateVal(…, 0, getModeCount()-1)` ([set.cpp:1211](../../wled00/set.cpp#L1211)) and never reaches the range branch. All changes are to undocumented or buggy behaviour:

- Any other string starting with `r` (`"random"`, `"r5"`) is no longer random. Not a match, so Solid. Today, in JSON, such a string longer than 3 characters takes `hw_random8(0, 255)` and lands on Solid about 13% of the time.
- Any other string that `atoi()` happened to accept (`"5abc"`, `" 5"`, `"1~5"` with one tilde, which today gives 1) is no longer a number. Not a match, so Solid, unless it is a name.
- JSON `~` from the last effect wraps to the first. Today it lands on `maxv` (one past the end), which `setMode()` turns into Solid; that only works because Solid is ordinal 0.
- JSON `~-` from Solid goes to the last effect. Today it goes to `maxv`, which `setMode()` turns back into Solid: stuck.
- JSON `~N` that overshoots stops at the last effect. Today it clamps to `maxv` and lands on Solid.
- JSON `w~N` / `w~-N` wrap. Today the forward wrap never triggers, because `val == maxv` cannot happen.
- Stepping skips gaps in both directions. Today `setMode()` skips gaps forward only, so `~-` into a gap moves forward again.
- `X~Yr` includes Y. The docs already say so ([json-api.md:140](https://github.com/wled/WLED-Docs/blob/main/docs/interfaces/json-api.md), "between presets 4 and 10 (inclusive)"), but `hw_random8(lo, hi)` returns `lo..hi-1`. Only `"fx"` changes here; `ps` and `pal` keep `getVal()` and its bug.
- `~-0` means no change; today it steps back by one (`atoi("-0") == 0` and `str[1] == '-'`).
- `X~Y` + step with X > Y does nothing; today it gives X, or garbage for `r` (unsigned underflow in `hw_random8`).
- HTTP `FX=` gains ranges: today `FX=1~5r` gives 1. New feature; changelog.
- No 12-character limit; the grammar bounds the input. In JSON, `""` keeps meaning "no change"; strings longer than 12 characters, which today change nothing, now go through name lookup and expressions, so an unknown long string selects Solid and unloads a running playlist.

## JSON converters

ArduinoJson 6.18.1 (bundled) supports custom converters.

- `bool convertToJson(const EffectRef&, JsonVariant)`: must return `bool` (`Converter::toJson` returns it, ArduinoJson-v6.h:4116-4118). `root["fx"] = seg.mode;` serializes the same everywhere (state, presets, usermods such as auto_save). It writes the ordinal until commit 8, which changes only this converter (plus clients). Names are written as `std::string_view` (they are not NUL-terminated); `ARDUINOJSON_ENABLE_STRING_VIEW` is on automatically under C++17. The string is copied into the document; string deduplication (on by default) keeps repeated names cheap.
- `void convertFromJson(JsonVariantConst, EffectChange&)` and `bool canConvertFromJson(JsonVariantConst, const EffectChange&)`: numbers, strings, arrays and objects are told apart in one place. `as<>`, `is<>` and `|` need the target type default-constructible, and `|` calls `is<>()`, so `canConvertFromJson` is required.
- Filters work on keys and are unaffected. Only json.cpp:289 and json.cpp:624 read or write `"fx"` today.

## Legacy C++ APIs

These are removed, in the commit that introduces their replacement: `strip.getModeCount()`, `getModeData()`, `strip.addEffect()`, `Segment::setMode(uint8_t)` taking a raw byte, `extractModeName(…, JSON_mode_names, …)`, `extractModeSlider(id…)` and `getModeDataSrc()`. Replacements go in the `Effects` namespace, for example `Effects::getHighestIndex()`. `effectCurrent` and `Segment::mode` keep their names and become `EffectRef`. A compatibility shim may come back as an optional final commit.

Hazard for the shim and for out-of-tree code: a count above 255 makes `for (uint8_t i = 0; i < count; i++)` loop forever.

In-tree usermods to port:

- **Effect registration** (`addEffect`): PS_Comet, Temperature, pixels_dice_tray (stores the returned id, including the 255 failure value: pixels_dice_tray.cpp:137-139), pov_display, user_fx, usermod_v2_animartrix
- **Effect state, names and sliders** (`seg.mode`, `setMode`, `effectCurrent`, `extractModeName`/`JSON_mode_names`, `extractModeSlider`, `getModeDataSrc`): Animated_Staircase, Enclosure_with_OLED_temp_ESP07, ST7789_display, TTGO-T-Display, Wemos_D1_mini+Wemos32_mini_shield, deep_sleep, pixels_dice_tray, stairway_wipe_basic, usermod_v2_HttpPullLightControl, usermod_v2_auto_save, usermod_v2_four_line_display_ALT, usermod_v2_rotary_encoder_ui_ALT, word-clock-matrix
- **rotary_encoder_ui_ALT** also sorts `byte` index arrays sized by the effect count (lines 185, 420, 472; `qsort` with `sizeof(byte)`). That breaks above 255; port it to `EffectRef` arrays or the iterator. Its list also gains the RSVD entries unless it skips gaps.

## Constraints

- ESP8266: rely on `NON32XFER_HANDLER` for reads from flash. Don't add `pgm_read_*` workarounds.
- Clean up trailing whitespace on lines this work touches; leave other lines alone.

## Release notes

Changelog and WLED-Docs PR items:

- **`"fx"` output is a name** (breaking for integrations reading it as an integer).
- **Usermod effect ordinals change.** `addEffect()` no longer fills core gaps, and usermod ordinals start at 256. Existing `presets.json` entries that saved a usermod effect by number (in a core gap, or 223 and above) load a different effect, or Solid, after upgrading. Re-save those presets. Presets of core effects are unaffected.
- **Downgrading to 16.x:** only presets written by 17.0 are affected; previously saved ones still hold numbers. 16.x reads a saved name as Solid (up to 12 characters, through `atoi`), ignores it (longer), or, in some cases (longer than 3 characters and containing `r`), picks a random effect.
- **UDP sync and DMX reach core effects only.** On the same build, usermod effects that filled core gaps (about 20 on ESP8266 builds with `WLED_DISABLE_PARTICLESYSTEM2D`) could be synced and DMX-selected today; after this change they cannot. A 16.x receiver that gets 255 goes to Solid, so a mixed-version fleet switches to Solid when the sender runs a usermod effect. Syncing usermod effects needs the new sync protocol.
- **`/json/effects`, `/json/fxdata`, `fxcount`** gain about 33 `RSVD` entries between the last core effect and ordinal 256. WLED-Docs json-api.md:248 documents `fxcount` as a "byte"; update it.
- **Effect expressions:** the stricter grammar and the fixes listed under `fromExpression()`; HTTP `FX=` gains ranges.

## Commit sequence

One PR for the whole sequence: the early commits only pay off at the end. Each commit adds a piece of the new API, moves every caller (core and in-tree usermods) to it, and removes what it replaces. No temporary scaffolding, and no API without callers: each piece lands in the commit that first uses it. Every commit builds.

The PR description leads with the stability requirement (a preset naming "My Cool Effect" survives ordinal changes; widening the id to `uint16_t` cannot do that), and presents commits 1-7 as steps toward commit 8. Commit 8, the wire break, is the likeliest place for a reviewer to want to cut the sequence.

1. **`Effect` table and `Effects` lookups.** Core table padded by ordinal with no `id`, runtime list of `const Effect*`, ordinal typedef, lookup by ordinal, the iterator, `Effects::getHighestIndex()`, `std::string_view` accessors for name and metadata. Moves all callers, including the six registration usermods and the name and slider display usermods. Removes `getModeData`, `getModeCount`, `strip.addEffect`, `JSON_mode_names`, `extractModeName`/`extractModeSlider` by id, `getModeDataSrc`. `addEffect()` stops filling core gaps; runtime ordinals follow `MODE_COUNT`.
2. **`EffectRef` for `Segment::mode`, `SegmentCopy::mode` and `effectCurrent`.** The deleted `uint8_t` constructor, `fromCoreOrdinal()`/`coreOrdinal()` for UDP and DMX, the JSON output converter (still writing the ordinal), `==`/`!=` and stepping. `setMode()` takes an `EffectRef`; service, blend and transition code compare pointers. Fix the sites that stop compiling: UDP receive, DMX, preset fallback (`applyPresetWithFallback`, `presetFallback`, `presetWithFallback`), nightlight `colNlT`, `relativeChange`, button `%=`, `DEFAULT_MODE`, usermod byte copies; also xml.cpp printf and overlay.cpp `mode > 0`. Relational operators and `a - b`, if kept, land here too.
3. **`EffectChange` with the strict grammar.** `fromExpression()` implementing the spec above, the none state, apply per segment, the JSON input converter, HTTP `FX=` (value cut at `&`), button, IR and remote. Removes effect handling from `getVal()`.
4. **Usermod ordinals start at 256, full width everywhere.** JSON `fx`, HTTP `FX=`, XML, MQTT, `/json/effects`/`fxdata`/`fxcount`.
5. **Naming rule and uniqueness** in `Effects::addEffect()`: name lookup by `std::optional<EffectRef>`, `fromExpression()` for the rule, and the compile-time check of core names if feasible (declare the `_data_FX_*` strings `static constexpr … PROGMEM`, as `builtinFXList` already is, [FX.cpp:11571](../../wled00/FX.cpp#L11571); `createBuiltinFXTable()` calls a non-`constexpr` function on failure, which makes it a compile error); otherwise a boot-time check in debug builds.
6. **Effect names accepted in `"fx"` input.** `EffectChange` gains name lookup first, the array and object forms; IR and remote `"FX"` get names through the same parser.
7. **The UI uses `/json/fxmap`**, added in the same commit as its first caller.
8. **Effects serialized by name (breaking).** The `EffectRef` output converter writes the name, in state and presets; the UI and pixelforge read names. Needs the release notes above and a WLED-Docs PR.
9. *(optional)* **Compatibility shim** for the removed C++ APIs.
10. **Static usermod effect registration** (independent; described below).
11. **Move usermods that register unconditionally** to static registration.

### Static usermod effect registration (commit 10)

Lets usermods declare effects at compile time, so they live in flash and use no RAM, instead of calling `Effects::addEffect()` at runtime.

- **Mechanism:** a `dynarray` of `Effect` objects, stored directly with no pointer indirection, so there is no extra flash or extra lookup. All registrations use one section key; their order is link order.
- **Padding:** every entry has the same type (8 bytes, 4-byte alignment), so the linker packs them with no gaps. The begin sentinel has the same alignment. Check the map file once, on Xtensa and on RISC-V.
- **Initialization:** the registration macro declares each entry `constexpr` together with the section attribute. ESP8266 builds as C++17, which has no `constinit`, and an object in flash rodata that falls back to dynamic initialization would fault at startup. With `constexpr`, that becomes a compile error.
- **Ordinals:** 256 + position in the `dynarray`. Runtime effects move up to follow these.
- **Iteration:** three ranges, in order: the core table (skipping empty slots), the usermod `dynarray`, then the runtime list.
- **Validation:** entries come from separate translation units, so neither the naming rule nor uniqueness is checked at compile time. A boot-time check in debug builds reports names that are effect expressions or duplicates. A static effect named `~` or `12` would otherwise take over that expression for every client, since name lookup runs first.
- **Duplicate names (overrides):** not a supported feature. No logic is spent on them: whatever lookup order falls out of the implementation is acceptable, and so is a duplicate appearing twice in name-keyed or ordinal-keyed outputs.
- **Usermods:** in-tree usermods that register unconditionally can move from `addEffect()` to static registration. Temperature keeps runtime registration.
- **Possible extra (not required):** remove the runtime list with weak-symbol tricks when nothing calls `addEffect()`.

## To measure during implementation

- ESP8266 `/json` buffer: `JSON_BUFFER_SIZE` is 10240 ([const.h:690](../../wled00/const.h#L690)) and holds state, info and the effects array ([json.cpp:1422-1425](../../wled00/json.cpp#L1422-L1425)). The RSVD entries, usermod entries and name strings in state add to it; check `memoryUsage()` with the maximum number of segments.
- Name lookup cost on ESP8266 (see "Storage").
- `sizeof(Segment)` before and after `EffectRef`.

## Related work

- Palettes have the same shape (byte `effectPalette`, unstable custom palette ids, `"pal"` accepting `~`/`r`). Out of scope; see the adjacent upstream PR #6094. `EffectRef`/`EffectChange` may serve as a template later.

## Open questions

- Compile-time check of core names: can `fromExpression()` be `constexpr` over `std::string_view`?
- Relational operators and `a - b`: keep (sketched above)? Is there a way to make `for (EffectRef e = 0; e < n; ++e)` terminate, or should such loops be steered to `Effects::all()`?
- Names over HTTP `FX=`: accept them? That needs URL decoding of the value.
