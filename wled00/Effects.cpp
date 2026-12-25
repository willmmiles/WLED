#include "wled.h"
#include <new>

namespace wled {

/*
 * Effect list
 * Core effects live in a table in flash (Effects::coreTable, see FX.cpp), indexed by FX_MODE_*.
 * Usermod effects registered with REGISTER_EFFECT() live in a dynamic array in flash, assembled by the
 * linker (dynarray.h); they take indices from 256, in link order.
 * Effects added at runtime (Effects::addEffect()) are kept in a list in RAM, which allocates nothing unless
 * an effect is added; they follow the static usermod effects. The list only grows, so an effect's index
 * never changes while the firmware runs.
 */

DECLARE_DYNARRAY(Effect, effects);  // static usermod effects (REGISTER_EFFECT())

// Runtime effect list; a function-local static so that it is constructed before first use
static std::vector<const Effect*>& runtimeEffects() {
  static std::vector<const Effect*> list;
  return list;
}

static constexpr EffectIndex USERMOD_INDEX_BASE = EFFECT_INDEX_NONE + 1;  // index of the first usermod effect: after the core range and the reserved 255

// The static usermod effects (in flash). The dynarray markers are empty arrays, so the compiler treats any element
// access through them as out of bounds and may fold the loads (to zero); the empty asm hides the pointers' origin.
static inline const Effect* staticEffects() {
  const Effect* first = DYNARRAY_BEGIN(effects);
  __asm__("" : "+r"(first));
  return first;
}
static inline size_t staticCount() {  // number of static usermod effects
  const Effect* end = DYNARRAY_END(effects);
  __asm__("" : "+r"(end));
  return end - staticEffects();
}

// Returns the core effect in a table slot, or nullptr if that slot is empty
static inline const Effect* coreEffect(size_t slot) {
  const Effect* effect = &Effects::coreTable.fx[slot];
  return effect->data ? effect : nullptr;
}

// Position of an address within an array of count Effects, or -1 (compared as integers: the arrays are unrelated objects)
static inline int positionIn(const Effect* effect, const Effect* array, size_t count) {
  uintptr_t address = reinterpret_cast<uintptr_t>(effect), start = reinterpret_cast<uintptr_t>(array);
  return (address >= start && address < start + count * sizeof(Effect)) ? (address - start) / sizeof(Effect) : -1;
}

const Effect* Effects::fromIndex(EffectIndex index) {
  if (index < MODE_COUNT) {
    for (size_t slot = index; slot < MODE_COUNT; slot++) {  // a missing core effect selects the next core effect
      const Effect* effect = coreEffect(slot);
      if (effect) return effect;
    }
    return nullptr;
  }
  if (index < USERMOD_INDEX_BASE) return nullptr;  // between the core table and the usermod effects, or the reserved 255
  size_t position = index - USERMOD_INDEX_BASE;
  if (position < staticCount()) return &staticEffects()[position];
  position -= staticCount();
  const auto& list = runtimeEffects();
  return position < list.size() ? list[position] : nullptr;
}

EffectIndex Effects::indexOf(const Effect* effect) {
  int position = positionIn(effect, coreTable.fx, MODE_COUNT);
  if (position >= 0) return position;
  position = positionIn(effect, staticEffects(), staticCount());
  if (position >= 0) return USERMOD_INDEX_BASE + position;
  const auto& list = runtimeEffects();
  for (size_t i = 0; i < list.size(); i++) {
    if (list[i] == effect) return USERMOD_INDEX_BASE + staticCount() + i;
  }
  return EFFECT_INDEX_NONE;
}

EffectIndex Effects::getHighestIndex() {
  size_t usermodCount = staticCount() + runtimeEffects().size();
  return usermodCount == 0 ? MODE_COUNT - 1 : USERMOD_INDEX_BASE + usermodCount - 1;
}

const Effect* Effects::find(std::string_view name) {
  if (name.empty()) return nullptr;
  for (const Effect* effect : all()) {
    const char* data = effect->data;  // compared in place: reject on the first character, then the rest, then the end of the name
    if (data[0] != name[0]) continue;
    size_t i = 1;
    while (i < name.size() && data[i] != '\0' && data[i] != '@' && data[i] == name[i]) i++;  // the name ends at '@' or NUL
    if (i == name.size() && (data[i] == '@' || data[i] == '\0')) return effect;
  }
  return nullptr;
}

// True if an effect may use this name: not empty, not an effect expression, and not used by another effect
static bool isValidNewName(std::string_view name, const Effect* self = nullptr) {
  if (name.empty() || EffectChange::fromExpression(name)) return false;
  const Effect* existing = Effects::find(name);
  return !existing || existing == self;
}

const Effect* Effects::addEffect(const Effect* effect) {
  if (!effect || !effect->data || !effect->fcn) return nullptr;
  if (!isValidNewName(effect->name())) {  // names identify effects: they must be unique and unambiguous
    DEBUG_PRINTF_P(PSTR("WARNING: invalid or duplicate effect name, could not add effect: %s\n"), effect->data);
    return nullptr;
  }
  auto& list = runtimeEffects();
  if (USERMOD_INDEX_BASE + staticCount() + list.size() >= UINT16_MAX) {  // indices must fit an EffectIndex (and leave UINT16_MAX unused, so loops up to the highest index end)
    DEBUG_PRINTF_P(PSTR("WARNING: effect list full, could not add effect: %s\n"), effect->data);
    return nullptr;
  }
  list.push_back(effect);
  return effect;
}

const Effect* Effects::addEffect(const char* data, effect_function fcn) {
  if (!data || !fcn) return nullptr;
  const Effect* effect = new (std::nothrow) Effect(data, fcn);  // never freed: effects stay registered
  if (!effect) return nullptr;
  if (!addEffect(effect)) {
    delete effect;
    return nullptr;
  }
  return effect;
}

#ifdef WLED_DEBUG
void Effects::reportInvalidStaticEffects() {
  // static usermod effects come from separate translation units, so their names can't be checked at compile time
  for (size_t position = 0; position < staticCount(); position++) {
    const Effect* effect = &staticEffects()[position];
    if (!effect->data || !effect->fcn) { DEBUG_PRINTF_P(PSTR("WARNING: malformed static effect entry %u (section padding?)\n"), (unsigned)position); continue; }
    if (!isValidNewName(effect->name(), effect)) DEBUG_PRINTF_P(PSTR("WARNING: static effect with an invalid or duplicate name: %s\n"), effect->data);
  }
}
#endif

const char* Effects::standardSliderLabel(unsigned slider) {
  switch (slider) {
    case 0:  return "FX Speed";
    case 1:  return "FX Intensity";
    case 2:  return "FX Custom 1";
    case 3:  return "FX Custom 2";
    case 4:  return "FX Custom 3";
    default: return "FX Custom";
  }
}

// Iteration: positions 0..MODE_COUNT-1 are core table slots (empty ones are skipped), then the static usermod
// effects, then the runtime list (indices from USERMOD_INDEX_BASE on)
Effects::Iterator::Iterator(size_t position) : _position(position) {
  while (_position < MODE_COUNT && !coreEffect(_position)) ++_position;
}

const Effect* Effects::Iterator::operator*() const {
  if (_position < MODE_COUNT) return &coreTable.fx[_position];
  size_t position = _position - MODE_COUNT;
  if (position < staticCount()) return &staticEffects()[position];
  return runtimeEffects()[position - staticCount()];
}

Effects::Iterator& Effects::Iterator::operator++() {
  *this = Iterator(_position + 1);
  return *this;
}

EffectIndex Effects::Iterator::index() const {
  return (_position < MODE_COUNT) ? _position : USERMOD_INDEX_BASE + (_position - MODE_COUNT);
}

Effects::Iterator Effects::Range::begin() const { return Iterator(0); }
Effects::Iterator Effects::Range::end() const { return Iterator(MODE_COUNT + staticCount() + runtimeEffects().size()); }


/*
 * Effect metadata accessors
 * data is in flash; on ESP8266 the byte reads below rely on the unaligned/byte access exception handler.
 */

std::string_view Effect::sliderLabel(unsigned slider) const {
  // slider labels are the comma-separated list between '@' and the first ';'
  const char* at = data;
  while (*at != '\0' && *at != '@') at++;
  const char* sectionEnd = at;
  if (*at == '@') {
    sectionEnd = at + 1;
    while (*sectionEnd != '\0' && *sectionEnd != ';') sectionEnd++;
  }
  if (*at != '@' || *sectionEnd != ';') return (slider < 2) ? "!" : "";  // no slider data: speed and intensity only
  const char* label = at + 1;
  for (unsigned i = 0; i < slider; i++) {
    while (label < sectionEnd && *label != ',') label++;
    if (label >= sectionEnd) return "";  // fewer sliders than requested
    label++;  // skip ','
  }
  const char* labelEnd = label;
  while (labelEnd < sectionEnd && *labelEnd != ',' && *labelEnd != '=') labelEnd++;  // a label may carry "=default"
  return std::string_view(label, labelEnd - label);
}

int Effect::defaultValue(std::string_view key) const {
  // defaults are the comma-separated "key=value" list after the last ';' (e.g. "Juggle@!,Trail;!,!,;!;012;sx=16,ix=240")
  const char* section = nullptr;
  for (const char* c = data; *c != '\0'; c++) if (*c == ';') section = c + 1;
  if (!section) return -1;
  while (*section != '\0') {
    const char* itemEnd = section;
    while (*itemEnd != '\0' && *itemEnd != ',') itemEnd++;
    const char* equals = section;
    while (equals < itemEnd && *equals != '=') equals++;
    if (equals < itemEnd && std::string_view(section, equals - section) == key) return atoi(equals + 1);
    section = (*itemEnd == ',') ? itemEnd + 1 : itemEnd;
  }
  return -1;
}


/*
 * EffectRef
 */

const Effect* EffectRef::resolve(int index) {
  const Effect* effect = (index >= 0 && index <= UINT16_MAX) ? Effects::fromIndex(index) : nullptr;
  return effect ? effect : solid();
}

uint8_t EffectRef::coreIndex() const {
  EffectIndex idx = index();
  return (idx < EFFECT_INDEX_NONE) ? idx : EFFECT_INDEX_NONE;
}

// Position of an effect among the existing effects (in index order), and the number of existing effects
static size_t effectPosition(const Effect* effect, size_t& count) {
  size_t position = 0;
  count = 0;
  for (const Effect* e : Effects::all()) {
    if (e == effect) position = count;
    count++;
  }
  return position;
}

EffectRef& EffectRef::step(int steps, bool backward) {
  size_t count;
  size_t position = effectPosition(_effect, count);
  int offset = steps % (int)count;  // reduced first: no overflow for any steps
  if (backward) offset = -offset;
  int target = ((int)position + offset) % (int)count;  // wrap around in both directions
  if (target < 0) target += count;
  for (const Effect* e : Effects::all()) {
    if (target-- == 0) { _effect = e; break; }
  }
  return *this;
}

int operator-(EffectRef a, EffectRef b) {
  size_t count;
  return (int)effectPosition(a._effect, count) - (int)effectPosition(b._effect, count);
}


/*
 * EffectChange
 */

EffectChange EffectChange::fromString(std::string_view str) {
  if (str.empty()) return EffectChange();
  if (auto expression = fromExpression(str)) return *expression;  // first: no name is an expression, and it saves scanning the names
  if (const Effect* effect = Effects::find(str)) return absolute(Effects::indexOf(effect));
  return absolute(FX_MODE_STATIC);
}

EffectRef EffectChange::apply(EffectRef current) const {
  switch (_kind) {
    case Kind::None:     return current;
    case Kind::Absolute: return EffectRef((unsigned)_index);
    default: break;
  }
  // candidates: the existing effects (in index order), or those with index in [_first, _last]
  auto isCandidate = [this](EffectIndex index) { return !_inRange || (index >= _first && index <= _last); };
  int count = 0, position = -1;  // number of candidates; position of current among them (-1: not a candidate)
  for (auto effect = Effects::all().begin(), end = Effects::all().end(); effect != end; ++effect) {
    if (!isCandidate(effect.index())) continue;
    if (*effect == current.get()) position = count;
    count++;
  }
  if (count == 0) return current;  // empty range: no change
  int target;
  if (_kind == Kind::Random) {
    target = hw_random16(count);
  } else if (_steps == 0) {
    return current;
  } else if (position < 0) {
    target = (_steps > 0) ? 0 : count - 1;  // from outside the range: its first / last effect
  } else if (_stepMode == StepMode::Cycle) {
    target = (position + _steps % count + count) % count;
  } else if (_stepMode == StepMode::WrapAtEnd && _steps > 0 && position == count - 1) {
    target = 0;
  } else if (_stepMode == StepMode::WrapAtEnd && _steps < 0 && position == 0) {
    target = count - 1;
  } else {
    int reached = position + _steps;  // Stop (and WrapAtEnd away from the ends): stop at the first / last effect
    target = (reached < 0) ? 0 : (reached >= count ? count - 1 : reached);
  }
  for (auto effect = Effects::all().begin(), end = Effects::all().end(); effect != end; ++effect) {
    if (isCandidate(effect.index()) && target-- == 0) return *effect;
  }
  return current;
}

void convertFromJson(JsonVariantConst src, EffectChange& dst) {
  if (src.is<JsonInteger>()) {
    JsonInteger number = src.as<JsonInteger>();
    if (number >= 0) dst = EffectChange::absolute(number > UINT16_MAX ? EFFECT_INDEX_NONE : number);  // too large: no such effect (Solid)
    else dst = EffectChange();  // negative: no change (e.g. {"fx":-1})
  } else if (src.is<JsonUInt>()) {
    dst = EffectChange::absolute(EFFECT_INDEX_NONE);  // beyond JsonInteger: no such effect (Solid)
  } else if (src.is<const char*>()) {
    const char* str = src.as<const char*>();
    dst = EffectChange::fromString(std::string_view(str, strlen(str)));
  } else if (src.is<JsonArrayConst>()) {
    // one pass, reservoir sampling: each known name is kept with probability 1/(number of known names so far)
    const Effect* chosen = nullptr;
    unsigned known = 0;
    for (JsonVariantConst item : src.as<JsonArrayConst>()) {
      const char* name = item.is<const char*>() ? item.as<const char*>() : nullptr;
      const Effect* candidate = name ? Effects::find(std::string_view(name, strlen(name))) : nullptr;
      if (candidate && hw_random16(++known) == 0) chosen = candidate;
    }
    dst = EffectChange::absolute(chosen ? Effects::indexOf(chosen) : FX_MODE_STATIC);
  } else if (src.is<JsonObjectConst>()) {
    JsonObjectConst range = src.as<JsonObjectConst>();
    auto bound = [&range](const char* key, EffectIndex missing, EffectIndex& index) {  // false for an unknown name
      JsonVariantConst value = range[key];
      if (value.isNull()) { index = missing; return true; }
      const char* name = value.as<const char*>();
      const Effect* effect = name ? Effects::find(std::string_view(name, strlen(name))) : nullptr;
      if (effect) index = Effects::indexOf(effect);
      return effect != nullptr;
    };
    JsonVariantConst pickValue = range["pick"];
    std::string_view pick = pickValue | "r";
    bool pickValid = (pickValue.isNull() || pickValue.is<const char*>()) && (pick == "r" || pick == "~" || pick == "~-");
    EffectIndex first, last;
    if (!bound("from", 0, first) || !bound("to", Effects::getHighestIndex(), last) || !pickValid) {
      dst = EffectChange::absolute(FX_MODE_STATIC);  // unknown name or pick
      return;
    }
    dst = (pick == "r") ? EffectChange::random() : *EffectChange::fromExpression(pick);
    dst._inRange = true;
    dst._first = first;
    dst._last = last;
  } else {
    dst = EffectChange();
  }
}

bool canConvertFromJson(JsonVariantConst src, const EffectChange&) {
  return src.is<JsonInteger>() || src.is<JsonUInt>() || src.is<const char*>() || src.is<JsonArrayConst>() || src.is<JsonObjectConst>();
}


/*
 * Compile-time checks of EffectRef's conversions and operators (FX.h): what old code that held an effect
 * index may still do, and what must not compile. They must hold under C++17 (ESP8266) and C++20 (ESP32).
 */
namespace {
  template <typename A, typename B, typename = void> struct CanEqual : std::false_type {};
  template <typename A, typename B> struct CanEqual<A, B, std::void_t<decltype(std::declval<A>() == std::declval<B>())>> : std::true_type {};
  template <typename A, typename B, typename = void> struct CanLess : std::false_type {};
  template <typename A, typename B> struct CanLess<A, B, std::void_t<decltype(std::declval<A>() < std::declval<B>())>> : std::true_type {};
  template <typename A, typename = void> struct CanModulo : std::false_type {};
  template <typename A> struct CanModulo<A, std::void_t<decltype(std::declval<A&>() %= 2)>> : std::true_type {};

  static_assert(std::is_convertible<int, EffectRef>::value, "an index (FX_MODE_*) selects an effect");
  static_assert(std::is_convertible<uint16_t, EffectRef>::value, "EffectIndex selects an effect");
  static_assert(std::is_convertible<unsigned, EffectRef>::value, "unsigned selects an effect");
  // uint32_t: unsigned int on ESP8266 (selects an effect), unsigned long on ESP32 (ambiguous: use Effects::fromIndex())
  static_assert(std::is_convertible<const Effect*, EffectRef>::value, "lookups compose: setMode(Effects::fromIndex(i))");
  static_assert(std::is_convertible<std::nullptr_t, EffectRef>::value, "nullptr gives Solid");
  static_assert(!std::is_convertible<uint8_t, EffectRef>::value, "a byte must go through Effects::fromIndex()");
  static_assert(!std::is_convertible<EffectRef, int>::value, "no conversion to an integer");
  static_assert(!std::is_convertible<EffectRef, uint8_t>::value, "no conversion to a byte");
  static_assert(!std::is_convertible<EffectRef, bool>::value, "no conversion to bool");
  static_assert(!std::is_convertible<EffectRef, const Effect*>::value, "no implicit conversion to a pointer");
  static_assert(CanEqual<EffectRef, EffectRef>::value && CanEqual<EffectRef, const Effect*>::value && CanEqual<const Effect*, EffectRef>::value, "comparison with effects");
  static_assert(CanEqual<EffectRef, int>::value && CanEqual<int, EffectRef>::value && CanEqual<EffectRef, uint8_t>::value && CanEqual<EffectRef, unsigned>::value, "comparison with indices");
  static_assert(CanLess<EffectRef, int>::value && CanLess<int, EffectRef>::value && CanLess<EffectRef, EffectRef>::value && CanLess<EffectRef, uint8_t>::value, "ordering by index");
  static_assert(!CanModulo<EffectRef>::value, "no index arithmetic");
  static_assert(std::is_same<decltype(std::declval<EffectRef>() + 1), EffectRef>::value && std::is_same<decltype(std::declval<EffectRef>() - std::declval<EffectRef>()), int>::value, "stepping");

  // literal 0 is also a null pointer constant: these must not be ambiguous
  [[maybe_unused]] void effectRefLiteralChecks(EffectRef ref) {
    ref = 0;
    ref = FX_MODE_STATIC;
    ref = nullptr;
    ref = EffectRef(0);
    bool result = (ref == 0) || (0 == ref) || (ref != FX_MODE_STATIC) || (ref < MODE_COUNT) || (ref >= 0) || (ref == nullptr);
    ++ref; --ref; ref += 2; ref -= 2; ref = ref + 1; ref = 1 + ref; ref = ref - 1;
    ref += INT_MAX; ref -= INT_MIN; ref = ref - INT_MIN;  // no overflow (steps are reduced modulo the effect count)
    (void)result;
  }
}

} // namespace wled


/*
 * Compatibility with code written for the effect list API before Effect and EffectRef (deprecated; see FX.h)
 */
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdeprecated-declarations"

const char JSON_mode_names[] PROGMEM = "[]";  // only its address is used: it selects effect names in extractModeName()

static const char _data_RESERVED[] PROGMEM = "RSVD";

// The effect at exactly this index (no index rule), or nullptr
static const wled::Effect* effectAtIndex(wled::EffectIndex index) {
  const wled::Effect* effect = wled::Effects::fromIndex(index);
  return (effect && wled::Effects::indexOf(effect) == index) ? effect : nullptr;
}

const char* WS2812FX::getModeData(unsigned id) const {
  if (id > wled::Effects::getHighestIndex()) return wled::Effects::coreTable.fx[FX_MODE_STATIC].data;  // as before: Solid beyond the highest index
  const wled::Effect* effect = effectAtIndex(id);
  return effect ? effect->data : _data_RESERVED;
}

const char** WS2812FX::getModeDataSrc() {
  static std::vector<const char*> modeData;  // rebuilt on each call: effects may have been added since
  modeData.resize(wled::Effects::getHighestIndex() + 1);
  for (size_t index = 0; index < modeData.size(); index++) modeData[index] = getModeData(index);
  return modeData.data();
}

wled::EffectIndex WS2812FX::addEffect(uint8_t, wled::effect_function fcn, const char* data) {
  const wled::Effect* effect = wled::Effects::addEffect(data, fcn);
  return effect ? wled::Effects::indexOf(effect) : wled::EFFECT_INDEX_NONE;
}

uint8_t extractModeName(wled::EffectRef effect, const char* src, char* dest, uint8_t maxLen) {
  if (src != JSON_mode_names) return extractModeName(effect.coreIndex(), src, dest, maxLen);
  std::string_view name = effect->name();
  size_t length = std::min(name.size(), (size_t)maxLen);
  snprintf_P(dest, maxLen + 1, PSTR("%.*s"), (int)length, name.data());
  return length;
}

uint8_t extractModeSlider(wled::EffectRef effect, uint8_t slider, char* dest, uint8_t maxLen, uint8_t* var) {
  if (slider == 255) {  // the palette: "pal", and its default in var
    snprintf_P(dest, maxLen, PSTR("pal"));
    const char* section = effect->data;  // the palette section follows the slider and color sections
    for (int separators = 0; *section && separators < 2; section++) if (*section == ';') separators++;
    if (var && *section) {
      const char* value = section;
      if (*value < '0' || *value > '9') while (*value && *value != ';' && *value != '=') value++;
      if (*value == '=') value++;
      if (*value >= '0' && *value <= '9') *var = atoi(value);
    }
    return strlen(dest);
  }
  std::string_view label = effect->sliderLabel(slider);
  if (var && label.data()[label.size()] == '=') *var = atoi(label.data() + label.size() + 1);  // a "label=default" value
  if (label == "!") label = wled::Effects::standardSliderLabel(slider);
  size_t length = std::min(label.size(), (size_t)maxLen - 1);
  snprintf_P(dest, maxLen, PSTR("%.*s"), (int)length, label.data());
  return length;
}

int16_t extractModeDefaults(wled::EffectRef effect, const char* segVar) {
  return effect->defaultValue(segVar ? segVar : "");
}

#pragma GCC diagnostic pop
