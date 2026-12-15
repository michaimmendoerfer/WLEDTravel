#pragma once
#include "wled.h"
#include <vector>
#include <Wire.h>
#include <Adafruit_GFX.h>
#define NO_ADAFRUIT_SSD1306_COLOR_COMPATIBILITY
#include <Adafruit_SSD1306.h>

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

    // Wandelt "TT.MM.JJJJ" in eine vergleichbare Zahl JJJJMMTT um (z.B. 20251106)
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
        display->print("Etappen: ");
        display->print(waypoints.size());
        display->print(" LEDs: ");
        display->println(route.size());
        display->display();
      }
    }

    void updateOled(int idx) {
      if (!oledReady || display == nullptr) return;
      display->clearDisplay();
      display->setTextColor(SSD1306_WHITE);

      if (testRunActive) {
        display->setTextSize(1);
        display->setCursor(0, 0);
        display->println("LED Testlauf...");
        display->setCursor(0, 16);
        const char* names[4] = {"1/4: Rot", "2/4: Gruen", "3/4: Blau", "4/4: Weiss"};
        display->println(names[testPhase % 4]);
        display->display();
        return;
      }

      if (idx < 0 || idx >= (int)route.size()) {
        display->setTextSize(1);
        display->setCursor(0, 0);
        display->println("Keine aktive Position");
        display->display();
        return;
      }

      const RenderStep& p = route[idx];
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

    // Erzeugt aus den CSV-Eckpunkten (Start & Ende) automatisch alle Zwischen-LEDs
    void expandWaypointsToRoute() {
      route.clear();
      if (waypoints.empty()) return;

      int stageCounter = 0;

      for (size_t w = 0; w < waypoints.size(); w++) {
        const CsvWaypoint& curr = waypoints[w];

        // 1. Den CSV-Punkt selbst hinzufuegen
        RenderStep rs;
        rs.led          = curr.led;
        rs.date         = curr.date;
        rs.place        = curr.place;
        rs.isCity       = (curr.place.length() > 0);
        rs.isStageStart = curr.isStart;
        rs.isStageEnd   = curr.isEnd;
        rs.lon          = curr.lon;
        rs.lat          = curr.lat;
        rs.pauseMs      = curr.pauseMs;
        rs.stageIndex   = stageCounter;
        route.push_back(rs);

        // 2. Falls es einen naechsten CSV-Punkt gibt: fehlende LEDs dazwischen auffuellen
        if (w + 1 < waypoints.size()) {
          const CsvWaypoint& next = waypoints[w + 1];
          int diff = (int)next.led - (int)curr.led;
          int stepSign = (diff > 0) ? 1 : ((diff < 0) ? -1 : 0);
          int gapCount = abs(diff) - 1;

          // Pruefen, ob zwischen curr und next eine geschlossene Etappe liegt oder ein Uebergang zur naechsten Teilroute
          // Wenn curr.isStart && !curr.isEnd, gehoert der Zwischenraum direkt zu dieser Teilroute -> next bildet das Etappen-Ende.
          // Wenn curr.isEnd && next.isStart, ist curr bereits Etappen-Ende und die Zwischen-LEDs fuehren bis kurz vor next.
          bool fillBelongsToNewStage = (curr.isEnd && next.isStart);

          if (gapCount > 0) {
            uint16_t interpPause = (curr.pauseMs > 0) ? curr.pauseMs : defaultStepDelayMs;
            for (int k = 1; k <= gapCount; k++) {
              RenderStep mid;
              mid.led          = (uint16_t)((int)curr.led + k * stepSign);
              // Erste Haelfte traegt das Datum des Startpunkts, zweite Haelfte das Datum des Zielpunkts
              mid.date         = (k <= (gapCount / 2)) ? curr.date : next.date;
              mid.place        = "";
              mid.isCity       = false;
              mid.isStageStart = (fillBelongsToNewStage && k == 1);
              mid.isStageEnd   = false;
              mid.lon          = "";
              mid.lat          = "";
              mid.pauseMs      = interpPause;
              mid.stageIndex   = fillBelongsToNewStage ? (stageCounter + 1) : stageCounter;
              route.push_back(mid);
            }
          }

          if (curr.isEnd) {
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

        CsvWaypoint wp;
        wp.id      = (uint16_t)line.substring(0, p[0]).toInt();
        int rawLed = line.substring(p[0] + 1, p[1]).toInt();
        wp.led     = (rawLed > 0) ? (uint16_t)(rawLed - 1) : 0;

        wp.date    = line.substring(p[1] + 1, p[2]); wp.date.trim();
        wp.place   = line.substring(p[2] + 1, p[3]); wp.place.trim();
        wp.isStart = parseBool(line.substring(p[3] + 1, p[4]));
        wp.isEnd   = parseBool(line.substring(p[4] + 1, p[5]));
        wp.lon     = normalizeCoord(line.substring(p[5] + 1, p[6]));
        wp.lat     = normalizeCoord(line.substring(p[6] + 1, p[7]));

        String pauseStr = line.substring(p[7] + 1);
        pauseStr.trim();
        wp.pauseMs = pauseStr.length() > 0 ? (uint16_t)pauseStr.toInt() : defaultStepDelayMs;

        waypoints.push_back(wp);
      }
      f.close();

      expandWaypointsToRoute();
    }

    uint32_t getPointColor(const RenderStep& rs) {
      Segment& seg = strip.getMainSegment();
      uint32_t fxColor = seg.colors[0];
      uint32_t bgColor = seg.colors[1];

      if ((fxColor & 0x00FFFFFF) == 0) {
        fxColor = RGBW32(255, 0, 0, 0);     // Staedte: Rot
      }
      if ((bgColor & 0x00FFFFFF) == 0) {
        bgColor = RGBW32(255, 255, 255, 0); // Zwischen-LEDs / Route: Weiss
      }

      if (rs.isCity) {
        return fxColor;
      }
      return bgColor;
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

    void applyLedsRange(int minIdx, int maxIdx) {
      if (testRunActive) {
        renderTestPattern();
        return;
      }

      clearAllLeds();
      if (minIdx >= 0 && maxIdx >= minIdx && maxIdx < (int)route.size()) {
        for (int i = minIdx; i <= maxIdx; i++) {
          writePixelAllLayers(route[i].led, getPointColor(route[i]));
        }
      }
    }

    void renderRangeState(int minIdx, int maxIdx, int oledIdx) {
      litMinIdx = minIdx;
      litMaxIdx = maxIdx;
      applyLedsRange(litMinIdx, litMaxIdx);
      updateOled(oledIdx);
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
      updateOled(-1);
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
        renderRangeState(0, 0, 0);
        if (route[0].isStageEnd && route.size() > 1) {
          holdingSubroute = true;
        }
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

    // Doppelklick: Heutiges Datum in den CSV-Eckpunkten suchen.
    // Findet die beiden angrenzenden Punkte (<= heute und >= heute) und beleuchtet beide Punkte inkl. aller LEDs dazwischen.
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

      // Falls Datum ausserhalb der Reise liegt, auf Start oder Ende clampen
      if (wpBefore < 0 && wpAfter >= 0) wpBefore = wpAfter;
      if (wpAfter < 0 && wpBefore >= 0) wpAfter = wpBefore;

      if (wpBefore >= 0 && wpAfter >= 0) {
        uint16_t startLed = waypoints[wpBefore].led;
        uint16_t endLed   = waypoints[wpAfter].led;

        int routeStartIdx = -1;
        int routeEndIdx   = -1;

        for (int i = 0; i < (int)route.size(); i++) {
          if (route[i].led == startLed && routeStartIdx < 0) routeStartIdx = i;
          if (route[i].led == endLed) routeEndIdx = i;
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

      if (oledReady && display != nullptr) {
        display->clearDisplay();
        display->setTextSize(1);
        display->setCursor(0, 0);
        display->println("Kein Bereich fuer:");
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
        instance->applyLedsRange(instance->litMinIdx, instance->litMaxIdx);
      }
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
      testRunPending = true;

      strip.addEffect(255, &TravelMapUsermod::mode_travel_map, PSTR("Travel Map@Geschwindigkeit;Stadt (Fx),Route (Bg)"));
    }

    void handleOverlayDraw() {
      if (!enabled) return;
      if (effectActive) return;

      if (testRunActive) {
        renderTestPattern();
        return;
      }

      if (playMode != MODE_IDLE || (litMinIdx >= 0 && litMaxIdx >= litMinIdx)) {
        applyLedsRange(litMinIdx, litMaxIdx);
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
            updateOled(-1);
          }
        }
        return;
      }

      if (playMode == MODE_IDLE || route.empty()) return;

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
            renderRangeState(0, currentIdx, currentIdx);
          } else {
            renderRangeState(0, currentIdx - 1, currentIdx);
          }

          bool reachedBoundary = (direction > 0 && route[currentIdx].isStageEnd) ||
                                 (direction < 0 && route[currentIdx].isStageStart);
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
        renderRangeState(0, currentIdx, currentIdx);
        return;
      }

      if (playMode == MODE_SUBROUTE) {
        if (nextIdx < 0 || nextIdx >= (int)route.size()) {
          playMode = MODE_IDLE;
          return;
        }

        currentIdx = nextIdx;
        if (direction > 0) {
          renderRangeState(0, currentIdx, currentIdx);
          if (route[currentIdx].isStageEnd) {
            playMode = MODE_IDLE;
          }
        } else {
          renderRangeState(0, currentIdx - 1, currentIdx);
          if (route[currentIdx].isStageStart) {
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
