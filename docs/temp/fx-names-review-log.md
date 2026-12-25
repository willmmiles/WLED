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
