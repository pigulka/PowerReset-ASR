// =====================================================================================
// channel_times.h - v2.17: czasy i limity osobno dla kazdego kanalu
// =====================================================================================
// Tryb "osobno": kanal = wejscie Ei -> przekaznik Ri (4 komplety czasow).
// Tryb "parami": para E1/E2 -> R1+R2 korzysta z kanalu 1, para E3/E4 -> R3+R4 z kanalu 3.
// Zapis: NVS "chtimes" (w0..w3, r0.., s0.., m0.., a0..; sekundy / liczba resetow).
// Przy pierwszym starcie v2.17 kazdy kanal dostaje dotychczasowe wspolne wartosci
// (NVS "timings"/"autooff"), wiec urzadzenie dziala tak samo jak przed aktualizacja.
#pragma once
#include <Arduino.h>
#include "http_conn.h"

// Zakresy (sekundy)
#define PR_WAIT_MIN      10
#define PR_WAIT_MAX    3600   // 60 min
#define PR_RESET_MIN     10
#define PR_RESET_MAX    600   // 10 min
#define PR_START_MIN     30
#define PR_START_MAX   3600   // 60 min
#define PR_AUTOOFF_MIN   30
#define PR_AUTOOFF_MAX 3600   // 60 min
#define PR_MAXR_MIN       1
#define PR_MAXR_MAX      10

struct PrChTimes {
  uint32_t wait;     // s - oczekiwanie na powrot sygnalu
  uint32_t reset;    // s - przekaznik zalaczony przy resecie
  uint32_t start;    // s - rozruch urzadzenia po resecie
  uint32_t autoOff;  // s - auto-off po recznym zalaczeniu
  uint8_t  maxR;     // maks. liczba resetow przy jednej awarii
};
extern PrChTimes g_ch[4];

int prChOf(int i);  // kanal z czasami dla wejscia/przekaznika i (tryb parami -> 0 albo 2)
inline uint32_t prWaitMs(int i)    { return g_ch[prChOf(i)].wait * 1000UL; }
inline uint32_t prResetMs(int i)   { return g_ch[prChOf(i)].reset * 1000UL; }
inline uint32_t prStartMs(int i)   { return g_ch[prChOf(i)].start * 1000UL; }
inline uint32_t prAutoOffMs(int i) { return g_ch[prChOf(i)].autoOff * 1000UL; }
inline uint8_t  prMaxResets(int i) { return g_ch[prChOf(i)].maxR; }

String prFmtSec(uint32_t s);        // "90 s", "15 min", "2 min 30 s"
uint32_t prFullCycleSec(int i);    // od awarii do blokady (martwe urzadzenie)
String prChTimesLine(int i);        // pasek na kafelku strony glownej
long prStateRemainSec(int i);
// v2.18: stan kafelka (wariant A): "ok","awaria","rozruch","reset","blok","czeka","off" + postep 0-100 (-1 = brak paska)
bool prInputWatched(int i);                   // v2.35: wejscie naprawde pilnowane (automat wlaczony + monitorowanie wejscia)
const char *prCardKind(int c, int &pct);
const char *prKindLabel(const char *k);       // ile sekund zostalo w biezacym stanie automatu (-1 = nie dotyczy)
void prChLoad();                    // przy starcie (po odczycie starych "timings")
void prChSave();
void prChDefaults(PrChTimes &t);


void sendSettingsPage_GET(HttpConn &client);                         // GET /settings ("Czasy i limity")
void handleSaveSettings_POST(HttpConn &client, const String &body);  // POST /saveSettings
void handleResetSettings_POST(HttpConn &client);                     // POST /resetSettings
