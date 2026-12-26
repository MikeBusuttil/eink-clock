#include <Arduino.h>
#include <SPI.h>
#include <WiFi.h>
#include <Preferences.h>
#include <time.h>
#include <sys/time.h>
#include <esp_sleep.h>
#include <esp_timer.h>
#include <esp_sntp.h>
#include <soc/rtc.h>
#include <esp_private/esp_clk.h>
#include <driver/usb_serial_jtag.h>

#include <Adafruit_GFX.h>
#include <GxEPD2_BW.h>
#include "clock_font.h"
#include "build_time.h"

// Seeed Studio XIAO 7.5" ePaper Panel (XIAO ESP32-C3 + UC8179 800x480)
// XIAO ESP32-C3 pins: D0=GPIO2 (RST), D1=GPIO3 (CS), D2=GPIO4 (BUSY), D3=GPIO5 (DC), D8=GPIO8 (SCK), D10=GPIO10 (MOSI)
static constexpr int PIN_EPD_RST  = D0;
static constexpr int PIN_EPD_CS   = D1;
static constexpr int PIN_EPD_BUSY = D2;
static constexpr int PIN_EPD_DC   = D3;
static constexpr int PIN_EPD_SCK  = D8;
static constexpr int PIN_EPD_MOSI = D10;

// Default timezone: America/Toronto (Eastern Time with automatic DST)
static const char* DEFAULT_TZ = "EST5EDT,M3.2.0,M11.1.0";
static const char* NTP_SERVER_1 = "pool.ntp.org";
static const char* NTP_SERVER_2 = "time.google.com";
static const char* NTP_SERVER_3 = "time.nist.gov";

// Daily full clean refresh time (24h local time): once per day at 12:00 pm (noon)
// clears accumulated partial-refresh ghosting and keeps the e-ink panel DC-balanced.
static constexpr int DAILY_FULL_REFRESH_HOUR = 12;
static constexpr int DAILY_FULL_REFRESH_MIN  = 0;
// How often to sync NTP if Wi-Fi credentials are configured
static constexpr time_t NTP_SYNC_INTERVAL_SEC = 6 * 3600;
// Fast retry interval after cold boot before first NTP sync succeeds
static constexpr time_t NTP_COLD_RETRY_SEC = 2 * 60;
// Backoff after a failed periodic NTP attempt (once already synced)
static constexpr time_t NTP_RETRY_INTERVAL_SEC = 15 * 60;

// Direct UC8179 GDEY075T7 driver + 48KB 1-bit offscreen canvas (0 = black, 1 = white)
GxEPD2_750_GDEY075T7 epd(PIN_EPD_CS, PIN_EPD_DC, PIN_EPD_RST, PIN_EPD_BUSY);
GFXcanvas1 canvas(CLOCK_SCREEN_W, CLOCK_SCREEN_H);

// Persisted across deep sleep in RTC memory
RTC_DATA_ATTR int32_t rtcLastDrawnMinuteKey = -1;
RTC_DATA_ATTR int8_t rtcPrevHour = -1;
RTC_DATA_ATTR int8_t rtcPrevMin = -1;
RTC_DATA_ATTR uint32_t rtcPartialCount = 0;
RTC_DATA_ATTR time_t rtcLastNtpSync = 0;
RTC_DATA_ATTR time_t rtcLastNtpAttempt = 0;
RTC_DATA_ATTR uint32_t rtcWakeCount = 0;
RTC_DATA_ATTR bool rtcTimeValid = false;
RTC_DATA_ATTR int rtcLastWifiStatus = -1;
RTC_DATA_ATTR int rtcLastWifiRssi = 0;
RTC_DATA_ATTR int rtcLastWifiErrCode = 0; // 0=ok, 1=wifi_connect_failed, 2=ntp_timeout

Preferences prefs;
String cfgSsid;
String cfgPass;
String cfgTz;

String serialLine;
bool epdInitialized = false;
uint32_t bootMillis = 0;

static void loadConfig() {
  prefs.begin("clock", true);
  cfgSsid = prefs.getString("ssid", "");
  cfgPass = prefs.getString("pass", "");
  cfgTz   = prefs.getString("tz", DEFAULT_TZ);
  prefs.end();
  if (cfgTz.length() == 0) cfgTz = DEFAULT_TZ;
  setenv("TZ", cfgTz.c_str(), 1);
  tzset();
}

static bool isUsbHostConnected() {
  return usb_serial_jtag_is_connected();
}

static void initClockTimeIfNeeded() {
  time_t now = time(nullptr);
  if (!rtcTimeValid || now < 1700000000L) {
    struct timeval tv;
    tv.tv_sec = BUILD_EPOCH;
    tv.tv_usec = 0;
    settimeofday(&tv, nullptr);
    rtcTimeValid = true;
  }
}

static bool connectWifiWithTxPower(wifi_power_t txPower, uint32_t timeoutMs) {
  WiFi.disconnect(true, true);
  delay(100);
  WiFi.mode(WIFI_STA);
  delay(150);
  WiFi.setTxPower(txPower);
  WiFi.setAutoReconnect(false);
  WiFi.begin(cfgSsid.c_str(), cfgPass.c_str());

  uint32_t start = millis();
  while (WiFi.status() != WL_CONNECTED && (millis() - start) < timeoutMs) {
    delay(100);
  }
  rtcLastWifiStatus = (int)WiFi.status();
  return (WiFi.status() == WL_CONNECTED);
}

static bool syncNtpNow(uint32_t timeoutMs = 10000) {
  if (cfgSsid.length() == 0) return false;

  rtcLastNtpAttempt = time(nullptr);
  rtcLastWifiErrCode = 0;
  rtcLastWifiRssi = 0;

  WiFi.persistent(false);
  // Try 8.5 dBm first (XIAO ESP32-C3 RF sweet spot), then fall back to 15 dBm for longer range
  bool connected = connectWifiWithTxPower(WIFI_POWER_8_5dBm, timeoutMs);
  if (!connected) {
    connected = connectWifiWithTxPower(WIFI_POWER_15dBm, timeoutMs);
  }
  if (!connected) {
    rtcLastWifiErrCode = 1;
    WiFi.disconnect(true, true);
    WiFi.mode(WIFI_OFF);
    return false;
  }

  rtcLastWifiRssi = WiFi.RSSI();
  sntp_set_sync_status(SNTP_SYNC_STATUS_RESET);
  configTzTime(cfgTz.c_str(), NTP_SERVER_1, NTP_SERVER_2, NTP_SERVER_3);

  uint32_t ntpStart = millis();
  bool synced = false;
  while ((millis() - ntpStart) < 12000) {
    if (sntp_get_sync_status() == SNTP_SYNC_STATUS_COMPLETED) {
      synced = true;
      break;
    }
    delay(100);
  }

  if (!synced) {
    rtcLastWifiErrCode = 2;
  }

  WiFi.disconnect(true, true);
  WiFi.mode(WIFI_OFF);

  if (synced) {
    rtcLastNtpSync = time(nullptr);
    rtcLastNtpAttempt = rtcLastNtpSync;
    rtcTimeValid = true;
  }
  return synced;
}

static const char* wifiErrName(int code) {
  switch (code) {
    case 0: return "";
    case 1: return "wifi_connect_failed";
    case 2: return "ntp_timeout";
    default: return "unknown";
  }
}

static bool shouldAttemptNtp(time_t now, bool isColdBoot) {
  if (cfgSsid.length() == 0) return false;
  if (isColdBoot && rtcLastNtpAttempt == 0) return true;
  if (rtcLastNtpSync > 0 && (now - rtcLastNtpSync) >= NTP_SYNC_INTERVAL_SEC) {
    if (rtcLastNtpAttempt == 0 || (now - rtcLastNtpAttempt) >= NTP_RETRY_INTERVAL_SEC) {
      return true;
    }
  }
  if (rtcLastNtpSync == 0 && (rtcLastNtpAttempt == 0 || (now - rtcLastNtpAttempt) >= NTP_COLD_RETRY_SEC)) {
    return true;
  }
  return false;
}

// Linear progress bar width (0..800px) from 10:00 pm (22:00) to 8:00 am (08:00) = 600 minutes.
// Returns 0 outside that window (8:00 am through 9:59 pm).
static int computeNightBarWidth(int hour24, int minute) {
  int elapsedMins = -1;
  if (hour24 >= 22) {
    elapsedMins = (hour24 - 22) * 60 + minute;
  } else if (hour24 < 8) {
    elapsedMins = (hour24 + 2) * 60 + minute;
  }
  if (elapsedMins <= 0) return 0;
  int w = (elapsedMins * CLOCK_SCREEN_W + 300) / 600;
  if (w > CLOCK_SCREEN_W) w = CLOCK_SCREEN_W;
  return w;
}

static void drawGlyph(const ClockGlyph& g, int x, int y) {
  canvas.drawBitmap(x, y, g.bitmap, g.width, g.height, 1);
}

static void drawDigitInBox(int digit, int boxX) {
  const ClockGlyph& g = CLOCK_DIGITS[digit];
  int x = boxX + (CLOCK_DIGIT_CELL_W - (int)g.width) / 2;
  int y = CLOCK_BASELINE_Y + (int)g.yRel;
  drawGlyph(g, x, y);
}

static void renderTimeToCanvas(int hour24, int minute) {
  bool isPm = (hour24 >= 12);
  int hour12 = hour24 % 12;
  if (hour12 == 0) hour12 = 12;

  // Solid black background (0 = black, 1 = white)
  canvas.fillScreen(0);

  // Night/morning top & bottom progress bars (10:00 pm -> 8:00 am, linear left-to-right)
  int barW = computeNightBarWidth(hour24, minute);
  if (barW > 0) {
    canvas.fillRect(0, 0, barW, CLOCK_BAR_H, 1);
    canvas.fillRect(0, CLOCK_BAR_BOTTOM_Y, barW, CLOCK_BAR_H, 1);
  }

  // Fixed-position digits so ':', 'm', and unchanged digits never shift
  if (hour12 >= 10) {
    const ClockGlyph& g1 = CLOCK_DIGITS[1];
    drawGlyph(g1, CLOCK_X_H1, CLOCK_BASELINE_Y + (int)g1.yRel);
  }
  drawDigitInBox(hour12 % 10, CLOCK_X_H2_BOX);
  drawGlyph(CLOCK_COLON, CLOCK_X_COLON, CLOCK_COLON_Y);
  drawDigitInBox(minute / 10, CLOCK_X_M1_BOX);
  drawDigitInBox(minute % 10, CLOCK_X_M2_BOX);

  // 'a' or 'p' right-aligned immediately left of fixed 'm'
  const ClockGlyph& ap = isPm ? CLOCK_P : CLOCK_A;
  drawGlyph(ap, CLOCK_X_AP_RIGHT - (int)ap.width, CLOCK_BASELINE_Y + (int)ap.yRel);
  drawGlyph(CLOCK_M, CLOCK_X_M, CLOCK_BASELINE_Y + (int)CLOCK_M.yRel);
}

static void renderClock(const struct tm& tmNow, bool forceFullRefresh) {
  bool canPartial = !forceFullRefresh && (rtcPrevHour >= 0) && (rtcPrevMin >= 0);

  if (!epdInitialized) {
    SPI.begin(PIN_EPD_SCK, -1, PIN_EPD_MOSI, PIN_EPD_CS);
    // initial=false when doing partial wake from deep sleep so UC8179 skips full-clear flash
    epd.init(0, !canPartial, 2, false);
    epdInitialized = true;
  }

  if (canPartial) {
    // Load exact previous screen into UC8179 0x10 ("previous") buffer so differential update
    // works identically both on USB and after full deep-sleep hibernate — zero flash!
    renderTimeToCanvas(rtcPrevHour, rtcPrevMin);
    epd.writeImageToPrevious(canvas.getBuffer(), 0, 0, CLOCK_SCREEN_W, CLOCK_SCREEN_H, false, false, false);

    // Load new screen into UC8179 0x13 ("current") buffer and run fast partial refresh
    renderTimeToCanvas(tmNow.tm_hour, tmNow.tm_min);
    epd.writeImage(canvas.getBuffer(), 0, 0, CLOCK_SCREEN_W, CLOCK_SCREEN_H, false, false, false);
    epd.refresh(true);
    rtcPartialCount++;
  } else {
    renderTimeToCanvas(tmNow.tm_hour, tmNow.tm_min);
    epd.writeImageForFullRefresh(canvas.getBuffer(), 0, 0, CLOCK_SCREEN_W, CLOCK_SCREEN_H, false, false, false);
    epd.refresh(false);
    rtcPartialCount = 0;
  }

  rtcPrevHour = (int8_t)tmNow.tm_hour;
  rtcPrevMin = (int8_t)tmNow.tm_min;
  rtcLastDrawnMinuteKey = (tmNow.tm_year * 1000000) + (tmNow.tm_yday * 1440) + (tmNow.tm_hour * 60) + tmNow.tm_min;

  // Power off panel rails to save battery (full hibernate before deep sleep)
  epd.powerOff();
}

static void printStatus() {
  time_t now = time(nullptr);
  struct tm tmNow;
  localtime_r(&now, &tmNow);
  char buf[64];
  strftime(buf, sizeof(buf), "%Y-%m-%d %I:%M:%S %p %Z", &tmNow);
  int barW = computeNightBarWidth(tmNow.tm_hour, tmNow.tm_min);
  Serial.printf("OK STATUS time=%lld local=\"%s\" barW=%d usb=%d wifi=%d ssid=\"%s\" ntpSync=%lld rssi=%d wstat=%d werr=\"%s\" wakes=%lu tz=\"%s\"\n",
                (long long)now,
                buf,
                barW,
                isUsbHostConnected() ? 1 : 0,
                cfgSsid.length() > 0 ? 1 : 0,
                cfgSsid.c_str(),
                (long long)rtcLastNtpSync,
                rtcLastWifiRssi,
                rtcLastWifiStatus,
                wifiErrName(rtcLastWifiErrCode),
                (unsigned long)rtcWakeCount,
                cfgTz.c_str());
}

static void handleSerialCommand(String line) {
  line.trim();
  if (line.length() == 0) return;

  if (line.startsWith("TIME ")) {
    long long epoch = strtoll(line.substring(5).c_str(), nullptr, 10);
    if (epoch > 1700000000LL) {
      struct timeval tv;
      tv.tv_sec = (time_t)epoch;
      tv.tv_usec = 0;
      settimeofday(&tv, nullptr);
      rtcTimeValid = true;
      struct tm tmNow;
      time_t now = time(nullptr);
      localtime_r(&now, &tmNow);
      renderClock(tmNow, true);
      char buf[64];
      strftime(buf, sizeof(buf), "%Y-%m-%d %I:%M:%S %p %Z", &tmNow);
      Serial.printf("OK TIME %lld \"%s\"\n", (long long)now, buf);
    } else {
      Serial.println("ERR TIME invalid epoch");
    }
  } else if (line == "STATUS") {
    printStatus();
  } else if (line == "REFRESH") {
    time_t now = time(nullptr);
    struct tm tmNow;
    localtime_r(&now, &tmNow);
    renderClock(tmNow, true);
    Serial.println("OK REFRESH");
  } else if (line == "NTP") {
    bool ok = syncNtpNow();
    time_t now = time(nullptr);
    struct tm tmNow;
    localtime_r(&now, &tmNow);
    if (ok) renderClock(tmNow, true);
    char buf[64];
    strftime(buf, sizeof(buf), "%Y-%m-%d %I:%M:%S %p %Z", &tmNow);
    Serial.printf("OK NTP synced=%d rssi=%d wstat=%d werr=\"%s\" local=\"%s\"\n",
                  ok ? 1 : 0, rtcLastWifiRssi, rtcLastWifiStatus, wifiErrName(rtcLastWifiErrCode), buf);
  } else if (line == "SCAN") {
    WiFi.mode(WIFI_STA);
    WiFi.setTxPower(WIFI_POWER_8_5dBm);
    WiFi.disconnect();
    int n = WiFi.scanNetworks();
    String out = "OK SCAN count=" + String(n);
    for (int i = 0; i < n && i < 12; i++) {
      out += " | \"" + WiFi.SSID(i) + "\"(" + String(WiFi.RSSI(i)) + "dBm,ch" + String(WiFi.channel(i)) + ")";
    }
    WiFi.scanDelete();
    WiFi.mode(WIFI_OFF);
    Serial.println(out);
  } else if (line.startsWith("WIFI ")) {
    String rest = line.substring(5);
    int sep = rest.indexOf('\t');
    if (sep < 0) sep = rest.indexOf(' ');
    if (sep > 0) {
      cfgSsid = rest.substring(0, sep);
      cfgPass = rest.substring(sep + 1);
      prefs.begin("clock", false);
      prefs.putString("ssid", cfgSsid);
      prefs.putString("pass", cfgPass);
      prefs.end();
      bool ok = syncNtpNow();
      time_t now = time(nullptr);
      struct tm tmNow;
      localtime_r(&now, &tmNow);
      renderClock(tmNow, true);
      char buf[64];
      strftime(buf, sizeof(buf), "%Y-%m-%d %I:%M:%S %p %Z", &tmNow);
      Serial.printf("OK WIFI saved ntp=%d rssi=%d wstat=%d werr=\"%s\" local=\"%s\"\n",
                    ok ? 1 : 0, rtcLastWifiRssi, rtcLastWifiStatus, wifiErrName(rtcLastWifiErrCode), buf);
    } else {
      Serial.println("ERR WIFI usage: WIFI <ssid>\\t<pass>");
    }
  } else if (line == "CLEARWIFI") {
    cfgSsid = "";
    cfgPass = "";
    prefs.begin("clock", false);
    prefs.remove("ssid");
    prefs.remove("pass");
    prefs.end();
    Serial.println("OK CLEARWIFI");
  } else if (line.startsWith("TZ ")) {
    String tz = line.substring(3);
    tz.trim();
    if (tz.length() > 0) {
      cfgTz = tz;
      prefs.begin("clock", false);
      prefs.putString("tz", cfgTz);
      prefs.end();
      setenv("TZ", cfgTz.c_str(), 1);
      tzset();
      time_t now = time(nullptr);
      struct tm tmNow;
      localtime_r(&now, &tmNow);
      renderClock(tmNow, true);
      Serial.printf("OK TZ \"%s\"\n", cfgTz.c_str());
    } else {
      Serial.println("ERR TZ empty");
    }
  } else {
    Serial.println("ERR UNKNOWN cmd (TIME, STATUS, REFRESH, NTP, SCAN, WIFI, CLEARWIFI, TZ)");
  }
}

static void pollSerial() {
  while (Serial.available()) {
    char c = (char)Serial.read();
    if (c == '\r') continue;
    if (c == '\n') {
      handleSerialCommand(serialLine);
      serialLine = "";
    } else if (serialLine.length() < 256) {
      serialLine += c;
    }
  }
}

static void recalibrateRtcSlowClock() {
  // Bumpless thermal recalibration of ESP32-C3 internal RC slow clock against 40MHz XTAL
  struct timeval tv;
  int64_t t0 = esp_timer_get_time();
  gettimeofday(&tv, nullptr);
  uint32_t newCal = rtc_clk_cal(RTC_CAL_RTC_MUX, 1024);
  int64_t dtUs = esp_timer_get_time() - t0;
  if (newCal > 0) {
    esp_clk_slowclk_cal_set(newCal);
    int64_t totalUs = (int64_t)tv.tv_usec + dtUs;
    tv.tv_sec += totalUs / 1000000LL;
    tv.tv_usec = totalUs % 1000000LL;
    settimeofday(&tv, nullptr);
  }
}

static void enterBatteryDeepSleep() {
  if (epdInitialized) {
    epd.hibernate();
  }

  recalibrateRtcSlowClock();

  struct timeval tvNow;
  gettimeofday(&tvNow, nullptr);
  struct tm tmNow;
  localtime_r(&tvNow.tv_sec, &tmNow);

  // Target waking at :00.25 of the next minute
  int64_t usIntoMinute = (int64_t)tmNow.tm_sec * 1000000LL + (int64_t)tvNow.tv_usec;
  int64_t sleepUs = 60000000LL - usIntoMinute + 250000LL;
  if (sleepUs < 250000LL) {
    sleepUs = 250000LL;
  }

  esp_sleep_enable_timer_wakeup((uint64_t)sleepUs);
  esp_deep_sleep_start();
}

void setup() {
  bootMillis = millis();
  rtcWakeCount++;

  Serial.begin(115200);
  esp_sleep_wakeup_cause_t cause = esp_sleep_get_wakeup_cause();
  if (cause != ESP_SLEEP_WAKEUP_TIMER) {
    delay(400);
  }

  loadConfig();
  initClockTimeIfNeeded();

  // If Wi-Fi is configured, sync NTP on cold boot or every 6 hours (with backoff on failure)
  time_t now = time(nullptr);
  bool isColdBoot = (cause != ESP_SLEEP_WAKEUP_TIMER);
  if (shouldAttemptNtp(now, isColdBoot)) {
    syncNtpNow();
    now = time(nullptr);
  }

  struct tm tmNow;
  localtime_r(&now, &tmNow);

  // If timer wake landed slightly early (at :58 or :59), wait briefly for the minute boundary
  if (!isColdBoot && tmNow.tm_sec >= 58) {
    int32_t origMin = tmNow.tm_min;
    uint32_t waitStart = millis();
    while (tmNow.tm_min == origMin && (millis() - waitStart) < 2500) {
      delay(50);
      now = time(nullptr);
      localtime_r(&now, &tmNow);
    }
  }

  int32_t minuteKey = (tmNow.tm_year * 1000000) + (tmNow.tm_yday * 1440) + (tmNow.tm_hour * 60) + tmNow.tm_min;

  if (isColdBoot || minuteKey != rtcLastDrawnMinuteKey) {
    bool isDailyClean = (tmNow.tm_hour == DAILY_FULL_REFRESH_HOUR && tmNow.tm_min == DAILY_FULL_REFRESH_MIN);
    bool forceFull = isColdBoot || isDailyClean;
    renderClock(tmNow, forceFull);
  }

  // On battery (no USB host), give a brief 3s grace window on cold boot only, then sleep until next minute
  if (!isUsbHostConnected()) {
    if (isColdBoot) {
      while (millis() - bootMillis < 3000) {
        if (isUsbHostConnected()) break;
        delay(50);
      }
    }
    if (!isUsbHostConnected()) {
      enterBatteryDeepSleep();
    }
  }
}

void loop() {
  pollSerial();

  // If USB gets unplugged while running, switch to battery deep-sleep mode cleanly
  if (!isUsbHostConnected()) {
    delay(500);
    if (!isUsbHostConnected()) {
      enterBatteryDeepSleep();
    }
  }

  time_t now = time(nullptr);

  // Periodic NTP sync if Wi-Fi is configured (with backoff on failure)
  if (shouldAttemptNtp(now, false)) {
    syncNtpNow();
    now = time(nullptr);
  }

  struct tm tmNow;
  localtime_r(&now, &tmNow);
  int32_t minuteKey = (tmNow.tm_year * 1000000) + (tmNow.tm_yday * 1440) + (tmNow.tm_hour * 60) + tmNow.tm_min;

  if (minuteKey != rtcLastDrawnMinuteKey) {
    bool forceFull = (tmNow.tm_hour == DAILY_FULL_REFRESH_HOUR && tmNow.tm_min == DAILY_FULL_REFRESH_MIN);
    renderClock(tmNow, forceFull);
  }

  delay(200);
}
