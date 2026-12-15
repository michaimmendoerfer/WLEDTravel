#pragma once
#include "wled.h"
#include <vector>
#include <SPI.h>
#include <Adafruit_GFX.h>
#include <Adafruit_ST7789.h>

struct CsvWaypoint {
  uint16_t id;
  uint16_t led; // 0-basierter WLED-Index
  String date;
  String place;
  bool isStart;
  bool isEnd;
  String lon;
  String lat;
  uint16_t pauseMs;
};

struct RenderStep {
  uint16_t led;
  String date;
  String place;
  bool isCity;        // true = CSV-Punkt mit Ortsname (Fx-Farbe), false = Zwischen-LED (Bg-Farbe)
  bool isStageStart;
  bool isStageEnd;
  String lon;
  String lat;
  uint16_t pauseMs;
  int stageIndex;     // Index der Etappe (0..N-1)
};

enum PlayMode {
  MODE_IDLE,
  MODE_SUBROUTE,
  MODE_INFINITE,
  MODE_BUILDUP_PAUSE
};

class TravelMapUsermod : public Usermod {
  private:
    // --- Standard-Belegung exakt fuer LilyGO TTGO T-Display (ESP32, 1.14" ST7789 240x135) ---
    bool enabled = true;
    int8_t fwdBtnPin = 35;
    int8_t revBtnPin = 0;

    // --- Eingebautes TFT ST7789 (240x135, SPI) auf dem TTGO T-Display ---
    bool tftEnabled = true;
    int8_t tftMosi = 19;
    int8_t tftSclk = 18;
    int8_t tftCs   = 5;
    int8_t tftDc   = 16;
    int8_t tftRst  = 23;
    int8_t tftBl   = 4;
    uint8_t tftRotation = 1; // 1 oder 3 = Querformat 240x135

    uint16_t defaultStepDelayMs = 120;
    uint16_t subrouteHoldMs = 4000;
    uint32_t endLoopDelayMs = 300000; // 5 Minuten am Ende der Route bis Neustart
    uint8_t tailLength = 4;           // Schweif-Laenge inklusive Spitze (z.B. 4 Pixel)
    String csvPath = "/route.csv";

    // --- Laufzeitvariablen ---
    SPIClass* tftSpi = nullptr;
    Adafruit_ST7789* display = nullptr;
    bool tftReady = false;
    std::vector<CsvWaypoint> waypoints;
    std::vector<RenderStep> route;

    int currentIdx = -1;
    int litMinIdx = -1;
    int litMaxIdx = -1;
    PlayMode playMode = MODE_IDLE;
    int direction = 1; // 1 = vorwaerts, -1 = rueckwaerts
    unsigned long lastStepTime = 0;
    bool holdingSubroute = false;
    bool holdingEnd = false;

    // --- Testlauf beim ersten Trigger (Taster oder Effekt-Aufruf) ---
    bool testRunPending = false;
    bool testRunActive = false;
    uint8_t testPhase = 0; // 0 = Rot, 1 = Gruen, 2 = Blau, 3 = Weiss
    unsigned long testLastSwitch = 0;
    int pendingDir = 1;
    uint8_t pendingAction = 0; // 0 = Effekt-Buildup, 1 = Shortpress, 2 = Longpress, 3 = Doubleclick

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

    void configureButtonPin(int8_t pin, BtnState& state) {
      state.pin = pin;
      if (pin < 0) return;
      if (pin >= 34 && pin <= 39) {
        pinMode(pin, INPUT);
      } else {
        pinMode(pin, INPUT_PULLUP);
      }
      state.lastRaw = digitalRead(pin);
      state.debounced = state.lastRaw;
    }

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

    long dateToComparable(const String& d) {
      int p1 = d.indexOf('.');
      int p2 = (p1 >= 0) ? d.indexOf('.', p1 + 1) : -1;
      if (p1 < 0 || p2 < 0) return -1;
      long dayVal   = d.substring(0, p1).toInt();
      long monthVal = d.substring(p1 + 1, p2).toInt();
      long yearVal  = d.substring(p2 + 1).toInt();
      if (yearVal < 100) yearVal += 2000;
      return yearVal * 10000L + monthVal * 100L + dayVal;
    }

    void initTft() {
      if (display != nullptr) {
        delete display;
        display = nullptr;
        tftReady = false;
      }
      if (tftSpi != nullptr) {
        tftSpi->end();
        delete tftSpi;
        tftSpi = nullptr;
      }
      if (!tftEnabled || tftSclk < 0 || tftMosi < 0 || tftDc < 0) return;

      if (tftBl >= 0) {
        pinMode(tftBl, OUTPUT);
        digitalWrite(tftBl, HIGH);
      }

      tftSpi = new SPIClass(VSPI);
      tftSpi->begin(tftSclk, -1, tftMosi, tftCs);

      display = new Adafruit_ST7789(tftSpi, tftCs, tftDc, tftRst);
      display->init(135, 240);
      display->setRotation(tftRotation % 4);
      display->cp437(true);
      tftReady = true;

      display->fillScreen(ST77XX_BLACK);
      display->setTextColor(ST77XX_CYAN);
      display->setTextSize(2);
      display->setCursor(8, 12);
      display->println("TravelMap bereit");

      display->setTextColor(ST77XX_WHITE);
      display->setTextSize(2);
      display->setCursor(8, 46);
      display->print("Etappen: ");
      display->println(waypoints.size());

      display->setCursor(8, 74);
      display->print("LEDs:    ");
      display->println(route.size());
    }

    void updateTft(int idx) {
      if (!tftReady || display == nullptr) return;
      display->fillScreen(ST77XX_BLACK);

      if (testRunActive) {
        uint16_t bannerColors[4] = {ST77XX_RED, ST77XX_GREEN, ST77XX_BLUE, ST77XX_WHITE};
        const char* names[4] = {"1/4: Rot", "2/4: Gruen", "3/4: Blau", "4/4: Weiss"};
        display->fillRect(0, 0, display->width(), 32, bannerColors[testPhase % 4]);
        display->setTextColor(testPhase == 3 ? ST77XX_BLACK : ST77XX_WHITE);
        display->setTextSize(2);
        display->setCursor(8, 8);
        display->println("LED Testlauf");

        display->setTextColor(ST77XX_WHITE);
        display->setCursor(8, 56);
        display->println(names[testPhase % 4]);
        return;
      }

      if (idx < 0 || idx >= (int)route.size()) {
        display->setTextColor(ST77XX_YELLOW);
        display->setTextSize(2);
        display->setCursor(8, 52);
        display->println("Keine Position");
        return;
      }

      const RenderStep& p = route[idx];

      display->fillRect(0, 0, display->width(), 28, 0x18E3);
      display->setTextColor(ST77XX_CYAN);
      display->setTextSize(2);
      display->setCursor(8, 6);
      display->print(p.date);

      String ledInfo = String(p.led + 1);
      display->setTextColor(ST77XX_LIGHTGREY);
      display->setCursor(display->width() - (ledInfo.length() * 12) - 8, 6);
      display->print(ledInfo);

      display->setTextColor(p.isCity ? ST77XX_ORANGE : ST77XX_WHITE);
      display->setTextSize(2);
      display->setCursor(8, 40);
      String placeText = p.place.length() > 0 ? p.place : "Unterwegs...";
      if (placeText.length() > 19) {
        placeText = placeText.substring(0, 18) + ".";
      }
      display->println(placeText);

      display->drawFastHLine(8, 70, display->width() - 16, 0x4208);

      display->setTextColor(ST77XX_GREEN);
      display->setTextSize(2);
      display->setCursor(8, 80);
      display->print("Lat: ");
      display->println(p.lat.length() > 0 ? p.lat : "-");

      display->setCursor(8, 106);
      display->print("Lon: ");
      display->println(p.lon.length() > 0 ? p.lon : "-");
    }

    void expandWaypointsToRoute() {
      route.clear();
      if (waypoints.empty()) return;

      int stageCounter = 0;

      for (size_t w = 0; w < waypoints.size(); w++) {
        const CsvWaypoint& curr = waypoints[w];

        RenderStep rs;
        rs.led          = curr.led;
        rs.date         = curr.date;
        rs.place        = curr.place;
        rs.isCity       = (curr.place.length() > 0);
        rs.isStageStart = (w == 0) ? true : curr.isStart;
        rs.isStageEnd   = (w > 0 && curr.isEnd);
        rs.lon          = curr.lon;
        rs.lat          = curr.lat;
        rs.pauseMs      = curr.pauseMs;
        rs.stageIndex   = stageCounter;
        route.push_back(rs);

        if (w + 1 < waypoints.size()) {
          const CsvWaypoint& next = waypoints[w + 1];
          int diff = (int)next.led - (int)curr.led;
          int stepSign = (diff > 0) ? 1 : ((diff < 0) ? -1 : 0);
          int gapCount = abs(diff) - 1;

          if (gapCount > 0) {
            uint16_t interpPause = (curr.pauseMs > 0) ? curr.pauseMs : defaultStepDelayMs;
            for (int k = 1; k <= gapCount; k++) {
              RenderStep mid;
              mid.led          = (uint16_t)((int)curr.led + k * stepSign);
              mid.date         = (k <= (gapCount / 2)) ? curr.date : next.date;
              mid.place        = "";
              mid.isCity       = false;
              mid.isStageStart = false;
              mid.isStageEnd   = false;
              mid.lon          = "";
              mid.lat          = "";
              mid.pauseMs      = interpPause;
              mid.stageIndex   = stageCounter;
              route.push_back(mid);
            }
          }

          if (w > 0 && curr.isEnd) {
            stageCounter++;
          }
        }
      }
    }

    void loadCsv() {
      waypoints.clear();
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

        // 0:ID | 1:LedNummer | 2:Datum | 3:Ortsname | 4:istStart | 5:istEnde | 6:Breitengrad | 7:Laengengrad | 8:Pause
        int p[8];
        int lastPos = -1;
        bool valid = true;
        for (int i = 0; i < 8; i++) {
          p[i] = line.indexOf(sep, lastPos + 1);
          if (p[i] < 0) { valid = false; break; }
          lastPos = p[i];
        }
        if (!valid) continue;

        CsvWaypoint wp;
        wp.id      = (uint16_t)line.substring(0, p[0]).toInt();
        int rawLed = line.substring(p[0] + 1, p[1]).toInt();
        wp.led     = (rawLed > 0) ? (uint16_t)(rawLed - 1) : 0;

        wp.date    = line.substring(p[1] + 1, p[2]); wp.date.trim();
        wp.place   = line.substring(p[2] + 1, p[3]); wp.place.trim();
        wp.isStart = parseBool(line.substring(p[3] + 1, p[4]));
        wp.isEnd   = parseBool(line.substring(p[4] + 1, p[5]));
        wp.lat     = normalizeCoord(line.substring(p[5] + 1, p[6]));
        wp.lon     = normalizeCoord(line.substring(p[6] + 1, p[7]));

        String pauseStr = line.substring(p[7] + 1);
        pauseStr.trim();
        wp.pauseMs = pauseStr.length() > 0 ? (uint16_t)pauseStr.toInt() : defaultStepDelayMs;

        waypoints.push_back(wp);
      }
      f.close();

      expandWaypointsToRoute();
    }

    uint32_t getCityColor() {
      Segment& seg = strip.getMainSegment();
      uint32_t fxColor = seg.colors[0];
      if (fxColor == 0) {
        return RGBW32(255, 0, 0, 0); // Standard: Rot
      }
      return fxColor;
    }

    uint32_t getRouteColor() {
      Segment& seg = strip.getMainSegment();
      uint32_t bgColor = seg.colors[1];
      if (bgColor == 0) {
        return RGBW32(255, 255, 255, 0); // Standard: Weiss
      }
      return bgColor;
    }

    uint32_t getCursorColor() {
      Segment& seg = strip.getMainSegment();
      uint32_t csColor = seg.colors[2];
      if (csColor == 0) {
        return RGBW32(0, 255, 255, 0); // Standard: Cyan
      }
      return csColor;
    }

    // Mischt zwei Farben linear (ratio 0..255: 255 = volle Farbe A, 0 = volle Farbe B)
    uint32_t blendColors(uint32_t colA, uint32_t colB, uint8_t ratio) {
      uint8_t rA = (colA >> 16) & 0xFF, gA = (colA >> 8) & 0xFF, bA = colA & 0xFF, wA = (colA >> 24) & 0xFF;
      uint8_t rB = (colB >> 16) & 0xFF, gB = (colB >> 8) & 0xFF, bB = colB & 0xFF, wB = (colB >> 24) & 0xFF;

      uint16_t inv = 255 - ratio;
      uint8_t r = (uint8_t)((rA * ratio + rB * inv) / 255);
      uint8_t g = (uint8_t)((gA * ratio + gB * inv) / 255);
      uint8_t b = (uint8_t)((bA * ratio + bB * inv) / 255);
      uint8_t w = (uint8_t)((wA * ratio + wB * inv) / 255);
      return RGBW32(r, g, b, w);
    }

    void writePixelAllLayers(uint16_t idx, uint32_t color) {
      uint16_t total = strip.getLengthTotal();
      if (idx >= total) return;
      strip.setPixelColor(idx, color);
      Segment& seg = strip.getMainSegment();
      if (idx >= seg.start && idx < seg.stop) {
        seg.setPixelColor(idx - seg.start, color);
      }
    }

    void clearAllLeds() {
      uint16_t total = strip.getLengthTotal();
      for (uint16_t i = 0; i < total; i++) {
        strip.setPixelColor(i, 0);
      }
      Segment& seg = strip.getMainSegment();
      uint16_t segLen = seg.length();
      for (uint16_t i = 0; i < segLen; i++) {
        seg.setPixelColor(i, 0);
      }
    }

    void renderTestPattern() {
      uint32_t colors[4] = {
        RGBW32(255, 0, 0, 0),
        RGBW32(0, 255, 0, 0),
        RGBW32(0, 0, 255, 0),
        RGBW32(255, 255, 255, 0)
      };
      uint32_t c = colors[testPhase % 4];
      uint16_t total = strip.getLengthTotal();
      for (uint16_t i = 0; i < total; i++) {
        writePixelAllLayers(i, c);
      }
    }

    // Drei-Pass-Zeichnung:
    // 1. Alle Zwischen-LEDs der beleuchteten Strecke in Routenfarbe (Bg)
    // 2. Alle Staedte der beleuchteten Strecke darueber in Stadtfarbe (Fx)
    // 3. Waehrend der Bewegung ein abklingender Schweif in Cursor-Farbe (Cs) hinter der aktuellen Spitze
    void applyLedsRange(int minIdx, int maxIdx, int headIdx) {
      if (testRunActive) {
        renderTestPattern();
        return;
      }

      clearAllLeds();
      if (minIdx >= 0 && maxIdx >= minIdx && maxIdx < (int)route.size()) {
        uint32_t routeCol = getRouteColor();
        uint32_t cityCol  = getCityColor();

        // Pass 1: Strecken-Pixel (Nicht-Staedte)
        for (int i = minIdx; i <= maxIdx; i++) {
          if (!route[i].isCity) {
            writePixelAllLayers(route[i].led, routeCol);
          }
        }

        // Pass 2: Staedte immer sichtbar ueber die Strecke zeichnen
        for (int i = minIdx; i <= maxIdx; i++) {
          if (route[i].isCity) {
            writePixelAllLayers(route[i].led, cityCol);
          }
        }
      }

      // Pass 3: Abklingender Schweif waehrend aktiver Bewegung
      bool isMoving = (playMode == MODE_SUBROUTE || playMode == MODE_INFINITE ||
                       (playMode == MODE_BUILDUP_PAUSE && !holdingSubroute && !holdingEnd));
      if (isMoving && tailLength > 0 && headIdx >= 0 && headIdx < (int)route.size()) {
        uint32_t cursorCol = getCursorColor();

        // Schweif vom hintersten Schweif-Pixel bis zur Spitze zeichnen, damit die Spitze (t = 0) dominiert
        for (int t = (int)tailLength - 1; t >= 0; t--) {
          int trailIdx = headIdx - (t * direction);
          if (trailIdx < 0 || trailIdx >= (int)route.size()) continue;
          // Keine Pixel beleuchten, die beim Vorwaertsaufbau noch vor dem aktuellen Fortschritt liegen
          if (direction > 0 && trailIdx > maxIdx) continue;

          // Helligkeits-/Mischungsanteil: Spitze = 255 (100%), danach linear abfallend
          uint8_t ratio = (uint8_t)((255 * ((int)tailLength - t)) / (int)tailLength);

          // Basisfarbe dieses Pixels bestimmen (falls er bereits zur beleuchteten Strecke gehoert)
          uint32_t baseCol = 0;
          if (minIdx >= 0 && trailIdx >= minIdx && trailIdx <= maxIdx) {
            baseCol = route[trailIdx].isCity ? getCityColor() : getRouteColor();
          }

          uint32_t blended = blendColors(cursorCol, baseCol, ratio);
          writePixelAllLayers(route[trailIdx].led, blended);
        }
      }
    }

    void renderRangeState(int minIdx, int maxIdx, int tftIdx) {
      litMinIdx = minIdx;
      litMaxIdx = maxIdx;
      applyLedsRange(litMinIdx, litMaxIdx, tftIdx);
      updateTft(tftIdx);
    }

    uint32_t getScaledStepDelay(uint16_t baseMs) {
      uint8_t spd = strip.getMainSegment().speed;
      if (spd == 0) spd = 1;
      float factor = 128.0f / (float)spd;
      if (factor < 0.15f) factor = 0.15f;
      if (factor > 8.0f) factor = 8.0f;
      return (uint32_t)(baseMs * factor);
    }

    void beginTestRun(int dir, uint8_t action) {
      if (bri == 0) {
        bri = 180;
        stateUpdated(CALL_MODE_DIRECT_CHANGE);
      }
      pendingDir = dir;
      pendingAction = action;
      testRunActive = true;
      testPhase = 0;
      testLastSwitch = millis();
      renderTestPattern();
      updateTft(-1);
    }

    void finishTestRunAndExecutePending() {
      testRunActive = false;
      if (pendingAction == 0 || pendingAction == 2) {
        startBuildupEffect(pendingDir);
      } else if (pendingAction == 1) {
        executeSubrouteAction(pendingDir);
      } else if (pendingAction == 3) {
        jumpToToday(pendingDir);
      }
    }

    void startBuildupEffect(int dir = 1) {
      if (route.empty()) loadCsv();
      if (route.empty()) return;

      if (bri == 0) {
        bri = 180;
        stateUpdated(CALL_MODE_DIRECT_CHANGE);
      }

      direction = (dir >= 0) ? 1 : -1;
      playMode = MODE_BUILDUP_PAUSE;
      holdingSubroute = false;
      holdingEnd = false;

      if (direction > 0) {
        currentIdx = 0;
        if (route[0].isStageEnd && route.size() > 1) {
          holdingSubroute = true;
        }
        renderRangeState(0, 0, 0);
      } else {
        int last = (int)route.size() - 1;
        currentIdx = last;
        renderRangeState(0, last, last);
      }
      lastStepTime = millis();
    }

    void executeSubrouteAction(int dir) {
      playMode = MODE_SUBROUTE;
      if (dir > 0) {
        if (currentIdx >= (int)route.size() - 1 || litMinIdx > 0) {
          currentIdx = -1;
          litMinIdx = 0;
          litMaxIdx = -1;
        }
      } else {
        if (currentIdx <= 0 || litMinIdx > 0) {
          currentIdx = (int)route.size();
          litMinIdx = 0;
          litMaxIdx = (int)route.size() - 1;
        }
      }
      lastStepTime = 0;
    }

    void jumpToToday(int dir) {
      if (route.empty()) loadCsv();
      if (route.empty() || waypoints.empty()) return;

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
      long todayNum = dateToComparable(todayStr);

      int wpBefore = -1;
      int wpAfter  = -1;

      for (int i = 0; i < (int)waypoints.size(); i++) {
        long wpNum = dateToComparable(waypoints[i].date);
        if (wpNum < 0) continue;
        if (wpNum <= todayNum) {
          wpBefore = i;
        }
        if (wpNum >= todayNum && wpAfter < 0) {
          wpAfter = i;
        }
      }

      if (wpBefore < 0 && wpAfter >= 0) wpBefore = wpAfter;
      if (wpAfter < 0 && wpBefore >= 0) wpAfter = wpBefore;

      if (wpBefore >= 0 && wpAfter >= 0) {
        int routeStartIdx = -1;
        int routeEndIdx   = -1;
        int wpCounter = 0;

        for (int i = 0; i < (int)route.size(); i++) {
          if (route[i].isCity || i == 0 || i == (int)route.size() - 1) {
            if (wpCounter == wpBefore) routeStartIdx = i;
            if (wpCounter == wpAfter)  routeEndIdx = i;
            wpCounter++;
          }
        }

        if (routeStartIdx >= 0 && routeEndIdx >= 0) {
          if (routeStartIdx > routeEndIdx) {
            int tmp = routeStartIdx;
            routeStartIdx = routeEndIdx;
            routeEndIdx = tmp;
          }
          currentIdx = (dir >= 0) ? routeEndIdx : routeStartIdx;
          renderRangeState(routeStartIdx, routeEndIdx, currentIdx);
          return;
        }
      }

      if (tftReady && display != nullptr) {
        display->fillScreen(ST77XX_BLACK);
        display->setTextColor(ST77XX_RED);
        display->setTextSize(2);
        display->setCursor(8, 24);
        display->println("Kein Bereich:");
        display->setTextColor(ST77XX_WHITE);
        display->setCursor(8, 56);
        display->println(todayStr);
      }
    }

    void triggerAction(int dir, uint8_t actionType) {
      if (route.empty()) loadCsv();
      if (route.empty()) return;

      direction = dir;
      holdingSubroute = false;
      holdingEnd = false;

      if (testRunPending) {
        testRunPending = false;
        beginTestRun(dir, actionType);
        return;
      }

      if (actionType == 3) {
        jumpToToday(dir);
        return;
      }

      if (actionType == 1) {
        executeSubrouteAction(dir);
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
        instance->testRunPending = false;
        instance->beginTestRun(1, 0);
        return;
      }

      if (instance->testRunActive) {
        instance->renderTestPattern();
      } else {
        instance->applyLedsRange(instance->litMinIdx, instance->litMaxIdx, instance->currentIdx);
      }
    }

  public:
    TravelMapUsermod() {
      instance = this;
    }

    void setup() {
      loadCsv();
      configureButtonPin(fwdBtnPin, btnFwd);
      configureButtonPin(revBtnPin, btnRev);
      initTft();
      testRunPending = true;

      strip.addEffect(255, &TravelMapUsermod::mode_travel_map, PSTR("Travel Map@Geschwindigkeit;Stadt (Fx),Route (Bg),Schweif (Cs)"));
    }

    void handleOverlayDraw() {
      if (!enabled) return;
      if (effectActive) return;

      if (testRunActive) {
        renderTestPattern();
        return;
      }

      if (playMode != MODE_IDLE || (litMinIdx >= 0 && litMaxIdx >= litMinIdx)) {
        applyLedsRange(litMinIdx, litMaxIdx, currentIdx);
      }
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

      unsigned long now = millis();

      if (testRunActive) {
        if (now - testLastSwitch >= 450) {
          testLastSwitch = now;
          testPhase++;
          if (testPhase >= 4) {
            finishTestRunAndExecutePending();
          } else {
            renderTestPattern();
            updateTft(-1);
          }
        }
        return;
      }

      if (playMode == MODE_IDLE || route.empty()) return;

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
            renderRangeState(litMinIdx, litMaxIdx, currentIdx);
            return;
          }

          currentIdx = nextIdx;

          bool reachedBoundary = (direction > 0 && route[currentIdx].isStageEnd) ||
                                 (direction < 0 && route[currentIdx].isStageStart);
          bool isLastOverall   = (direction > 0 && currentIdx == (int)route.size() - 1) ||
                                 (direction < 0 && currentIdx == 0);

          if (isLastOverall) {
            holdingEnd = true;
          } else if (reachedBoundary) {
            holdingSubroute = true;
          }

          if (direction > 0) {
            renderRangeState(0, currentIdx, currentIdx);
          } else {
            renderRangeState(0, currentIdx - 1, currentIdx);
          }
        }
        return;
      }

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
        renderRangeState(0, currentIdx, currentIdx);
        return;
      }

      if (playMode == MODE_SUBROUTE) {
        if (nextIdx < 0 || nextIdx >= (int)route.size()) {
          playMode = MODE_IDLE;
          renderRangeState(litMinIdx, litMaxIdx, currentIdx);
          return;
        }

        currentIdx = nextIdx;
        if (direction > 0) {
          if (route[currentIdx].isStageEnd) {
            playMode = MODE_IDLE;
          }
          renderRangeState(0, currentIdx, currentIdx);
        } else {
          if (route[currentIdx].isStageStart) {
            playMode = MODE_IDLE;
          }
          renderRangeState(0, currentIdx - 1, currentIdx);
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
        if (m == "test") {
          beginTestRun(dir, 0);
        } else if (m == "buildup") {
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

      top[FPSTR("TFTAktiv")] = tftEnabled;
      top[FPSTR("TFTMosiGPIO")] = tftMosi;
      top[FPSTR("TFTSclkGPIO")] = tftSclk;
      top[FPSTR("TFTCsGPIO")] = tftCs;
      top[FPSTR("TFTDcGPIO")] = tftDc;
      top[FPSTR("TFTRstGPIO")] = tftRst;
      top[FPSTR("TFTBacklightGPIO")] = tftBl;
      top[FPSTR("TFTRotation")] = tftRotation;

      top[FPSTR("StandardSchrittMs")] = defaultStepDelayMs;
      top[FPSTR("TeilroutenPauseMs")] = subrouteHoldMs;
      top[FPSTR("EndeNeustartMs")] = endLoopDelayMs;
      top[FPSTR("SchweifLaenge")] = tailLength;
      top[FPSTR("CSVPfad")] = csvPath;
    }

    bool readFromConfig(JsonObject& root) {
      JsonObject top = root[FPSTR("TravelMap")];
      if (top.isNull()) return false;

      enabled            = top[FPSTR("Aktiv")] | enabled;
      fwdBtnPin          = top[FPSTR("ButtonVorwaertsGPIO")] | fwdBtnPin;
      revBtnPin          = top[FPSTR("ButtonRueckwaertsGPIO")] | revBtnPin;

      tftEnabled         = top[FPSTR("TFTAktiv")] | tftEnabled;
      tftMosi            = top[FPSTR("TFTMosiGPIO")] | tftMosi;
      tftSclk            = top[FPSTR("TFTSclkGPIO")] | tftSclk;
      tftCs              = top[FPSTR("TFTCsGPIO")] | tftCs;
      tftDc              = top[FPSTR("TFTDcGPIO")] | tftDc;
      tftRst             = top[FPSTR("TFTRstGPIO")] | tftRst;
      tftBl              = top[FPSTR("TFTBacklightGPIO")] | tftBl;
      tftRotation        = top[FPSTR("TFTRotation")] | tftRotation;

      defaultStepDelayMs = top[FPSTR("StandardSchrittMs")] | defaultStepDelayMs;
      subrouteHoldMs     = top[FPSTR("TeilroutenPauseMs")] | subrouteHoldMs;
      endLoopDelayMs     = top[FPSTR("EndeNeustartMs")] | endLoopDelayMs;
      tailLength         = top[FPSTR("SchweifLaenge")] | tailLength;
      csvPath            = top[FPSTR("CSVPfad")] | csvPath;

      configureButtonPin(fwdBtnPin, btnFwd);
      configureButtonPin(revBtnPin, btnRev);
      initTft();
      loadCsv();
      return true;
    }

    void addToJsonInfo(JsonObject& root) {
      JsonObject user = root[FPSTR("u")];
      if (user.isNull()) user = root.createNestedObject(FPSTR("u"));

      JsonArray wpArr = user.createNestedArray(FPSTR("TravelMap CSV-Punkte"));
      wpArr.add(waypoints.size());

      JsonArray ledArr = user.createNestedArray(FPSTR("TravelMap Gesamt-LEDs"));
      ledArr.add(route.size());

      JsonArray modeArr = user.createNestedArray(FPSTR("TravelMap Status"));
      if (testRunActive) modeArr.add("Testlauf aktiv");
      else if (playMode == MODE_IDLE) modeArr.add("Bereit (Idle)");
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
