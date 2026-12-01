#pragma once

#include <Arduino.h>
#include "http_conn.h"

// PowerReset v2.26 - nadzor urzadzen przez ping (zamiast wejsc E1..E4, ktorych jest tylko 4).
//
// Dla kazdego adresu z tabeli (maks. 16):
//   co "interwal" min ping (N zapytan, timeout 1 s kazde). Brak odpowiedzi -> powtorka po
//   "powtorka" s ... az do "limit" nieudanych sprawdzen pod rzad -> RESET przypisanego kanalu
//   MD20002 (albo tylko wpis w logu). Po resecie NIC nie robimy przez "po resecie nie sprawdzaj"
//   (0 = do nastepnego planowego sprawdzenia, domyslnie). Po "maks. resetow"
//   pod rzad bez odpowiedzi -> BLOKADA (dalej sprawdzamy rzadko, odblokowanie gdy odpowie
//   albo recznie). Kanal wylaczony swiadomie (czasowo / na stale) nie jest sprawdzany.
//   Nadzor dziala tylko w ustawionym oknie godzin i przy znanym czasie (NTP / przegladarka).
//   Pingi ida po kolei, z przerwa miedzy nimi - bez zalewania sieci.
//
// Watchdog sieci (osobno, domyslnie WYLACZONY): ping bramy (lub innego adresu); po "limit"
// nieudanych sprawdzeniach - restart PowerReset; maks. "restartow pod rzad" (licznik w NVS,
// zerowany przy pierwszej odpowiedzi) - zeby nie restartowac w kolko, gdy np. padl switch.
// Dziala przez cala dobe (nie zalezy od okna godzin).

constexpr int PR_PW_MAX = 16;

void prPingBegin();     // w setup() po starcie sieci
void prPingLoop();      // w loop()

void sendPingPage_GET(HttpConn &client);
void sendPingEditPage_GET(HttpConn &client, const String &requestLine);
void sendApiPing(HttpConn &client);
void prPingMainSection(HttpConn &client);                              // v2.50: skrot na stronie glownej
void prPingCounts(bool &enabled, int &entries, int &blocked, int &retry);   // v2.50
void handlePingSettings_POST(HttpConn &client, const String &body);
void handlePingNet_POST(HttpConn &client, const String &body);       // v2.27
void handlePingEdit_POST(HttpConn &client, const String &body);
void handlePingAction_POST(HttpConn &client, const String &body);

// warstwa ICMP (ping_icmp.cpp; w testach zastepowana atrapa)
bool prIcmpStart(uint32_t ipBE, uint8_t count, uint16_t timeoutMs);  // ipBE: a.b.c.d jako (a<<24)|(b<<16)|(c<<8)|d
int prIcmpPoll(uint8_t &replies, uint16_t &rttMs);                   // 0 = trwa, 1 = koniec, -1 = brak sesji
void prPwRestartEsp();                                                // ESP.restart() (atrapa w testach)
int prLocalMinOfDay();                                                // minuta doby czasu lokalnego (0..1439)
