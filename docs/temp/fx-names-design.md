# Effect identity by name: design and staging

Working notes for the `fx-names` branch. It is rebuilt from upstream `main` and borrows code from `fx-management-v2`; it is not a patch of that branch.

## Goals

- Saved effect state (`/json/state`, presets) stays valid across firmware builds. If a preset is saved with usermod effect "My Cool Effect", it still loads after usermod ordinals change.
- Internal code refers to effects through `const Effect*` and the `Effects` library functions. Numeric ordinals are only for interfaces that need a number.
- The effect count is limited only by flash.

Non-goal: surviving effect renames. A rename breaks saved state that refers to the effect, and there is no alias table.

## Identity

- Every effect has a **name** and an **ordinal**.
- Names are unique and matched case-sensitively. Whitespace is an ordinary character.
- Ordinals 0-254 are core effects and stable across builds. Ordinals 255 and up belong to usermod effects; they are unique within one firmware build only.
- Ordinals are not stored in `Effect`. They come from where the effect is stored:
  - core: index in the core table
  - static usermod effects (commit 10): 255 + position in the usermod `dynarray`
  - runtime effects (`Effects::addEffect()`): the next ordinals, by position in the runtime list
- The width of the ordinal type is deliberately left open; use a typedef. Every API that accepts a number parses the full ordinal width, as long as that doesn't break its parser.

### Naming rule

A name must not be accepted by the legacy `"fx"` string parser (see `EffectChange`). The rule is defined by that parser, not by a separate list. Today that means the documented expressions:
`r`, `~`, `~-`, `~N`, `~-N`, `w~N`, `w~-N`, a plain number, `X~Y~`, `X~Yr`.

Names may start with `~` or with a lowercase letter; out-of-tree usermods do both. `Effects::addEffect()` enforces the rule (`parseLegacy(name)` must fail) and uniqueness. If the parser can be `constexpr`, the same function drives the compile-time check of core names is wanted, if it is feasible (see commit 5).

Previously undocumented inputs may change behaviour. For example, `"fx":"random"`, or any other string starting with `r`, was random only because the code checks `str[0] == 'r'`.

## Storage

- **Core:** the explicit `constexpr` table in FX.cpp, padded to `MODE_COUNT` with empty slots (`data == nullptr`) and indexed by ordinal. Removing `Effect::id` saves more flash than the empty slots cost, about 900 B compared with `fx-management-v2`. Trailing empty slots can be trimmed at compile time.
- **Runtime list:** a RAM `vector` for `Effects::addEffect()`. It stays, because some effects are registered conditionally (Temperature only registers when it finds a sensor).
- **Static usermod effects:** see "Static usermod effect registration" below.

## JSON API

- **Output:** written through the `EffectRef` JSON converter (see "JSON converters"), so every writer agrees. `"fx"` is always the effect **name**, in `/json/state` and in presets alike. This is a breaking change for clients that read `"fx"` as an integer. It is accepted for 17.0. The change is loud and consistent: there is no case where `"fx"` is a number for some effects and a string for others.
- **Input to `"fx"`:**
  - number: an ordinal, full width. Usermod ordinals are valid for the current firmware.
  - string: an exact name lookup first. If no name matches, the existing legacy grammar (`~`, `~-`, `r`, ranges, `w~`).
  - array of names: a random effect from the set. Unknown names are skipped.
  - object `{"from":name,"to":name,"pick":"r"|"~"|"~-"}`: pick within an ordinal range. A missing end means the end of the registry.
  - A failed lookup selects Solid.
- `"~"`, `"r"` and numeric ranges keep their current meaning, over all ordinals including usermod ones. They must step through `Effects` over ordinals that exist, not through `getVal()` byte arithmetic followed by `setMode()` skipping gaps forward: with the gap between the last core ordinal and 255, `"~-"` from 255 would get stuck, and `"r"` would pick 255 about 30 times too often. This also fixes the same bug at today's small RSVD gaps.
- A number naming a core ordinal that is compiled out keeps its current meaning: the next registered effect.
- `/json/effects`, `/json/fxdata` and `fxcount` keep their current meaning (an array indexed by ordinal, gaps shown as `RSVD`). They are kept as redundant compatibility APIs. Changelog: they gain about 32 `RSVD` entries between the last core effect and ordinal 255.
- `/json/fxmap`: an object keyed by name, `{"<name>":{"info":"<data>","id":<ordinal>}}`, with no gaps. The UI uses it.

## Other interfaces

- **UDP sync:** byte-wide, through `EffectRef::coreOrdinal()`. Effects with an ordinal above 254 are sent as 255, and the receiver keeps its own effect. Syncing usermod effects needs the new protocol, which is a separate work in progress.
- **DMX/E1.31:** byte-wide, through `coreOrdinal()` on output and core-only lookup on input, so it reaches core effects only.
- **HTTP `FX=`:** parses the full ordinal width.
- **XML reply `<fx>` (xml.cpp) and MQTT `/v`:** carry the full ordinal. They are not serialized state.
- **pixelforge.htm:** compares the state's `fx` with a number (around line 1308); it changes in the same commit as the switch to names in output.

## Effect references: `EffectRef`

Every place that holds a reference to an effect uses one type, `EffectRef` (name provisional): the global `effectCurrent`, `Segment::mode`, and parameters and members elsewhere. It wraps a `const Effect*` and provides:

- implicit construction from an ordinal; a missing ordinal gives Solid
- `==` and `!=` against an ordinal, and against another `EffectRef`
- `<`, `<=`, `>`, `>=` against an ordinal (both operand orders) and against another `EffectRef`, comparing ordinals. No deprecation warning. They keep old range checks such as `if (effectCurrent >= MODE_COUNT) effectCurrent = 0;` compiling; with wrapping steps those checks are dead for core effects, and stepping forward into a usermod effect snaps back to 0, so those mods still never reach usermod effects, as today.
- `++`, `--`, `+=`, `-=`, and `ref + n`, `n + ref`, `ref - n`: step `n` effects over effects that exist, wrapping around. Old code that wrote `effectCurrent + 1` and relied on `setMode()` to skip gaps gets the same result.
- `a - b` between two `EffectRef`s: the signed number of steps from `b` to `a`, without wrapping, so `b + (a - b) == a`. Step order is ordinal order, so `a < b` exactly when `a - b < 0`. Counting walks the gaps, which is fine for its rare uses.
- `->` for the `Effect`, and an explicit `.ordinal()`: full width, valid within this build only
- `.coreOrdinal()`: `uint8_t`, 255 when the effect is not a core effect. The only accessor byte-wide interfaces (UDP, DMX) use, so the "255 means keep your own effect" rule lives in one place and byte-wide code never touches `.ordinal()`.

`EffectRef` is **never null**: construction from a missing ordinal gives Solid, and holders never check for null. Lookups that can genuinely fail (name lookup for the array form, the duplicate check in `addEffect()`) return `std::optional<EffectRef>`, not a naked pointer, so each fallback to Solid is a visible choice at the call site.

ESP8266 builds as C++17 (no rewritten comparison candidates) and ESP32 as C++20 or later (with them), so every mixed operator is written for both operand orders (or as a small template), and the operators must compile unambiguously under both standards: under C++20 a written candidate beats a rewritten one, so this holds, but build both platforms when changing them. `ref >= MODE_COUNT` converts `int` to `ordinal_t` (a standard conversion), which beats constructing an `EffectRef` from the `int` (a user-defined conversion), so mixed overloads are not ambiguous.

It has **no implicit conversion to an integer**. Code that assigns, compares or steps keeps compiling. Code that stores an ordinal (`colNlT[0] = effectCurrent`, `uint8_t knownMode`), passes it where an integer is expected (`relativeChange()`), uses `%=`, or indexes an array with it fails to compile. Those are the uses that would silently truncate or misbehave above 255.

In core code, prefer saying what is meant: [overlay.cpp:99](../../wled00/overlay.cpp#L99) `segment.mode > 0` becomes `!= FX_MODE_STATIC`.

Varargs are not caught: GCC may accept the class in a printf argument list and print garbage. Check printf-style uses by hand (xml.cpp).

### Iteration

`Effects::all()`, and the ranges used by the object input form, use an iterator type that is separate from `EffectRef`: it has an end, while `EffectRef` wraps. The iterator dereferences to an `EffectRef`. It hides the storage ranges (core table skipping empty slots, then, after commit 10, the static usermod table, then the runtime list).

### Names and metadata: `std::string_view`

`Effect` returns `std::string_view` for its parts, sliced from `data` at the `@`: `name()`, and accessors for the metadata such as `slider(i)`. These replace `extractModeName()`/`extractModeSlider()` and their copy-into-buffer APIs. Comparing a name with a JSON string compares lengths first, which handles embedded NULs in JSON strings and keeps matching exact and case-sensitive. All targets build as C++17 or later (ESP8266 `-std=gnu++17`, ESP32 IDF 5 `-std=gnu++2a`/`2b`), so `std::string_view` and `std::optional` are available everywhere.

## Effect selection: `EffectChange`

Every `"fx"`-style input (JSON `"fx"`, HTTP `FX=`, IR and remote custom commands, presets) is parsed once into an `EffectChange` (name provisional), then applied per segment:

- a small sum type: absolute (`EffectRef`), relative step (`±n`, with or without wrap), random, range (`X~Y~`, `X~Yr`, the object form), set (the array form)
- `EffectRef apply(EffectRef current) const`: relative forms are relative to each segment's own effect, as today
- parsing and applying are separate; `getVal()` no longer handles effects
- the legacy-grammar part of the parser, `parseLegacy()`, also defines the naming rule

### `parseLegacy()` spec

`std::optional<EffectChange> parseLegacy(std::string_view str)`: recognizes the legacy string grammar for `"fx"`. It is pure syntax: no lookups, no knowledge of which effects exist, no current-effect state. Name lookup runs before it; if neither matches, the input selects Solid.

Grammar (whole string must match; no whitespace, no sign other than shown, no trailing characters):

```
legacy  := "r"                        random over all effects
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
| `N` | ordinal N (same rule as a JSON number; see below) |
| `X~Yr` | uniformly random existing effect with ordinal in [X, Y], **inclusive** |
| `X~Y` + step | the step, confined to [X, Y]: `~` and `~-` wrap within it; `~N` stops at its ends. If `current` is outside the range, `~` gives the first effect in it, `~-` the last |
| X > Y, or no existing effect in [X, Y] | no change |

Changes from today's `parseNumber()`/`getVal()`, all to undocumented or buggy behaviour:

- Any other string starting with `r` (`"random"`, `"r5"`) is no longer random. Not a match, so Solid.
- Any other string that `atoi()` happened to accept (`"5abc"`, `" 5"`, `"1~5"` with one tilde, which today gives 1) is no longer a number. Not a match, so Solid. Exception: such a string can now be a name.
- `X~Yr` includes Y. The docs already say so ([json-api.md:140](https://github.com/wled/WLED-Docs/blob/main/docs/interfaces/json-api.md), "between presets 4 and 10 (inclusive)"), but `hw_random8(lo, hi)` returns `lo..hi-1`. Only `"fx"` changes here; `ps` and `pal` keep `getVal()` and its bug.
- `~-0` means no change; today it steps back by one (`atoi("-0") == 0` and `str[1] == '-'`).
- Stepping skips gaps in both directions, and `~` from the last effect wraps to the first (today it lands on `getModeCount()` and `setMode()` turns that into Solid, which only works because Solid is ordinal 0).
- `X~Y` + step with X > Y does nothing; today it gives X, or garbage for `r` (unsigned underflow in `hw_random8`).
- No 12-character limit; the grammar bounds the input.

Naming rule: a name is reserved exactly when `parseLegacy(name)` returns a value. Only whole-string matches are reserved: `r`, `12`, `~12` and `4~10r` are not valid names, while `~Cool`, `5~Cool`, `r2d2` and `random` are.

Ordinal rule for `N` and JSON numbers: an ordinal in a gap selects the next existing effect; beyond the highest ordinal selects Solid. This matches today's `setMode()` ([FX_fcn.cpp:723-724](../../wled00/FX_fcn.cpp#L723-L724)). `EffectRef`'s implicit construction from an ordinal should use the same rule, so that `effectCurrent = n` in old code behaves as today (see open questions).

## JSON converters

ArduinoJson 6.18.1 (bundled) supports custom converters (`convertToJson`, `convertFromJson`, `canConvertFromJson`).

- `convertToJson(EffectRef, JsonVariant)`: `root["fx"] = seg.mode;` serializes the same everywhere (state, presets, usermods such as auto_save). It writes the ordinal until commit 8, which changes only this converter (plus clients).
- `convertFromJson(JsonVariantConst, EffectChange&)`: numbers, strings, arrays and objects are told apart in one place.

## Legacy C++ APIs

These are removed, in the commit that introduces their replacement: `strip.getModeCount()`, `getModeData()`, `strip.addEffect()`, `Segment::setMode(uint8_t)` taking a raw byte, `extractModeName(…, JSON_mode_names, …)`, `extractModeSlider(id…)` and `getModeDataSrc()`. Replacements go in the `Effects` namespace, for example `Effects::getHighestIndex()`. `effectCurrent` and `Segment::mode` keep their names and become `EffectRef`. A compatibility shim may come back as an optional final commit.

Hazard for the shim and for out-of-tree code: a count above 255 makes `for (uint8_t i = 0; i < count; i++)` loop forever.

In-tree usermods to port:

- **Effect registration** (`addEffect`): PS_Comet, Temperature, pixels_dice_tray, pov_display, user_fx, usermod_v2_animartrix
- **Effect state, names and sliders** (`seg.mode`, `setMode`, `effectCurrent`, `extractModeName`/`JSON_mode_names`, `extractModeSlider`, `getModeDataSrc`): Animated_Staircase, Enclosure_with_OLED_temp_ESP07, ST7789_display, TTGO-T-Display, Wemos_D1_mini+Wemos32_mini_shield, deep_sleep, pixels_dice_tray, stairway_wipe_basic, usermod_v2_HttpPullLightControl, usermod_v2_auto_save, usermod_v2_four_line_display_ALT, usermod_v2_rotary_encoder_ui_ALT, word-clock-matrix

## Constraints

- ESP8266: rely on `NON32XFER_HANDLER` for reads from flash. Don't add `pgm_read_*` workarounds.
- Clean up trailing whitespace on lines this work touches; leave other lines alone.

## Commit sequence

One PR for the whole sequence: the early commits only pay off at the end. Each commit adds a piece of the new API, moves every caller (core and in-tree usermods) to it, and removes what it replaces. No temporary scaffolding, and no API without callers. Every commit builds.

The PR description leads with the stability requirement (a preset naming "My Cool Effect" survives ordinal changes; widening the id to `uint16_t` cannot do that), and presents commits 1-7 as steps toward commit 8. Commit 8, the wire break, is the likeliest place for a reviewer to want to cut the sequence.

1. **`Effect` table and `Effects` lookups.** Core table padded by ordinal with no `id`, runtime list, ordinal typedef, lookup by ordinal and by name, `Effects::getHighestIndex()`, `std::string_view` accessors for name and metadata. Moves all callers, including the six registration usermods and the name and slider display usermods. Removes `getModeData`, `getModeCount`, `strip.addEffect`, `JSON_mode_names`, `extractModeName`/`extractModeSlider` by id, `getModeDataSrc`. Runtime ordinals still follow `MODE_COUNT`.
2. **`EffectRef` for `Segment::mode` and `effectCurrent`.** Includes `coreOrdinal()`, the iterator, `std::optional<EffectRef>` lookups and the JSON output converter (still writing the ordinal). `setMode()` takes an `EffectRef`; service, blend and transition code compare pointers. Fix the sites that stop compiling (nightlight `colNlT`, `relativeChange`, button `%=`, xml.cpp printf, usermod byte copies; overlay.cpp `mode > 0`).
3. **`EffectChange`.** Parse once, apply per segment; the JSON input converter; HTTP `FX=`; button, IR and remote. `~`, `~-`, `r` and ranges step over existing effects, which fixes today's behaviour at RSVD gaps. Removes effect handling from `getVal()`.
4. **Usermod ordinals start at 255, full width everywhere.** JSON `fx`, HTTP `FX=`, XML, MQTT, `/json/effects`/`fxdata`/`fxcount`; UDP sends 255 and the receiver keeps its effect; DMX reaches core effects only.
5. **Naming rule and uniqueness** in `Effects::addEffect()`, using `parseLegacy()`, with the compile-time check of core names if feasible (it probably needs the `_data_FX_*` strings declared `constexpr`); otherwise a boot-time check in debug builds.
6. **Effect names accepted in `"fx"` input.** `EffectChange` gains name lookup first, the array and object forms, and `r` only in its exact forms; IR and remote `"FX"` get names through the same parser.
7. **The UI uses `/json/fxmap`**, added in the same commit as its first caller.
8. **Effects serialized by name (breaking).** The `EffectRef` output converter writes the name, in state and presets; the UI and pixelforge read names. Needs a changelog entry, a note for integration authors and a WLED-Docs PR.
9. *(optional)* **Compatibility shim** for the removed C++ APIs.
10. **Static usermod effect registration** (independent; described below).
11. **Move usermods that register unconditionally** to static registration.

### Static usermod effect registration (commit 10)

Lets usermods declare effects at compile time, so they live in flash and use no RAM, instead of calling `Effects::addEffect()` at runtime.

- **Mechanism:** a `dynarray` of `Effect` objects, stored directly with no pointer indirection, so there is no extra flash or extra lookup. All registrations use one section key; their order is link order.
- **Padding:** every entry has the same type (8 bytes, 4-byte alignment), so the linker packs them with no gaps. The begin sentinel has the same alignment. Check the map file once, on Xtensa and on RISC-V.
- **Initialization:** the registration macro declares each entry `constexpr` together with the section attribute. ESP8266 builds as C++17, which has no `constinit`, and an object in flash rodata that falls back to dynamic initialization would fault at startup. With `constexpr`, that becomes a compile error.
- **Ordinals:** 255 + position in the `dynarray`. Runtime effects move up to follow these.
- **Iteration:** three ranges, in order: the core table (skipping empty slots), the usermod `dynarray`, then the runtime list.
- **Duplicate names:** not checked at compile time, because the entries come from separate translation units. A usermod effect may override a core effect with the same name:
  - Lookup by name searches usermod effects before core effects.
  - Outputs keyed by name (`/json/fxmap`) skip shadowed entries.
  - `/json/effects` is indexed by ordinal, so a shadowed name may appear twice under different ordinals.
- **Usermods:** in-tree usermods that register unconditionally can move from `addEffect()` to static registration. Temperature keeps runtime registration.
- **Possible extra (not required):** remove the runtime list with weak-symbol tricks when nothing calls `addEffect()`.

## Related work

- Palettes have the same shape (byte `effectPalette`, unstable custom palette ids, `"pal"` accepting `~`/`r`). Out of scope; see the adjacent upstream PR #6094. `EffectRef`/`EffectChange` may serve as a template later.

## Open questions

- `EffectRef(ordinal)` for a missing ordinal: "next existing, Solid beyond the end" (matches `setMode()` and the JSON rule), or plain Solid as written above? Recommended: the `setMode()` rule everywhere.
- Compile-time check of core names: how feasible is it (commit 5)? Can `parseLegacy()` be `constexpr` over `std::string_view`?
- Name lookup order between static usermod effects and runtime effects, if both can override.
