#include "wled.h"
#include "FX.h"
#include <new>

// Namespace Effects: Global effects list
// Built-in effects are stored in a table in flash (Effects::builtinEffects, see FX.cpp), indexed by id.
// Effects added at runtime are tracked in a list in RAM, which stays empty (no heap) unless usermods add effects.
// Construct-on-first-use idiom to avoid static initialization fiasco with WS2812FX
static std::vector<const Effect*>& _runtimeEffectsList() {
  static std::vector<const Effect*> _g;
  return _g;
};

// Highest used effect ID
static uint8_t _highestId = MODE_COUNT - 1;

static inline const Effect* _builtinEffect(size_t index) {
  const Effect* e = &Effects::builtinEffects[index];
  return e->data ? e : nullptr;  // empty slots have no data
}

// Returns nullptr if no effect has the given id
static const Effect* _findEffect(uint8_t id) {
  if (id == Effects::NO_ID) return nullptr;
  if (id < MODE_COUNT) {
    const Effect* e = _builtinEffect(id);
    if (e) return e;
  }
  for (const Effect* e : _runtimeEffectsList()) {
    if (Effects::getIdForEffect(e) == id) return e;
  }
  return nullptr;
}

// Returns nullptr if no effect has the given name (name_len characters, without the "@..." data)
static const Effect* _findEffectByName(const char* name, size_t len) {
  for (const Effect* e : Effects::all()) {
    if (strncmp_P(name, e->data, len) == 0) {
      char next = e->data[len];
      if ((next == '@') || (next == 0)) return e;
    }
  }
  return nullptr;
}

bool Effects::addEffect(const Effect* new_effect) {
  if (!new_effect) return false;
  auto id = getIdForEffect(new_effect);
  if (_findEffect(id)) {
    DEBUG_PRINTF_P("WARNING: effect id %u already in use, could not add effect: ", id);
    DEBUG_PRINTLN(new_effect->data);
    return false;
  }
  char name[128];
  size_t name_len = new_effect->getName(name, sizeof(name));
  if (_findEffectByName(name, name_len)) { // names identify effects in the JSON API, so they must be unique
    DEBUG_PRINT("WARNING: effect name already in use, could not add effect: ");
    DEBUG_PRINTLN(new_effect->data);
    return false;
  }
  _runtimeEffectsList().push_back(new_effect);
  if (id != NO_ID && id > _highestId) {
    _highestId = id;
  }
  return true;
}

uint8_t Effects::addEffect(const char *mode_name, effect_function mode_fn, uint8_t id) {
  if (id == NO_ID) { // find next available id
    for (unsigned i = 1; i < NO_ID; ++i) {
      if (!_findEffect(i)) { id = i; break; }
    }
    if (id == NO_ID) {
      DEBUG_PRINT("WARNING: effect list full, could not add effect: ");
      DEBUG_PRINTLN(mode_name);
      return NO_ID;
    }
  } else if (_findEffect(id)) {
    return NO_ID; // do not overwrite an already added effect
  }

  const Effect* new_effect = new(std::nothrow) Effect { mode_name, mode_fn, id };
  if (!new_effect || !addEffect(new_effect)) {
    delete new_effect;
    return NO_ID;
  }
  return id;
}

const Effect* Effects::getEffectByName(const char* name, size_t len) {
  const Effect* e = _findEffectByName(name, len);
  return e ? e : &builtinEffects[0]; // set solid mode, always the first element of the list
}

const Effect* Effects::getEffectById(uint8_t id) {
  const Effect* e = _findEffect(id);
  return e ? e : &builtinEffects[0]; // set solid mode, always the first element of the list
}

const Effect* Effects::getEffectByLegacyId(uint8_t id) {
  unsigned candidate = id;
  while (candidate <= _highestId && !_findEffect(candidate)) ++candidate; // skip unused ids
  return getEffectById(candidate); // Solid if past the highest id
}

const Effect* Effects::getNextEffect(const Effect* effect, bool wrap) {
  auto range = all();
  for (auto it = range.begin(); it != range.end(); ++it) {
    if (*it != effect) continue;
    ++it;
    if (it != range.end()) return *it;
    return wrap ? *range.begin() : effect;
  }
  return *range.begin(); // unknown effect: start from the beginning
}

const Effect* Effects::getPreviousEffect(const Effect* effect, bool wrap) {
  const Effect* previous = nullptr;
  const Effect* last = nullptr;
  for (const Effect* e : all()) {
    if (e == effect) {
      if (previous) return previous;
      if (!wrap) return effect;
    }
    previous = e;
    last = e;
  }
  return last; // first effect wrapped around, or unknown effect
}

const Effect* Effects::getRandomEffect() {
  size_t skip = hw_random16(getCount());
  for (const Effect* e : all()) {
    if (skip-- == 0) return e;
  }
  return &builtinEffects[0];
}

const Effect* Effects::findEffectByName(const char* name) {
  return _findEffectByName(name, strlen(name));
}

// Position of an effect in registry order, or SIZE_MAX if it is not registered
static size_t _registryIndex(const Effect* effect) {
  size_t index = 0;
  for (const Effect* e : Effects::all()) {
    if (e == effect) return index;
    ++index;
  }
  return SIZE_MAX;
}

// Effect at a position in registry order; Solid if past the end
static const Effect* _registryAt(size_t index) {
  for (const Effect* e : Effects::all()) {
    if (index-- == 0) return e;
  }
  return &Effects::builtinEffects[0];
}

const Effect* Effects::pickEffect(const Effect* first, const Effect* last, const Effect* current, Pick pick) {
  size_t lo = first ? _registryIndex(first) : 0;
  size_t hi = last ? _registryIndex(last) : getCount() - 1;
  if (lo == SIZE_MAX || hi == SIZE_MAX) return nullptr; // not registered
  if (lo > hi) std::swap(lo, hi);
  size_t pos = _registryIndex(current);
  bool inRange = pos >= lo && pos <= hi; // SIZE_MAX (unregistered) is never in range
  switch (pick) {
    case Pick::Next:     pos = (inRange && pos < hi) ? pos + 1 : lo; break; // outside the range: start at its beginning
    case Pick::Previous: pos = (inRange && pos > lo) ? pos - 1 : hi; break; // outside the range: start at its end
    default:             pos = lo + hw_random16(hi - lo + 1); break;
  }
  return _registryAt(pos);
}

uint8_t Effects::getHighestId() { return _highestId; };

size_t Effects::getCount() {
  size_t count = _runtimeEffectsList().size();
  for (size_t i = 0; i < MODE_COUNT; ++i) if (_builtinEffect(i)) ++count;
  return count;
}

size_t Effects::getCapacity() { return _runtimeEffectsList().capacity(); }

// Range interface: for (const Effect* effect : Effects::all())
// Iterates the populated slots of the built-in table, then the runtime list
Effects::iterator::iterator(size_t index) : _index(index) {
  while (_index < MODE_COUNT && !_builtinEffect(_index)) ++_index; // skip empty built-in slots
}

const Effect* Effects::iterator::operator*() const {
  return (_index < MODE_COUNT) ? &builtinEffects[_index] : _runtimeEffectsList()[_index - MODE_COUNT];
}

Effects::iterator& Effects::iterator::operator++() {
  *this = iterator(_index + 1);
  return *this;
}

Effects::iterator Effects::asRange::begin() { return iterator(0); }
Effects::iterator Effects::asRange::end() { return iterator(MODE_COUNT + _runtimeEffectsList().size()); }


// Effect parsing utilities
String Effect::getName() const {
#ifdef ESP8266
  char lineBuffer[256];
  strncpy_P(lineBuffer, data, sizeof(lineBuffer)/sizeof(char)-1);
  lineBuffer[sizeof(lineBuffer)/sizeof(char)-1] = '\0'; // terminate string
  char* p = strchr(lineBuffer, '@');
  if (p) {
    *p = '\0'; // terminate there
  }
  return String(lineBuffer);
#else
  const char* p = strchr(data, '@');
  if (p) {
    return String(data, p - data);
  } else {
    return String(data);
  }
#endif
}

size_t Effect::getName(char* dest, size_t dest_size) const {
  if (!dest_size) return 0;
  char lineBuffer[256];
  strncpy_P(lineBuffer, data, sizeof(lineBuffer)/sizeof(char)-1);
  lineBuffer[sizeof(lineBuffer)/sizeof(char)-1] = '\0'; // terminate string
  size_t j = 0;
  for (; j < dest_size - 1; j++) {
    if (lineBuffer[j] == '\0' || lineBuffer[j] == '@') break;
    dest[j] = lineBuffer[j];
  }
  dest[j] = 0; // terminate string
  return strlen(dest);
}
