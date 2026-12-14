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

    String formatCoordForOled(String s) {
      s.trim();
      s.replace("\xC2\xB0", String((char)248));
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
      display->println(p.lon.length() > 0 ? formatCoordForOled(p.lon) : "-");

      display->setCursor(0, 46);
      display->print("Lat:   ");
      display->println(p.lat.length() > 0 ? formatCoordForOled(p.lat) : "-");

      display->display();
    }

    void loadCsv() {
      route.clear();
      if (!WLED_FS.exists(csvPath)) return;

      File f = WLED_FS.open(csvPath, "r");
      if (!f) return;

      bool firstLine = true;
      char sep = ';';

      while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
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

        // 0:ID | 1:LedNummer | 2:Datum | 3:Ortsname | 4:istStart | 5:istEnde | 6:Laengengrad | 7:Breitengrad | 8:Pause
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
        rp.led     = (uint16_t)line.substring(p[0] + 1, p[1]).toInt();
        rp.date    = line.substring(p[1] + 1, p[2]); rp.date.trim();
        rp.place   = line.substring(p[2] + 1, p[3]); rp.place.trim();
        rp.isStart = parseBool(line.substring(p[3] + 1, p[4]));
        rp.isEnd   = parseBool(line.substring(p[4] + 1, p[5]));
        rp.lon     = line.substring(p[5] + 1, p[6]); rp.lon.trim();
        rp.lat     = line.substring(p[6] + 1, p[7]); rp.lat.trim();

        String pauseStr = line.substring(p[7] + 1);
        pauseStr.trim();
        rp.pauseMs = pauseStr.length() > 0 ? (uint16_t)pauseStr.toInt() : defaultStepDelayMs;

        route.push_back(rp);
      }
      f.close();
    }

    // Farben aus dem WLED-Farbwaehler (Hauptsegment 0):
    // colors[0] = Fx (Staedte / Orte)
    // colors[1] = Bg (normale Streckenpixel)
    // Unbenutzte Pixel = Schwarz (0)
    uint32_t getPointColor(const RoutePoint& rp) {
      Segment& seg = strip.getMainSegment();
      uint32_t fxColor = seg.colors[0];
      uint32_t bgColor = seg.colors[1];

      // Fallback falls Bg im Farbwaehler noch auf Schwarz steht
      if ((bgColor & 0x00FFFFFF) == 0 && (fxColor & 0x00FFFFFF) == 0) {
        fxColor = RGBW32(255, 0, 0, 0);
        bgColor = RGBW32(255, 255, 255, 0);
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

    void renderRouteState(int maxIdx, int oledIdx) {
      clearAllLeds();
      if (maxIdx >= 0 && maxIdx < (int)route.size()) {
        for (int i = 0; i <= maxIdx; i++) {
          if (route[i].led < strip.getLengthTotal()) {
            strip.setPixelColor(route[i].led, getPointColor(route[i]));
          }
        }
      }
      if (!effectActive) {
        strip.show();
      }
      updateOled(oledIdx);
    }

    void renderSinglePixel(int targetIdx) {
      clearAllLeds();
      if (targetIdx >= 0 && targetIdx < (int)route.size()) {
        if (route[targetIdx].led < strip.getLengthTotal()) {
          strip.setPixelColor(route[targetIdx].led, getPointColor(route[targetIdx]));
        }
      }
      if (!effectActive) {
        strip.show();
      }
      updateOled(targetIdx);
    }

    // Berechnet die Schrittdauer abhaengig vom WLED-Speed-Regler (0..255, Mitte 128 = 1.0x)
    uint32_t getScaledStepDelay(uint16_t baseMs) {
      uint8_t spd = strip.getMainSegment().speed;
      if (spd == 0) spd = 1;
      // spd = 128 -> Faktor 1.0 | spd = 255 -> ~0.25x (schneller) | spd = 1 -> ~4.0x (langsamer)
      float factor = 128.0f / (float)spd;
      if (factor < 0.15f) factor = 0.15f;
      if (factor > 8.0f) factor = 8.0f;
      return (uint32_t)(baseMs * factor);
    }

    void startBuildupEffect(int dir = 1) {
      if (route.empty()) loadCsv();
      if (route.empty()) return;

      direction = (dir >= 0) ? 1 : -1;
      playMode = MODE_BUILDUP_PAUSE;
      holdingSubroute = false;
      holdingEnd = false;

      if (direction > 0) {
        currentIdx = -1;
        litMaxIdx = -1;
      } else {
        currentIdx = (int)route.size();
        litMaxIdx = (int)route.size() - 1;
      }
      lastStepTime = 0;
      renderRouteState(litMaxIdx, currentIdx);
    }

    void jumpToToday(int dir) {
      if (route.empty()) loadCsv();
      if (route.empty()) return;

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

    // --- WLED Effekt-Callback (wird von der WLED Effekt-Engine zyklisch gerufen) ---
    static uint16_t mode_travel_map(void) {
      if (instance == nullptr) return 350;
      instance->lastEffectCall = millis();

      if (!instance->effectActive) {
        instance->effectActive = true;
        instance->startBuildupEffect(1);
      }

      // WLED Effekt-Loop aktualisiert das Segment kontinuierlich mit aktuellen Fx/Bg-Farben
      instance->renderRouteState(instance->litMaxIdx, instance->currentIdx);
      return FRAMETIME;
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

      // Effekt in der WLED-Effektliste registrieren
      // Syntax: "Effektname@Slider1,Slider2;Farbe1(Fx),Farbe2(Bg)"
      strip.addEffect(255, &TravelMapUsermod::mode_travel_map, PSTR("Travel Map@Geschwindigkeit;Stadt (Fx),Route (Bg)"));
    }

    void loop() {
      if (!enabled) return;

      // Pruefen, ob der WLED-Effekt im UI wieder deaktiviert/gewechselt wurde
      if (effectActive && (millis() - lastEffectCall > 500)) {
        effectActive = false;
        holdingEnd = false;
        playMode = MODE_IDLE;
      }

      handleButton(btnFwd, 1);
      handleButton(btnRev, -1);

      if (playMode == MODE_IDLE || route.empty()) return;

      unsigned long now = millis();

      // --- Effekt: Teilroute sukzessive aufbauen -> kurz pausieren -> naechste -> am Ende 5 Min warten -> Neustart ---
      if (playMode == MODE_BUILDUP_PAUSE) {
        if (holdingEnd) {
          if (now - lastStepTime < endLoopDelayMs) return;
          // Nach 5 Minuten komplett neu von vorne starten
          holdingEnd = false;
          holdingSubroute = false;
          if (direction > 0) {
            currentIdx = -1;
            litMaxIdx = -1;
          } else {
            currentIdx = (int)route.size();
            litMaxIdx = (int)route.size() - 1;
          }
          lastStepTime = 0;
          renderRouteState(litMaxIdx, currentIdx);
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
            // Am Ende der kompletten Route 5 Minuten verharren, dann Neustart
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

    // --- Start per WLED-Preset / JSON-API moeglich ---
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

    uint16_t getId() {
      return USERMOD_ID_EXAMPLE;
    }
};

TravelMapUsermod* TravelMapUsermod::instance = nullptr;
