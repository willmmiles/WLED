# fx-names: build, test and review log

One section per commit of the series (see "Commit sequence" in fx-names-design.md). For each commit:
builds, on-device tests, agent review findings, CodeRabbit findings, and how each finding was handled.
Fixes for review findings are separate `fixup!` commits, to be folded in with `git rebase --autosquash`
once the series is complete. This log and the design notes are committed as fixups of the design-notes
commit, which is dropped before submission.

Bench boards: ESP32 `esp32dev` (192.168.1.198) and ESP8266 `nodemcuv2_160` (192.168.1.161), flashed
with local `*_bench` envs (`platformio_override.ini`, not committed) that add WiFi credentials and the
out-of-tree test usermod `/workspaces/testing/usermods/fx_names_test`. Tests: `/workspaces/testing/test_fx_names.py <ip> <stage>`.

## Base (8122976c6, upstream main)

| Build | Flash | RAM |
|---|---|---|
| esp32dev_bench | 1,330,927 | 85,248 |
| nodemcuv2_160_bench | 913,531 | 45,088 |

Reference data captured from both boards: `/workspaces/testing/results_fxnames/base/` (`/json/info`, `/json/effects`, `/json/fxdata`, `/json/state`). The base firmware puts the test usermod's runtime effects into core gaps (ESP32: indices 142, 169; ESP8266: 53, 142).

## Commit 1: Add Effect and the Effects effect list (d56dc2b35)

### Build

| Build | Flash | RAM | vs base |
|---|---|---|---|
| esp32dev_bench | 1,331,403 | 85,264 | +476 / +16 |
| nodemcuv2_160_bench | 914,183 | 45,108 | +652 / +20 |
| usermods (all, ESP32) | ok | | |

No new compiler warnings in the changed files. Not compilable here (no `library.json`, or `usermods.ignore`), ported by inspection only: Enclosure_with_OLED_temp_ESP07, Wemos_D1_mini+Wemos32_mini_shield, TTGO-T-Display, ST7789_display, pixels_dice_tray.

### Tests

`test_fx_names.py <ip> 1`: 27/27 on both boards. Covers: runtime effects follow the core table (223, 224, both `addEffect()` forms); `/json/effects` and `/json/fxdata` identical to base for every core index (the base's gap-filled slots are now `RSVD` / `""`), also through a slow chunked reader; runtime names and metadata; selection by index, gaps select the next core effect, beyond the highest index selects Solid; `fxdef` loads defaults from runtime and core metadata (`Effect::defaultValue()`); JSON `"~"`, `"r"`; HTTP `FX=n`, `FX=~`, `FX=~-` with wrap; rendering the runtime effects; no reboot.

### Deviations from the design notes

- Added `Effects::indexOf(const Effect*)`: `Segment::mode` is still a byte in this commit, so `setMode()` and the byte-index callers need the index of a looked-up effect. It is also what `EffectRef::index()` will use in commit 2.
- Not added (no callers): `Effect::sliderDefault()` and `Effect::paletteDefault()` from the type reference. No in-tree code reads a slider's `=default` or the palette default through the old `extractModeSlider(…, var)` path.
- `Effect::sliderLabel()` returns `"!"` for sliders 0 and 1 when an effect has no slider metadata, matching `extractModeSlider()`'s "FX Speed" / "FX Intensity" fallback.

### Agent review (round 1)

| # | Finding | Disposition |
|---|---|---|
| 1 | `Effects::coreEffects` is an extern *pointer*; commit 2 needs the table object for a `constexpr` Solid | Fixed (f383e89e9): `Effects::CoreTable` in FX.h, `constexpr … Effects::coreTable PROGMEM` in FX.cpp. Also saves a load per lookup. |
| 2 | `usermod_v2_four_line_display.h` converted CRLF→LF (whole-file churn) | Fixed (13cbce9c1). Cause: text-mode rewrite in my edit script; edits now go through a line-ending-preserving helper. No other file affected (checked numstat vs `-w`). |
| 3 | Orphan comment "extracts effect slider data" left in util.cpp | Fixed (a054a47e4) |
| 4 | `/json/effects` stops at the last existing effect while `fxcount`/`fxdata` count trailing empty core slots | Fixed (a054a47e4): pad to `getHighestIndex()`. Not reachable today (index 222 is unconditional). |
| 5 | `for (const Effect *e : Effects::all())` will break when the iterator yields `EffectRef` | Not changed: the iterator keeps yielding `const Effect*`; `EffectRef` will construct implicitly from it, so both loop forms work. Design notes to be updated in commit 2. |
| 6 | Rotary encoder sort order: names now compare without metadata ("Fire" before "Fire 2012"), RSVD entries gone | Accepted (benign; arguably a fix) |
| 7 | Rotary sorted list 4 B/effect; malloc unchecked | Null check added (a054a47e4); 4 B kept (the old list also held 4 B pointers once usermods added effects). `malloc` kept for consistency with the palette arrays in the same file. |
| 8 | Stale "modes or palettes" comments in rotary encoder | Fixed (a054a47e4) |
| 9 | `extractModeName(…, nullptr, …)` now dereferences null; `'@'` branch dead | Fixed (a054a47e4): null guard, branch removed |
| 10 | Null `data()` passed to `%.*s` on a lookup miss | Fixed (a054a47e4): fallback `""`. No helper: commit 2 makes these `EffectRef->name()`, which is never null. |
| 11 | Magic `0xFF` in pixels_dice_tray | Fixed (a054a47e4): `EFFECT_INDEX_NONE` |
| 12 | `addEffect()` accepts null data/fcn | Fixed (a054a47e4) |
| 13 | Dead `index < RUNTIME_INDEX_BASE` condition | Kept (live from commit 4), comment added |
| 14 | Commit message misstates what was removed | Fixed (56a597ef3, `amend!`) |
| 15 | Flash +476 B: nothing obviously wasteful | No change |

### CodeRabbit (round 1)

| Finding | Disposition |
|---|---|
| `extractModeName(nullptr)` reaches `strlen_P` | Fixed (agent #9) |
| `push_back` failure in `addEffect()` aborts instead of returning nullptr | Not changed: same behaviour as the removed `WS2812FX::addEffect()` (`_customModes.push_back`); no new failure mode. |
| `getVal(…, getHighestIndex() + 1)` narrows to 0 if index 255 is registered | Refuted: registration is capped at 254 in this commit; commit 3 removes `getVal()` from effect selection. |
| Rotary encoder keeps `Effect*` that later registration could invalidate | Refuted: the runtime list stores pointers; `Effect` objects never move. Effects registered after the encoder sorted are missing from its list, as before (it sorted once in `setup()`). |
| ESP8266 flash reads through `name()` / `%.*s` without `pgm_read_*` | Refuted per project rule: the ESP8266 builds rely on `NON32XFER_HANDLER` (byte reads from flash are handled). Verified on the ESP8266 board: `/json/effects`, `/json/fxdata` and selection use these paths. The rotary/display paths themselves can't be exercised without the hardware. |

Re-test after fixups: builds pass (ESP32 flash 1,331,407, ESP8266 914,227); `test_fx_names.py … 1` 27/27 on both boards.

### Agent review (round 2) and CodeRabbit (round 2)

- Agent: all fixes confirmed; one new nit (`extractModeName` comment still mentioned "SR extensions") fixed in 190ead296. It also pointed out the design notes still said the iterator yields `EffectRef`; updated.
- CodeRabbit (base 209633a4d, commit + fixups): 0 findings.

Commit 1 done.

## Commit 2: Hold effects by EffectRef (48f4cfdf5)

### Build

| Build | Flash | RAM | vs commit 1 (with fixups) |
|---|---|---|---|
| esp32dev_bench | 1,332,691 | 85,280 | +1,284 / +16 |
| nodemcuv2_160_bench | 915,823 | 45,124 | +1,596 / +20 |
| usermods (all, ESP32) | ok | | |

The bench numbers include the test usermod, which grew a `readFromJsonState()` test hook in this step, so they overstate the firmware's own growth. The compile-time checks at the end of Effects.cpp (conversions, comparisons, literal-0 cases, no `%=`) pass under C++17 (ESP8266) and C++20 (ESP32). `Segment` grows by 4 bytes: `mode` (now a pointer) at offset 28 moves the byte fields and `name` from 36 to 40; the byte fields after `cct` leave only one byte of padding, so reordering cannot absorb it.

The compiler found the expected sites: `%=` (button), byte → EffectRef (UDP receive, DMX, IR `changeEffect`/`presetFallback`, remote, HTTP `FX=`, JSON `fx`, nightlight `colNlT`), EffectRef → byte (UDP send, `SegmentCopy`, usermod `knownMode` copies). The xml.cpp `printf_P` varargs use of `effectCurrent` compiled silently, as the design notes predicted, and was fixed by hand (`effectCurrent.index()`).

### Tests

`test_fx_names.py <ip> 2` (stage 1 checks plus): EffectRef stepping wraps in both directions and skips gaps both ways; `+= count + 2` wraps; `EffectRef - EffectRef`; comparison with ints including a gap index (index rule); legacy `effectCurrent = n` writes from a usermod (runtime index, gap, 999 → Solid); XML `<fx>` carries the index; sunrise nightlight selects Sunrise and restores a runtime effect when cancelled; preset round trip of a runtime effect; UDP sync ESP32 → ESP8266 (receiver follows a core effect and, while indices fit a byte, a runtime effect). All pass on both boards (UDP checked with the ESP32 as sender).

### Deviations from the design notes

- `fromCoreOrdinal()` was already dropped in the design; byte-wide inputs use `Effects::fromIndex()` and test for `nullptr`.
- `EffectRef(int)` / `EffectRef(unsigned)` are not `constexpr` (they consult the runtime list); `effectCurrent` and usermod `knownMode` globals use the `constexpr` default constructor, so they stay constant-initialized.
- `coreIndex()` returns the index whenever it fits a byte (< 255), not only for core effects: in this commit runtime effects still have byte-sized indices, so UDP keeps syncing them. From commit 4 (runtime indices ≥ 256) it returns 255 for them, as designed.
- `applyPresetWithFallback()` lost its default arguments (fcn_declare.h is included before FX.h, so `EffectRef` is incomplete there); every caller passed all four.
- four_line_display_ALT: `showCurrentEffectOrPalette()` is now palette-only; new `showCurrentEffect(EffectRef, row)`; both share a private `showName()`.

### Agent review (round 1)

| # | Finding | Disposition |
|---|---|---|
| 1 | "uint32_t is unsigned int on both toolchains", so `EffectRef(uint32_t)` compiles; add a static_assert | Partly wrong: the assert fails on esp32dev. The IDF 5 Xtensa toolchain makes `uint32_t` `unsigned long` (ambiguous, as designed); on ESP8266 it is `unsigned int` (selects the unsigned overload). Documented in the compile-time checks instead (1d62ba644). |
| 2 | `EffectRef(int/unsigned)` aren't constexpr; `Segment` ctor calls `resolve()` via `mode(DEFAULT_MODE)` | `mode()` (constexpr Solid); `DEFAULT_MODE` removed (no other users). Static init verified by the agent in the ELFs: `effectCurrent` is in `.data`, holding `&Effects::coreTable`. |
| 3 | `SEGMENT.mode == FX_MODE_CHASE_RANDOM` calls out-of-line `indexOf()` every frame | Fixed: comparison with a core index is a pointer compare (a reference never points at an empty slot). |
| 4 | `+= INT_MAX` / `-= INT_MIN` overflow | Fixed: `step(int, bool backward)` reduces modulo the count before adding/negating, in int (a `long long` version pulled `__moddi3` into the ESP8266 image, +360 B). Compile-time checks cover the extremes. |
| 5 | Pointer constructor accepts unregistered effects | Comment added ("a registered effect"). |
| 6 | Null pointer → Solid in mixed comparisons/ternaries | By design; no in-tree site affected (agent checked). |
| 7 | Unlisted behaviour changes: `effectCurrent = n` resolves at once; nightlight no longer uses `colNlT[0]` | Added to the commit message (`amend!` 0a2354fce). |
| 8 | `applyPresetWithFallback()` lost default args | Not changed: a 2-arg overload would have no in-tree callers. Out-of-tree callers that relied on defaults fail to compile (loud). |
| 9 | `showCurrentEffectOrPalette()` is palette-only but keeps its name | Not changed: renaming ripples into rotary_encoder_ui_ALT for no functional gain. |
| 10 | `ir.cpp` `effectCurrent != 0` | Not changed: unchanged lines that keep compiling with the same meaning. |

### CodeRabbit (round 1)

| Finding | Disposition |
|---|---|
| Signed overflow in `+=` / `-= INT_MIN` | Fixed (agent #4). |
| `Effects::fromIndex()` result passed to `setMode()` without a null check (json.cpp, set.cpp) | Refuted: `EffectRef(const Effect*)` maps `nullptr` to Solid. |
| Display usermods dereference `knownMode` without a null check | Refuted: `EffectRef` is never null. |
| pixels_dice_tray: `setMode(nullptr)` if registration failed | Refuted: gives Solid, as `setMode(0xFF)` did. |

Fixes: 1d62ba644 (code), 0a2354fce (message). Builds pass (ESP32 flash 1,332,703; ESP8266 915,967); stage 1+2 tests pass on both boards, UDP included.
- Agent round 2: fixes confirmed; it retracted its uint32_t finding (it had checked the IDF 4 toolchain). New low-risk observation: `ref == 255` was true for an unregistered effect (`indexOf()` returns 255) — guarded in 55607b53c.
- CodeRabbit round 2 (base ca4e25da0, head 0a2354fce; run from a separate detached worktree, /workspaces/WLED-fx-names-cr, so work could continue): 5 findings, all refuted, no change:
  - JSON / HTTP parse `fx` into a byte, so an index ≥ 256 can't be selected — not reachable in this commit (registration capped at 254); commit 3 replaces that parsing with `EffectChange`.
  - Three null-reference questions (`setMode(Effects::fromIndex(x))` in set.cpp, IR/remote fallback, pixels_dice_tray `Draw`) — refuted: `EffectRef(const Effect*)` maps `nullptr` to Solid. CodeRabbit reports it cannot retrieve FX.h at the reviewed revision, which is why these recur.

Commit 2 done.

## Commit 3: Parse effect selections into EffectChange (38fd565ca)

### Build

| Build | Flash | RAM | vs commit 2 (with fixups) |
|---|---|---|---|
| esp32dev_bench | 1,334,027 | 85,288 | +1,324 / +8 |
| nodemcuv2_160_bench | 918,063 | 45,124 | +2,096 / 0 |
| usermods (all, ESP32) | ok | | |

### Tests

`test_fx_names.py <ip> 3` (stages 1–3): every row of the `fromExpression()` spec — `~`/`~-`/`w~`/`w~-` wrap, `~N`/`~-N` stop, `w~N`/`w~-N` jump at the ends and stop elsewhere, `~0`/`~-0` no change, stepping across a gap both ways; ranges: `1~3r` inclusive (all of 1, 2, 3 drawn), `X~Y~`/`~-`/`~N`/`w~` within the range and from outside it, X > Y and empty ranges change nothing; strings that only looked like expressions (`random`, `r5`, `5abc`, `1~5`, ` 5`, `~ 1`, `w`, `1~3rr`, `70000`, names) select Solid; `""`, -1, 3.5, true, null change nothing; numbers > 65535 and beyond the highest index select Solid; HTTP `FX=5&SX=10` (value ends at `&`), `FX=1~3r` (HTTP ranges), `FX=abc`, empty `FX=`. All pass on both boards, with the stage 1–2 checks.

### Deviations from the design notes

- `EffectChange::fromString()` is introduced here rather than in commit 6: commit 3 already has two string callers (JSON converter, HTTP `FX=`). For now it is `""` → none, expression, else Solid; commit 6 puts the name lookup in front.
- Factories `EffectChange::absolute(index)` and `EffectChange::random()` (used by the JSON converter, IR and remote "FX" fallback).
- HTTP `FX=` stays relative to the selected segment and applies the result to all selected segments (today's behaviour); JSON stays per segment.
- `getVal()`/`parseNumber()` are unchanged (other fields, including `ps` and its range hook, still use them).

### Agent review (round 1)

No bugs; the parser was checked against every grammar form and many rejects (`5~`, `1~5`, `5~-`, `5w~`, `~5w`, `~-5-`, `w`, `ww~`, `-5`, `~+5`, `1~5rr`), `apply()` for every step mode and range case.

| # | Finding | Disposition |
|---|---|---|
| 1 | Commit message misses: IR/remote `presetFallback` "FX" semantics; long JSON strings now select Solid; HTTP `FX=N` no longer truncated to a byte | Added (`amend!` 5a9700cfd) |
| 2 | JSON numbers ≥ 2³¹ (stored as unsigned) give no change, not Solid | Fixed (9ab6f2b8f): `JsonUInt` → Solid; `canConvertFromJson` agrees. Test added (3000000000 → Solid). |
| 3 | JSON strings are cut at an embedded NUL (`strlen`) | No code change: ArduinoJson 6 stores NUL-terminated strings, so the length isn't available. The design note about embedded NULs in name matching is moot for JSON input. |
| 4 | HTTP `FX=` parsing (other keys, `strcspn`, URL-encoding, callers without a request) | No issue |
| 5 | `long` clamp gains nothing (32-bit) | Fixed (9ab6f2b8f) |
| 6 | `parseStep` comment names the wrong outputs | Fixed (9ab6f2b8f) |

Round 2: fixes confirmed. Optional leftovers not taken: whole-number floats ≥ 2³² still change nothing (as before); the message could add that a long unknown string also unloads a running playlist.

Re-test after fixups: stages 1–3 pass on both boards.

### CodeRabbit (base 55607b53c, head 5a9700cfd: commit 3 with fixups)

| Finding | Disposition |
|---|---|
| HTTP `FX=` applies the selected segment's result to all selected segments, so an empty range (`FX=65000~65001r`) copies the selected segment's effect to the others instead of leaving each unchanged | Not changed: that is today's HTTP semantics (`effectIn` from the selected segment, applied to all), kept deliberately; applying per segment would also change `FX=~` (each segment would step from its own effect). Noted for the PR description. |

Commit 3 done.

## Commit 4: Start runtime effect indices at 256 (32c4978bb)

### Build

| Build | Flash | RAM | vs commit 3 (with fixups) |
|---|---|---|---|
| esp32dev_bench | 1,334,107 | 85,288 | +80 / 0 |
| nodemcuv2_160_bench | 918,159 | 45,124 | +96 / 0 |
| usermods (all, ESP32) | ok | | |

### Tests

`test_fx_names.py <ip> 4` (stages 1–4; the test script now takes the first runtime index from the stage): runtime effects at 256 and 257, fxcount 258, 33 `RSVD` entries (223..255) with empty metadata; 240, 254, 255 select Solid; `"~"`/`"~-"` step between 222 and 256; ranges span the reserved range; HTTP `FX=257`; XML `<fx>257</fx>`; UDP: with the sender on a runtime effect the receiver keeps its own effect (255 on the wire). All pass on both boards.

`/json` (state, info, effects, palettes) on the ESP8266: 5,286 bytes with 258 effects, 73 palettes, single segment; free heap 23.9 KB. (The design's "measure with the maximum number of segments" is still open.)

### Agent review (round 1)

No issues beyond the commit message: nothing in wled00, the usermods or wled00/data still assumes byte indices or indices following MODE_COUNT (index.js uses positions from `/json/effects` and filters `RSVD` by name; pixelforge hard-codes core indices only; `/json/si` has no effect list).

| # | Finding | Disposition |
|---|---|---|
| 1 | Commit message misses: saved state referring to usermod effects by number changes; a 16.x UDP receiver selects Solid on 255 | Added (`amend!` a620ce704) |

### CodeRabbit (base 5a9700cfd, head 32c4978bb)

| Finding | Disposition |
|---|---|
| UDP/DMX send `coreIndex()` = 255 for runtime effects; does the receiver keep its effect? | Confirmed by design and by test: the receiver keeps its effect (bench: ESP32 → ESP8266). Documented in the commit message and release notes. |
| Could a compact positional effect list put the first runtime effect at MODE_COUNT instead of 256? | Refuted: `/json/effects` and `/json/fxdata` pad unused indices with `RSVD`/`""`; index.js uses array positions; tested (`effects[256] == "FXN Runtime A"`). |

Commit 4 done.

## Commit 5: Require unique effect names that are not expressions (25d76b883)

### Build

| Build | Flash | RAM | vs commit 4 |
|---|---|---|---|
| esp32dev_bench | 1,334,291 | 85,384 | +184 / +96 |
| nodemcuv2_160_bench | 919,955 | 45,256 | +1,796 / +132 |
| usermods (all, ESP32) | ok | | |

The RAM growth (and part of the flash growth) is the test usermod (its rejected-name strings and `String` buffers). ESP8266 ELF checked: the `_data_FX_*` strings are still in `.irom0.text` (flash); no effect metadata appears in `.rodata` or `.data`.

Compile-time check verified to fire, temporarily renaming "Copy Segment": to "Blink" → `error: call to non-'constexpr' function 'void coreEffectNameIsADuplicate()'`; to "1~5r" → `… coreEffectNameIsAnEffectExpression()`. Compiles under C++17 (ESP8266) and C++20 (ESP32).

### Tests

`test_fx_names.py <ip> 5` (stages 1–5): `setup()` registrations rejected for a core name ("Blink"), a runtime name ("FXN Runtime A"), an empty name, and the expressions "~", "12", "4~10r", "w~-3"; at runtime "~fxn tilde" (leading "~", lowercase) and "r2d2" are accepted, a repeat is rejected, and both are listed in `/json/effects`. The test then reboots the board and checks the effect list is back to normal. All pass on both boards.

### Deviations from the design notes

- The compile-time check needed `fromExpression()` (and its helpers, `absolute()`, `random()`, `Effect::name()`) to be `constexpr` in FX.h, and the core `_data_FX_*` strings to be `constexpr` (the design notes predicted the latter). `fromString()`, `apply()` and the converters stay in Effects.cpp.
- `addEffect()` also rejects an empty name (not an expression, but it can't identify an effect).

### Agent review (round 1)

Checked: no ODR issue with the header constexpr functions; the static_assert evaluates every name (no silent skip); all 219 strings constexpr + PROGMEM; no in-tree usermod name breaks the rule.

| # | Finding | Disposition |
|---|---|---|
| 1 | `Effects::find()` matches a query that runs past the name into the metadata (`"Blink@!,Duty cycle"` → Blink) | Fixed (242e8093d): stop at `'@'`. Tested in stage 6 (`"Blink@..."` selects Solid). |
| 2 | user_fx README: copied core names are now rejected silently | One line added on what `addEffect()` rejects (242e8093d). The Sinelon strings shown are the core code, and the text already says to rename the copy. |
| 3 | O(n²) compile-time duplicate check | Not changed: ~2–3 M constexpr operations, well inside GCC's limit; build time unaffected in practice. |
| 4 | Inlined `Effect::name()` may duplicate code | Measured: ESP32 +184 B for the whole commit. |

Round 2: fix confirmed.

## Commit 6: Accept effect names in effect input (b3fd7c13b)

### Build

| Build | Flash | RAM | vs commit 5 |
|---|---|---|---|
| esp32dev_bench | 1,334,751 | 85,384 | +460 / 0 |
| nodemcuv2_160_bench | 920,739 | 45,256 | +784 / 0 |
| usermods (all, ESP32) | ok | | |

### Tests

`test_fx_names.py <ip> 6` (stages 1–6; the stage-3 "names select Solid" case is stage-dependent): names select exactly (case-sensitive; `"blink"`, `"Blink "`, `"Blink@..."` → Solid; `"Blink Rainbow"` not its prefix), runtime effects by name, `"Fire 2012"`; array form picks only among known names, no known name or `[]` → Solid; object form random within `from`..`to`, `"~"`/`"~-"` wrap within, missing ends, unknown name / pick → Solid, reversed → no change; HTTP `FX=Blink&SX=33`, `FX=Fire%202012`, `FX=FXN+Runtime+A`. All pass on both boards.

### Deviations from the design notes

- Array with no known name, and an unknown `from`/`to`/`pick`, select Solid (the design's general "failed lookup selects Solid"; the donor branch changed nothing). `from` after `to` changes nothing (consistent with `X~Y` for X > Y; the donor swapped). Default `pick` is `"r"`.
- The array form draws when the JSON is converted, which happens once per segment in `deserializeSegment()`, so each segment still gets its own draw; `EffectChange` needs no storage for the set. The object form becomes a range `EffectChange` (the converter is a friend so it can set the range).

### Agent review (round 1)

| # | Finding | Disposition |
|---|---|---|
| 1 | A non-string `"pick"` (5, true, ["~"]) became `"r"` (ArduinoJson `|` returns the default for non-strings) | Fixed (446e5dbd1): only a missing or string pick is valid; tests `pick:5` → Solid. |
| 2 | Trying the expression before the name gives the same results and avoids scanning all effects for `"~"`, `"r"`, numbers | Taken (446e5dbd1): `fromString()` = expression, then name. Equivalent because no name is an expression; comments updated. |
| 3 | Object form: numeric `from`/`to` select Solid | Documented: the object form takes names (`"10~20r"` covers numeric ranges). Test added. |
| 4 | Array form: non-strings skipped, duplicates weigh more, draw happens at conversion (still per segment) | Documented in FX.h. |
| 5 | `{}` means any effect | Documented; test added. |
| 6 | Commit message implies URL-decoding everywhere; only `/win` requests are decoded | Reworded (`amend!` 3761d2ab8). |

## Commit 7: Show effects by name in the UI, from /json/fxmap (c3cbd48bc)

### Build

| Build | Flash | RAM | vs commit 6 (with fixups) |
|---|---|---|---|
| esp32dev_bench | 1,335,471 | 85,384 | +720 / 0 |
| nodemcuv2_160_bench | 921,427 | 45,256 | +688 / 0 |
| usermods (all, ESP32) | ok | | |
| `npm test` | pass | | |

(The flash numbers include the web UI change.)

### Tests

- `test_fx_names.py <ip> 7`: `/json/fxmap` equals `{name: {info: fxdata[i], id: i}}` built from `/json/effects` + `/json/fxdata` (221 entries on ESP32, 204 on ESP8266), also through a slow reader (5 chunks). The UDP check now waits until the receiver has been up 20 s (it missed the first packets right after the previous run's reboot once).
- New `test_fx_names_ui.js` (jsdom, installed in the scratchpad, loads the board's own UI page): one list item per fxmap entry, Solid first, sorted, names unique, no `RSVD`; the selected item follows the state (a runtime effect at index 256); clicking "Blink" and "FXN Runtime B" selects them on the board (the UI sends `{"seg":{"fx":"<name>"}}`); slider labels follow the metadata; no script errors. Needed a jsdom `innerText` polyfill (not a UI bug). Passes on both boards.
- Noted, unchanged: the UI shows a slider label's `=default` as part of the label ("Size=40"), as before; no core effect uses label defaults.

### Deviations from the design notes

- The UI is the donor branch's index.js change, adapted: the state's `"fx"` is still an index in this commit, so `readState()` maps it to a name (`fxName()`); commit 8 drops the mapping.

### Agent review (round 1)

Checked: `serveFxMap` chunking (partial elements never counted, closing brace once, `RESPONSE_TRY_AGAIN` when nothing fits), routing order, escaping (`esc()` for attributes and labels, `CSS.escape()` in selectors, `onClick` passes `this`), every former effect-id site in index.js (Solid first, 2D/1D filter, sticky Solid, legacy `<128` slider rule, `makePUtil`, simplified UI, `loadFX()` reload), web UI style rules.

| # | Finding | Disposition |
|---|---|---|
| 1 | Effect tooltip shows "(Blink)" instead of the index users rely on for the API | Fixed (065e02a84): `generateListItemHtml()` takes a `title` (default: id); effects pass their index. UI test checks the tooltip. |
| 2 | `data-opt` (effect metadata) inserted into HTML unescaped (pre-existing) | Fixed (065e02a84): `esc(effectPar)`; `dataset.opt` decodes it back. |
| 3 | Sticky check `id==0` is loose: a name like `" "` would be pinned | Fixed (065e02a84): strict per list. |
| 4 | Integer-like names (allowed above 65535) reorder object keys, breaking Solid-first | Fixed (065e02a84): the sorted list is an array of `[name, effect]` pairs. |
| 5 | Comment typo from the donor patch | Fixed (065e02a84) |

Round 2: all five confirmed.

## Commit 8: Serialize effects by name (708dbf297)

### Build

| Build | Flash | RAM | vs commit 7 (with fixups) |
|---|---|---|---|
| esp32dev_bench | 1,335,467 | 85,384 | −4 / 0 |
| nodemcuv2_160_bench | 921,347 | 45,256 | −80 / 0 |
| usermods (all, ESP32) | ok | | |
| `npm test` | pass | | |

### Tests

- `test_fx_names.py <ip> 8` (all stages; from stage 8 the script maps the state's name back to an index for the earlier checks): `/json/state`, `/json/si` and `/json` report `"fx"` as the name; the XML reply keeps the index; a saved preset (presets.json) stores `"fx":"FXN Runtime B"` and restores it; state round trip by name; UDP sync (receiver state mapped the same way). Pass on both boards.
- `test_fx_names_ui.js <ip> 8`: clicking an effect gives its name in the state; pass on both boards.
- `/json` with the maximum number of segments (ESP8266, 16, 10 KB document): with 16-character segment names the document is full at 16 segments and the `effects` array is dropped; without segment names all 16 fit. The base firmware (flashed for the comparison over OTA, then commit 8 restored) drops `effects` at the same point (16 named segments), so names in state don't move this existing limit.

### Agent review (round 1)

No remaining consumer of `"fx"` as a number in wled00/data, the firmware or in-tree usermods; `differs()` compares `EffectRef`s; playlists use preset ids; the preset editor shows JSON as text; WebSocket broadcasts are the same `serializeState()` output.

| # | Finding | Disposition |
|---|---|---|
| 1 | Downgrade note is accurate for core names only; usermod names starting with a digit, `r` or `~` select another effect on 16.x. The design's downgrade note was also wrong (only a *leading* `r` is random). | Message amended (`amend!` ba42241d9); design note corrected. |
| 2 | Name the main affected client (Home Assistant / python-wled) | Added to the message. |
| 3 | Names use JSON pool memory; a preset saved from a full document would store `"fx":null` silently | Not changed: measured above (no change to the limit); the key slot could already fail the same way before. A `pDoc->overflowed()` check in `savePreset()` would be a separate robustness change. |

## Commit 9 (optional): Add a deprecated shim for the old effect list API (26a0353fc)

### Build and tests

| Build | Flash | RAM | vs commit 8 |
|---|---|---|---|
| esp32dev_bench | 1,335,483 | 85,384 | +16 / 0 (unused shim functions are discarded) |
| nodemcuv2_160_bench | 921,427 | 45,256 | +80 / 0 (`JSON_mode_names` branch in `extractModeName()`) |
| usermods (all, ESP32) | ok, no deprecation warnings | | |

New out-of-tree test usermod `/workspaces/testing/usermods/fx_compat_test`, written against the old API and built in a separate env (`esp32dev_compat`, so its extra effect doesn't disturb the main suite): `strip.addEffect(255, …)`, `getModeCount()`, `getModeData()` (effect, gap = "RSVD"), `getModeDataSrc()`, `extractModeName(…, JSON_mode_names, …)`, `extractModeSlider()`, `extractModeDefaults()`; after the fixup also `getModeData(effectCurrent)`, `extractModeName(effectCurrent, …)` and the palette query (slider 255). Compiles with only the intended deprecation warnings; all 10 runtime checks pass on ESP32. Regression suites pass on both boards with the normal bench builds.

### Agent review

| # | Finding | Disposition |
|---|---|---|
| 1 | `uint8_t id = strip.addEffect(255, …)` silently becomes Solid (256 truncated to 0) | Deprecation text says so (307a84fa9); no shim can fix it. |
| 2 | Old display code passing `effectCurrent` to `getModeData()` / `extractModeName()` doesn't compile | Added `EffectRef` overloads (307a84fa9); integer arguments still pick the integer versions. |
| 3 | Differences from old values: `getModeData()` beyond the highest ("Solid"), `extractModeName()` of a gap ("RSVD"), palette query of `extractModeSlider()` | Matched (307a84fa9). Remaining (accepted): beyond the highest, `extractModeName()` writes "" instead of leaving `dest` untouched; the palette query returns "pal" also for an effect without metadata. |
| 4 | `getModeDataSrc()` keeps its array in RAM | Lifetime documented. |

## Commit 10: Register usermod effects at compile time (0f4aa299d)

### Build

| Build | Flash | RAM | vs commit 9 (with fixup) |
|---|---|---|---|
| esp32dev_bench | 1,335,727 | 85,384 | +244 / 0 (includes the test usermod's static effect) |
| nodemcuv2_160_bench | 921,707 | 45,256 | +280 / 0 |
| esp32dev_debug | ok | | |
| usermods (all, ESP32) | ok | | |

### Tests

- Test usermod gains a static effect `REGISTER_EFFECT(fxnEffectC, …)`. Both boards: "FXN Static C" at 256, runtime A/B at 257/258 (`u.fxnames [257, 258, 258, 256]`), name and metadata listed, selectable by name, `fxdef` loads its default, stepping core → static → runtime, fxmap lists it; all earlier stages pass (the test script now separates the first usermod index, 256, from the first runtime index).
- Debug-build check (`esp32dev_badstatic`: WLED_DEBUG plus `/workspaces/testing/usermods/fx_static_bad`, which statically registers "Blink" and "~"): serial log shows `WARNING: static effect with an invalid or duplicate name: Blink@!;!;;01` and `… ~@!;!;;01`.
- **Bug found and fixed before committing:** the first run printed `(null)` for every static entry although the ELF layout was right (`effects_begin` 0x3f4316a0, entries at a0 and a8, `effects_end` b0). GCC folded loads through `&effects_begin[i]` — a zero-length `static const` array with `= {}` — to zero. All accesses now go through `staticEffects()` / `staticCount()`, which pass the marker pointers through an empty `asm` barrier.
- Layout checked: Xtensa (above) and RISC-V (esp32c3dev build with three entries: begin 3c13f000, entries 000/008/010, end 018) — packed, no gaps.

### Agent review

| # | Finding | Disposition |
|---|---|---|
| 1 | The usermods dynarray (`um_manager.cpp`) iterates `DYNARRAY_BEGIN(usermods)` the same way: same latent folding UB, works today by luck | Out of scope for this series (dynarray.h / usermod manager): flagged to the user as a separate change. |
| 2 | No-gap layout untested on RISC-V | Checked on esp32c3 (above); the debug check now also reports malformed entries (null data/fcn) (7e079c1ac). |
| 3 | `REGISTER_EFFECT` in a header registers the effect once per including file | Comment says "one .cpp file, not a header" (7e079c1ac). |
| 4 | Bad static names stay registered in release builds | Consistent with the design ("duplicates not supported"); a duplicate of a core name is reachable by index only. |

## Commit 11: Register usermod effects at compile time where possible (821794d78)

user_fx (8), PS_Comet, pov_display, usermod_v2_animartrix (51) move from `Effects::addEffect()` in `setup()` to `REGISTER_EFFECT`; Temperature and pixels_dice_tray register conditionally and keep `addEffect()`. The user_fx README shows the new registration.

- Build: usermods (all, ESP32) ok.
- Test (`esp32dev_umfx`: bench + user_fx + PS_Comet, ESP32): all 9 effects listed at 256–264, before the test usermod's (265–267); "Diffusion Fire", "PS Comet", "Ants", "Lava Lamp" select by name and render, no reboot. Observed: the linker places one file's entries in reverse declaration order, so the generated comment says the indices "follow link order".

Agent review of commit 11: no findings (declaration order, no `#if` guards, nothing conditional moved, README accurate).

## Final checks (whole series)

### CodeRabbit

- Commit 8 (base 065e02a84, head ba42241d9): 3 findings. pixelforge keeps the name in `dataset.fx` and the deserializer accepts names in object and array segment requests (both refuted: code and tests); "preserve the numeric `fx`" — the breaking change is the deliberate purpose of commit 8, documented in the message and release notes.
- Commit 9 (base b712784e9, head 307a84fa9): 1 finding, valid: storing a runtime index in a byte doesn't always select Solid (257 → 1, an unrelated effect). Deprecation text corrected (1bd377013).
- Commit 10 (base 307a84fa9, head 0f4aa299d): 1 finding, valid: `REGISTER_EFFECT(x, fcn, nullptr)` compiled. Now a compile-time `static_assert` (b4a71f32e, verified to fire; no `-Waddress` warnings for valid registrations).
- Whole series without design notes (base 8122976c6): 3 findings. An explicit `null` in the object form is treated like a missing key (kept: consistent with `"fx":null` meaning no change); "does the state serialize names" and "pixels_dice_tray null entries" (both refuted, as before).

### Agent review of the whole series

Stale comments from intermediate commits (FX.h list header and iterator, FX.cpp table, `coreIndex()` naming DMX) fixed (daaf31349, 4d0fe3a88); `DEFAULT_MODE` back in the compatibility shim (09acec9f4); `isRegistrable()` marked internal. For the PR description: total flash/RAM cost (below), the generic global names `Effect` / `Effects`, and the expected "split this PR" discussion (commits 1–7 are non-breaking; 8 is the wire break; 9–11 are optional/independent).

Out of scope, flagged: the usermods dynarray (`um_manager.cpp`) iterates `DYNARRAY_BEGIN(usermods)` the same way that broke in commit 10's debug check; a fix belongs in dynarray.h.

### Fold test and bisect builds

The fold was tested in a throwaway worktree (`/workspaces/WLED-fx-names-sq`, branch `fx-names-sqtest`). Some code fixups also carry review-log changes (55607b53c), so drop `docs/temp` from every commit first, then autosquash, dropping the commits that became empty but keeping the empty `amend!` commits (`fixup -C` lines), which carry the reworded messages:

```sh
git filter-branch -f --index-filter 'git rm -r --cached -q --ignore-unmatch docs/temp' 8122976c6..HEAD
GIT_SEQUENCE_EDITOR=<drop_empty_picks.sh> GIT_EDITOR=: git rebase -i --autosquash --keep-empty 8122976c6
```

(`drop_empty_picks.sh`: comment out `pick`/`fixup` lines of empty commits, keep `fixup -C` lines; copy in `/workspaces/testing/drop_empty_picks.sh`.) Result: 11 commits, code identical to the branch tip, amended messages present, no leftover `fixup!`/`amend!` markers. Every one of the 11 folded commits builds for `esp32dev` and `nodemcuv2_160` (bisectable). The last three comment fixups (daaf31349, 09acec9f4, 4d0fe3a88) came after the fold test; they change comments and add one macro.

### Size (plain release envs, no test usermods)

| Build | Base (8122976c6) | Series | Δ |
|---|---|---|---|
| esp32dev flash | 1,330,171 | 1,334,183 | +4,012 |
| esp32dev RAM | 85,232 | 85,248 | +16 |
| nodemcuv2_160 flash | 912,237 | 917,801 | +5,564 |
| nodemcuv2_160 RAM | 45,072 | 45,116 | +44 |

Other RAM effects: `Segment` +4 bytes each; usermod effects registered with `REGISTER_EFFECT` use no RAM (61 in-tree effects moved; about 16 bytes each before).

### Final run

Both boards on the series tip: `test_fx_names.py <ip> 10` (all stages), `test_fx_names_ui.js <ip> 8`, UDP sync — all pass.

## Rework after the overnight run: "ef" instead of names in "fx" (2026-12-25)

Backup of the state before this change: branch `fx-names-backup-pre-ef` (at ac2fad37f).

Discussion with the user: python-wled (Home Assistant) translates effect indices to and from names internally and has no path to accept a name in `"fx"`; requiring the integration to update is not acceptable. Keeping `"fx"` as the index and adding a read-only name (option "C") was rejected: the goal is to banish indices from public APIs, and clients mapping indices to names themselves is the long-standing problem. Decision: a new two-letter key **`"ef"`** (short keys keep flash cost down) carries the name, in state and presets; `"fx"` is deprecated, kept as the index in live state for old clients, removed later. Precedence when both arrive and disagree: **the changed argument wins** (fingerprinting the effect list was judged too complex); the remaining edge case is documented together with the preferred protocol (send only `"ef"`).

Implemented as fixup 343553aba and `amend!` 85f96a361 of commit 8 ("Add "ef": effects by name in state and presets"):
- `serializeSegment()`: `root["ef"] = seg.mode` (the converter writes the name); `root["fx"] = seg.mode.index()` unless `forPreset`.
- `deserializeSegment()`: `"ef"` and `"fx"` both through `EffectChange`; if both are present and `"ef"` doesn't change the effect but `"fx"` does, `"fx"` wins; otherwise `"ef"`.
- index.js reads `i.ef` and sends `{"ef": name}`; pixelforge reads/sends `ef`.

Tests (both boards, all stages): `/json/state`, `/json/si`, `/json`: `"ef"` is the name, `"fx"` the index; presets.json stores `"ef"` only and restores by name; `"ef"` accepts a name, an expression (`"~"`) and the array form; precedence: agree → that effect; stale echo (`"ef"` = current, `"fx"` changed) → `"fx"`; restore (both differ) → `"ef"`; relative `"fx":"~"` with an echoed `"ef"` steps; documented edge (`"ef"` current, stale `"fx"`) → `"fx"`. UI test: clicking sends `"ef"`, state shows both fields. npm test, usermods build pass.

| Build | Flash | RAM |
|---|---|---|
| esp32dev_bench | 1,335,923 (+196) | 85,384 |
| nodemcuv2_160_bench | 921,947 (+240) | 45,256 |

Reviews (agent, CodeRabbit) of this change are deferred to the end, at the user's request.

### Reviews of the "ef" rework

- CodeRabbit (base ac2fad37f, head 85f96a361): 0 findings.
- Agent: precedence code, playlist unload, `fxdef`, writers/readers, downgrade claim (16.x has no `"ef"` handling) all correct; python-wled ignores the new key (its base model forbids no extra keys) and live `"fx"` is unchanged.

| # | Finding | Disposition |
|---|---|---|
| 1 | Restoring full saved state from another build onto a device that already shows the saved effect selects the stale `"fx"` index (the documented edge case) — possibly more common than echo-and-edit clients | Design trade-off: raised with the user (rule unchanged pending their decision). |
| 2 | With a seg object and no id, one request can resolve differently per segment | Documented in the code comment (fixup 5c7bce42e) and the design notes. |
| 3 | python-wled parses preset segments (`Preset.segments`, `effect_id` alias `"fx"`, default 0): presets written by this version show effect 0 there (display only; presets are applied by id) | Release-note item added to the design notes. |
| 4 | python-wled's `"fx"` field is typed `int | str`; the precise statement is that it maps effects by integer index | Design notes reworded. |
| 5 | Comments fine | — |

### Decision on agent finding 1 (restore onto the same effect)

User decision: keep "changed argument wins" for live API requests, make **presets always privilege `"ef"`** (saving already omits `"fx"`; loading now ignores the precedence rule and lets `"ef"` win), and accept that automations sending both keys may see the wrong usermod effect after a firmware update that moved its index (documented: send only `"ef"`). Checked first that nothing in `state` can disambiguate a stored state from an echo (no build identity or timestamp in `/json/state`; build identity only in `info`).

Implemented: fixup (json.cpp: `!presetId` guard on the precedence rule) and `amend!` of commit 8's message. Test: a presets.json uploaded with `{"ef":"Blink","fx":5}` for preset 248, loaded while the segment shows Blink, stays on Blink (the same pair via the live API selects 5, the documented edge case). All stages pass on both boards.

Reviews of the preset change: agent — guard correct (only `handlePresets()` passes a non-zero `presetId`, for preset-file content including playlists, `"ps"` and the temporary preset 255; `"win"` goes through `handleSet()` and never reaches `deserializeSegment()`); noted that a hand-made preset with `{"ef":…, "fx":"~"}` now ignores the relative `"fx"`, consistent with the rule. CodeRabbit (base 85f96a361, head 9edfe5ca8): 1 finding — the design notes stated the precedence rule before the preset exception; reworded ("a live API request (not a preset)").

## The wled namespace (2026-12-25)

User decision: put the new types in `wled::` (generic global names `Effect`/`Effects` would draw review comments; WLED is moving towards a `wled::` namespace). Backup of the state before: branch `fx-names-backup-pre-ns`.

Factored into the early commits by rewriting every commit of 8122976c6..fx-names through a deterministic source transform (`/workspaces/testing/fxnames_ns_transform.py`; rebuild script `fxnames_ns_rewrite.sh`): FX.h wraps the effect block in `namespace wled` (REGISTER_EFFECT's body fully qualified), Effects.cpp is wrapped except its global compatibility section, fcn_declare.h forward-declares `namespace wled { class EffectRef; }`, and all other uses (core, wled.h, usermods, the user_fx README) get `wled::` — in code only, not comments or strings. Same messages and metadata; commit 1 (and its `amend!`) gain one sentence on the namespace. The fixup!/amend! structure is unchanged, so the series still folds the same way.

Checks: the transform is a no-op on the base tree and idempotent; the tip builds for esp32dev_bench, nodemcuv2_160_bench, esp32dev_compat, esp32dev_debug, esp32c3dev_static and usermods; the rewritten series folds into 11 commits identical to the tip. The out-of-tree test usermods were transformed the same way.

Reviews:
- CodeRabbit (namespace change only): 1 question — does `DECLARE_DYNARRAY` inside a namespace break the linker script? Refuted: entries are collected by section name (`KEEP(*(SORT(.dynarray.*)))`), not symbol names; every configuration links, including the RISC-V cross-file check.
- Agent: lookup sound (hidden friends and ArduinoJson converters found by ADL; `operator-` and the friend `convertFromJson` match; `wled::Effects::coreTable` defined with its qualified name; macro hygienic); the transform can't have changed an intermediate commit's meaning. Findings: (1) deprecation messages named unqualified APIs — qualified (fixup of commit 9); (2) the `REGISTER_EFFECT` comment users copy now says `wled::Effects::addEffect()` and "any namespace" (fixup of commit 10); (3) style: keep full qualification (matches `BusManager::`/`PinManager::` usage; no `using namespace` in the base tree) — kept; (4) PR-time note: `effectCurrent` stays a global of type `wled::EffectRef` (the legacy globals would move with the server API refactor).

Final checks after the namespace fixups: every one of the 11 folded (namespaced) commits builds for esp32dev and nodemcuv2_160; on both boards `test_fx_names.py … 10` and `test_fx_names_ui.js … 8` pass with the namespaced tip; the old-API compat build shows 14 deprecation warnings, all naming `wled::` replacements.
