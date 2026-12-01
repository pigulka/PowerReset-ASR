#ifndef GLOBALS_H
#define GLOBALS_H

#include <Arduino.h>
#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include "NTPConfig.h"  // jeśli potrzebujesz typów
#include "text_safe.h"  // v2.05: ochrona przed XSS

// --- Stałe globalne ---
#define PRODUCT_NAME   
#define DEVICE_NUMBER 
#define MAX_LOGS 100
#define MAX_LOG_FILE_SIZE  (16 * 1024)  // R7: SPIFFS 128 KB (bylo 128 KB)
#define MAX_LOG_BACKUPS    2            // R7 (bylo 10)
#define NUM_RELAYS 4 
constexpr int ILOSC_PRZEKAZNIKOW = 4;
constexpr int ILOSC_WEJSC = 4;
const int MAX_LOGIN_HISTORY = 10;

// --- Struktury ---
struct LoginEvent {
    String username;
    String ip;
    String time;        // Formatowana data/czas
    String event;       // "login", "logout", "fail"
    String status;      // "OK" albo "FAIL"
    unsigned long durationSec;
};

// --- Enumy ---
enum ResetState {
  IDLE,
  WAITING_1MIN,
  DO_RESET,
  WAIT_START,
  MAX_ATTEMPTS,
};

enum InputViewState {
  VIEW_IDLE,
  VIEW_WAITING_1MIN,
  VIEW_DO_RESET,
  VIEW_WAIT_START,
  VIEW_MAX_ATTEMPTS,
  VIEW_PAIR_ACTIVE
};

// --- Zmienne globalne systemowe ---
extern const String firmwareVersion;
extern const char* WERSJA_OPROGRAMOWANIA;
extern String firmwareDescription;

extern ResetState currentState;
extern bool autoResetEnabled;
extern bool ntpTimeSynced;
extern bool enableLogFiles;
extern bool hwWatchdogActive;
extern bool wasLoggedIn;
extern bool timing;
extern bool autoRefreshEnabled;

extern unsigned long deviceUptime;
extern unsigned long totalUptime;
extern unsigned long lastRestartEpoch;
extern unsigned long lastEpochTime;           // czas UNIX

extern uint32_t deviceRestarts;
extern uint32_t wdtResets;
extern uint32_t loginAttempts;
extern uint32_t failedLoginAttempts;
extern volatile uint32_t loopCounter;

extern uint8_t ACTIVE_RELAYS;

// v2.14: jedna lista wartosci domyslnych (start bez zapisanych ustawien
// i przycisk "Przywroc domyslne" daja to samo)
#define PR_DEF_WAIT_S      120   // czas oczekiwania na powrot sygnalu
#define PR_DEF_RESET_S      60   // czas trwania resetu (przekaznik zalaczony)
#define PR_DEF_START_S     900   // czas na uruchomienie urzadzenia po resecie
#define PR_DEF_AUTOOFF_S    30   // auto-off recznie zalaczonego przekaznika
#define PR_DEF_MAX_RESETS    2   // ile resetow, zanim automat sie zatrzyma
// v2.17: czasy i limity kazdego kanalu - channel_times.h (zakresy PR_*_MIN/MAX)
bool prChannelActive(int i);       // v2.14: czy wejscie/przekaznik i jest w uzyciu
int prActiveTiles();               // v2.14: ile kafelkow na stronie glownej
void prApplyActiveRelays(const String &who);  // v2.14: wylacz nieaktywne kanaly
void prSavePairLinked();           // v2.14: zapis "Polaczone sterowanie"
extern const uint32_t WDT_TIMEOUT;

extern int relayMode; // 0 = 4x1, 1 = 2x2
extern int relayPins[NUM_RELAYS];
extern uint8_t prevRelayStates[NUM_RELAYS];

// --- Logi i sesje ---
extern LoginEvent loginHistory[MAX_LOGIN_HISTORY];
extern int loginHistoryIndex;
extern String logHistory[MAX_LOGS];
extern int logIndex;
extern String lastLoginTime;
extern String lastLoginIP;
extern String placeStr;

// --- Wejścia ---
extern bool inputMonitoringEnabled[ILOSC_WEJSC];
extern int inputPins[ILOSC_WEJSC];
extern String inputLabels[ILOSC_WEJSC];
extern String linkDescriptions[ILOSC_WEJSC];
extern String linkDetails[ILOSC_WEJSC];   // v2.38: dlugi opis przekaznika

extern ResetState inputState[ILOSC_WEJSC];
extern unsigned long stateStartTime[ILOSC_WEJSC];
extern unsigned int resetAttempts[ILOSC_WEJSC];
extern bool maxResetReached[ILOSC_WEJSC];

extern uint32_t inputCycles[ILOSC_WEJSC];
extern uint32_t inputRisingEdges[ILOSC_WEJSC];
extern uint32_t inputFallingEdges[ILOSC_WEJSC];
extern unsigned long inputActiveTime[ILOSC_WEJSC];
extern unsigned long inputInactiveTime[ILOSC_WEJSC];
extern unsigned long inputLastChange[ILOSC_WEJSC];
extern uint8_t prevInputStates[ILOSC_WEJSC];

// --- Przekaźniki ---
extern String relayNames[NUM_RELAYS];
extern String relayStates[NUM_RELAYS];
extern uint32_t relayCycles[NUM_RELAYS];
extern unsigned long relayActiveTime[NUM_RELAYS];
extern unsigned long relayInactiveTime[NUM_RELAYS];
extern unsigned long relayLastChange[NUM_RELAYS];
extern unsigned long relayOnTime[NUM_RELAYS];
extern bool relayPairLinked[2];

// --- NTP / czas ---
extern NTPConfig ntpConfig;
extern String ntpServerAddress;
extern int ntpServerPort;
extern String currentDate;
extern String currentTime;
extern String timeZone;
extern String ntpServer1;
extern String ntpServer3;
extern String ntpServer4;
extern int savedOffset;

// --- Sieć ---
extern String ipStr;
extern String gatewayStr;
extern String subnetStr;
extern String dnsStr;
extern byte mac[];
extern bool g_macCustom;  // v2.00
extern String g_macStr;   // v2.00: MAC zapisany w NVS ("" = fabryczny)

// --- Panel / WWW ---
extern unsigned int refreshInterval;

// --- R6: watchdog i limity HTTP ---
#include <esp_task_wdt.h>
// Karmienie sprzetowego watchdoga petli glownej (no-op, gdy nieaktywny).
inline void wdtFeed() { if (hwWatchdogActive) esp_task_wdt_reset(); }
constexpr int HTTP_MAX_BODY = 4096;                 // max Content-Length poza OTA
constexpr unsigned long HTTP_IDLE_TIMEOUT_MS = 2000; // max przerwa miedzy bajtami (v2.54: bylo 3000)
constexpr unsigned long HTTP_TOTAL_TIMEOUT_MS = 5000; // max czas odbioru linii/tresci (v2.54: bylo 10000)
constexpr uint32_t PR_TLS_HANDSHAKE_MS = 5000;        // v2.54: max czas handshake TLS (bylo 10000) - jedno wolne polaczenie blokuje petle
constexpr size_t HTTP_MAX_REQUEST_LINE = 1024;
// v2.56: naglowki bezpieczenstwa stron HTML (bez CSP - panel uzywa wbudowanych skryptow i stylow)
#define PR_SEC_HDRS "X-Frame-Options: DENY\r\nReferrer-Policy: same-origin\r\nX-Content-Type-Options: nosniff"
constexpr size_t HTTP_MAX_HEADERS = 8192;

// --- Funkcje ---
void addLog(const String &eventMessage);
void logUpdateError(const String& reason);
void sendPanelDiagnostyczny(HttpConn &client);
void handleTestAlarm(HttpConn &client);
void listSpiffsFiles();
void handleDeleteSpiffsFile(HttpConn &client, const String &request);

String getCurrentDateTime();

#endif
