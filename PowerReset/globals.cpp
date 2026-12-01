#include <Arduino.h>
#include "globals.h"
#include "version.h"
#include "time_keeper.h"
#include "NTPConfig.h"
#include <Preferences.h>

// --- Obiekt Preferences ---
Preferences preferences;

// --- Tryb pracy przekaźników ---
int relayMode = 0;  // 0 = 4x1 (domyślny), 1 = 2x2

// --- Historia logowań ---
LoginEvent loginHistory[MAX_LOGIN_HISTORY];
int loginHistoryIndex = 0;
uint32_t loginAttempts = 0;
uint32_t failedLoginAttempts = 0;
String lastLoginTime = "";
String lastLoginIP = "";

// --- Ustawienia Telnet ---
// v2.03: zmienne przeniesione z usunietego telnet.cpp (uzywane w diagnostyce)
bool watchdogEnabled = true;
unsigned long watchdogTimeout = 120;

// --- Watchdog / timery ---
volatile uint32_t loopCounter = 0;
unsigned long lastEpochTime = 0; // czas UNIX
const uint32_t WDT_TIMEOUT = 30000;

// --- Status systemu ---
bool wasLoggedIn = false;
bool enableLogFiles = true;
bool autoResetEnabled = false;
bool ntpTimeSynced = false;
bool relayPairLinked[2] = { false, false };

// --- Czas pracy i restartów ---
unsigned long deviceUptime = 0;
unsigned long totalUptime = 0;
unsigned long lastRestartEpoch = 0;
uint32_t deviceRestarts = 0;

// --- Informacje o firmware ---
const String firmwareVersion = PR_FW_VERSION;  // wersja tylko w version.h
const char* WERSJA_OPROGRAMOWANIA = "PowerReset 2";
String firmwareDescription = "Poprawiono błędy";

// --- Liczniki wejść ---
uint32_t inputCycles[ILOSC_WEJSC] = {0};
uint32_t inputRisingEdges[ILOSC_WEJSC] = {0};
uint32_t inputFallingEdges[ILOSC_WEJSC] = {0};
unsigned long inputActiveTime[ILOSC_WEJSC] = {0};
unsigned long inputInactiveTime[ILOSC_WEJSC] = {0};
unsigned long inputLastChange[ILOSC_WEJSC] = {0};
uint8_t prevInputStates[ILOSC_WEJSC] = {0};
bool inputMonitoringEnabled[ILOSC_WEJSC] = {false, false, false, false};

// --- Liczniki przekaźników ---
uint32_t relayCycles[NUM_RELAYS] = {0};
unsigned long relayActiveTime[NUM_RELAYS] = {0};
unsigned long relayInactiveTime[NUM_RELAYS] = {0};
unsigned long relayLastChange[NUM_RELAYS] = {0};
uint8_t prevRelayStates[NUM_RELAYS] = {0};
uint8_t ACTIVE_RELAYS = 4;

String relayNames[NUM_RELAYS] = {
    "Przekaźnik 1", "Przekaźnik 2", "Przekaźnik 3", "Przekaźnik 4"
};
String relayStates[NUM_RELAYS] = {"OFF", "OFF", "OFF", "OFF"};
unsigned long relayOnTime[NUM_RELAYS] = {0, 0, 0, 0};

// --- Konfiguracja pinów ---
int inputPins[ILOSC_WEJSC] = { 16, 17, 25, 26 };
int relayPins[NUM_RELAYS] = { 12, 13, 14, 27 };

// --- Etykiety wejść ---
String inputLabels[ILOSC_WEJSC] = {
    "Wejście 1", "Wejście 2", "Wejście 3", "Wejście 4"
};
String linkDescriptions[ILOSC_WEJSC] = {
    "Brak opisu", "Brak opisu", "Brak opisu", "Brak opisu"
};
String linkDetails[ILOSC_WEJSC] = { "", "", "", "" };  // v2.38: dlugi opis przekaznika (do 200 znakow), pusty = brak

// --- Maszyna stanów ---
ResetState currentState = IDLE;
ResetState inputState[ILOSC_WEJSC] = { IDLE, IDLE, IDLE, IDLE };
unsigned long stateStartTime[ILOSC_WEJSC] = { 0, 0, 0, 0 };
unsigned int resetAttempts[ILOSC_WEJSC] = { 0, 0, 0, 0 };
bool maxResetReached[ILOSC_WEJSC] = { false, false, false, false };


// --- Logi ---
String logHistory[MAX_LOGS];
int logIndex = 0;


// --- Opis lokalizacji ---
String placeStr = "Brak miejsca";

// --- NTP / czas ---
bool autoRefreshEnabled = true;
unsigned int refreshInterval = 5; // sekundy
String currentDate = "0000-00-00";
String currentTime = "00:00:00";

String ntpServerAddress = "192.168.0.10";
int ntpServerPort = 123;
String timeZone   = "CET-1CEST,M3.5.0,M10.5.0/3";
String ntpServer1 = "pl.pool.ntp.org";
String ntpServer3 = "pool.ntp.org";
String ntpServer4 = "europe.pool.ntp.org";
int savedOffset   = 3600;

NTPConfig ntpConfig(false);  // domyślnie false (true = debug)

// --- Sieć ---
String ipStr = "";
String gatewayStr = "";
String subnetStr = "";
String dnsStr = "";

// --- Funkcje pomocnicze ---
String getCurrentDateTime() {
    return prNowStr();  // v2.01: jeden zegar urzadzenia
}


