// time_keeper.cpp - v2.01: jeden zegar urzadzenia. Opis w time_keeper.h.
#include "time_keeper.h"
#include "ota_guard.h"  // v2.10
#include <Preferences.h>
#include <sys/time.h>
#include "esp_sntp.h"

void addLog(const String &eventMessage);

volatile PrTimeSource g_timeSource = PR_TS_NONE;

static volatile bool s_sntpEvent = false;      // ustawiane w zadaniu lwIP (callback SNTP)
static uint32_t s_lastNtpMs = 0;               // millis() ostatniej synchronizacji NTP
static uint32_t s_lastSaveMs = 0;
static const uint32_t SAVE_EVERY_MS = 10UL * 60UL * 1000UL;  // zapis do NVS co 10 min
static String s_srv[3];                        // SNTP trzyma wskazniki - napisy musza zyc

const char *prTimeSourceName(PrTimeSource s) {
  switch (s) {
    case PR_TS_NTP: return "NTP";
    case PR_TS_BROWSER: return "przeglądarka";
    case PR_TS_RESTORED: return "odtworzony – przybliżony";
    default: return "brak";
  }
}

void prTimeApplyTz(const String &posixTz) {
  setenv("TZ", posixTz.length() ? posixTz.c_str() : "CET-1CEST,M3.5.0,M10.5.0/3", 1);
  tzset();
}

time_t prCompileEpoch() {
  struct tm t = {};
  strptime(__DATE__ " " __TIME__, "%b %d %Y %H:%M:%S", &t);
  t.tm_isdst = -1;  // mktime sam ustali czas letni/zimowy wg TZ
  return mktime(&t);
}

bool prTimeIsValid() { return time(nullptr) >= PR_TIME_MIN_VALID; }

static String fmtLocal(time_t t, const char *fmt) {
  struct tm tmv;
  localtime_r(&t, &tmv);
  char b[32];
  strftime(b, sizeof(b), fmt, &tmv);
  return String(b);
}

String prNowStr() { return fmtLocal(time(nullptr), "%Y-%m-%d %H:%M:%S"); }
String prNowDate() { return fmtLocal(time(nullptr), "%Y-%m-%d"); }
String prNowTime() { return fmtLocal(time(nullptr), "%H:%M:%S"); }
String prTimeStatusLine() { return prNowStr() + " (" + prTimeSourceName(g_timeSource) + ")"; }

// v2.06: czas lokalny ostatniej synchronizacji NTP ("" = jeszcze nie bylo)
String prTimeLastNtpStr() {
  if (!s_lastNtpMs) return "";
  time_t t = time(nullptr) - (time_t)((millis() - s_lastNtpMs) / 1000UL);
  return fmtLocal(t, "%Y-%m-%d %H:%M:%S");
}

// v2.06: chwila z przeszlosci podana w millis() -> czas lokalny ("czas nieznany" bez zegara)
String prMillisToLocalStr(uint32_t ms) {
  if (!prTimeIsValid()) return "czas nieznany";
  time_t t = time(nullptr) - (time_t)((millis() - ms) / 1000UL);
  return fmtLocal(t, "%Y-%m-%d %H:%M:%S");
}

static void saveNow() {
  time_t now = time(nullptr);
  if (now < PR_TIME_MIN_VALID) return;
  Preferences p;
  if (p.begin("prtime", false)) {
    p.putULong64("last", (uint64_t)now);
    p.putUChar("src", (uint8_t)g_timeSource);
    p.end();
  }
  s_lastSaveMs = millis();
}

static uint64_t readU64(const char *ns, const char *key, bool ulong32) {
  Preferences p;
  if (!p.begin(ns, true)) return 0;
  uint64_t v = ulong32 ? (uint64_t)p.getULong(key, 0) : p.getULong64(key, 0);
  p.end();
  return v;
}

void prTimeBegin(const String &posixTz) {
  prTimeApplyTz(posixTz);

  time_t rtc = time(nullptr);  // po restarcie programowym/OTA zegar RTC liczy dalej
  time_t nvs = (time_t)readU64("prtime", "last", false);
  time_t old1 = (time_t)readU64("ntp", "lastEpochTime", true);  // zapisy starszych wersji
  time_t old2 = (time_t)readU64("time-sync", "lastSync", true);
  time_t comp = prCompileEpoch();

  time_t best = comp;
  const char *from = "czas kompilacji";
  if (rtc > best) { best = rtc; from = "zegar RTC (restart programowy)"; }
  if (nvs > best) { best = nvs; from = "ostatni zapis w pamieci"; }
  if (old1 > best) { best = old1; from = "zapis starszej wersji"; }
  if (old2 > best) { best = old2; from = "zapis starszej wersji"; }

  struct timeval tv = { best, 0 };
  settimeofday(&tv, nullptr);
  g_timeSource = PR_TS_RESTORED;
  Serial.println("[CZAS] Start: " + prNowStr() + " - odtworzony (" + String(from) +
                 "), czeka na NTP albo przegladarke");
}

uint32_t g_ntpSyncH = 1;  // v2.57

static String s_tryTime, s_trySrv;  // v2.60
static bool s_tryOk = false;
void prNtpNoteTry(bool ok, const String &server) { s_tryTime = prNowStr(); s_tryOk = ok; s_trySrv = server; }
String prNtpTryTime() { return s_tryTime; }
bool prNtpTryOk() { return s_tryOk; }
String prNtpTryServer() { return s_trySrv; }

static void onSntpSync(struct timeval *tv) {
  (void)tv;
  s_sntpEvent = true;  // obsluga w prTimeLoop() (nie wolno tu pisac do SPIFFS)
}

void prTimeStartSntp(const String &posixTz, const String &s1, const String &s2, const String &s3) {
  s_srv[0] = s1;
  s_srv[1] = s2;
  s_srv[2] = s3;
  sntp_set_time_sync_notification_cb(onSntpSync);
  // configTzTime: strefa jak w ustawieniach (zmiana letni/zimowy), bez blokowania startu.
  configTzTime(posixTz.length() ? posixTz.c_str() : "CET-1CEST,M3.5.0,M10.5.0/3",
               s_srv[0].length() ? s_srv[0].c_str() : nullptr,
               s_srv[1].length() ? s_srv[1].c_str() : nullptr,
               s_srv[2].length() ? s_srv[2].c_str() : nullptr);
  sntp_set_sync_interval(g_ntpSyncH * 3600UL * 1000UL);  // v2.57: odstep z ustawien (domyslnie 1 h)
  Serial.println("[CZAS] SNTP: " + s1 + ", " + s2 + ", " + s3 + " (co " + String(g_ntpSyncH) + " h)");
}

static void logChange(time_t before, PrTimeSource src, const String &who) {
  long delta = (long)(time(nullptr) - before);
  String msg = "[CZAS] Czas ustawiony: " + prNowStr() + ", zrodlo: " + String(prTimeSourceName(src));
  if (who.length()) msg += " (" + who + ")";
  if (delta != 0) msg += ", korekta " + String(delta) + " s";
  addLog(msg);
}

bool prTimeSet(time_t utc, PrTimeSource src, const String &who) {
  if (src == PR_TS_NTP) prOtaGuardProof("odpowiedź " + who);  // v2.10: dowod, ze siec dziala
  if (utc < PR_TIME_MIN_VALID || utc > (time_t)4102444800LL) return false;  // 2024..2100
  if (src == PR_TS_BROWSER && g_timeSource == PR_TS_NTP && s_lastNtpMs &&
      millis() - s_lastNtpMs < PR_NTP_STALE_MS) {
    return false;  // NTP jest wazniejszy od zegara komputera
  }
  time_t before = time(nullptr);
  long delta = (long)(utc - before);
  bool sourceUp = src > g_timeSource;
  if (!sourceUp && src == g_timeSource && labs(delta) < 5) return true;  // bez zmian - bez logu

  struct timeval tv = { utc, 0 };
  settimeofday(&tv, nullptr);
  g_timeSource = src;
  if (src == PR_TS_NTP) s_lastNtpMs = millis();
  logChange(before, src, who);
  saveNow();
  return true;
}

void prTimeNoteSet(PrTimeSource src, const String &who) {
  if (src == PR_TS_NTP) prOtaGuardProof("odpowiedź " + who);  // v2.10
  bool first = g_timeSource != src;
  g_timeSource = src;
  if (src == PR_TS_NTP) s_lastNtpMs = millis();
  if (first) addLog("[CZAS] Czas ustawiony: " + prNowStr() + ", zrodlo: " + String(prTimeSourceName(src)) +
                    (who.length() ? " (" + who + ")" : String("")));
  saveNow();
}

void prTimeLoop() {
  if (s_sntpEvent) {
    s_sntpEvent = false;
    prTimeNoteSet(PR_TS_NTP, "SNTP");
  }
  if (millis() - s_lastSaveMs >= SAVE_EVERY_MS) saveNow();
}
