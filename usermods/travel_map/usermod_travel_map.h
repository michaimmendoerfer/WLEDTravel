#pragma once
#include "wled.h"
#include <vector>
#include <Wire.h>
#include <Adafruit_GFX.h>
#define NO_ADAFRUIT_SSD1306_COLOR_COMPATIBILITY
#include <Adafruit_SSD1306.h>

struct RoutePoint {
  uint16_t id;
  uint16_t led;
  String date;
  String place;
  bool isStart;
  bool isEnd;
  String lon;
  String lat;
  uint16_t pauseMs;
};

enum PlayMode {
  MODE_IDLE,
  MODE_SUBROUTE,
  MODE_INFINITE,
  MODE_BUILDUP_PAUSE
};

class TravelMapUsermod : public Usermod {
  private:
    // --- Konfigurierbare Parameter (WLED UI -> Config -> Usermods) ---
    bool enabled = true;
    int8_t fwdBtnPin = 18;
    int8_t revBtnPin = 19;
    bool oledEnabled = true;
    int8_t oledSda = 21;
    int8_t oledScl = 22;
    uint16_t defaultStepDelayMs = 120;
    uint16_t subrouteHoldMs = 4000;
    uint32_t endLoopDelayMs = 300000; // 5 Minuten am Ende der Route bis Neustart
    String csvPath = "/route.csv";

    // --- Laufzeitvariablen ---
    Adafruit_SSD1306* display = nullptr;
    bool oledReady = false;
    std::vector<RoutePoint> route;

    int currentIdx = -1;
    int litMaxIdx = -1;
    PlayMode playMode = MODE_IDLE;
    int direction = 1; // 1 = vorwaerts, -1 = rueckwaerts
    unsigned long lastStepTime = 0;
    bool holdingSubroute = false;
    bool holdingEnd = false;

    // --- WLED Effekt-Steuerung (Effect-Tab) ---
    static TravelMapUsermod* instance;
    bool effectActive = false;
    unsigned long lastEffectCall = 0;

    // --- Button-Zustandsautomat ---
    struct BtnState {
      int8_t pin = -1;
      bool lastRaw = HIGH;
      bool debounced = HIGH;
      unsigned long lastDebounce = 0;
      unsigned long pressStart = 0;
      unsigned long lastRelease = 0;
      uint8_t clickCount = 0;
      bool longHandled = false;
    };
    BtnState btnFwd;
    BtnState btnRev;

    const unsigned long DEBOUNCE_MS = 30;
    const unsigned long LONG_PRESS_MS = 650;
    const unsigned long DOUBLE_CLICK_MS = 350;

    bool parseBool(String s) {
      s.trim();
      s.toLowerCase();
      return (s == "1" || s == "true" || s == "ja" || s == "yes");
    }

    String normalizeCoord(String s) {
      s.trim();
      if (s.length() == 0) return "";
      s.replace("\xC2\xB0", String((char)248));

      int firstDot = s.indexOf('.');
      int secondDot = (firstDot >= 0) ? s.indexOf('.', firstDot + 1) : -1;
      bool looksLikeGermanThousands = (secondDot >= 0) ||
        (firstDot >= 0 && (s.length() - firstDot - 1) == 3 && s.indexOf((char)248) < 0 && s.indexOf(' ') < 0);

      if (looksLikeGermanThousands) {
        String clean = "";
        for (size_t i = 0; i < s.length(); i++) {
          char c = s[i];
          if (c == '-' || (c >= '0' && c <= '9')) {
            clean += c;
          }
        }
        if (clean.length() >= 5) {
          long rawVal = clean.toInt();
          float deg = rawVal / 10000.0f;
          return String(deg, 4);
        }
      }
      return s;
    }

    void initOled() {
      if (display != nullptr) {
        delete display;
        display = nullptr;
        oledReady = false;
      }
      if (!oledEnabled || oledSda < 0 || oledScl < 0) return;

      Wire.begin(oledSda, oledScl);
      display = new Adafruit_SSD1306(128, 64, &Wire, -1);
      if (display->begin(SSD1306_SWITCHCAPVCC, 0x3C)) {
        oledReady = true;
        display->cp437(true);
        display->clearDisplay();
        display->setTextColor(SSD1306_WHITE);
        display->setTextSize(1);
        display->setCursor(0, 0);
        display->println("TravelMap bereit");
        display->setCursor(0, 14);
        display->print("Punkte: ");
        display->println(route.size());
        display->display();
      }
    }

    void updateOled(int idx) {
      if (!oledReady || display == nullptr) return;
      display->clearDisplay();
      display->setTextColor(SSD1306_WHITE);

      if (idx < 0 || idx >= (int)route.size()) {
        display->setTextSize(1);
        display->setCursor(0, 0);
        display->println("Keine aktive Position");
        display->display();
        return;
      }

      const RoutePoint& p = route[idx];
      display->setTextSize(1);
      display->setCursor(0, 0);
      display->print("Datum: ");
      display->println(p.date);

      display->setCursor(0, 14);
      display->print("Ort:   ");
      display->println(p.place.length() > 0 ? p.place : "-");

      display->setCursor(0, 32);
      display->print("Lon:   ");
      display->println(p.lon.length() > 0 ? p.lon : "-");

      display->setCursor(0, 46);
      display->print("Lat:   ");
      display->println(p.lat.length() > 0 ? p.lat : "-");

      display->display();
    }

    void loadCsv() {
      route.clear();
      String path = csvPath;
      path.trim();
      if (!path.startsWith("/")) path = "/" + path;

      if (!WLED_FS.exists(path)) return;

      File f = WLED_FS.open(path, "r");
      if (!f) return;

      bool firstLine = true;
      char sep = ';';

      while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.startsWith("\xEF\xBB\xBF")) {
          line.remove(0, 3);
        }
        if (line.length() == 0 || line.startsWith("#")) continue;

        if (firstLine) {
          firstLine = false;
          if (line.indexOf(';') < 0 && line.indexOf(',') >= 0) {
            sep = ',';
          }
          String lower = line;
          lower.toLowerCase();
          if (lower.startsWith("id") || lower.indexOf("lednummer") >= 0) continue;
        }

        int p[8];
        int lastPos = -1;
        bool valid = true;
        for (int i = 0; i < 8; i++) {
          p[i] = line.indexOf(sep, lastPos + 1);
          if (p[i] < 0) { valid = false; break; }
          lastPos = p[i];
        }
        if (!valid) continue;

        RoutePoint rp;
        rp.id      = (uint16_t)line.substring(0, p[0]).toInt();
        int rawLed = line.substring(p[0] + 1, p[1]).toInt();
        rp.led     = (rawLed > 0) ? (uint16_t)(rawLed - 1) : 0;

        rp.date    = line.substring(p[1] + 1, p[2]); rp.date.trim();
        rp.place   = line.substring(p[2] + 1, p[3]); rp.place.trim();
        rp.isStart = parseBool(line.substring(p[3] + 1, p[4]));
        rp.isEnd   = parseBool(line.substring(p[4] + 1, p[5]));
        rp.lon     = normalizeCoord(line.substring(p[5] + 1, p[6]));
        rp.lat     = normalizeCoord(line.substring(p[6] + 1, p[7]));

        String pauseStr = line.substring(p[7] + 1);
        pauseStr.trim();
        rp.pauseMs = pauseStr.length() > 0 ? (uint16_t)pauseStr.toInt() : defaultStepDelayMs;

        route.push_back(rp);
      }
      f.close();
    }

    uint32_t getPointColor(const RoutePoint& rp) {
      Segment& seg = strip.getMainSegment();
      uint32_t fxColor = seg.colors[0];
      uint32_t bgColor = seg.colors[1];

      // Falls Fx oder Bg im Farbwaehler noch auf Schwarz (0) stehen, sinnvolle Standardfarben nutzen
      if ((fxColor & 0x00FFFFFF) == 0) {
        fxColor = RGBW32(255, 0, 0, 0);     // Staedte: Rot
      }
      if ((bgColor & 0x00FFFFFF) == 0) {
        bgColor = RGBW32(255, 255, 255, 0); // Route: Weiss
      }

      if (rp.place.length() > 0) {
        return fxColor;
      }
      return bgColor;
    }

    void clearAllLeds() {
      for (uint16_t i = 0; i < strip.getLengthTotal(); i++) {
        strip.setPixelColor(i, 0);
      }
    }

    // Schreibt die Pixel immer direkt in den LED-Buffer.
    // Wenn WLED im Effekt-Modus laeuft, ruft WLED selbst strip.show() direkt nach mode_travel_map() auf.
    // Im Button-Modus (wenn ein anderer Effekt wie Solid aktiv ist) rufen wir strip.show() auf.
    void applyLedsToStrip(int maxIdx, bool singleOnly) {
      clearAllLeds();
      if (maxIdx >= 0 && maxIdx < (int)route.size()) {
        if (singleOnly) {
          if (route[maxIdx].led < strip.getLengthTotal()) {
            strip.setPixelColor(route[maxIdx].led, getPointColor(route[maxIdx]));
          }
        } else {
          for (int i = 0; i <= maxIdx; i++) {
            if (route[i].led < strip.getLengthTotal()) {
              strip.setPixelColor(route[i].led, getPointColor(route[i]));
            }
          }
        }
      }
      if (!effectActive) {
        strip.show();
      }
    }

    void renderRouteState(int maxIdx, int oledIdx) {
      applyLedsToStrip(maxIdx, false);
      updateOled(oledIdx);
    }

    void renderSinglePixel(int targetIdx) {
      applyLedsToStrip(targetIdx, true);
      updateOled(targetIdx);
    }

    uint32_t getScaledStepDelay(uint16_t baseMs) {
      uint8_t spd = strip.getMainSegment().speed;
      if (spd == 0) spd = 1;
      float factor = 128.0f / (float)spd;
      if (factor < 0.15f) factor = 0.15f;
      if (factor > 8.0f) factor = 8.0f;
      return (uint32_t)(baseMs * factor);
    }

    void startBuildupEffect(int dir = 1) {
      if (route.empty()) loadCsv();
      if (route.empty()) return;

      // WLED einschalten falls es noch auf "Off" (bri == 0) steht
      if (bri == 0) {
        bri = 180;
        stateUpdated(CALL_MODE_DIRECT_CHANGE);
      }

      direction = (dir >= 0) ? 1 : -1;
      playMode = MODE_BUILDUP_PAUSE;
      holdingSubroute = false;
      holdingEnd = false;

      if (direction > 0) {
        // Direkt mit dem allerersten Pixel starten statt komplett dunkel zu warten
        currentIdx = 0;
        litMaxIdx = 0;
        if (route[0].isEnd && route.size() > 1) {
          holdingSubroute = true;
        }
      } else {
        currentIdx = (int)route.size() - 1;
        litMaxIdx = (int)route.size() - 1;
      }
      lastStepTime = millis();
      renderRouteState(litMaxIdx, currentIdx);
    }

    void jumpToToday(int dir) {
      if (route.empty()) loadCsv();
      if (route.empty()) return;

      if (bri == 0) {
        bri = 180;
        stateUpdated(CALL_MODE_DIRECT_CHANGE);
      }

      playMode = MODE_IDLE;
      holdingSubroute = false;
      holdingEnd = false;
      char todayBuf[16];
      snprintf(todayBuf, sizeof(todayBuf), "%02d.%02d.%04d", day(localTime), month(localTime), year(localTime));
      String todayStr(todayBuf);

      int found = -1;
      if (dir > 0) {
        for (int i = 0; i < (int)route.size(); i++) {
          if (route[i].date == todayStr) { found = i; break; }
        }
      } else {
        for (int i = (int)route.size() - 1; i >= 0; i--) {
          if (route[i].date == todayStr) { found = i; break; }
        }
      }

      if (found >= 0) {
        currentIdx = found;
        litMaxIdx = found;
        renderSinglePixel(currentIdx);
      } else if (oledReady && display != nullptr) {
        display->clearDisplay();
        display->setTextSize(1);
        display->setCursor(0, 0);
        display->println("Datum nicht in CSV:");
        display->setCursor(0, 16);
        display->println(todayStr);
        display->display();
      }
    }

    void triggerAction(int dir, uint8_t actionType) {
      if (route.empty()) loadCsv();
      if (route.empty()) return;

      if (bri == 0) {
        bri = 180;
        stateUpdated(CALL_MODE_DIRECT_CHANGE);
      }

      direction = dir;
      holdingSubroute = false;
      holdingEnd = false;

      if (actionType == 3) {
        jumpToToday(dir);
        return;
      }

      if (actionType == 1) {
        playMode = MODE_SUBROUTE;
        if (dir > 0) {
          if (currentIdx >= (int)route.size() - 1) {
            currentIdx = -1;
            litMaxIdx = -1;
          }
        } else {
          if (currentIdx <= 0) {
            currentIdx = (int)route.size();
            litMaxIdx = (int)route.size() - 1;
          }
        }
        lastStepTime = 0;
      } else if (actionType == 2) {
        startBuildupEffect(dir);
      }
    }

    void handleButton(BtnState& b, int dir) {
      if (b.pin < 0) return;
      bool raw = digitalRead(b.pin);
      unsigned long now = millis();

      if (raw != b.lastRaw) {
        b.lastDebounce = now;
        b.lastRaw = raw;
      }

      if ((now - b.lastDebounce) > DEBOUNCE_MS) {
        if (raw != b.debounced) {
          b.debounced = raw;
          if (b.debounced == LOW) {
            b.pressStart = now;
            b.longHandled = false;
          } else {
            if (!b.longHandled) {
              b.clickCount++;
              b.lastRelease = now;
            }
          }
        }
      }

      if (b.debounced == LOW && !b.longHandled && (now - b.pressStart) >= LONG_PRESS_MS) {
        b.longHandled = true;
        b.clickCount = 0;
        triggerAction(dir, 2);
      }

      if (b.clickCount > 0 && b.debounced == HIGH) {
        if (b.clickCount >= 2) {
          b.clickCount = 0;
          triggerAction(dir, 3);
        } else if ((now - b.lastRelease) > DOUBLE_CLICK_MS) {
          b.clickCount = 0;
          triggerAction(dir, 1);
        }
      }
    }

    static void mode_travel_map(void) {
      if (instance == nullptr) return;
      instance->lastEffectCall = millis();

      if (!instance->effectActive) {
        instance->effectActive = true;
        instance->startBuildupEffect(1);
      }

      instance->applyLedsToStrip(instance->litMaxIdx, false);
    }

  public:
    TravelMapUsermod() {
      instance = this;
    }

    void setup() {
      loadCsv();
      if (fwdBtnPin >= 0) { pinMode(fwdBtnPin, INPUT_PULLUP); btnFwd.pin = fwdBtnPin; }
      if (revBtnPin >= 0) { pinMode(revBtnPin, INPUT_PULLUP); btnRev.pin = revBtnPin; }
      initOled();

      strip.addEffect(255, &TravelMapUsermod::mode_travel_map, PSTR("Travel Map@Geschwindigkeit;Stadt (Fx),Route (Bg)"));
    }

    void loop() {
      if (!enabled) return;

      if (effectActive && (millis() - lastEffectCall > 500)) {
        effectActive = false;
        holdingEnd = false;
        playMode = MODE_IDLE;
      }

      handleButton(btnFwd, 1);
      handleButton(btnRev, -1);

      // Wichtig: Wenn WLED einen Standard-Effekt (z.B. Solid mit Schwarz) aktiv hat,
      // ueberschreibt WLED den Strip zyklisch. Deshalb zeichnen wir unseren Zustand im Idle nach.
      if (!effectActive && playMode == MODE_IDLE && litMaxIdx >= 0 && !route.empty()) {
        applyLedsToStrip(litMaxIdx, false);
        return;
      }

      if (playMode == MODE_IDLE || route.empty()) return;

      unsigned long now = millis();

      // --- Effekt: Teilroute sukzessive aufbauen -> kurz pausieren -> naechste -> am Ende 5 Min warten -> Neustart ---
      if (playMode == MODE_BUILDUP_PAUSE) {
        if (holdingEnd) {
          if (now - lastStepTime < endLoopDelayMs) return;
          holdingEnd = false;
          holdingSubroute = false;
          startBuildupEffect(direction);
          return;
        }

        if (holdingSubroute) {
          if (now - lastStepTime < subrouteHoldMs) return;
          holdingSubroute = false;
          lastStepTime = now;
        } else {
          uint16_t baseWait = (currentIdx >= 0 && currentIdx < (int)route.size()) ? route[currentIdx].pauseMs : 0;
          uint32_t wait = getScaledStepDelay(baseWait);
          if (lastStepTime != 0 && (now - lastStepTime < wait)) return;
          lastStepTime = now;

          int nextIdx = currentIdx + direction;
          if (nextIdx < 0 || nextIdx >= (int)route.size()) {
            holdingEnd = true;
            return;
          }

          currentIdx = nextIdx;
          if (direction > 0) {
            litMaxIdx = currentIdx;
            renderRouteState(litMaxIdx, currentIdx);
          } else {
            litMaxIdx = currentIdx - 1;
            renderRouteState(litMaxIdx, currentIdx);
          }

          bool reachedBoundary = (direction > 0 && route[currentIdx].isEnd) ||
                                 (direction < 0 && route[currentIdx].isStart);
          bool isLastOverall   = (direction > 0 && currentIdx == (int)route.size() - 1) ||
                                 (direction < 0 && currentIdx == 0);

          if (isLastOverall) {
            holdingEnd = true;
          } else if (reachedBoundary) {
            holdingSubroute = true;
          }
        }
        return;
      }

      // --- Einzelschritt / Teilroute (Shortpress) oder Endlos ---
      uint16_t baseWait = defaultStepDelayMs;
      if (currentIdx >= 0 && currentIdx < (int)route.size()) {
        baseWait = route[currentIdx].pauseMs;
      }
      uint32_t wait = getScaledStepDelay(baseWait);

      if (now - lastStepTime < wait) return;
      lastStepTime = now;

      int nextIdx = currentIdx + direction;

      if (playMode == MODE_INFINITE) {
        if (nextIdx >= (int)route.size()) nextIdx = 0;
        if (nextIdx < 0) nextIdx = (int)route.size() - 1;
        currentIdx = nextIdx;
        litMaxIdx = currentIdx;
        renderRouteState(litMaxIdx, currentIdx);
        return;
      }

      if (playMode == MODE_SUBROUTE) {
        if (nextIdx < 0 || nextIdx >= (int)route.size()) {
          playMode = MODE_IDLE;
          return;
        }

        currentIdx = nextIdx;
        if (direction > 0) {
          litMaxIdx = currentIdx;
          renderRouteState(litMaxIdx, currentIdx);
          if (route[currentIdx].isEnd) {
            playMode = MODE_IDLE;
          }
        } else {
          litMaxIdx = currentIdx - 1;
          renderRouteState(litMaxIdx, currentIdx);
          if (route[currentIdx].isStart) {
            playMode = MODE_IDLE;
          }
        }
      }
    }

    void readFromJsonState(JsonObject& root) {
      JsonObject mod = root[FPSTR("TravelMap")];
      if (mod.isNull()) return;

      if (mod[FPSTR("mode")].is<const char*>()) {
        String m = mod[FPSTR("mode")].as<String>();
        m.toLowerCase();
        int dir = mod[FPSTR("dir")] | 1;
        if (m == "buildup") {
          startBuildupEffect(dir);
        } else if (m == "subroute") {
          triggerAction(dir, 1);
        } else if (m == "infinite") {
          if (route.empty()) loadCsv();
          direction = (dir >= 0) ? 1 : -1;
          playMode = MODE_INFINITE;
          holdingSubroute = false;
          holdingEnd = false;
          lastStepTime = 0;
        } else if (m == "today") {
          jumpToToday(dir);
        }
      }
    }

    void addToConfig(JsonObject& root) {
      JsonObject top = root[FPSTR("TravelMap")];
      if (top.isNull()) top = root.createNestedObject(FPSTR("TravelMap"));

      top[FPSTR("Aktiv")] = enabled;
      top[FPSTR("ButtonVorwaertsGPIO")] = fwdBtnPin;
      top[FPSTR("ButtonRueckwaertsGPIO")] = revBtnPin;
      top[FPSTR("OLEDAktiv")] = oledEnabled;
      top[FPSTR("OLEDSdaGPIO")] = oledSda;
      top[FPSTR("OLEDSclGPIO")] = oledScl;
      top[FPSTR("StandardSchrittMs")] = defaultStepDelayMs;
      top[FPSTR("TeilroutenPauseMs")] = subrouteHoldMs;
      top[FPSTR("EndeNeustartMs")] = endLoopDelayMs;
      top[FPSTR("CSVPfad")] = csvPath;
    }

    bool readFromConfig(JsonObject& root) {
      JsonObject top = root[FPSTR("TravelMap")];
      if (top.isNull()) return false;

      enabled            = top[FPSTR("Aktiv")] | enabled;
      fwdBtnPin          = top[FPSTR("ButtonVorwaertsGPIO")] | fwdBtnPin;
      revBtnPin          = top[FPSTR("ButtonRueckwaertsGPIO")] | revBtnPin;
      oledEnabled        = top[FPSTR("OLEDAktiv")] | oledEnabled;
      oledSda            = top[FPSTR("OLEDSdaGPIO")] | oledSda;
      oledScl            = top[FPSTR("OLEDSclGPIO")] | oledScl;
      defaultStepDelayMs = top[FPSTR("StandardSchrittMs")] | defaultStepDelayMs;
      subrouteHoldMs     = top[FPSTR("TeilroutenPauseMs")] | subrouteHoldMs;
      endLoopDelayMs     = top[FPSTR("EndeNeustartMs")] | endLoopDelayMs;
      csvPath            = top[FPSTR("CSVPfad")] | csvPath;

      if (fwdBtnPin >= 0) { pinMode(fwdBtnPin, INPUT_PULLUP); btnFwd.pin = fwdBtnPin; }
      if (revBtnPin >= 0) { pinMode(revBtnPin, INPUT_PULLUP); btnRev.pin = revBtnPin; }
      initOled();
      loadCsv();
      return true;
    }

    void addToJsonInfo(JsonObject& root) {
      JsonObject user = root[FPSTR("u")];
      if (user.isNull()) user = root.createNestedObject(FPSTR("u"));

      JsonArray countArr = user.createNestedArray(FPSTR("TravelMap Punkte"));
      countArr.add(route.size());

      JsonArray modeArr = user.createNestedArray(FPSTR("TravelMap Status"));
      if (playMode == MODE_IDLE) modeArr.add("Bereit (Idle)");
      else if (playMode == MODE_SUBROUTE) modeArr.add("Teilroute aktiv");
      else if (playMode == MODE_BUILDUP_PAUSE) modeArr.add(holdingEnd ? "Ende-Pause (5m)" : (holdingSubroute ? "Etappen-Pause" : "Aufbau laeuft"));
      else modeArr.add("Endlos");

      if (currentIdx >= 0 && currentIdx < (int)route.size()) {
        JsonArray posArr = user.createNestedArray(FPSTR("TravelMap Aktiv"));
        String info = route[currentIdx].date;
        if (route[currentIdx].place.length() > 0) {
          info += " - " + route[currentIdx].place;
        }
        posArr.add(info);
      }
    }

    uint16_t getId() {
      return USERMOD_ID_EXAMPLE;
    }
};

TravelMapUsermod* TravelMapUsermod::instance = nullptr;
