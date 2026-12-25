# Effect identity by name: design and staging

Working notes for the `fx-names` branch. It is rebuilt from upstream `main` and borrows code from `fx-management-v2`; it is not a patch of that branch.

## Goals

- Saved effect state (`/json/state`, presets) stays valid across firmware builds. If a preset is saved with usermod effect "My Cool Effect", it still loads after the usermod effect's index changes.
- Internal code refers to effects through `EffectRef` and the `Effects` library functions. Numeric indices are only for interfaces that need a number.
- The effect count is limited only by flash.

Non-goal: surviving effect renames. A rename breaks saved state that refers to the effect, and there is no alias table.

## Identity

- Every effect has a **name** and an **index**.
- The **name** is the effect's identity. Names are unique and matched case-sensitively; whitespace is an ordinary character.
- The **index** is the effect's position in the effect list: the index into `/json/effects`, the number that numeric interfaces carry, and what code and docs have called the "effect id" or "mode" until now. It is positional, so it is only as stable as the list:
  - **0-254: core effects.** Stable across builds.
  - **255: reserved.** Never names an effect. Today it already means "no effect" (`addEffect()` returns it on failure, [FX.cpp:11606-11623](../../wled00/FX.cpp#L11606-L11623)), and byte-wide interfaces use it as "not a core effect".
  - **256 and up: usermod effects.** Unique within one firmware build only.
- Indices are not stored in `Effect`; they come from where the effect is stored:
  - core: position in the core table
  - static usermod effects (commit 10): 256 + position in the usermod `dynarray`
  - runtime effects (`Effects::addEffect()`): the next indices, by position in the runtime list. The list only grows, so an effect's index never changes while the firmware runs.
- The index type is `EffectIndex`; its width is deliberately left open (expected `uint16_t`). Every API that accepts a number parses the full width, as long as that doesn't break its parser.

### Index rule

How an index selects an effect. Used by JSON numbers, the `N` expression, `Effects::fromIndex()` and `EffectRef`'s construction from an integer:

| Index | Result |
|---|---|
| names an existing effect | that effect |
| 0-254, missing (a gap, or a trimmed trailing slot) | the next existing **core** effect; none if there is no later core effect |
| 255, or beyond the highest usermod index | none |

"None" is `nullptr` from `Effects::fromIndex()`, and Solid for `EffectRef`. The gap behaviour matches today's `setMode()` ([FX_fcn.cpp:723-724](../../wled00/FX_fcn.cpp#L723-L724)) without crossing into the build-dependent usermod range.

### Naming rule

A name must not be an effect expression: `EffectChange::fromExpression(name)` must not match (see its spec below). The rule is defined by that function, not by a separate list. Only whole-string matches are reserved: `r`, `12`, `~`, `w~-`, `~12`, `4~10r` and `1~17w~-3` are not valid names, while `~Cool`, `5~Cool`, `r2d2` and `random` are.

Names may start with `~` or with a lowercase letter; out-of-tree usermods do both. `Effects::addEffect()` enforces the rule and uniqueness. A compile-time check of core names is wanted: if `fromExpression()` can be `constexpr`, the same function drives it (see commit 5).

Previously undocumented inputs may change behaviour. For example, `"fx":"random"`, or any other string starting with `r`, was random only because the code checks `str[0] == 'r'`.

## Storage

- **Core:** the explicit `constexpr` table in FX.cpp, padded to `MODE_COUNT` with empty slots (`data == nullptr`), so an effect's position is its index. Upstream already builds one with `createBuiltinFXTable()` ([FX.cpp:11304-11571](../../wled00/FX.cpp#L11304-L11571)), as separate `data`/`fn` arrays; it becomes one array of `Effect`. Removing `Effect::id` saves more flash than the empty slots cost, about 900 B compared with `fx-management-v2`. Trailing empty slots can be trimmed at compile time. The table becomes `extern` (today it is file-local `static`), so `EffectRef` can name Solid in a `constexpr` initializer.
- **Runtime list:** a RAM `std::vector<const Effect*>` for `Effects::addEffect()`, as in the donor branch. It holds pointers, not `Effect` values, so growing it never invalidates an `EffectRef` (including those in transition copies of old segments). It stays, because some effects are registered conditionally (Temperature only registers when it finds a sensor).
- **Static usermod effects:** see "Static usermod effect registration" below.
- `addEffect()` no longer fills gaps in the core table; runtime effects always follow the table. This changes usermod effect indices (see "Release notes").

## Types

All of these live in FX.h unless noted. Names are provisional where marked.

### `EffectIndex`

```cpp
using EffectIndex = uint16_t;   // position in the effect list; see "Identity"
constexpr EffectIndex EFFECT_INDEX_NONE = 255;   // reserved; never names an effect
```

A plain integer typedef. It carries no behaviour; `EffectRef` is the type that enforces semantics. Code should hold an `EffectRef`, not an `EffectIndex`; indices are for numeric interfaces only.

### `Effect`

```cpp
typedef void (*effect_function)();

struct Effect {
  const char* data;     // "Name@sliders;colors;palette;flags;defaults" in flash
  effect_function fcn;  // render function

  constexpr Effect(const char* data, effect_function fcn);
  constexpr Effect();   // empty core-table slot: data == nullptr

  std::string_view name() const;                           // up to '@' (or the whole string)
  std::string_view sliderLabel(unsigned slider) const;     // label as written; "" if absent
  int              sliderDefault(unsigned slider) const;   // "label=N" default, or -1
  int              defaultValue(std::string_view key) const; // from the last section, e.g. "sx", "m12"; -1 if absent
  int              paletteDefault() const;                 // default palette, or -1
};
```

- 8 bytes, 4-byte aligned, trivially copyable. No `id` field.
- An `Effect` always has static lifetime (core table, static usermod table, or a usermod's own `static const Effect`, or one allocated by `addEffect()` and never freed). Pointers to it stay valid forever.
- **Metadata format** (unchanged): `Name@sliders;colors;palette;flags;defaults`, as parsed today by `extractModeName()`, `extractModeSlider()` and `extractModeDefaults()` ([util.cpp:381-560](../../wled00/util.cpp#L381-L560)). Sliders are comma-separated `label[=default]`; a label of `!` means the standard label for that slot.
- **Accessors** return views into `data`; they never allocate or copy. `sliderLabel()` returns the raw label, including `!`; a helper `standardSliderLabel(unsigned slider)` returns "FX Speed", "FX Intensity", "FX Custom 1"… for callers that display it. These replace `extractModeName()`, `extractModeSlider()`, `extractModeDefaults()` and their copy-into-buffer APIs.
- Comparing a name with a JSON string compares lengths first, which handles embedded NULs in JSON strings and keeps matching exact and case-sensitive.
- Views into flash: on ESP8266 every byte read goes through `NON32XFER_HANDLER`. Callers that need a NUL-terminated copy (display usermods) copy the view.

### `EffectRef`

A non-null reference to an effect. Every place that holds an effect uses it: `Segment::mode`, `SegmentCopy::mode` ([json.cpp:26](../../wled00/json.cpp#L26)), the global `effectCurrent`, and parameters and members elsewhere.

```cpp
class EffectRef {
  const Effect* _effect;   // never null
public:
  constexpr EffectRef();                    // Solid
  constexpr EffectRef(const Effect* e);     // implicit; nullptr -> Solid
  constexpr EffectRef(int index);           // implicit; the index rule, none -> Solid
  constexpr EffectRef(unsigned index);      // implicit; the index rule, none -> Solid
  EffectRef(uint8_t) = delete;              // byte-wide paths must use Effects::fromIndex()

  const Effect* operator->() const;
  const Effect* get() const;
  EffectIndex index() const;                // full width; valid within this build only
  uint8_t coreIndex() const;                // index if core, else 255; for byte-wide output

  EffectRef& operator++();  EffectRef operator++(int);
  EffectRef& operator--();  EffectRef operator--(int);
  EffectRef& operator+=(int n);  EffectRef& operator-=(int n);
  friend EffectRef operator+(EffectRef, int);  friend EffectRef operator+(int, EffectRef);
  friend EffectRef operator-(EffectRef, int);

  friend bool operator==(EffectRef, EffectRef);  friend bool operator!=(EffectRef, EffectRef);
  friend bool operator==(EffectRef, int);        friend bool operator==(int, EffectRef);   // and !=
  friend bool operator==(EffectRef, unsigned);   friend bool operator==(unsigned, EffectRef);
  // ordering, same operand sets: <, <=, >, >=; and friend int operator-(EffectRef, EffectRef)
};
```

**Representation.** A `const Effect*`, so calling the effect (`seg.mode->fcn()`) is one load, the cheapest form of the hottest operation: [FX_fcn.cpp:1463](../../wled00/FX_fcn.cpp#L1463) calls the effect once per segment per frame, and again for the old segment during a transition. Today that goes through `getModeFn()` ([FX.cpp:11573-11583](../../wled00/FX.cpp#L11573-L11583)), which checks bounds, reads the data entry and scans `_customModes`.

**Construction.**

- From `const Effect*`, implicitly, so lookups compose: `seg.setMode(Effects::find(name))` selects Solid on a miss, which is the documented fallback, applied in one place. A branch in `setMode()`, not in the render path.
- From `int` and `unsigned`, implicitly, with the index rule (none gives Solid). `int` gives literals an exact match: `0`, `FX_MODE_*` (plain integer literals, [FX.h:143](../../wled00/FX.h#L143)) and `effectCurrent = 5` are not ambiguous with the pointer constructor, even though `0` is also a null pointer constant. `uint16_t` and `int16_t` promote to `int`.
- From `uint8_t`: deleted. An exact match, so a byte-sourced value fails to compile and every byte-wide path is found: UDP receive (`setMode(udpIn[11+ofs])`, [udp.cpp:358](../../wled00/udp.cpp#L358) and :410), DMX ([e131.cpp:279-280](../../wled00/e131.cpp#L279-L280)), `applyPresetWithFallback(…, uint8_t effectID, …)`, `DEFAULT_MODE` (`(uint8_t)0`, [FX.h:42](../../wled00/FX.h#L42)).
- From `uint32_t` / `long` (on these toolchains `uint32_t` is `unsigned long`): ambiguous between `int`, `unsigned` and the deleted `uint8_t`, so a compile error. Callers use `Effects::fromIndex()` or narrow explicitly. If that turns out to be common, `EffectRef(unsigned long)` is one more line.
- Default: Solid, `constexpr` (address of the `extern` core table's first entry). `effectCurrent` ([wled.h:668](../../wled00/wled.h#L668)) stays constant-initialized; no constructor reads the runtime list during static initialization.

**Stepping.** `++`, `--`, `+=`, `-=`, `ref + n`, `n + ref`, `ref - n` move `n` effects over effects that exist, in index order, wrapping around. This is "next effect" for buttons, IR and remotes. Old code that wrote `effectCurrent + 1` and relied on `setMode()` to skip gaps gets the same result.

**Comparison.** `==`/`!=` against another `EffectRef`, and against `int` and `unsigned` in both operand orders, comparing indices. No overload takes a pointer: `ref == p` converts `p` to `EffectRef`. All operators are `const` hidden friends, which also avoids GCC's reversed-candidate warnings under C++20.

**Ordering** (implemented in the first sketch; may be revisited): `<`, `<=`, `>`, `>=` with the same operand sets, comparing indices, and `int operator-(EffectRef a, EffectRef b)`, the signed number of steps from `b` to `a` without wrapping (so `b + (a - b) == a`, and `a < b` exactly when `a - b < 0`). The goal is that as much old code as possible drops in and compiles unchanged; we change course if that doesn't work out. The only in-tree users are the two `wled06_usermod.ino` files, which have no `library.json` and are never built. Hazards:

- `for (EffectRef e = 0; e < n; ++e)` never ends when `n` is beyond the highest effect, because `++` wraps. Such loops go to `Effects::all()`; making them terminate is worth a try if it falls out cheaply.
- Old range checks become partly dead: `if (effectCurrent >= MODE_COUNT) effectCurrent = 0;` after `+= 1` snaps forward steps into usermod effects back to 0, but `-= 1` from Solid wraps to the last effect (a usermod effect, if any), and the following `< 0` check never fires. So battery_keypad_controller-style code reaches usermod effects going backward only.

**Not provided, deliberately.**

- No implicit conversion to an integer. Code that assigns, compares or steps keeps compiling. Code that stores an index (`colNlT[0] = effectCurrent`, `uint8_t knownMode`), passes it where an integer is expected (`relativeChange()`), uses `%=`, or indexes an array with it fails to compile. Those are the uses that would silently truncate or misbehave above 255.
- No implicit conversion to a pointer: `->` and `.get()` only. An implicit one would bring back pointer-to-`bool` (`if (seg.mode)` always true) and the `== 0` ambiguity.

**Properties.**

- **Never null.** Every constructor yields an effect, so holders never check.
- **Trivially copyable:** `Segment` is copied with `memcpy` ([FX_fcn.cpp:60, 85, 104, 136](../../wled00/FX_fcn.cpp#L60)). `static_assert(std::is_trivially_copyable_v<EffectRef>)`.
- **Size:** 4 bytes instead of today's 1 in `Segment` and `SegmentCopy`. Reorder fields to absorb it; check with `sizeof`.
- **`index()` and `coreIndex()`** map the pointer back: core and static effects by range check and subtraction (on `uintptr_t`, or `std::less<>`; raw `<` across unrelated arrays is unspecified), runtime effects by a linear search of the short runtime list. These are rare operations.
- **Varargs** are not caught: GCC may accept the class in a printf argument list and print garbage. Check printf-style uses by hand (xml.cpp, `DEBUG_PRINTF` in udp.cpp).

**Overload test.** Commit 2 adds a small compile-time test (`static_assert` with `std::is_constructible` / `std::is_convertible`, and comparison expressions in an unevaluated context) covering `0`, `nullptr`, `uint8_t`, `uint16_t`, `int`, `unsigned`, `uint32_t`, `FX_MODE_STATIC`, `const Effect*`, and every comparison operand pair. ESP8266 builds as C++17 and ESP32 as C++20 or later, so the same set must behave the same under both (C++20 adds rewritten comparison candidates; a written candidate beats a rewritten one, so this should hold, but it is exactly what the test is for).

In core code, prefer saying what is meant: [overlay.cpp:99](../../wled00/overlay.cpp#L99) `segment.mode > 0` becomes `!= FX_MODE_STATIC`.

### Nullable effects: `const Effect*`

A lookup that can miss returns `const Effect*`, with `nullptr` meaning none. No separate optional type: `if (const Effect* e = …)` makes the fallback visible where one is wanted, and the implicit conversion to `EffectRef` applies the Solid fallback where that is wanted.

- Never do pointer arithmetic on `const Effect*`: `p + 1` happens to work inside one table, but it breaks at gaps and across the core, static and runtime ranges. Step with `EffectRef` or the iterator. (Convention, not compiler-checked; a review checklist item.)
- No API is overloaded on both an integer and `const Effect*`; otherwise the literal `0` is ambiguous. APIs take `EffectRef`.

### `Effects` namespace

```cpp
namespace Effects {
  const Effect* fromIndex(EffectIndex index);        // the index rule; nullptr for none
  const Effect* find(std::string_view name);         // exact, case-sensitive; nullptr if absent
  const Effect* addEffect(const Effect* effect);     // caller-owned static Effect; returns it, or nullptr
  const Effect* addEffect(const char* data, effect_function fcn);  // allocates a permanent Effect; or nullptr
  EffectIndex   getHighestIndex();                   // highest index in use (for /json/effects and fxcount)
  Range         all();                               // iterable over all existing effects, in index order
}
```

- **`fromIndex()`** is the one path in from numeric interfaces, including byte-wide ones: with usermod indices starting at 256 and 255 reserved, any `uint8_t` is a core index or the reserved value, so a byte-wide interface needs no separate function. UDP receive keeps its own effect on `nullptr`; DMX ignores the value, as it does today with its `< getModeCount()` check.
- **`find()`** compares in place: reject on the first character, compare the rest of the name, then require the next byte of `data` to be `@` or NUL. It does not search for the `@` first. On ESP8266 every byte read from flash goes through `NON32XFER_HANDLER`, and a lookup scans all effects (~290), once per segment when a preset is applied.
- **`addEffect()`** fails (returns `nullptr`) if the name is an effect expression, is already in use, or memory runs out. The returned pointer is the effect's handle; callers that need a number for a numeric interface ask the `EffectRef` for its `index()`.
- Random and range selection used by `EffectChange` are internal to FX.cpp unless another caller needs them.

### Iteration

```cpp
for (EffectRef effect : Effects::all()) { … }
```

`Effects::all()` returns a range whose iterator is separate from `EffectRef`: the iterator has an end, while `EffectRef` wraps. It dereferences to a `const Effect*` (which converts implicitly to `EffectRef`, so both `for (const Effect *e : …)` and `for (EffectRef e : …)` work) and has `index()`, visits existing effects in index order, and hides the storage ranges (core table skipping empty slots, then, after commit 10, the static usermod table, then the runtime list). The object input form iterates sub-ranges of it.

### `EffectChange`

Every `"fx"`-style input (JSON `"fx"`, HTTP `FX=`, IR and remote custom commands, presets) is parsed once into an `EffectChange` (name provisional), then applied to each segment.

```cpp
class EffectChange {
public:
  constexpr EffectChange();   // none: no change
  static EffectChange fromString(std::string_view str);   // any string input: name, then expression, else Solid
  static std::optional<EffectChange> fromExpression(std::string_view str);   // see spec below
  bool isNone() const;
  EffectRef apply(EffectRef current) const;   // the effect this change selects for a segment showing `current`
};
```

- A small hand-written tagged struct (not `std::variant`). Alternatives: **none**, **absolute** (`EffectRef`), **step** (`±n`, plain or `w`), **random** (all effects), **range** (`[X, Y]` with random or a step; also the object form), **set** (the array form).
- **None** is the default-constructed state and means "no change": ArduinoJson default-constructs the target type before converting, and the "no change" JSON inputs map to it.
- `apply()`: relative forms are relative to each segment's own effect, and random forms draw per segment, as today.
- The set form needs storage for its names, or a reference into the JSON document with a lifetime that covers `apply()`; decide when implementing.
- Parsing and applying are separate; `getVal()` no longer handles effects.
- **`fromString()`** is the one function for string input, used by the JSON input converter and by HTTP `FX=` alike: `""` gives none; an exact name match gives absolute; otherwise `fromExpression()`; otherwise absolute Solid.
- `fromExpression()` also defines the naming rule. It returns `std::optional` because "this string is not an expression" is distinct from "this expression changes nothing" (`~0`).

#### `EffectChange::fromExpression()` spec

`static std::optional<EffectChange> EffectChange::fromExpression(std::string_view str)`: recognizes the effect expressions accepted by `"fx"`. It is pure syntax: no lookups, no knowledge of which effects exist, no current-effect state. Name lookup runs before it; if neither matches, the input selects Solid.

Grammar (whole string must match; no whitespace, no sign other than shown, no trailing characters):

```
expr    := "r"                        random over all effects
         | step                       relative to the segment's current effect
         | num                        absolute index
         | num "~" num "r"            random within [X, Y]
         | num "~" num step           step within [X, Y]
step    := ["w"] "~" ["-"] [num]
num     := digit { digit }            decimal, full EffectIndex width; overflow -> no match
```

Meaning, applied to `current` by `EffectChange::apply()` over **existing** effects in index order:

| Form | Result |
|---|---|
| `r` | uniformly random existing effect |
| `~` / `~-` (also `w~` / `w~-`) | next / previous effect, wrapping at the ends |
| `~N` / `~-N` | N effects forward / back, stopping at the first / last effect |
| `w~N` / `w~-N` | as `~N` / `~-N`, but if already at the end in that direction, jump to the other end |
| `~0`, `~-0` | no change |
| `N` | index N (the index rule; none gives Solid) |
| `X~Yr` | uniformly random existing effect with index in [X, Y], **inclusive** |
| `X~Y` + step | the step, confined to [X, Y]: `~` and `~-` wrap within it; `~N` stops at its ends. If `current` is outside the range, `~` gives the first effect in it, `~-` the last |
| X > Y, or no existing effect in [X, Y] | no change |

Changes from today. JSON calls `getVal(elem["fx"], fx, 0, getModeCount())` ([json.cpp:289](../../wled00/json.cpp#L289)), so `maxv` is one past the last index; HTTP calls `updateVal(…, 0, getModeCount()-1)` ([set.cpp:1211](../../wled00/set.cpp#L1211)) and never reaches the range branch. All changes are to undocumented or buggy behaviour:

- Any other string starting with `r` (`"random"`, `"r5"`) is no longer random. Not a match, so Solid. Today, in JSON, such a string longer than 3 characters takes `hw_random8(0, 255)` and lands on Solid about 13% of the time.
- Any other string that `atoi()` happened to accept (`"5abc"`, `" 5"`, `"1~5"` with one tilde, which today gives 1) is no longer a number. Not a match, so Solid, unless it is a name.
- JSON `~` from the last effect wraps to the first. Today it lands on `maxv` (one past the end), which `setMode()` turns into Solid; that only works because Solid is index 0.
- JSON `~-` from Solid goes to the last effect. Today it goes to `maxv`, which `setMode()` turns back into Solid: stuck.
- JSON `~N` that overshoots stops at the last effect. Today it clamps to `maxv` and lands on Solid.
- JSON `w~N` / `w~-N` wrap. Today the forward wrap never triggers, because `val == maxv` cannot happen.
- Stepping skips gaps in both directions. Today `setMode()` skips gaps forward only, so `~-` into a gap moves forward again.
- `X~Yr` includes Y. The docs already say so ([json-api.md:140](https://github.com/wled/WLED-Docs/blob/main/docs/interfaces/json-api.md), "between presets 4 and 10 (inclusive)"), but `hw_random8(lo, hi)` returns `lo..hi-1`. Only `"fx"` changes here; `ps` and `pal` keep `getVal()` and its bug.
- `~-0` means no change; today it steps back by one (`atoi("-0") == 0` and `str[1] == '-'`).
- `X~Y` + step with X > Y does nothing; today it gives X, or garbage for `r` (unsigned underflow in `hw_random8`).
- HTTP `FX=` gains ranges: today `FX=1~5r` gives 1. New feature; changelog.
- No 12-character limit; the grammar bounds the input. In JSON, `""` keeps meaning "no change"; strings longer than 12 characters, which today change nothing, now go through name lookup and expressions, so an unknown long string selects Solid and unloads a running playlist.

### JSON converters

ArduinoJson 6.18.1 (bundled) supports custom converters. Declared next to the types, in the `ArduinoJson` sense (found by ADL).

```cpp
bool convertToJson(const EffectRef& src, JsonVariant dst);                 // "ef" output (the name)
void convertFromJson(JsonVariantConst src, EffectChange& dst);             // "ef" / "fx" input
bool canConvertFromJson(JsonVariantConst src, const EffectChange&);        // required by is<> and |
```

- **Output:** `root["ef"] = seg.mode;` writes the name everywhere (state, presets, usermods such as auto_save). Until commit 8 the converter wrote the index into `"fx"`; from commit 8 `"fx"` is written explicitly as `seg.mode.index()` (deprecated, not in presets). Must return `bool` (`Converter::toJson` returns it, ArduinoJson-v6.h:4116-4118). Names are written as `std::string_view` (they are not NUL-terminated); `ARDUINOJSON_ENABLE_STRING_VIEW` is on automatically under C++17. The string is copied into the document; string deduplication (on by default) keeps repeated names cheap.
- **Input:** numbers, strings, arrays and objects are told apart in one place:

| JSON value | `EffectChange` |
|---|---|
| number ≥ 0 | absolute, by the index rule (full width; usermod indices valid for the current firmware) |
| string | `EffectChange::fromString()` (`""` gives none) |
| array of names | set (random from the named effects; unknown names skipped) |
| object `{"from":name,"to":name,"pick":"r"\|"~"\|"~-"}` | range (a missing end means the end of the list) |
| missing, null, negative number, float, bool | none (no change, and no playlist unload, as today at [json.cpp:289-290](../../wled00/json.cpp#L289-L290)) |

- `as<>`, `is<>` and `|` need the target type default-constructible, and `|` calls `is<>()`, so `canConvertFromJson` is required.
- Filters work on keys and are unaffected. Only json.cpp:289 and json.cpp:624 read or write `"fx"` today.

## JSON API

- **Output:** segments carry **`"ef"`, the effect name**, in `/json/state`, `/json/si`, `/json` and WebSocket state. Presets store only `"ef"`.
- **`"fx"` is deprecated**: it keeps the effect **index** in live state output (not in presets), so clients that read it as a number (Home Assistant via python-wled, which maps effects by integer index internally, so a name in `"fx"` would break its effect mapping) keep working. It is removed in a later breaking release. New clients use `"ef"` and need no index-to-name mapping (the long-standing problem of caching that mapping and falling out of step after a firmware change). Decided 2026-12-25; an earlier version of this design put the name into `"fx"` (breaking), see the review log.
- **Input:** `"ef"` and `"fx"` both take the converter table above (name, expression, array, object; `"fx"` also an index). If a live API request (not a preset) has both and they disagree, **the one that changes the segment's effect wins**: a client that changed `"fx"` and echoed the `"ef"` it read gets its change; otherwise (e.g. restoring state saved on another build with a stale `"fx"` index) `"ef"` wins. Decided per segment, against each segment's own effect (so one request with a seg object and no id can resolve differently on different segments). Documented edge case: if `"ef"` names the current effect and a stale `"fx"` names another, `"fx"` wins — this includes restoring full saved state (from another build) onto a device that already shows the saved effect. **Presets always privilege `"ef"`** (saving omits `"fx"`; loading lets an absolute `"ef"` win even if a hand-made or imported preset also has `"fx"`). Accepted (2026-12-25): automations that keep sending both keys may see the wrong usermod effect after a firmware update that moved its index; the documented fix is to send only `"ef"`. **Preferred protocol: name-aware clients send only `"ef"` and never echo `"fx"`.** (A fingerprint of the effect list would resolve the edge case exactly but was judged too complex.)
- Steps, random and ranges work over existing effects, including usermod ones, not through `getVal()` byte arithmetic followed by `setMode()` skipping gaps forward. With the gap between the last core index and 256, the old arithmetic would trap `"~-"` and bias `"r"`.
- `/json/effects`, `/json/fxdata` and `fxcount` keep their current meaning (an array by index, gaps shown as `RSVD`). They are kept as redundant compatibility APIs.
- `/json/fxmap`: an object keyed by name, `{"<name>":{"info":"<data>","id":<index>}}`, with no gaps. The UI uses it.

## Other interfaces

- **UDP sync:** byte-wide. Send uses `coreIndex()`: effects that are not core effects are sent as 255. Receive uses `Effects::fromIndex()`: `nullptr` (255) means the receiver keeps its own effect. Syncing usermod effects needs the new protocol, a separate work in progress.
- **DMX/E1.31:** byte-wide, through `Effects::fromIndex()`, so it reaches core effects only.
- **HTTP `FX=`:** `updateVal()` passes a pointer into the whole query string ([util.cpp:155-161](../../wled00/util.cpp#L155-L161)); today `atoi()` stops at `&`. Whole-string matching needs the value cut at `&` first, or `FX=5&SX=10` selects Solid. The same path serves IR and remote `win&…` commands ([ir.cpp:606-614](../../wled00/ir.cpp#L606-L614)). The value (up to the next `&`, or the end) goes to `EffectChange::fromString()`, so HTTP accepts names, expressions and full-width numbers like JSON does, and gains ranges (today it never reaches the range branch).
  - **Decoding:** for `/win` requests the value is already URL-decoded: `handleSet()` gets `request->url()` ([wled_server.cpp:823](../../wled00/wled_server.cpp#L823)), which ESPAsyncWebServer decodes (`_url = urlDecode(u)`, WebRequest.cpp:311; `+` becomes a space). The other `handleSet()` callers (IR, remote, MQTT, UDP, JSON `"win"`, presets) pass raw strings. So `FX=` does no decoding of its own.
  - **Limits:** a name containing `&` cannot be selected over HTTP, because `%26` is decoded before the value is cut at `&` (no in-tree name contains `&`). Clients send `+` in a name as `%2B`, and spaces as `%20` or `+`.
- **Preset fallback:** `applyPresetWithFallback(…, uint8_t effectID, …)` ([presets.cpp:137-141](../../wled00/presets.cpp#L137-L141)), IR `presetFallback()` ([ir.cpp:74](../../wled00/ir.cpp#L74)) and remote `presetWithFallback()` ([remote.cpp:124](../../wled00/remote.cpp#L124)) take an `EffectRef`. Keep the behaviour where a missing `"FX"` in custom commands falls back to a random effect (ir.cpp:600, remote.cpp:167).
- **XML reply `<fx>` (xml.cpp) and MQTT `/v`:** carry the full index. They are not serialized state. Alexa, Hue and MQTT have no other effect-id code; playlists hold preset ids only.
- **pixelforge.htm:** reads `fx` as a number at lines 489, 491, 511 and 1308; these change in the same commit as the switch to names in output. Its numeric sends (`fx:53`, `fx:122`; lines 1204-1205, 1327, 1338) keep working.

## Legacy C++ APIs

These are removed, in the commit that introduces their replacement: `strip.getModeCount()`, `getModeData()`, `getModeFn()`, `strip.addEffect()`, `Segment::setMode(uint8_t)` taking a raw byte, `extractModeName(…, JSON_mode_names, …)`, `extractModeSlider(id…)`, `extractModeDefaults(id…)` and `getModeDataSrc()`. Replacements are in "Types" above, for example `Effects::getHighestIndex()`. `effectCurrent` and `Segment::mode` keep their names and become `EffectRef`. A compatibility shim may come back as an optional final commit.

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

- **New `"ef"` (effect name) in state and presets; `"fx"` deprecated** (still the index in live state; presets store only `"ef"`). Document the preferred protocol (send only `"ef"`) and the precedence rule. Clients that parse preset segments (python-wled's `Preset.segments`) see no `"fx"` in presets written by this version, so their effect id defaults to 0 (display only; presets are applied by id).
- **Usermod effect indices change.** `addEffect()` no longer fills core gaps, and usermod indices start at 256. Existing `presets.json` entries that saved a usermod effect by number (in a core gap, or 223 and above) load a different effect, or Solid, after upgrading. Re-save those presets. Presets of core effects are unaffected.
- **Downgrading to 16.x:** only presets written by 17.0 are affected; previously saved ones still hold numbers. 16.x ignores `"ef"`, so a preset written by 17.0 leaves the effect unchanged there (its other settings still apply).
- **UDP sync and DMX reach core effects only.** On the same build, usermod effects that filled core gaps (about 20 on ESP8266 builds with `WLED_DISABLE_PARTICLESYSTEM2D`) could be synced and DMX-selected today; after this change they cannot. A 16.x receiver that gets 255 goes to Solid, so a mixed-version fleet switches to Solid when the sender runs a usermod effect. Syncing usermod effects needs the new sync protocol.
- **`/json/effects`, `/json/fxdata`, `fxcount`** gain about 33 `RSVD` entries between the last core effect and index 256. WLED-Docs json-api.md:248 documents `fxcount` as a "byte"; update it.
- **Effect expressions:** the stricter grammar and the fixes listed under `fromExpression()`; HTTP `FX=` gains ranges.

## Commit sequence

One PR for the whole sequence: the early commits only pay off at the end. Each commit adds a piece of the new API, moves every caller (core and in-tree usermods) to it, and removes what it replaces. No temporary scaffolding, and no API without callers: each piece lands in the commit that first uses it. Every commit builds.

The PR description leads with the stability requirement (a preset naming "My Cool Effect" survives index changes; widening the id to `uint16_t` cannot do that), and presents commits 1-7 as steps toward commit 8 (`"ef"`). No commit breaks existing JSON clients; `"fx"` removal is a later release.

1. **`Effect`, `EffectIndex` and the effect list.** `Effect` with its `std::string_view` accessors; the core table as one padded array of `Effect` with no `id`; the runtime list of `const Effect*`; `Effects::fromIndex()`, `addEffect()`, `getHighestIndex()` and `all()`. Moves all callers, including the six registration usermods and the name and slider display usermods. Removes `getModeData`, `getModeFn`, `getModeCount`, `strip.addEffect`, `JSON_mode_names`, `extractModeName`/`extractModeSlider`/`extractModeDefaults` by id, `getModeDataSrc`. `addEffect()` stops filling core gaps; runtime indices follow `MODE_COUNT`.
2. **`EffectRef` for `Segment::mode`, `SegmentCopy::mode` and `effectCurrent`.** Construction, stepping, `==`/`!=`, `index()`/`coreIndex()`, the JSON output converter (still writing the index), and the overload test. `setMode()` takes an `EffectRef`; service, blend and transition code use the pointer. Fix the sites that stop compiling: UDP receive and DMX (through `fromIndex()`), preset fallback (`applyPresetWithFallback`, `presetFallback`, `presetWithFallback`), nightlight `colNlT`, `relativeChange`, button `%=`, `DEFAULT_MODE`, usermod byte copies; also xml.cpp printf and overlay.cpp `mode > 0`. The ordering operators and `a - b` land here too.
3. **`EffectChange` with the strict grammar.** `fromExpression()` implementing the spec, the none state, `apply()`, the JSON input converter, HTTP `FX=` (value cut at `&`), button, IR and remote. Strings go through `fromExpression()` directly; there are no names yet. Removes effect handling from `getVal()`.
4. **Usermod indices start at 256, full width everywhere.** JSON `fx`, HTTP `FX=`, XML, MQTT, `/json/effects`/`fxdata`/`fxcount`.
5. **Naming rule and uniqueness** in `Effects::addEffect()`: `Effects::find()`, `fromExpression()` for the rule, and the compile-time check of core names if feasible (declare the `_data_FX_*` strings `static constexpr … PROGMEM`, as `builtinFXList` already is, [FX.cpp:11571](../../wled00/FX.cpp#L11571); `createBuiltinFXTable()` calls a non-`constexpr` function on failure, which makes it a compile error); otherwise a boot-time check in debug builds.
6. **Effect names accepted in input.** `EffectChange::fromString()` (name first, then expression), used by the JSON input converter and HTTP `FX=`; the array and object forms. IR, remote and MQTT get names through the same paths.
7. **The UI uses `/json/fxmap`**, added in the same commit as its first caller.
8. **Add `"ef"`: effects by name in state and presets.** `"ef"` (name) in state and presets, `"fx"` deprecated (index in live state only), changed-argument precedence on input; the UI and pixelforge use `"ef"`. Needs the release notes above and a WLED-Docs PR.
9. *(optional)* **Compatibility shim** for the removed C++ APIs.
10. **Static usermod effect registration** (independent; described below).
11. **Move usermods that register unconditionally** to static registration.

### Static usermod effect registration (commit 10)

Lets usermods declare effects at compile time, so they live in flash and use no RAM, instead of calling `Effects::addEffect()` at runtime.

- **Mechanism:** a `dynarray` of `Effect` objects, stored directly with no pointer indirection, so there is no extra flash or extra lookup. All registrations use one section key; their order is link order.
- **Padding:** every entry has the same type (8 bytes, 4-byte alignment), so the linker packs them with no gaps. The begin sentinel has the same alignment. Check the map file once, on Xtensa and on RISC-V.
- **Initialization:** the registration macro declares each entry `constexpr` together with the section attribute. ESP8266 builds as C++17, which has no `constinit`, and an object in flash rodata that falls back to dynamic initialization would fault at startup. With `constexpr`, that becomes a compile error.
- **Indices:** 256 + position in the `dynarray`. Runtime effects move up to follow these.
- **Iteration:** three ranges, in order: the core table (skipping empty slots), the usermod `dynarray`, then the runtime list.
- **Validation:** entries come from separate translation units, so neither the naming rule nor uniqueness is checked at compile time. A boot-time check in debug builds reports names that are effect expressions or duplicates. A static effect named `~` or `12` would otherwise take over that expression for every client, since name lookup runs first.
- **Duplicate names (overrides):** not a supported feature. No logic is spent on them: whatever lookup order falls out of the implementation is acceptable, and so is a duplicate appearing twice in name-keyed or index-keyed outputs.
- **Usermods:** in-tree usermods that register unconditionally can move from `addEffect()` to static registration. Temperature keeps runtime registration.
- **Possible extra (not required):** remove the runtime list with weak-symbol tricks when nothing calls `addEffect()`.

## To measure during implementation

- ESP8266 `/json` buffer: `JSON_BUFFER_SIZE` is 10240 ([const.h:690](../../wled00/const.h#L690)) and holds state, info and the effects array ([json.cpp:1422-1425](../../wled00/json.cpp#L1422-L1425)). The RSVD entries, usermod entries and name strings in state add to it; check `memoryUsage()` with the maximum number of segments.
- `Effects::find()` cost on ESP8266.
- `sizeof(Segment)` before and after `EffectRef`.

## Related work

- Palettes have the same shape (byte `effectPalette`, unstable custom palette ids, `"pal"` accepting `~`/`r`). Out of scope; see the adjacent upstream PR #6094. `EffectRef`/`EffectChange` may serve as a template later.

## Try during implementation

These affect the implementation, not the design.

- `constexpr EffectChange::fromExpression()` over `std::string_view`, to drive the compile-time check of core names (commit 5). Otherwise a boot-time check in debug builds.
- `EffectRef(unsigned)`: keep, or drop it so that unsigned values (like `uint32_t` already) must go through `fromIndex()`. `int` must stay: it is what gives literals an exact match. Decide by what the in-tree call sites need.
- Making `for (EffectRef e = 0; e < n; ++e)` terminate, if it falls out cheaply.

## Open questions

None at the moment.
