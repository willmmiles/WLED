
#include "wled.h"
#include "json_chunked.h"

using namespace json_chunked;

#define JSON_PATH_STATE      1
#define JSON_PATH_INFO       2
#define JSON_PATH_STATE_INFO 3
#define JSON_PATH_NODES      4
#define JSON_PATH_PALETTES   5
#define JSON_PATH_FXDATA     6
#define JSON_PATH_NETWORKS   7
#define JSON_PATH_EFFECTS    8

/*
 * JSON API (De)serialization
 */
namespace {
  typedef struct {
    uint32_t colors[NUM_COLORS];
    uint16_t start;
    uint16_t stop;
    uint16_t offset;
    uint16_t grouping;
    uint16_t spacing;
    uint16_t startY;
    uint16_t stopY;
    uint16_t options;
    uint8_t  mode;
    uint8_t  palette;
    uint8_t  opacity;
    uint8_t  speed;
    uint8_t  intensity;
    uint8_t  custom1;
    uint8_t  custom2;
    uint8_t  custom3;
    bool     check1;
    bool     check2;
    bool     check3;
  } SegmentCopy;

  uint8_t differs(const Segment& b, const SegmentCopy& a) {
    uint8_t d = 0;
    if (a.start != b.start)         d |= SEG_DIFFERS_BOUNDS;
    if (a.stop != b.stop)           d |= SEG_DIFFERS_BOUNDS;
    if (a.offset != b.offset)       d |= SEG_DIFFERS_GSO;
    if (a.grouping != b.grouping)   d |= SEG_DIFFERS_GSO;
    if (a.spacing != b.spacing)     d |= SEG_DIFFERS_GSO;
    if (a.opacity != b.opacity)     d |= SEG_DIFFERS_BRI;
    if (a.mode != b.mode)           d |= SEG_DIFFERS_FX;
    if (a.speed != b.speed)         d |= SEG_DIFFERS_FX;
    if (a.intensity != b.intensity) d |= SEG_DIFFERS_FX;
    if (a.palette != b.palette)     d |= SEG_DIFFERS_FX;
    if (a.custom1 != b.custom1)     d |= SEG_DIFFERS_FX;
    if (a.custom2 != b.custom2)     d |= SEG_DIFFERS_FX;
    if (a.custom3 != b.custom3)     d |= SEG_DIFFERS_FX;
    if (a.check1 != b.check1)       d |= SEG_DIFFERS_FX;
    if (a.check2 != b.check2)       d |= SEG_DIFFERS_FX;
    if (a.check3 != b.check3)       d |= SEG_DIFFERS_FX;
    if (a.startY != b.startY)       d |= SEG_DIFFERS_BOUNDS;
    if (a.stopY != b.stopY)         d |= SEG_DIFFERS_BOUNDS;

    //bit pattern: (msb first)
    // set:2, sound:2, mapping:3, transposed, mirrorY, reverseY, [reset,] paused, mirrored, on, reverse, [selected]
    if ((a.options & 0b1111111111011110U) != (b.options & 0b1111111111011110U)) d |= SEG_DIFFERS_OPT;
    if ((a.options & 0x0001U) != (b.options & 0x0001U))                         d |= SEG_DIFFERS_SEL;
    for (unsigned i = 0; i < NUM_COLORS; i++) if (a.colors[i] != b.colors[i])   d |= SEG_DIFFERS_COL;

    return d;
  }
}

static bool deserializeSegment(JsonObject elem, byte it, byte presetId = 0)
{
  byte id = elem["id"] | it;
  if (id >= WS2812FX::getMaxSegments()) return false;

  bool newSeg = false;
  int stop = elem["stop"] | -1;

  // append segment
  if (id >= strip.getSegmentsNum()) {
    if (stop <= 0) return false; // ignore empty/inactive segments
    strip.appendSegment(0, strip.getLengthTotal());
    id = strip.getSegmentsNum()-1; // segments are added at the end of list
    newSeg = true;
  }

  //DEBUG_PRINTLN(F("-- JSON deserialize segment."));
  Segment& seg = strip.getSegment(id);
  if (newSeg && presetId == 0) {
    seg.colors[0] = DEFAULT_COLOR; // set color of newly created segment to warm orange as an indicator to the user
  }
  // we do not want to make segment copy as it may use a lot of RAM (effect data and pixel buffer)
  // so we will create a copy of segment options and compare it with original segment when done processing
  SegmentCopy prev = {
    {seg.colors[0], seg.colors[1], seg.colors[2]},
    seg.start,
    seg.stop,
    seg.offset,
    seg.grouping,
    seg.spacing,
    seg.startY,
    seg.stopY,
    seg.options,
    seg.mode,
    seg.palette,
    seg.opacity,
    seg.speed,
    seg.intensity,
    seg.custom1,
    seg.custom2,
    seg.custom3,
    seg.check1,
    seg.check2,
    seg.check3
  };

  int start = elem["start"] | seg.start;
  if (stop < 0) {
    int len = elem["len"];
    stop = (len > 0) ? start + len : seg.stop;
  }
  // 2D segments
  int startY = elem["startY"] | seg.startY;
  int stopY = elem["stopY"] | seg.stopY;

  //repeat, multiplies segment until all LEDs are used, or max segments reached
  bool repeat = elem["rpt"] | false;
  if (repeat && stop>0) {
    elem.remove("id");  // remove for recursive call
    elem.remove("rpt"); // remove for recursive call
    elem.remove("n");   // remove for recursive call
    unsigned len = stop - start;
    for (size_t i=id+1; i<WS2812FX::getMaxSegments(); i++) {
      start = start + len;
      if (start >= strip.getLengthTotal()) break;
      //TODO: add support for 2D
      elem["start"] = start;
      elem["stop"]  = start + len;
      elem["rev"]   = !elem["rev"]; // alternate reverse on even/odd segments
      deserializeSegment(elem, i, presetId); // recursive call with new id
    }
    return true;
  }

  if (elem["n"]) {
    // name field exists
    const char * name = elem["n"].as<const char*>();
    seg.setName(name); // will resolve empty and null correctly
  } else if (start != seg.start || stop != seg.stop) {
    // clearing or setting segment without name field
    seg.clearName();
  }

  uint16_t grp       = elem["grp"] | seg.grouping;
  uint16_t spc       = elem["spc"] | seg.spacing;
  uint16_t of        = seg.offset;
  uint8_t  soundSim  = elem["si"] | seg.soundSim;
  uint8_t  map1D2D   = elem["m12"] | seg.map1D2D;
  uint8_t  set       = elem["set"] | seg.set;
  bool     selected  = getBoolVal(elem["sel"], seg.selected);
  bool     reverse   = getBoolVal(elem["rev"], seg.reverse);
  bool     mirror    = getBoolVal(elem["mi"] , seg.mirror);
  #ifndef WLED_DISABLE_2D
  bool     reverse_y = getBoolVal(elem["rY"]   , seg.reverse_y);
  bool     mirror_y  = getBoolVal(elem["mY"]   , seg.mirror_y);
  bool     transpose = getBoolVal(elem["tp"], seg.transpose);
  #endif

  // if segment's virtual dimensions change we need to restart effect (segment blending and PS rely on dimensions)
  if (seg.mirror != mirror) seg.markForReset();
  #ifndef WLED_DISABLE_2D
  if (seg.mirror_y != mirror_y || seg.transpose != transpose) seg.markForReset();
  #endif

  int len = (stop > start) ? stop - start : 1;
  int offset = elem["of"] | INT32_MAX;
  if (offset != INT32_MAX) {
    int offsetAbs = abs(offset);
    if (offsetAbs > len - 1) offsetAbs %= len;
    if (offset < 0) offsetAbs = len - offsetAbs;
    of = offsetAbs;
  }
  if (stop > start && of > len -1) of = len -1;

  // update segment (delete if necessary)
  seg.setGeometry(start, stop, grp, spc, of, startY, stopY, map1D2D); // strip needs to be suspended for this to work without issues

  if (newSeg) seg.refreshLightCapabilities(); // fix for #3403

  if (seg.reset && seg.stop == 0) {
    if (id == strip.getMainSegmentId()) strip.setMainSegmentId(0); // fix for #3403
    return true; // segment was deleted & is marked for reset, no need to change anything else
  }

  byte segbri = seg.opacity;
  if (getVal(elem["bri"], segbri)) {
    if (segbri > 0) seg.setOpacity(segbri); // use transition
    seg.setOption(SEG_OPTION_ON, segbri); // use transition
  }

  seg.setOption(SEG_OPTION_ON, getBoolVal(elem["on"], seg.on)); // use transition
  seg.freeze = getBoolVal(elem["frz"], seg.freeze);

  seg.setCCT(elem["cct"] | seg.cct);

  JsonArray colarr = elem["col"];
  if (!colarr.isNull())
  {
    if (seg.getLightCapabilities() & 3) {
      // segment has RGB or White
      for (size_t i = 0; i < NUM_COLORS; i++) {
        // JSON "col" array can contain the following values for each of segment's colors (primary, background, custom):
        // "col":[int|string|object|array, int|string|object|array, int|string|object|array]
        //   int = Kelvin temperature or 0 for black
        //   string = hex representation of [WW]RRGGBB or "r" for random color
        //   object = individual channel control {"r":0,"g":127,"b":255,"w":255}, each being optional (valid to send {})
        //   array = direct channel values [r,g,b,w] (w element being optional)
        int rgbw[] = {0,0,0,0};
        bool colValid = false;
        JsonArray colX = colarr[i];
        if (colX.isNull()) {
          JsonObject oCol = colarr[i];
          if (!oCol.isNull()) {
            // we have a JSON object for color {"w":123,"r":123,...}; allows individual channel control
            rgbw[0] = oCol["r"] | R(seg.colors[i]);
            rgbw[1] = oCol["g"] | G(seg.colors[i]);
            rgbw[2] = oCol["b"] | B(seg.colors[i]);
            rgbw[3] = oCol["w"] | W(seg.colors[i]);
            colValid = true;
          } else {
            byte brgbw[] = {0,0,0,0};
            const char* hexCol = colarr[i];
            if (hexCol == nullptr) { //Kelvin color temperature (or invalid), e.g 2400
              int kelvin = colarr[i] | -1;
              if (kelvin <  0) continue;
              if (kelvin == 0) seg.setColor(i, 0);
              if (kelvin >  0) colorKtoRGB(kelvin, brgbw);
              colValid = true;
            } else if (hexCol[0] == 'r' && hexCol[1] == '\0') { // Random colors via JSON API in Segment object like col=["r","r","r"] · Issue #4996
              setRandomColor(brgbw);
              colValid = true;
            } else { //HEX string, e.g. "FFAA00"
              colValid = colorFromHexString(brgbw, hexCol);
            }
            for (size_t c = 0; c < 4; c++) rgbw[c] = brgbw[c];
          }
        } else { //Array of ints (RGB or RGBW color), e.g. [255,160,0]
          byte sz = colX.size();
          if (sz == 0) continue; //do nothing on empty array
          copyArray(colX, rgbw, 4);
          colValid = true;
        }

        if (!colValid) continue;

        seg.setColor(i, RGBW32(rgbw[0],rgbw[1],rgbw[2],rgbw[3])); // use transition
        if (seg.mode == FX_MODE_STATIC) strip.trigger(); //instant refresh
      }
    } else {
      // non RGB & non White segment (usually On/Off bus)
      seg.setColor(0, ULTRAWHITE); // use transition
      seg.setColor(1, BLACK); // use transition
    }
  }

  // lx parser
  #ifdef WLED_ENABLE_LOXONE
  int lx = elem["lx"] | -1;
  if (lx >= 0) {
    parseLxJson(lx, id, false);
  }
  int ly = elem["ly"] | -1;
  if (ly >= 0) {
    parseLxJson(ly, id, true);
  }
  #endif

  seg.set       = constrain(set, 0, 3);
  seg.soundSim  = constrain(soundSim, 0, 3);
  seg.selected  = selected;
  seg.reverse   = reverse;
  seg.mirror    = mirror;
  #ifndef WLED_DISABLE_2D
  seg.reverse_y = reverse_y;
  seg.mirror_y  = mirror_y;
  seg.transpose = transpose;
  #endif

  byte fx = seg.mode;
  if (getVal(elem["fx"], fx, 0, strip.getModeCount())) {
    if (!presetId && currentPlaylist>=0) unloadPlaylist();
    if (fx != seg.mode) seg.setMode(fx, elem["fxdef"]); // use transition (WARNING: may change map1D2D causing geometry change)
  }

  getVal(elem["sx"], seg.speed);
  getVal(elem["ix"], seg.intensity);

  uint8_t pal = seg.palette;
  if (seg.getLightCapabilities() & 1) {  // ignore palette for White and On/Off segments
    if (getVal(elem["pal"], pal, 0, getPaletteCount())) seg.setPalette(pal);
  }

  getVal(elem["c1"], seg.custom1);
  getVal(elem["c2"], seg.custom2);
  uint8_t cust3 = seg.custom3;
  getVal(elem["c3"], cust3, 0, 31); // we can't pass reference to bitfield
  seg.custom3 = constrain(cust3, 0, 31);

  seg.check1 = getBoolVal(elem["o1"], seg.check1);
  seg.check2 = getBoolVal(elem["o2"], seg.check2);
  seg.check3 = getBoolVal(elem["o3"], seg.check3);

  getVal(elem["bm"], seg.blendMode);

  JsonArray iarr = elem["i"]; //set individual LEDs
  if (!iarr.isNull()) {
    // set brightness immediately and disable transition
    jsonTransitionOnce = true;
    if (seg.isInTransition()) seg.startTransition(0); // setting transition time to 0 will stop transition in next frame
    strip.setTransition(0);
    strip.setBrightness(bri, true);

    // freeze and init to black
    if (!seg.freeze) {
      seg.freeze = true;
      seg.clear();
    }

    unsigned iStart = 0, iStop = 0;
    unsigned iSet = 0; //0 nothing set, 1 start set, 2 range set

    for (size_t i = 0; i < iarr.size(); i++) {
      if (iarr[i].is<JsonInteger>()) {
        if (!iSet) {
          iStart = abs(iarr[i].as<int>());
          iSet++;
        } else {
          iStop = abs(iarr[i].as<int>());
          iSet++;
        }
      } else { //color
        uint8_t rgbw[] = {0,0,0,0};
        JsonArray icol = iarr[i];
        if (!icol.isNull()) { //array, e.g. [255,0,0]
          byte sz = icol.size();
          if (sz > 0 && sz < 5) copyArray(icol, rgbw);
        } else { //hex string, e.g. "FF0000"
          byte brgbw[] = {0,0,0,0};
          const char* hexCol = iarr[i];
          if (colorFromHexString(brgbw, hexCol)) {
            for (size_t c = 0; c < 4; c++) rgbw[c] = brgbw[c];
          }
        }

        if (iSet < 2 || iStop <= iStart) iStop = iStart + 1;
        uint32_t c = RGBW32(rgbw[0], rgbw[1], rgbw[2], rgbw[3]);
        while (iStart < iStop) seg.setRawPixelColor(iStart++, c); // sets pixel color without 1D->2D expansion, grouping or spacing
        iSet = 0;
      }
    }
    strip.trigger(); // force segment update
  }
  // send UDP/WS if segment options changed (except selection; will also deselect current preset)
  if (differs(seg, prev) & ~SEG_DIFFERS_SEL) stateChanged = true;

  return true;
}

// deserializes WLED state
// presetId is non-0 if called from handlePreset()
bool deserializeState(JsonObject root, byte callMode, byte presetId)
{
  bool stateResponse = root["v"] | false;

  #if defined(WLED_DEBUG) && defined(WLED_DEBUG_HOST)
  netDebugEnabled = root["debug"] | netDebugEnabled;
  #endif

  bool onBefore = bri;
  byte briBefore = bri;
  getVal(root["bri"], bri);
  if (bri != briBefore) stateChanged = true; // compare to request start, not briOld (transition origin)

  bool on = root["on"] | (bri > 0);
  if (!on != !bri) toggleOnOff();

  if (root["on"].is<const char*>() && root["on"].as<const char*>()[0] == 't') {
    if (onBefore || !bri) toggleOnOff(); // do not toggle off again if just turned on by bri (makes e.g. "{"on":"t","bri":32}" work)
  }

  if (bri && !onBefore) { // unfreeze all segments when turning on
    for (size_t s=0; s < strip.getSegmentsNum(); s++) {
      strip.getSegment(s).freeze = false;
    }
    if (realtimeMode && !realtimeOverride && useMainSegmentOnly) { // keep live segment frozen if live
      strip.getMainSegment().freeze = true;
    }
  }

  long tr = -1;
  if (!presetId || currentPlaylist < 0) { //do not apply transition time from preset if playlist active, as it would override playlist transition times
    tr = root["transition"] | -1;
    if (tr >= 0) {
      transitionDelay = tr * 100;
      strip.setTransition(transitionDelay);
    }
  }

  blendingStyle = root["bs"] | blendingStyle;
  blendingStyle &= 0x1F;

  // temporary transition (applies only once)
  tr = root["tt"] | -1;
  if (tr >= 0) {
    jsonTransitionOnce = true;
    strip.setTransition(tr * 100);
  }

  tr = root["tb"] | -1;
  if (tr >= 0) strip.timebase = (unsigned long)tr - millis();

  JsonObject nl       = root["nl"];
  if (!nl.isNull()) stateChanged = true;
  nightlightActive    = getBoolVal(nl["on"], nightlightActive);
  nightlightDelayMins = nl["dur"]     | nightlightDelayMins;
  nightlightMode      = nl["mode"]    | nightlightMode;
  nightlightTargetBri = nl["tbri"] | nightlightTargetBri;

  JsonObject udpn      = root["udpn"];
  sendNotificationsRT  = getBoolVal(udpn["send"], sendNotificationsRT);
  syncGroups           = udpn["sgrp"] | syncGroups;
  receiveGroups        = udpn["rgrp"] | receiveGroups;
  if ((bool)udpn["nn"]) callMode = CALL_MODE_NO_NOTIFY; //send no notification just for this request

  unsigned long timein = root["time"] | UINT32_MAX; //backup time source if NTP not synced
  if (timein != UINT32_MAX) {
    setTimeFromAPI(timein);
    if (presetsModifiedTime == 0) presetsModifiedTime = timein;
  }

  if (root["psave"].isNull()) doReboot = root["rb"] | doReboot;

  // do not allow changing main segment while in realtime mode (may get odd results else)
  if (!realtimeMode) strip.setMainSegmentId(root["mainseg"] | strip.getMainSegmentId()); // must be before realtimeLock() if "live"

  realtimeOverride = root["lor"] | realtimeOverride;
  if (realtimeOverride > 2) realtimeOverride = REALTIME_OVERRIDE_ALWAYS;
  if (realtimeMode && useMainSegmentOnly) {
    strip.getMainSegment().freeze = !realtimeOverride;
    realtimeOverride = REALTIME_OVERRIDE_NONE;  // ignore request for override if using main segment only
  }

  if (root.containsKey("live")) {
    if (root["live"].as<bool>()) {
      jsonTransitionOnce = true;
      strip.setTransition(0);
      realtimeLock(65000);
    } else {
      exitRealtime();
    }
  }

  int it = 0;
  JsonVariant segVar = root["seg"];
  if (!segVar.isNull()) {
    // we may be called during strip.service() so we must not modify segments while effects are executing
    strip.suspend();
    strip.waitForIt();
    if (segVar.is<JsonObject>()) {
      int id = segVar["id"] | -1;
      //if "seg" is not an array and ID not specified, apply to all selected/checked segments
      if (id < 0) {
        //apply all selected segments
        for (size_t s = 0; s < strip.getSegmentsNum(); s++) {
          const Segment &sg = strip.getSegment(s);
          if (sg.isActive() && sg.isSelected()) {
            deserializeSegment(segVar, s, presetId);
          }
        }
      } else {
        deserializeSegment(segVar, id, presetId); //apply only the segment with the specified ID
      }
    } else {
      size_t deleted = 0;
      JsonArray segs = segVar.as<JsonArray>();
      for (JsonObject elem : segs) {
        if (deserializeSegment(elem, it++, presetId) && !elem["stop"].isNull() && elem["stop"]==0) deleted++;
      }
      if (strip.getSegmentsNum() > 3 && deleted >= strip.getSegmentsNum()/2U) strip.purgeSegments(); // batch deleting more than half segments
    }
    strip.resume();
  }
  // reset segment request
  if (root["rSeg"] | false) {
    strip.suspend();
    strip.waitForIt();
    strip.makeAutoSegments(true);  // respects autoSegments flag
    strip.resume();
    stateChanged = true;
  }

  UsermodManager::readFromJsonState(root);

  loadLedmap = root["ledmap"] | loadLedmap;

  byte ps = root["psave"];
  if (ps > 0 && ps < 251) savePreset(ps, nullptr, root);

  ps = root["pdel"]; //deletion
  if (ps > 0 && ps < 251) deletePreset(ps);

  // HTTP API commands (must be handled before "ps")
  const char* httpwin = root["win"];
  if (httpwin) {
    String apireq = "win"; apireq += '&'; // reduce flash string usage
    apireq += httpwin;
    handleSet(nullptr, apireq, false);    // may set stateChanged
  }

  // Applying preset from JSON API has 2 cases: a) "pd" AKA "preset direct" and b) "ps" AKA "preset select"
  // a) "preset direct" can only be an integer value representing preset ID. "preset direct" assumes JSON API contains the rest of preset content (i.e. from UI call)
  //    "preset direct" JSON can contain "ps" API (i.e. call from UI to cycle presets) in such case stateChanged has to be false (i.e. no "win" or "seg" API)
  // b) "preset select" can be cycling ("1~5~""), random ("r" or "1~5r"), ID, etc. value allowed from JSON API. This type of call assumes no state changing content in API call
  byte presetToRestore = 0;
  if (!root["pd"].isNull() && stateChanged) {
    // a) already applied preset content (requires "seg" or "win" but will ignore the rest)
    currentPreset = root["pd"] | currentPreset;
    if (root["win"].isNull()) presetCycCurr = currentPreset; // otherwise presetCycCurr was set in handleSet() [set.cpp]
    presetToRestore = currentPreset; // stateUpdated() will clear the preset, so we need to restore it after
    DEBUG_PRINTF_P("Preset direct: %d\n", currentPreset);
  } else if (!root["ps"].isNull()) {
    // we have "ps" call (i.e. from button or external API call) or "pd" that includes "ps" (i.e. from UI call)
    if (root["win"].isNull() && getVal(root["ps"], presetCycCurr, 1, 250) && presetCycCurr > 0 && presetCycCurr < 251 && presetCycCurr != currentPreset) {
      DEBUG_PRINTF_P("Preset select: %d\n", presetCycCurr);
      // b) preset ID only or preset that does not change state (use embedded cycling limits if they exist in getVal())
      // async load from file system (only preset ID was specified)
      // avoid propogating CALL_MODE_INIT, which may cause accidental recursion
      applyPreset(presetCycCurr, callMode == CALL_MODE_INIT ? CALL_MODE_DIRECT_CHANGE : callMode);
      return stateResponse;
    } else presetCycCurr = currentPreset; // restore presetCycCurr
  }

  JsonObject playlist = root["playlist"];
  if (!playlist.isNull() && loadPlaylist(playlist, presetId)) {
    //do not notify here, because the first playlist entry will do
    if (root["on"].isNull()) callMode = CALL_MODE_NO_NOTIFY;
    else callMode = CALL_MODE_DIRECT_CHANGE;  // possible bugfix for playlist only containing HTTP API preset FX=~
  }

  if (root.containsKey("rmcpal")) {
    char fileName[32];
    sprintf_P(fileName, "/palette%d.json", root["rmcpal"].as<uint8_t>());
    if (WLED_FS.exists(fileName)) WLED_FS.remove(fileName);
    loadCustomPalettes();
  }

  doAdvancePlaylist = root["np"] | doAdvancePlaylist; //advances to next preset in playlist when true

  JsonObject wifi = root["wifi"];
  if (!wifi.isNull()) {
    bool apMode = getBoolVal(wifi["ap"], apActive);
    if (!apActive && apMode) WLED::instance().initAP();  // start AP mode immediately
    else if (apActive && !apMode) { // stop AP mode immediately
      dnsServer.stop();
      WiFi.softAPdisconnect(true);
      apActive = false;
    }
    //bool restart = wifi[F("restart")] | false;
    //if (restart) forceReconnect = true;
  }

  if (stateChanged) stateUpdated(callMode);
  if (presetToRestore) currentPreset = presetToRestore;

  return stateResponse;
}

static void serializeSegment(JsonObject& root, const Segment& seg, byte id, bool forPreset, bool segmentBounds)
{
  root["id"] = id;
  if (segmentBounds) {
    root["start"] = seg.start;
    root["stop"] = seg.stop;
    #ifndef WLED_DISABLE_2D
    if (strip.isMatrix) {
      root["startY"] = seg.startY;
      root["stopY"]  = seg.stopY;
    }
    #endif
  }
  if (!forPreset) root["len"] = seg.stop - seg.start;
  root["grp"]    = seg.grouping;
  root["spc"] = seg.spacing;
  root["of"]  = seg.offset;
  root["on"]     = seg.on;
  root["frz"]    = seg.freeze;
  byte segbri    = seg.opacity;
  root["bri"]    = (segbri) ? segbri : 255;
  root["cct"]    = seg.cct;
  root["set"] = seg.set;
  root["lc"]     = seg.getLightCapabilities();

  if (seg.name != nullptr) root["n"] = reinterpret_cast<const char *>(seg.name); //not good practice, but decreases required JSON buffer
  else if (forPreset) root["n"] = "";

  // to conserve RAM we will serialize the col array manually
  // this will reduce RAM footprint from ~300 bytes to 84 bytes per segment
  char colstr[70]; colstr[0] = '['; colstr[1] = '\0';  //max len 68 (5 chan, all 255)
  const char *format = strip.hasWhiteChannel() ? "[%u,%u,%u,%u]" : "[%u,%u,%u]";
  for (size_t i = 0; i < 3; i++)
  {
    byte segcol[4]; byte* c = segcol;
    segcol[0] = R(seg.colors[i]);
    segcol[1] = G(seg.colors[i]);
    segcol[2] = B(seg.colors[i]);
    segcol[3] = W(seg.colors[i]);
    char tmpcol[22];
    sprintf_P(tmpcol, format, (unsigned)c[0], (unsigned)c[1], (unsigned)c[2], (unsigned)c[3]);
    strcat(colstr, i<2 ? strcat(tmpcol, ",") : tmpcol);
  }
  strcat(colstr, "]");
  root["col"] = serialized(colstr);

  root["fx"]  = seg.mode;
  root["sx"]  = seg.speed;
  root["ix"]  = seg.intensity;
  root["pal"] = seg.palette;
  root["c1"]  = seg.custom1;
  root["c2"]  = seg.custom2;
  root["c3"]  = seg.custom3;
  root["sel"] = seg.isSelected();
  root["rev"] = seg.reverse;
  root["mi"]  = seg.mirror;
  #ifndef WLED_DISABLE_2D
  if (strip.isMatrix) {
    root["rY"] = seg.reverse_y;
    root["mY"] = seg.mirror_y;
    root["tp"] = seg.transpose;
  }
  #endif
  root["o1"]  = seg.check1;
  root["o2"]  = seg.check2;
  root["o3"]  = seg.check3;
  root["si"]  = seg.soundSim;
  root["m12"] = seg.map1D2D;
  root["bm"]  = seg.blendMode;
}

void serializeState(JsonObject root, bool forPreset, bool includeBri, bool segmentBounds, bool selectedSegmentsOnly)
{
  if (includeBri) {
    root["on"] = (bri > 0);
    root["bri"] = briLast;
    root["transition"] = transitionDelay/100; //in 100ms
    root["bs"] = blendingStyle;
  }

  if (!forPreset) {
    if (errorFlag) {root["error"] = errorFlag; errorFlag = ERR_NONE;} //prevent error message to persist on screen

    root["ps"] = (currentPreset > 0) ? currentPreset : -1;
    root["pl"] = currentPlaylist;
    root["ledmap"] = currentLedmap;

    UsermodManager::addToJsonState(root);

    JsonObject nl = root.createNestedObject("nl");
    nl["on"] = nightlightActive;
    nl["dur"] = nightlightDelayMins;
    nl["mode"] = nightlightMode;
    nl["tbri"] = nightlightTargetBri;
    nl["rem"] = nightlightActive ? (int)(nightlightDelayMs - (millis() - nightlightStartTime)) / 1000 : -1; // seconds remaining

    JsonObject udpn = root.createNestedObject("udpn");
    udpn["send"] = sendNotificationsRT;
    udpn["recv"] = receiveGroups != 0;
    udpn["sgrp"] = syncGroups;
    udpn["rgrp"] = receiveGroups;

    root["lor"] = realtimeOverride;
  }

  root["mainseg"] = strip.getMainSegmentId();

  JsonArray seg = root.createNestedArray("seg");
  for (size_t s = 0; s < WS2812FX::getMaxSegments(); s++) {
    if (s >= strip.getSegmentsNum()) {
      if (forPreset && segmentBounds && !selectedSegmentsOnly) { //disable segments not part of preset
        JsonObject seg0 = seg.createNestedObject();
        seg0["stop"] = 0;
        continue;
      } else
        break;
    }
    const Segment &sg = strip.getSegment(s);
    if (forPreset && selectedSegmentsOnly && !sg.isSelected()) continue;
    if (sg.isActive()) {
      JsonObject seg0 = seg.createNestedObject();
      serializeSegment(seg0, sg, s, forPreset, segmentBounds);
    } else if (forPreset && segmentBounds) { //disable segments not part of preset
      JsonObject seg0 = seg.createNestedObject();
      seg0["stop"] = 0;
    }
  }
}


void serializeInfo(JsonObject root)
{
  root["ver"] = versionString;
  root["vid"] = VERSION;
  root["cn"] = WLED_CODENAME;
  root["release"] = releaseString;
  root["repo"] = repoString;
#if !defined(ARDUINO_ARCH_ESP32) || (ESP_IDF_VERSION < ESP_IDF_VERSION_VAL(6, 0, 0)) // ToDO: verify that this works correctly in V5
  root["deviceId"] = getDeviceId();
#else
  //#if defined(ARDUINO_ARCH_ESP32) && !defined(WLED_DISABLE_OTA)
  // fake 38char fingerprint from bootloaderSHA1. WARNING: only for testing, not suitable for production!
  //root[F("deviceId")] = String("0000") + getBootloaderSHA256Hex().substring(4, 34) + String("0000");
  //#endif
#endif

  JsonObject leds = root.createNestedObject("leds");
  leds["count"] = strip.getLengthTotal();
  leds["pwr"] = BusManager::currentMilliamps();
  leds["fps"] = strip.getFps();
  leds["maxpwr"] = BusManager::currentMilliamps()>0 ? BusManager::ablMilliampsMax() : 0;
  leds["maxseg"] = WS2812FX::getMaxSegments();
  //leds[F("actseg")] = strip.getActiveSegmentsNum();
  //leds[F("seglock")] = false; //might be used in the future to prevent modifications to segment config
  leds["bootps"] = bootPreset;

  #ifndef WLED_DISABLE_2D
  if (strip.isMatrix) {
    JsonObject matrix = leds.createNestedObject("matrix");
    matrix["w"] = Segment::maxWidth;
    matrix["h"] = Segment::maxHeight;
  }
  #endif

  unsigned totalLC = 0;
  JsonArray lcarr = leds.createNestedArray("seglc"); // deprecated, use state.seg[].lc
  size_t nSegs = strip.getSegmentsNum();
  for (size_t s = 0; s < nSegs; s++) {
    if (!strip.getSegment(s).isActive()) continue;
    unsigned lc = strip.getSegment(s).getLightCapabilities();
    totalLC |= lc;
    lcarr.add(lc); // deprecated, use state.seg[].lc
  }

  leds["lc"] = totalLC;

  leds["rgbw"] = strip.hasRGBWBus(); // deprecated, use info.leds.lc
  leds["wv"]   = totalLC & 0x02;     // deprecated, true if white slider should be displayed for any segment
  leds["cct"]     = totalLC & 0x04;     // deprecated, use info.leds.lc

  #ifdef WLED_DEBUG
  JsonArray i2c = root.createNestedArray("i2c");
  i2c.add(i2c_sda);
  i2c.add(i2c_scl);
  JsonArray spi = root.createNestedArray("spi");
  spi.add(spi_mosi);
  spi.add(spi_sclk);
  spi.add(spi_miso);
  #endif

  root["str"] = false; // sync toggle receive

  root["name"] = serverDescription;
  root["udpport"] = udpPort;
  root["simplifiedui"] = simplifiedUI;
  root["live"] = (bool)realtimeMode;
  root["liveseg"] = useMainSegmentOnly ? strip.getMainSegmentId() : -1;  // if using main segment only for live

  switch (realtimeMode) {
    case REALTIME_MODE_INACTIVE: root["lm"] = ""; break;
    case REALTIME_MODE_GENERIC:  root["lm"] = ""; break;
    case REALTIME_MODE_UDP:      root["lm"] = "UDP"; break;
    case REALTIME_MODE_HYPERION: root["lm"] = "Hyperion"; break;
    case REALTIME_MODE_E131:     root["lm"] = "E1.31"; break;
    case REALTIME_MODE_ADALIGHT: root["lm"] = "USB Adalight/TPM2"; break;
    case REALTIME_MODE_ARTNET:   root["lm"] = "Art-Net"; break;
    case REALTIME_MODE_TPM2NET:  root["lm"] = "tpm2.net"; break;
    case REALTIME_MODE_DDP:      root["lm"] = "DDP"; break;
    case REALTIME_MODE_DMX:      root["lm"] = "DMX"; break;
  }

  root["lip"] = realtimeIP[0] == 0 ? "" : realtimeIP.toString();

  #ifdef WLED_ENABLE_WEBSOCKETS
  root["ws"] = ws.count();
  #else
  root["ws"] = -1;
  #endif

  root["fxcount"] = strip.getModeCount();
  root["palcount"] = getPaletteCount();
  root["cpalcount"] = customPalettes.size();   // number of user custom palettes (includes gray placeholders)
  root["umpalcount"] = usermodPalettes.size(); // number of usermod-registered palettes
  root["cpalmax"] = WLED_MAX_CUSTOM_PALETTES;  // maximum number of custom palettes
  // send usermod palette names so the UI can label them correctly
  if (usermodPalettes.size() > 0) {
    JsonArray umpalnames = root.createNestedArray("umpalnames");
    for (size_t j = 0; j < usermodPalettes.size(); j++) {
      char buf[34];
      extractModeName(WLED_USERMOD_PALETTE_ID_BASE - j, JSON_palette_names, buf, sizeof(buf) - 1);
      umpalnames.add(buf);
    }
  }

  JsonArray ledmaps = root.createNestedArray("maps");
  for (size_t i=0; i<WLED_MAX_LEDMAPS; i++) {
    if ((ledMaps>>i) & 0x00000001U) {
      JsonObject ledmaps0 = ledmaps.createNestedObject();
      ledmaps0["id"] = i;
      #ifndef ESP8266
      if (i && ledmapNames[i-1]) ledmaps0["n"] = ledmapNames[i-1];
      #endif
    }
  }

  JsonObject wifi_info = root.createNestedObject("wifi");
  wifi_info["bssid"] = WiFi.BSSIDstr();
  int qrssi = WiFi.RSSI();
  wifi_info["rssi"] = qrssi;
  wifi_info["signal"] = getSignalQuality(qrssi);
  int wifiChannel = WiFi.channel();
  wifi_info["channel"] = wifiChannel;
  if ((wifiChannel > 0) && (unsigned(WiFi.status()) < unsigned(WL_CONNECT_FAILED))) { // Wifi Status > 3 are error statuses (disconnected, stopped, signal lost)
    #if defined(ARDUINO_ARCH_ESP32) && SOC_WIFI_SUPPORT_5G
      auto wifiBand = WiFi.getBand();
      wifi_info["band"] = wifiBand == WIFI_BAND_2G ? "2.4GHz" : (wifiBand == WIFI_BAND_5G ? "5GHz": "(other)");
    #else
      wifi_info["band"] = "2.4GHz";
    #endif
  } else {
    wifi_info["band"] = "not connected";
  }
  wifi_info["ap"] = apActive;

  JsonObject fs_info = root.createNestedObject("fs");
  fs_info["u"] = getFsBytesUsed() / 1000;
  fs_info["t"] = getFsBytesTotal() / 1000;
  fs_info["pmt"] = presetsModifiedTime;

  root["ndc"] = nodeListEnabled ? (int)Nodes.size() : -1;

#ifdef ARDUINO_ARCH_ESP32
  #ifdef WLED_DEBUG
    wifi_info["txPower"] = (int) WiFi.getTxPower();
    wifi_info["sleep"] = (bool) WiFi.getSleep();
  #endif
  #if defined(ARDUINO_ARCH_ESP32) && defined(CONFIG_IDF_TARGET_ESP32) // classic esp32 only: report "esp32" without package details
    root["arch"] = "esp32";
  #else
    root["arch"] = ESP.getChipModel();
  #endif
  root["core"] = ESP.getSdkVersion();
  root["clock"] = ESP.getCpuFreqMHz();
  root["flash"] = (ESP.getFlashChipSize()/1024)/1024;
  #ifdef WLED_DEBUG
  root["maxalloc"] = getContiguousFreeHeap();
  root["resetReason0"] = (int)rtc_get_reset_reason(0);
  root["resetReason1"] = (int)rtc_get_reset_reason(1);
  #endif
  root["lwip"] = 0; //deprecated
  #ifndef WLED_DISABLE_OTA
  root["bootloaderSHA256"] = getBootloaderSHA256Hex();
  #endif
#else
  root["arch"] = "esp8266";
  root["core"] = ESP.getCoreVersion();
  root["clock"] = ESP.getCpuFreqMHz();
  root["flash"] = (ESP.getFlashChipSize()/1024)/1024;
  #ifdef WLED_DEBUG
  root["maxalloc"] = getContiguousFreeHeap();
  root["resetReason"] = (int)ESP.getResetInfoPtr()->reason;
  #endif
  root["lwip"] = LWIP_VERSION_MAJOR;
#endif

  root["freeheap"] = getFreeHeapSize();
  #if defined(ARDUINO_ARCH_ESP32) && defined(BOARD_HAS_PSRAM)
  // Report PSRAM information
  // Free PSRAM in bytes (backward compatibility)
  root["psram"] = ESP.getFreePsram(); 
  // Total PSRAM size in MB, round up to correct for allocator overhead
  root["psrSz"] = (ESP.getPsramSize() + (1024U * 1024U - 1)) / (1024U * 1024U); 
  #endif
  root["uptime"] = millis()/1000 + getRolloverMillis()*4294967;

  char time[32];
  getTimeString(time);
  root["time"] = time;

  UsermodManager::addToJsonInfo(root);

  uint16_t os = 0;
  #ifdef WLED_DEBUG
  os  = 0x80;
    #ifdef WLED_DEBUG_HOST
    os |= 0x0100;
    if (!netDebugEnabled) os &= ~0x0080;
    #endif
  #endif
  #ifndef WLED_DISABLE_ALEXA
  os += 0x40;
  #endif

  //os += 0x20; // indicated now removed Blynk support, may be reused to indicate another build-time option

  #ifdef USERMOD_CRONIXIE
  os += 0x10;
  #endif
  #ifndef WLED_DISABLE_FILESYSTEM
  os += 0x08;
  #else
    #error "WLED_DISABLE_FILESYSTEM is not supported any more"
  #endif
  #ifndef WLED_DISABLE_HUESYNC
  os += 0x04;
  #endif
  #ifdef WLED_ENABLE_ADALIGHT
  os += 0x02;
  #endif
  #ifndef WLED_DISABLE_OTA
  os += 0x01;
  #endif
  root["opt"] = os;

  root["brand"] = WLED_BRAND;
  root["product"] = WLED_PRODUCT_NAME;
  root["mac"] = escapedMac;
  char s[16] = "";
  if (WLEDNetwork.isConnected())
  {
    IPAddress localIP = WLEDNetwork.localIP();
    sprintf(s, "%d.%d.%d.%d", localIP[0], localIP[1], localIP[2], localIP[3]);
  }
  root["ip"] = s;
}

static size_t json_int32_list(uint8_t* dest, size_t maxLen, const uint8_t val[4])  {
  int r = snprintf_P((char*)dest, maxLen, "[%d,%d,%d,%d]", val[0], val[1], val[2], val[3]);
  return (r > 0) && (r < (int) maxLen) ? r : 0;
}

// streamPalette16: streams a runtime palette as [[pos,r,g,b], ...].
// Custom and usermod palettes live in std::vectors that can be reloaded or edited
// (loadCustomPalettes(), removeUsermodPalettes()) while the response streams, so
// the writer captures an index plus a lookup function rather than a reference,
// and re-checks bounds on every entry: a shrunken vector is never indexed past
// its end (a vanished palette streams as black).
// KNOWN RISK: there is no palette lock.  On ESP32 a reload on another task can
// reallocate the vector during a single entry read, so that read may return
// stale or garbled colors.  The access is read-only, so the worst case is bad
// preview data, not corruption.  TODO: replace with a real palette lock.
typedef const CRGBPalette16* (*PaletteLookup)(size_t);
static const CRGBPalette16* customPaletteAt(size_t i)  { return i < customPalettes.size()  ? &customPalettes[i]          : nullptr; }
static const CRGBPalette16* usermodPaletteAt(size_t i) { return i < usermodPalettes.size() ? &usermodPalettes[i].palette : nullptr; }

static json_chunked::Element streamPalette16(PaletteLookup lookup, size_t pal) {
  return writeJSONList(0, 16,
    // Indexes are ints because CRGBPalette16 operator[] doesn't accept size_t
    [lookup, pal](int idx, uint8_t* dest, size_t maxLen) -> size_t {
      const CRGBPalette16* palette = lookup(pal);
      const CRGB c = palette ? (*palette)[idx] : CRGB(0);
      std::array<uint8_t,4> e = {uint8_t(idx<<4), c.red, c.green, c.blue};
      return json_int32_list((uint8_t*)dest, maxLen, e.data());
    });
}

// PROGMEM palette (TProgmemRGBPalette16): captures a pointer to the flash
// array and reads each 0x00RRGGBB entry on demand, with no RAM copy.
static json_chunked::Element streamPalette16(const TProgmemRGBPalette16& palette) {
  const uint32_t* pal = palette;
  return writeJSONList(0, 16,
    [pal](int idx, uint8_t* dest, size_t maxLen) -> size_t {
      const uint32_t c = pgm_read_dword(pal + idx);
      std::array<uint8_t,4> e = {uint8_t(idx<<4), uint8_t(c >> 16), uint8_t(c >> 8), uint8_t(c)};
      return json_int32_list((uint8_t*)dest, maxLen, e.data());
    });
}

// makePaletteArrayWriter: builds and streams the color array for one palette entry.
static json_chunked::Element makePaletteArrayWriter(size_t i, size_t palettesCount, size_t umPalettesCount) {
  // Dynamic palettes
  switch (i) {
    case 0: return streamPalette16(PartyColors_gc22);
    // The pre-serialized progmem strings here are smaller than the list of pointers to the elements (!)
    case 1: return makeProgmemRawWriter("[\"r\",\"r\",\"r\",\"r\"]");
    case 2: return makeProgmemRawWriter("[\"c1\"]");
    case 3: return makeProgmemRawWriter("[\"c1\",\"c1\",\"c2\",\"c2\"]");
    case 4: return makeProgmemRawWriter("[\"c3\",\"c2\",\"c1\"]");
    case 5: return makeProgmemRawWriter("[\"c1\",\"c1\",\"c1\",\"c1\",\"c1\",\"c2\",\"c2\",\"c2\",\"c2\",\"c2\",\"c3\",\"c3\",\"c3\",\"c3\",\"c3\",\"c1\"]");
  }

  // Custom palettes
  if (i >= palettesCount + umPalettesCount)   return streamPalette16(customPaletteAt,  i - palettesCount - umPalettesCount);
  // Usermod palettes
  if (i >= palettesCount)                      return streamPalette16(usermodPaletteAt, i - palettesCount);
  // FastLED fixed palettes
  if (i < DYNAMIC_PALETTE_COUNT + FASTLED_PALETTE_COUNT) return streamPalette16(*fastledPalettes[i - DYNAMIC_PALETTE_COUNT]);

  // Gradient palette: 4-byte {index,r,g,b} entries in PROGMEM, terminated by index 255.
  // The gGradientPalettes pointer table is dword aligned, so it is read directly.
  // Entries are read whole with pgm_read_dword, the same access fastled_slim's
  // CRGBPalette16 gradient constructor uses on these arrays.
  {
    const TRGBGradientPaletteEntryUnion* begin_ent = (const TRGBGradientPaletteEntryUnion*) gGradientPalettes[i - (DYNAMIC_PALETTE_COUNT + FASTLED_PALETTE_COUNT)];
    const TRGBGradientPaletteEntryUnion* end_ent = begin_ent;
    while (pgm_read_byte(&end_ent->index) != 255) end_ent++;
    end_ent++;  // advance past the terminator so [begin_ent, end_ent) is inclusive    
    return writeJSONList((ptrdiff_t) 0, (ptrdiff_t)(end_ent - begin_ent),
      [begin_ent](int idx, uint8_t* dest, size_t maxLen) -> size_t {
        TRGBGradientPaletteEntryUnion e;
        e.dword = pgm_read_dword(begin_ent + idx); // read the whole entry at once
        return json_int32_list((uint8_t*)dest, maxLen, e.bytes);
      });
  }
}

void respondPalettes(AsyncWebServerRequest* request, size_t page) {
  const size_t customPalettesCount = customPalettes.size();
  const size_t umPalettesCount     = usermodPalettes.size();
  const size_t palettesCount       = FIXED_PALETTE_COUNT;
  #ifdef ESP8266
  constexpr int itemPerPage = 5;
  #else
  constexpr size_t itemPerPage = 8;
  #endif
  const size_t total = palettesCount + umPalettesCount + customPalettesCount;
  const size_t maxPage = total / itemPerPage;
  if (page > maxPage) page = maxPage;
  const size_t start = itemPerPage * page;
  const size_t end   = start + itemPerPage < total ? start + itemPerPage : total;

  respondJSONObject(request, size_t(0), size_t(2),
    [maxPage, start, end, palettesCount, umPalettesCount](size_t idx) -> KeyValuePair {
      if (idx == 0) {
        return KeyValuePair{ "m", maxPage };
      }
      // idx == 1: "p" -> nested object of palette arrays
      return KeyValuePair{
        "p",
        json_chunked::Element(writeJSONObject(start, end,
          [palettesCount, umPalettesCount](size_t i) -> KeyValuePair {
            size_t paletteId;
            if (i >= palettesCount + umPalettesCount)
              paletteId = WLED_CUSTOM_PALETTE_ID_BASE  - (i - palettesCount - umPalettesCount);
            else if (i >= palettesCount)
              paletteId = WLED_USERMOD_PALETTE_ID_BASE - (i - palettesCount);
            else
              paletteId = i;
            return KeyValuePair{
              String(paletteId),
              makePaletteArrayWriter(i, palettesCount, umPalettesCount)
            };
          }))
      };
    });
}


static void serializeNetworks(JsonObject root)
{
  JsonArray networks = root.createNestedArray("networks");
  int16_t status = WiFi.scanComplete();

  switch (status) {
    case WIFI_SCAN_FAILED:
      #if defined(SOC_WIFI_SUPPORT_5G) && (ESP_IDF_VERSION >= ESP_IDF_VERSION_VAL(5, 4, 2))
      if (!WiFi.setBandMode(wifi_band_mode_t(wifiBandMode))) { DEBUG_PRINTLN("serializeNetworks(): WiFi band configuration failed!"); }
      #endif
      WiFi.scanNetworks(true);
      return;
    case WIFI_SCAN_RUNNING:
      return;
  }

  for (int i = 0; i < status; i++) {
    JsonObject node = networks.createNestedObject();
    node["ssid"]    = WiFi.SSID(i);
    node["rssi"]    = WiFi.RSSI(i);
    node["bssid"]   = WiFi.BSSIDstr(i);
    node["channel"] = WiFi.channel(i);
    node["enc"]     = WiFi.encryptionType(i);
  }

  WiFi.scanDelete();

  if (WiFi.scanComplete() == WIFI_SCAN_FAILED) {
    WiFi.scanNetworks(true);
  }
}

// writePinItem: build a streaming writer for one GPIO pin object.
// Returns an immediately-done writer for pins that should be skipped.
static json_chunked::Element writePinItem(int gpio) {
  bool canInput    = PinManager::isPinOk(gpio, false);
  bool canOutput   = PinManager::isPinOk(gpio, true);
  bool isAllocated = PinManager::isPinAllocated(gpio);
  if (!canInput && !canOutput && !isAllocated)
    return [](uint8_t*, size_t) -> WriteResult { return {true, 0}; };

  uint8_t caps = 0;
  #ifdef ARDUINO_ARCH_ESP32
  if (PinManager::isAnalogPin(gpio)) caps |= PIN_CAP_ADC;
  if (canInput && !canOutput) caps |= PIN_CAP_INPUT_ONLY;
  #if defined(CONFIG_IDF_TARGET_ESP32S3)
  if (gpio == 0) caps |= PIN_CAP_BOOT;
  if (gpio == 45 || gpio == 46) caps |= PIN_CAP_BOOTSTRAP;
  #elif defined(CONFIG_IDF_TARGET_ESP32S2)
  if (gpio == 0) caps |= PIN_CAP_BOOT;
  if (gpio == 45 || gpio == 46) caps |= PIN_CAP_BOOTSTRAP;
  #elif defined(CONFIG_IDF_TARGET_ESP32C3)
  if (gpio == 9) caps |= PIN_CAP_BOOT;
  if (gpio == 2 || gpio == 8) caps |= PIN_CAP_BOOTSTRAP;
  #elif defined(CONFIG_IDF_TARGET_ESP32)
  if (gpio == 0) caps |= PIN_CAP_BOOT;
  if (gpio == 2 || gpio == 12) caps |= PIN_CAP_BOOTSTRAP;
  #elif defined(CONFIG_IDF_TARGET_ESP32C5)
  if (gpio == 28) caps |= PIN_CAP_BOOT;  // pull low to enter bootloader mode
  if (gpio == 27) caps |= PIN_CAP_BOOTSTRAP; // must be high when GPIO28 is low for download mode
  if (gpio == 2 || gpio == 3 || gpio == 7 || gpio == 25 || gpio == 26) caps |= PIN_CAP_BOOTSTRAP; // additional C5 strapping pins per Espressif boot configuration docs
  #elif defined(CONFIG_IDF_TARGET_ESP32C6)
  if (gpio == 9) caps |= PIN_CAP_BOOT;   // pull low to enter bootloader mode
  if (gpio == 8) caps |= PIN_CAP_BOOTSTRAP; // must be high when GPIO9 is low for download mode
  if (gpio == 4 || gpio == 5 || gpio == 15) caps |= PIN_CAP_BOOTSTRAP; // additional C6 strapping pins per Espressif strapping-pin docs
  #elif defined(CONFIG_IDF_TARGET_ESP32C61)
  if (gpio == 9) caps |= PIN_CAP_BOOT;   // pull low to enter bootloader mode
  if (gpio == 8) caps |= PIN_CAP_BOOTSTRAP; // must be high when GPIO9 is low for download mode
  if (gpio == 7 || gpio == 3 || gpio == 4) caps |= PIN_CAP_BOOTSTRAP; //  GPIO7, MTMS, and MTDI are also strapping pins
  #elif defined(CONFIG_IDF_TARGET_ESP32P4)
  if (gpio == 35) caps |= PIN_CAP_BOOT;  // pull low to enter bootloader mode
  if (gpio == 36) caps |= PIN_CAP_BOOTSTRAP; // must be high when GPIO35 is low for download mode
  #endif
  #else
  if (gpio == 0) caps |= PIN_CAP_BOOT;
  if (gpio == 2 || gpio == 15) caps |= PIN_CAP_BOOTSTRAP;
  if (gpio == 17) caps = PIN_CAP_INPUT_ONLY | PIN_CAP_ADC;
  #endif

  // Build fields dynamically; all values are read eagerly here on the calling
  // stack, then moved into a shared_ptr for the async streaming lifetime.
  std::array<KeyValuePair, 9> fields; // 9 is largest number of fields we may write for a pin (see below)
  auto num_fields = 0U;
  fields[num_fields++] = {"p", gpio};
  fields[num_fields++] = {"c", caps};
  fields[num_fields++] = {"a", isAllocated};

  if (isAllocated) {
    PinOwner owner      = PinManager::getPinOwner(gpio);
    int      buttonIndex = PinManager::getButtonIndex(gpio);
    fields[num_fields++] = {"o", static_cast<uint8_t>(owner)};
    fields[num_fields++] = {"n", String(PinManager::getPinOwnerName(gpio))};
    if (owner == PinOwner::Relay) {
      fields[num_fields++] = {"m", 1};
      fields[num_fields++] = {"s", digitalRead(rlyPin)} ;
    } else if (buttonIndex >= 0) {
      fields[num_fields++] = {"m", 0};
      fields[num_fields++] = {"t", buttons[buttonIndex].type};
      fields[num_fields++] = {"s", isButtonPressed(buttonIndex) ? 1 : 0};
      #if defined(CONFIG_IDF_TARGET_ESP32) || defined(CONFIG_IDF_TARGET_ESP32S2) || defined(CONFIG_IDF_TARGET_ESP32S3)
      if (buttons[buttonIndex].type == BTN_TYPE_TOUCH || buttons[buttonIndex].type == BTN_TYPE_TOUCH_SWITCH) {
        if (digitalPinToTouchChannel(gpio) >= 0) {
          #ifdef SOC_TOUCH_VERSION_2
          fields[num_fields++] = {"r", touchRead(gpio) >> 4};
          #else
          fields[num_fields++] = {"r", touchRead(gpio)};
          #endif
        }
      }
      #endif
      if (buttons[buttonIndex].type == BTN_TYPE_ANALOG || buttons[buttonIndex].type == BTN_TYPE_ANALOG_INVERTED) {
        int analogRaw = 0;
        #ifdef ESP8266
        analogRaw = analogRead(A0) >> 2;
        #else
        if (digitalPinToAnalogChannel(gpio) >= 0) analogRaw = (analogRead(gpio) >> 4);
        #endif
        if (buttons[buttonIndex].type == BTN_TYPE_ANALOG_INVERTED) analogRaw = 255 - analogRaw;
        fields[num_fields++] = {"r", analogRaw};
      }
    } else if (owner == PinOwner::BusOnOff || owner == PinOwner::UM_MultiRelay) {
      fields[num_fields++] = {"m", 1};
      fields[num_fields++] = {"s", digitalRead(gpio)};
    }
  }

  return writeJSONObject(0U, num_fields,
    [JC_CAPTURE_BY_MOVE(fields)](size_t i) mutable -> KeyValuePair { return std::move(fields[i]); });
}

static Element writePins() {
  constexpr size_t ENUM_PINS = WLED_NUM_PINS;
  return writeJSONObject(size_t(0), size_t(1),
    [](size_t) -> KeyValuePair {
      return KeyValuePair{ "pins", writeJSONList(size_t(0), ENUM_PINS, writePinItem) };
    });
}

static Element writeNodes() {
  // Produces {"nodes":[{"name":..,"type":N,"ip":..,"age":N,"vid":N},...]}
  // Nodes has no lock and is modified from other tasks (udp.cpp); following map
  // iterators or node references held across writer calls has caused crashes.
  // Instead the cursor is the node key itself (uint8_t unit id, walked 0-255):
  // each item looks its key up afresh, copies what it needs, and holds nothing.
  // Absent or IP-less keys produce an immediately-done writer, which is skipped.
  // TODO: some kind of locking on Nodes...
  return writeJSONObject({
    { "nodes", writeJSONList(0U, 256U, [](unsigned key) -> json_chunked::Element {
        auto it = Nodes.find(key);
        if (it == Nodes.end() || it->second.ip[0] == 0)
          return [](uint8_t*, size_t) -> WriteResult { return {true, 0}; };
        const NodeStruct& node = it->second;
        return writeJSONObject({
          { "name",   node.nodeName         },
          { "type",   node.nodeType         },
          { "ip",     node.ip.toString()    },
          { "age",    node.age              },
          { "vid",    node.build            }
        });
      })
    }
  });
}

static Element writeModeData() {
  return writeJSONList(size_t(0), size_t(strip.getModeCount()),
    [](size_t i, uint8_t* dest, size_t maxLen) -> size_t {
      // Extract the portion of ModeData after the '@' character
      char buf[256];
      strncpy_P(buf, strip.getModeData(i), sizeof(buf) - 1);
      buf[sizeof(buf) - 1] = '\0';
      const char* p = strchr(buf, '@');
      return quoteJsonString(dest, maxLen, p ? p + 1 : "");
    });
}

static Element writeModeNames() {
  return writeJSONList(size_t(0), size_t(strip.getModeCount()),
    [](size_t i, uint8_t* dest, size_t maxLen) -> size_t {
      // Extract the portion of ModeData before the '@' character, which is the user-friendly name
      char buf[256];
      strncpy_P(buf, strip.getModeData(i), sizeof(buf) - 1);
      buf[sizeof(buf) - 1] = '\0';
      char* p = strchr(buf, '@');
      if (p) *p = '\0';
      return quoteJsonString(dest, maxLen, buf);
    });
}

// AI: below section was generated by an AI
// Streaming response that owns the JSON buffer lock, for writers that reference pDoc.
// The lock is released as soon as the writer finishes, or when the response is destroyed
// (eg. if the client disconnects before the transfer completes).
class LockedChunkedResponse : public AsyncAbstractResponse {
  JSONBufferGuard _guard;   // declared before _writer so the lock outlives anything referencing pDoc
  Element _writer;

  public:
  LockedChunkedResponse(const AsyncWebServerRequest* request, Element writer, JSONBufferGuard&& guard)
    : _guard(std::move(guard)), _writer(std::move(writer)) {
    _code = 200;
    _contentType = FPSTR(CONTENT_TYPE_JSON);
    _sendContentLength = false;
    _chunked = request->version() > 0;  // HTTP/1.0 doesn't support chunked encoding; see beginChunkedResponse()
  }

  bool _sourceValid() const override { return bool(_writer); }

  size_t _fillBuffer(uint8_t* buf, size_t maxLen) override {
    WriteResult r = _writer(buf, maxLen);
    if (r.done) _guard.release();
    return toFillerResult(r, maxLen);
  }
};
// AI: end

static void respondJsonAll(AsyncWebServerRequest* request) {
  JSONBufferGuard guard(JSON_LOCK_SERVEJSON);
  if (!guard) {
    request->deferResponse();
    return;
  }

  // Populate state and info into pDoc sub-objects.
  // The lock is held until the chunked response finishes streaming.
  pDoc->clear();
  JsonObject stateObj = pDoc->createNestedObject("state");
  serializeState(stateObj);
  JsonObject infoObj = pDoc->createNestedObject("info");
  serializeInfo(infoObj);

  // Capture JsonVariants by value (pointer into pDoc, valid while lock held).
  JsonVariant stateVar = stateObj;
  JsonVariant infoVar  = infoObj;

  auto writer = writeJSONObject({
    { "state",       stateVar },
    { "info",        infoVar  },
    { "effects",     writeModeNames() },
    { "palettes",    makeProgmemRawWriter(JSON_palette_names) }
  });

  request->send(new LockedChunkedResponse(request, std::move(writer), std::move(guard)));
}

// Global buffer locking response helper class (to make sure lock is released when AsyncJsonResponse is destroyed)
class LockedJsonResponse: public AsyncJsonResponse {
  bool _holding_lock;
  public:
  // WARNING: constructor assumes requestJSONBufferLock() was successfully acquired externally/prior to constructing the instance
  // Not a good practice with C++. Unfortunately AsyncJsonResponse only has 2 constructors - for dynamic buffer or existing buffer,
  // with existing buffer it clears its content during construction
  // if the lock was not acquired (using JSONBufferGuard class) previous implementation still cleared existing buffer
  inline LockedJsonResponse(JsonDocument* doc, bool isArray) : AsyncJsonResponse(doc, isArray), _holding_lock(true) {};

  virtual size_t _fillBuffer(uint8_t *buf, size_t maxLen) { 
    size_t result = AsyncJsonResponse::_fillBuffer(buf, maxLen);
    // Release lock as soon as we're done filling content
    if (((result + _sentLength) >= (_contentLength)) && _holding_lock) {
      releaseJSONBufferLock();
      _holding_lock = false;
    }
    return result;
  }

  // destructor will remove JSON buffer lock when response is destroyed in AsyncWebServer
  virtual ~LockedJsonResponse() { if (_holding_lock) releaseJSONBufferLock(); };
};

void serveJson(AsyncWebServerRequest* request)
{
  enum class json_target {
    state, info, state_info, networks, config
  };
  // Default: bare /json → streaming all-in-one response
  bool isAll = true;
  json_target subJson = json_target::state; // placeholder; only used when isAll==false

  const String& url = request->url();
  if      (url.indexOf("state")    > 0) { isAll = false; subJson = json_target::state; }
  else if (url.indexOf("info")     > 0) { isAll = false; subJson = json_target::info; }
  else if (url.indexOf("si")       > 0) { isAll = false; subJson = json_target::state_info; }
  else if (url.indexOf("nodes") > 0) { respondJSONChunked(request, writeNodes()); return; }
  else if (url.indexOf("eff")   > 0) { respondJSONChunked(request, writeModeNames()); return; }
  else if (url.indexOf("palx")  > 0) { respondPalettes(request, request->hasParam(F("page")) ? max(0L, request->getParam(F("page"))->value().toInt()) : 0); return; }
  else if (url.indexOf("fxda")  > 0) { respondJSONChunked(request, writeModeData()); return; }
  else if (url.indexOf("net")   > 0) { isAll = false; subJson = json_target::networks; }
  else if (url.indexOf("cfg")   > 0) { isAll = false; subJson = json_target::config; }
  else if (url.indexOf("pins")  > 0) { respondJSONChunked(request, writePins()); return; }
  #ifdef WLED_ENABLE_JSONLIVE
  else if (url.indexOf("live")     > 0) {
    serveLiveLeds(request);
    return;
  }
  #endif
  else if (url.indexOf("pal") > 0) {
    request->send_P(200, FPSTR(CONTENT_TYPE_JSON), JSON_palette_names);
    return;
  }
  else if (url.length() > 6) { //not just /json
    serveJsonError(request, 501, ERR_NOT_IMPL);
    return;
  }

  if (isAll) { respondJsonAll(request); return; }

  if (!requestJSONBufferLock(JSON_LOCK_SERVEJSON)) {
    request->deferResponse();
    return;
  }
  // releaseJSONBufferLock() will be called when "response" is destroyed (from AsyncWebServer)
  // make sure you delete "response" if no "request->send(response);" is made
  LockedJsonResponse *response = new LockedJsonResponse(pDoc, false); // will clear and convert JsonDocument into JsonObject if necessary

  JsonVariant lDoc = response->getRoot();

  switch (subJson)
  {
    case json_target::state:
      serializeState(lDoc); break;
    case json_target::info:
      serializeInfo(lDoc); break;
    case json_target::networks:
      serializeNetworks(lDoc); break;
    case json_target::config:
      serializeConfig(lDoc); break;
    case json_target::state_info:
      {
        JsonObject state = lDoc.createNestedObject("state");
        serializeState(state);
        JsonObject info = lDoc.createNestedObject("info");
        serializeInfo(info);
      }
      break;
  }

  DEBUG_PRINTF_P("JSON buffer size: %u for request: %d\n", lDoc.memoryUsage(), subJson);

  [[maybe_unused]] size_t len = response->setLength();
  DEBUG_PRINTF_P("JSON content length: %u\n", len);

  request->send(response);
}

#ifdef WLED_ENABLE_JSONLIVE
#define MAX_LIVE_LEDS 256

bool serveLiveLeds(AsyncWebServerRequest* request, uint32_t wsClient)
{
  #ifdef WLED_ENABLE_WEBSOCKETS
  AsyncWebSocketClient * wsc = nullptr;
  if (!request) { //not HTTP, use Websockets
    wsc = ws.client(wsClient);
    if (!wsc || wsc->queueLength() > 0) return false; //only send if queue free
  }
  #endif

  unsigned used = strip.getLengthTotal();
  unsigned n = (used -1) /MAX_LIVE_LEDS +1; //only serve every n'th LED if count over MAX_LIVE_LEDS
#ifndef WLED_DISABLE_2D
  if (strip.isMatrix) {
    // ignore anything behid matrix (i.e. extra strip)
    used = Segment::maxWidth*Segment::maxHeight; // always the size of matrix (more or less than strip.getLengthTotal())
    n = 1;
    if (used > MAX_LIVE_LEDS) n = 2;
    if (used > MAX_LIVE_LEDS*4) n = 4;
  }
#endif

  DynamicBuffer buffer(9 + (9*(1+(used/n))) + 7 + 5 + 6 + 5 + 6 + 5 + 2);  
  char* buf = buffer.data();      // assign buffer for oappnd() functions
  strncpy_P(buffer.data(), "{\"leds\":[", buffer.size());
  buf += 9; // sizeof(PSTR()) from last line

  for (size_t i = 0; i < used; i += n)
  {
#ifndef WLED_DISABLE_2D
    if (strip.isMatrix && n>1 && (i/Segment::maxWidth)%n) i += Segment::maxWidth * (n-1);
#endif
    uint32_t c = strip.getPixelColor(i);
    uint8_t r = R(c);
    uint8_t g = G(c);
    uint8_t b = B(c);
    uint8_t w = W(c);
    r = scale8(qadd8(w, r), strip.getBrightness()); //R, add white channel to RGB channels as a simple RGBW -> RGB map
    g = scale8(qadd8(w, g), strip.getBrightness()); //G
    b = scale8(qadd8(w, b), strip.getBrightness()); //B
    buf += sprintf_P(buf, "\"%06X\",", RGBW32(r,g,b,0));
  }
  buf--;  // remove last comma
  buf += sprintf_P(buf, "],\"n\":%d", n);
#ifndef WLED_DISABLE_2D
  if (strip.isMatrix) {
    buf += sprintf_P(buf, ",\"w\":%d", Segment::maxWidth/n);
    buf += sprintf_P(buf, ",\"h\":%d", Segment::maxHeight/n);
  }
#endif
  (*buf++) = '}';
  (*buf++) = 0;
  
  if (request) {
    request->send(200, FPSTR(CONTENT_TYPE_JSON), toString(std::move(buffer)));
  }
  #ifdef WLED_ENABLE_WEBSOCKETS
  else {
    wsc->text(toString(std::move(buffer)));
  }
  #endif  
  return true;
}
#endif
