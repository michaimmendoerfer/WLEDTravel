
#pragma once
#include "wled.h"
#include <vector>
#include <Wire.h>
#include <Adafruit_GFX.h>
#include <Adafruit_SSD1306.h>

struct RoutePoint {
  String date;
  String place;
  bool isStart;
  bool isEnd;
  float lon;
  float lat;
  uint16_t led;
};

enum PlayMode {
  MODE_IDLE,
  MODE_SUBROUTE,
  MODE_INFINITE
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
    uint16_t stepDelayMs = 120;
    uint16_t stopDelayMs = 800;
    String csvPath = "/route.csv";

    // --- Laufzeitvariablen ---
    Adafruit_SSD1306* display = nullptr;
    bool oledReady = false;
    std::vector<RoutePoint> route;

    int currentIdx = -1;
    PlayMode playMode = MODE_IDLE;
    int direction = 1; // 1 = vorwaerts, -1 = rueckwaerts
    unsigned long lastStepTime = 0;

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
      display->println(p.lon, 4);

      display->setCursor(0, 46);
      display->print("Lat:   ");
      display->println(p.lat, 4);

      display->display();
    }

    void loadCsv() {
      route.clear();
      if (!WLED_FS.exists(csvPath)) return;

      File f = WLED_FS.open(csvPath, "r");
      if (!f) return;

      bool firstLine = true;
      while (f.available()) {
        String line = f.readStringUntil('\n');
        line.trim();
        if (line.length() == 0 || line.startsWith("#")) continue;

        if (firstLine) {
          firstLine = false;
          if (line.startsWith("Datum") || line.startsWith("datum")) continue;
        }

        int p[6];
        int lastPos = -1;
        bool valid = true;
        for (int i = 0; i < 6; i++) {
          p[i] = line.indexOf(';', lastPos + 1);
          if (p[i] < 0) { valid = false; break; }
          lastPos = p[i];
        }
        if (!valid) continue;

        RoutePoint rp;
        rp.date    = line.substring(0, p[0]); rp.date.trim();
        rp.place   = line.substring(p[0] + 1, p[1]); rp.place.trim();
        rp.isStart = parseBool(line.substring(p[1] + 1, p[2]));
        rp.isEnd   = parseBool(line.substring(p[2] + 1, p[3]));
        rp.lon     = line.substring(p[3] + 1, p[4]).toFloat();
        rp.lat     = line.substring(p[4] + 1, p[5]).toFloat();
        rp.led     = (uint16_t)line.substring(p[5] + 1).toInt();
        route.push_back(rp);
      }
      f.close();
    }

    void clearAllLeds() {
      for (uint16_t i = 0; i < strip.getLengthTotal(); i++) {
        strip.setPixelColor(i, 0);
      }
    }

    uint32_t getPointColor(const RoutePoint& rp) {
      // Wenn Ort angegeben -> Rot, sonst Weiss
      if (rp.place.length() > 0) {
        return RGBW32(255, 0, 0, 0);
      }
      return RGBW32(255, 255, 255, 0);
    }

    void renderUpTo(int targetIdx) {
      clearAllLeds();
      if (targetIdx >= 0 && targetIdx < (int)route.size()) {
        for (int i = 0; i <= targetIdx; i++) {
          if (route[i].led < strip.getLengthTotal()) {
            strip.setPixelColor(route[i].led, getPointColor(route[i]));
          }
        }
      }
      strip.show();
      updateOled(targetIdx);
    }

    void renderSinglePixel(int targetIdx) {
      clearAllLeds();
      if (targetIdx >= 0 && targetIdx < (int)route.size()) {
        if (route[targetIdx].led < strip.getLengthTotal()) {
          strip.setPixelColor(route[targetIdx].led, getPointColor(route[targetIdx]));
        }
      }
      strip.show();
      updateOled(targetIdx);
    }

    void jumpToToday(int dir) {
      if (route.empty()) loadCsv();
      if (route.empty()) return;

      playMode = MODE_IDLE;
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
      // actionType: 1 = Short (Subroute), 2 = Long (Infinite), 3 = Double (Today)
      if (route.empty()) loadCsv();
      if (route.empty()) return;

      direction = dir;

      if (actionType == 3) {
        jumpToToday(dir);
        return;
      }

      if (actionType == 1) {
        playMode = MODE_SUBROUTE;
        if (dir > 0 && currentIdx >= (int)route.size() - 1) currentIdx = -1;
        if (dir < 0 && currentIdx <= 0) currentIdx = (int)route.size();
      } else if (actionType == 2) {
        playMode = MODE_INFINITE;
        if (dir > 0 && currentIdx >= (int)route.size() - 1) currentIdx = -1;
        if (dir < 0 && currentIdx <= 0) currentIdx = (int)route.size();
      }
      lastStepTime = 0;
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

  public:
    void setup() {
      loadCsv();
      if (fwdBtnPin >= 0) { pinMode(fwdBtnPin, INPUT_PULLUP); btnFwd.pin = fwdBtnPin; }
      if (revBtnPin >= 0) { pinMode(revBtnPin, INPUT_PULLUP); btnRev.pin = revBtnPin; }
      initOled();
    }

    void loop() {
      if (!enabled) return;

      handleButton(btnFwd, 1);
      handleButton(btnRev, -1);

      if (playMode == MODE_IDLE || route.empty()) return;

      unsigned long now = millis();
      uint16_t wait = stepDelayMs;
      if (currentIdx >= 0 && currentIdx < (int)route.size() && route[currentIdx].place.length() > 0) {
        wait = stopDelayMs;
      }

      if (now - lastStepTime < wait) return;
      lastStepTime = now;

      int nextIdx = currentIdx + direction;

      if (playMode == MODE_INFINITE) {
        if (nextIdx >= (int)route.size()) nextIdx = 0;
        if (nextIdx < 0) nextIdx = (int)route.size() - 1;
        currentIdx = nextIdx;
        renderUpTo(currentIdx);
        return;
      }

      if (playMode == MODE_SUBROUTE) {
        if (nextIdx < 0 || nextIdx >= (int)route.size()) {
          playMode = MODE_IDLE;
          return;
        }
        currentIdx = nextIdx;
        renderUpTo(currentIdx);

        if (direction > 0 && route[currentIdx].isEnd) {
          playMode = MODE_IDLE;
        } else if (direction < 0 && route[currentIdx].isStart) {
          playMode = MODE_IDLE;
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
      top[FPSTR("SchrittZeitMs")] = stepDelayMs;
      top[FPSTR("OrtPauseMs")] = stopDelayMs;
      top[FPSTR("CSVPfad")] = csvPath;
    }

    bool readFromConfig(JsonObject& root) {
      JsonObject top = root[FPSTR("TravelMap")];
      if (top.isNull()) return false;

      enabled     = top[FPSTR("Aktiv")] | enabled;
      fwdBtnPin   = top[FPSTR("ButtonVorwaertsGPIO")] | fwdBtnPin;
      revBtnPin   = top[FPSTR("ButtonRueckwaertsGPIO")] | revBtnPin;
      oledEnabled = top[FPSTR("OLEDAktiv")] | oledEnabled;
      oledSda     = top[FPSTR("OLEDSdaGPIO")] | oledSda;
      oledScl     = top[FPSTR("OLEDSclGPIO")] | oledScl;
      stepDelayMs = top[FPSTR("SchrittZeitMs")] | stepDelayMs;
      stopDelayMs = top[FPSTR("OrtPauseMs")] | stopDelayMs;
      csvPath     = top[FPSTR("CSVPfad")] | csvPath;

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

