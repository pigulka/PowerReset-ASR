// =====================================================================================
// time_keeper.h - v2.01: jeden zegar urzadzenia (zegar systemowy ESP32)
// =====================================================================================
// Wczesniej byly trzy niezalezne zrodla czasu, ktore sie nie zgadzaly:
//  - zegar systemowy (time()) - ustawiany przez configTime()/settimeofday(),
//  - NTPClient w NTPConfig (wlasny licznik, bez synchronizacji = 1970-01-01 01:00),
//  - zapisy w NVS ("time-sync"/"lastSync", "ntp"/"lastEpochTime").
// Logi skladaly date z kompilacji z godzina z NTPClient ("Nov 11 2026 01:00:06"),
// a po restarcie programowym stary bledny czas (2025-06-23) wracal i byl oznaczany
// jako "zsynchronizowany".
//
// Teraz jedyny zegar to zegar systemowy, ze strefa czasowa z ustawien (TZ POSIX,
// np. CET-1CEST,M3.5.0,M10.5.0/3 - zmiana czasu letni/zimowy automatycznie).
// Zrodla czasu (od najslabszego):
//   ODTWORZONY   - po starcie: najnowszy z (zegar RTC po restarcie programowym,
//                  ostatni zapis w NVS, czas kompilacji) - czas nigdy nie cofa sie
//                  ponizej czasu kompilacji,
//   PRZEGLADARKA - panel WWW wysyla czas komputera, gdy urzadzenie nie ma NTP,
//   NTP          - SNTP (serwer z ustawien + pule) albo klient NTP z NTPConfig.
// Czas jest zapisywany w NVS co 10 min i przy kazdej korekcie.
// =====================================================================================
#pragma once

#include <Arduino.h>
#include <time.h>

enum PrTimeSource : uint8_t {
  PR_TS_NONE = 0,      // nic nie wiadomo (tylko przed prTimeBegin)
  PR_TS_RESTORED = 1,  // odtworzony po starcie - przyblizony
  PR_TS_BROWSER = 2,   // z przegladarki (komputer administratora)
  PR_TS_NTP = 3        // z serwera NTP
};

extern volatile PrTimeSource g_timeSource;

// Granica "sensownego" czasu: 2024-01-01 00:00:00 UTC.
static constexpr time_t PR_TIME_MIN_VALID = 1704067200;
// Ile godzin bez NTP, zanim przegladarka moze poprawic czas ustawiony z NTP.
static constexpr uint32_t PR_NTP_STALE_MS = 6UL * 3600UL * 1000UL;

const char *prTimeSourceName(PrTimeSource s);  // "NTP", "przegladarka", ...
void prTimeApplyTz(const String &posixTz);    // setenv TZ + tzset
time_t prCompileEpoch();                       // __DATE__ __TIME__ w strefie z ustawien
void prTimeBegin(const String &posixTz);       // po starcie: odtworzenie czasu
void prTimeStartSntp(const String &posixTz, const String &s1, const String &s2, const String &s3);
// v2.57: odstep synchronizacji z serwerem czasu w godzinach (1,2,3,4,6,8,12,24); NVS "ntp"/"syncH"
extern uint32_t g_ntpSyncH;
// v2.60: ostatnia proba synchronizacji (reczna / wymuszona w petli) - do strony "Czas i NTP"
void prNtpNoteTry(bool ok, const String &server);
String prNtpTryTime();      // "" gdy jeszcze nie bylo proby
bool prNtpTryOk();
String prNtpTryServer();
inline bool prNtpSyncHValid(uint32_t h) { return h == 1 || h == 2 || h == 3 || h == 4 || h == 6 || h == 8 || h == 12 || h == 24; }
void prTimeLoop();                             // w loop(): zdarzenia SNTP, zapis do NVS
// Ustawienie czasu z zewnetrznego zrodla (UTC). Zwraca false, gdy odrzucone
// (np. przegladarka przy swiezym NTP albo czas spoza zakresu).
bool prTimeSet(time_t utc, PrTimeSource src, const String &who);
// Zegar zostal juz ustawiony przez kogos innego (settimeofday) - tylko odnotuj.
void prTimeNoteSet(PrTimeSource src, const String &who);
bool prTimeIsValid();                          // czas >= 2024-01-01
String prNowStr();                             // "YYYY-MM-DD HH:MM:SS" (czas lokalny)
String prNowDate();                            // "YYYY-MM-DD"
String prNowTime();                            // "HH:MM:SS"
String prTimeStatusLine();                     // "2026-11-11 20:31:05 (NTP)"
String prTimeLastNtpStr();                     // v2.06: ostatnia synchronizacja NTP ("" = brak)
String prMillisToLocalStr(uint32_t ms);        // v2.06: millis() z przeszlosci -> czas lokalny
