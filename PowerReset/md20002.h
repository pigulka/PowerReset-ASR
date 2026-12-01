#pragma once

#include <Arduino.h>
#include "http_conn.h"

// PowerReset v2.24 - MODIG MD20002 (16 przekaznikow, Modbus RTU) przez konwerter HW-519.
//
// ZASADA BEZPIECZENSTWA (jak 4 przekazniki PowerReset):
//   urzadzenia sa podlaczone na stykach NC (normalnie zwartych).
//   Cewka przekaznika OFF  = styk zwarty   = urzadzenie ZASILONE (stan spoczynkowy).
//   Cewka przekaznika ON   = styk rozwarty = urzadzenie BEZ ZASILANIA.
//   Awaria MD20002 / RS485 / ESP32 => cewki puszczaja => wszystko zasilone.
//
// Tryby kanalu: ZASILONE, RESET (odciecie na X s), WYLACZONY CZASOWO (wraca sam),
// WYLACZONY NA STALE (swiadomie, przetrwa restart). Po restarcie ESP32 wszystkie kanaly
// poza "na stale" wracaja do ZASILONE. Kanal krytyczny (np. zasilanie switcha/routera):
// tylko reset - bez wylaczania czasowego i na stale.
//
// Podlaczenie przez zlacze DISPLAY TFT (U16, GP10) - wyswietlacz nie jest juz uzywany:
//   pin 2  IO33 (TX ESP32) -> HW-519 TXD   (opis HW-519 jest od strony mikrokontrolera)
//   pin 3  IO32 (RX ESP32) <- HW-519 RXD
//   pin 9  +3V3            -> HW-519 VCC
//   pin 10 GND             -> HW-519 GND
constexpr int PR_MODBUS_RX_PIN = 32;
constexpr int PR_MODBUS_TX_PIN = 33;
constexpr int PR_MODBUS_ALT_PIN = 15;   // v2.33: zamiast IO33 (gdy ten pin jest uszkodzony) - zlacze TFT pin 4
constexpr int PR_MODBUS_DE_PIN = 4;     // v2.31: DE+RE (razem) modulu RS485 - zlacze TFT pin 8
constexpr uint32_t PR_MODBUS_BAUD = 19200;
constexpr uint8_t PR_MODBUS_SLAVE = 1;
constexpr int PR_MD_CH = 16;            // maksimum kanalow (rozmiar tablic); liczba uzywana: prModbusChannelCount()

// v2.51: profil modulu przekaznikow
//   0 = MODIG MD20002 (16 kanalow, numeracja od 1, FC0F, TOGGLE, rejestry zasilania/wersji, styki NC) - jak dotad
//   1 = standardowy modul cewek Modbus RTU (FC01 odczyt, FC05 zapis pojedynczy); liczba kanalow 1..16,
//       poczatek numeracji 0 lub 1, polaryzacja ustawialna
enum PrMdProfile : uint8_t { MD_PROF_MD20002 = 0, MD_PROF_STANDARD = 1 };

// zakresy ustawien kanalu
constexpr uint16_t PR_MD_RESET_MIN = 5,  PR_MD_RESET_MAX = 600,  PR_MD_RESET_DEF = 30;   // s
constexpr uint16_t PR_MD_OFF_MIN = 1,    PR_MD_OFF_MAX = 480,    PR_MD_OFF_DEF = 480;    // min
constexpr size_t PR_MD_NAME_BYTES = 64;   // ok. 40 znakow
constexpr size_t PR_MD_DESC_BYTES = 300;  // ok. 200 znakow

enum PrMdMode : uint8_t { MD_POWERED = 0, MD_RESET = 1, MD_TIMED_OFF = 2, MD_PERM_OFF = 3 };

bool prModbusEnabled();
bool prModbusSwapped();
void prModbusBeginFromPrefs();
void prModbusSetEnabled(bool enabled);
void prModbusSetSwapped(bool swapped);
uint32_t prModbusCrcBadCount();                // v2.32: ramki z poprawnym naglowkiem, ale zlym CRC (odrzucone)
bool prModbusAltPin();                      // v2.33: true = zamiast IO33 uzywany jest IO15
void prModbusSetAltPin(bool on);
bool prModbusDeMode();                     // v2.31: true = kierunek RS485 steruje ESP32 (DE/RE na IO4), false = automatyka HW-519
void prModbusSetDeMode(bool on);
bool prModbusSetLine(uint32_t baud, uint8_t slave);   // v2.30: predkosc i adres modulu (NVS "modbus": baud, slave)
uint32_t prModbusBaud();
uint8_t prModbusSlave();
uint8_t prModbusProfile();                 // v2.51: PrMdProfile
int prModbusChannelCount();                // v2.51: 1..16 (MD20002: zawsze 16)
uint8_t prModbusBase();                    // v2.51: adres pierwszego wyjscia (0 lub 1)
bool prModbusInverted();                   // v2.51: true = cewka ON = urzadzenie ZASILONE (styk NO) - bez zabezpieczenia fail-safe
bool prModbusSetModule(uint8_t profile, int count, uint8_t base, bool invert);   // zapis do NVS "modbus": prof, nch, base, inv
const char *prModbusProfileName();         // "MODIG MD20002" / "Standardowy moduł Modbus"
void prModbusLoop();                       // v2.24: wolac w loop() - powroty czasowe, odczyt stanu, korekta

// Niskopoziomowe ramki (uzywane tez przez testy)
bool prMd20002WriteRelay(uint8_t channel, uint16_t commandValue); // 1..16, 0x0000 OFF / 0xFF00 ON / 0x5500 TOGGLE
bool prMd20002WriteAll(uint16_t commandValue);
bool prMd20002WriteMask(uint16_t coilMask);                        // FC0F: wszystkie 16 cewek naraz
bool prMd20002ReadAll(uint16_t &mask);
bool prMd20002ReadSupply(uint16_t &centiVolt, int16_t &tempC);
bool prMd20002ReadVersion(uint16_t &ver);

uint32_t prModbusOkCount();
uint32_t prModbusErrorCount();
uint32_t prModbusTimeoutCount();

// v2.26: dla nadzoru ping (ch = 1..16)
uint8_t prMdChannelMode(int ch);                          // PrMdMode; 255 = zly numer
String prMdChannelName(int ch);                           // "CH3 (Serwer)"
bool prMdOnline();
uint8_t prMdLinkState();                                  // v2.50                                        // modul odpowiada
bool prMdChannelAutoReset(int ch, const String &why);     // reset jak z panelu (z potwierdzeniem modulu)

void prMdMainSection(HttpConn &client);                   // v2.25: skrot 16 kanalow na stronie glownej
void sendModbusPage_GET(HttpConn &client);
void sendModbusSettingsPage_GET(HttpConn &client);
void sendModbusTimesPage_GET(HttpConn &client);                      // v2.39: czasy i limity 16 kanalow
void handleModbusTimes_POST(HttpConn &client, const String &body);
void handleModbusTimesReset_POST(HttpConn &client);   // v2.37: ustawienia, diagnostyka, podlaczenie
void sendModbusEditPage_GET(HttpConn &client, const String &requestLine);
void sendApiModbus(HttpConn &client);
void sendApiMdStats(HttpConn &client);               // v2.46
void handleMdStatsReset_POST(HttpConn &client);
void prSysModbusBody(HttpConn &client);               // v2.46: zakladka "Modbus" w "Stan systemu"
void prMdStatsReset();
void handleModbusSettings_POST(HttpConn &client, const String &body);
void handleModbusScan_POST(HttpConn &client, const String &body);   // v2.30: skaner predkosci i adresow (tylko odczyt FC01)
void handleModbusChannel_POST(HttpConn &client, const String &body);
void handleModbusEdit_POST(HttpConn &client, const String &body);
