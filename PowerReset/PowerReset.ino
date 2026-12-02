#include "diagnostics_ajax.h"
#include <time.h>
#include "globals.h"
#include "version.h"  // numer wersji (PR_FW_VERSION)
#include "esp_ota_ops.h"  // v2.09: esp_ota_get_running_partition
#include "ota_guard.h"    // v2.10: bezpieczna aktualizacja zdalna
#include "channel_times.h"  // v2.17: czasy i limity dla kazdego kanalu
#include "ui_style.h"      // v2.20: jedna kolorystyka (wariant A)
#include "functions.h"
#include "sendMainPageHTML.h"
#include "htmlpages.h"
//#include "about.h"
#include <FS.h>
#include "time_utils.h"
#include <sys/time.h>
#include <FS.h>
#include <vector>
#include <algorithm>
#include <regex>
#include "esp_system.h"
#include <SPIFFS.h>
#include <HTTPUpdate.h>
//WATCHDOG
#include <esp_task_wdt.h>  //dołączam bibliotekę watchdog
// v2.02: bez TFT i bez RTC (decyzja D9) - kod i biblioteki TFT_eSPI / RTClib usuniete.
// H3: HTTP (port 80) przekierowuje na HTTPS, gdy HTTPS dziala (g_tlsReady).
// Wyjatek: GET /device.crt (pobranie certyfikatu do instalacji w Windows).
#ifndef PR_HTTP_REDIRECT
#define PR_HTTP_REDIRECT 1
#endif
// H4: aktualizacja firmware (OTA) tylko przez HTTPS. Jesli HTTPS nie wstal
// (brak certyfikatu), OTA przez HTTP zostaje jako droga ratunkowa.
#ifndef PR_OTA_HTTPS_ONLY
#define PR_OTA_HTTPS_ONLY 1
#endif
#include <Preferences.h>
#include <SPI.h>
#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include "tls_cert.h"    // H2: certyfikat HTTPS generowany na ESP32
#include "log_budget.h"  // R7: limity logow dla SPIFFS 128 KB
#include "time_keeper.h"
#include "syslog_out.h"  // v2.62: logi na serwer (syslog UDP)
#include "esp_sntp.h"  // v2.60: stan serwerow SNTP // v2.01: jeden zegar urzadzenia
#include "NTPConfig.h"
#include "session_auth.h"
#include "active_sessions.h"
#include "attention.h"   // v2.50
#include "time_utils.h"
#include "ntp_utils.h"
#include <NTPClient.h>  //nowe
#include <base64.h>
// v2.03: Telnet usuniety (decyzja: bez Telnetu) - plik telnet.cpp/h nie jest juz czescia programu
#include "auth_store.h"  // v2.03: skrot hasla, limit prob logowania
#include "config_backup.h"  // v2.04: kopia ustawien, reset fabryczny (BOOT 10 s), walidacja IP
#include "md20002.h"      // v2.21: opcjonalny MODIG MD20002 / Modbus RTU
#include "ping_watch.h"   // v2.26: nadzor urzadzen przez ping + watchdog sieci

#define PRODUCT_NAME "PowerReset"
#define DEVICE_NUMBER 1  // lub np. 118 jeśli chcesz mieć końcówkę IP/MAC

bool debug = false;
extern NTPConfig ntpConfig;
extern const uint32_t WDT_TIMEOUT;
EthernetUDP udp;
EthernetCompat Ethernet;  // H1: obiekt zgodnosci (net_compat.h)

#define LOGIN_HISTORY_MAX_SIZE PR_SMALL_LOG_MAX  // R7: 6 KB (bylo 50 kB)

// R7: MAX_LOG_FILE_SIZE / MAX_LOG_BACKUPS w globals.h (16 KB / 2), zgodne z log_budget.h

void handleClearLogs_POST(HttpConn &client);
void logLoginAttemptToFile(const String &ip, bool success);

extern unsigned long lastEpochTime;
extern bool ntpSyncSuccess;


// Definicje pamięci dla różnych platform
#if defined(__AVR_ATmega328P__) || defined(__AVR_ATmega168__)
#define MEMORY_SIZE 2048  // Arduino Uno/Nano
#elif defined(__AVR_ATmega2560__)
#define MEMORY_SIZE 8192  // Arduino Mega
#elif defined(ESP8266)
#define MEMORY_SIZE 81920  // ESP8266
#elif defined(ESP32)
#define MEMORY_SIZE 327680  // ESP32
#else
#define MEMORY_SIZE 2048  // Domyślna wartość
#endif


// Zmienne systemowe
unsigned long startTime = millis();
const String SYSTEM_VERSION = PR_FW_VERSION;  // = firmwareVersion (version.h)
bool isWatchdogInitialized = false;


//----------------------------------------------------------
// KONFIGURACJA W5500
//----------------------------------------------------------
#define W5500_CS 5
#define W5500_RST 21  // R6: linia RST modulu W5500 (schemat v5), aktywny stan niski
#define W5500_INT 22  // linia INT modulu W5500 (nieuzywana przez Ethernet.h)
// v2.00: mac[] = MAC faktycznie uzywany przez W5500 (uzupelniany po starcie sieci).
// Wlasny MAC: Panel -> Siec -> "Adres MAC" (NVS "net"/"mac_str");
// v2.07: puste = domyslny 02:50:57:01:01:75 (PR_LEGACY_MAC, jak w starym sofcie).
byte mac[] = { 0x02, 0x50, 0x57, 0x01, 0x01, 0x75 };
bool g_macCustom = false;  // true = MAC ustawiony w panelu, false = domyslny (v2.07)
String g_macStr = "";      // zapisany w NVS ("" = domyslny PR_LEGACY_MAC)
int timezoneOffset = 7200;
EthernetUDP udpClient;  // Do komunikacji UDP (jeśli używasz NTP)
bool timeSynced = false;
IPAddress ip, gateway, subnet, dns;
EthernetServer server(80);
EthernetServer httpsServer(443);  // H2: HTTPS
bool g_reqIsTls = false;          // H2: czy biezace zadanie przyszlo przez HTTPS
bool g_tlsReady = false;          // H2: certyfikat gotowy, serwer 443 aktywny
uint32_t g_tlsConnections = 0, g_tlsHandshakeFail = 0, g_tlsLastHandshakeMs = 0;
uint32_t g_httpRedirects = 0, g_otaHttpRejected = 0;  // H3/H4: liczniki do [ETHDIAG]
static void wdtFeedCb() { wdtFeed(); }
bool unreadLogs = false;                                   // Flaga nowych nieprzeczytanych logów
bool errorLogsPresent = false;                             // Flaga obecności błędów w logach
bool autoResetActive[4] = { false, false, false, false };  // jeśli per wejście
bool reinitEthernet = false;
bool isPostChangeInput = false;
bool ntpSyncSuccess = false;

// Wybieramy, które wejścia będą decydować o auto-resecie.
const int E1Pin = 16;
const int E2Pin = 17;
const int E3Pin = 26;
const int E4Pin = 25;


//----------------------------------------------------------
// PREFERENCES / LOGINY / PLACE
//----------------------------------------------------------
String httpUser;  // v2.03: tylko login; haslo wylacznie jako skrot (auth_store)

struct LogLine {
  String line;
  bool isError;
  bool isWarn;
  bool isSuccess;
  bool isInfo;
};

struct GroupState {
  ResetState state;
  unsigned long stateStartTime;
  unsigned long relayOnTime;
  int attempts;
};
GroupState relayGroup[2];

// Flaga określająca, czy wyświetlić pełną historię, czy tylko ostatnie 20 logów.
// Jeśli w URL pojawi się parametr ?history=1 lub ustawimy tę flagę w inny sposób, wyświetlimy pełną historię.
bool showAllLogs = false;  // Domyślnie tylko ostatnie 20 zdarzeń

//----------------------------------------------------------
// Funkcja: removePolish
// Usuwa polskie znaki z podanego ciągu znaków
//----------------------------------------------------------




void setCurrentDateTime(const String &timeStr) {
  // Oczekiwany format: "YYYY-MM-DD HH:MM:SS"
  int spaceIndex = timeStr.indexOf(' ');
  if (spaceIndex <= 0) {
    Serial.println(F("Błąd: niepoprawny format daty/czasu. Oczekiwany format: YYYY-MM-DD HH:MM:SS"));
    return;
  }

  currentDate = timeStr.substring(0, spaceIndex);
  currentTime = timeStr.substring(spaceIndex + 1);

  Serial.print("Ustawiono datę: ");
  Serial.println(currentDate);
  Serial.print("Ustawiono czas: ");
  Serial.println(currentTime);

  struct tm tm;
  memset(&tm, 0, sizeof(tm));   // v2.51: pola poza datą i godziną wyzerowane (wcześniej śmieci ze stosu)
  long long tq[6] = {0, 0, 0, 0, 0, 0};
  int parsed = prScanSeq(timeStr.c_str(), "-- ::", tq, 6);   // v2.51: bez sscanf (mniejszy program)
  if (parsed == 6) { tm.tm_year = (int)tq[0]; tm.tm_mon = (int)tq[1]; tm.tm_mday = (int)tq[2]; tm.tm_hour = (int)tq[3]; tm.tm_min = (int)tq[4]; tm.tm_sec = (int)tq[5]; }

  if (parsed == 6) {
    tm.tm_year -= 1900;  // Przekształcenie roku
    tm.tm_mon -= 1;      // Miesiące od 0 do 11

    time_t t = mktime(&tm);
    if (t == -1) {
      Serial.println(F("Błąd: mktime zwróciło -1"));
      return;
    }

    struct timeval now;
    now.tv_sec = t;
    now.tv_usec = 0;

    if (settimeofday(&now, nullptr) == 0) {
      Serial.println(F("Zegar systemowy ESP32 ustawiony."));
      prTimeNoteSet(PR_TS_NTP, "serwer czasu - recznie");  // v2.01
    } else {
      Serial.println(F("Błąd: settimeofday() nie powiodło się."));
    }
  } else {
    Serial.println(F("Błąd: nie udało się sparsować czasu do struktury tm"));
  }
}

void (*resetFunc)(void) = 0;

void sendLogPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "");
  sendMainContainerBegin(client, "Historia zdarzeń");

  unreadLogs = false;  // Oznacz jako przeczytane

  // Panel filtrów i wyszukiwarka
  client.println("<div style='display:flex;align-items:center;gap:10px;margin-bottom:10px;'>");
  client.println("<input type='text' id='logSearch' placeholder='Szukaj...' style='flex:1; padding:6px;'>");
  client.println("<label><input type='checkbox' id='infoCb' checked> INFO</label>");
  client.println("<label><input type='checkbox' id='warnCb' checked> WARN</label>");
  client.println("<label><input type='checkbox' id='errCb' checked> ERROR</label>");
  client.println("<label style='margin-left:20px;'><input type='checkbox' id='autoRefreshCb' checked> Auto-odświeżanie</label>");
  client.println("</div>");

  client.println("<div style='margin-bottom:28px; padding:12px; background:"
                 + String(enableLogFiles ? "#12301f" : "#3a1515")
                 + "; color:"
                 + String(enableLogFiles ? "#86efac" : "#fca5a5")
                 + "; border-radius:7px; border:1px solid "
                 + String(enableLogFiles ? "#15803d" : "#b91c1c")
                 + "; font-size:1.08em;'>");
  client.println("<label style='display:flex; align-items:center; opacity:0.65;'>");
  client.print("<input type='checkbox' disabled style='width:1.3em;height:1.3em;margin-right:10px;' ");
  if (enableLogFiles) client.print(" checked");
  client.print("> ");
  client.print("Zapis plików logów i historii logowań</label>");
  client.print("<div style='margin-top:4px;font-size:0.96em;'>Status: <b>"
               + String(enableLogFiles ? "Aktywny" : "Wyłączony")
               + "</b></div>");
  if (!enableLogFiles) {
    client.println("<div style='margin-top:2px;color:#fca5a5;font-size:0.97em;'>"
                   "Uwaga: logi oraz backupy nie są tworzone – funkcja wyłączona.<br>"
                   "Możesz ją <b>włączyć w <a href='/settings' style='color:#7dd3fc;text-decoration:underline;'>Czasy i limity</a></b> (sekcja „Ogólne”).</div>");
  }
  client.println("</div>");

  // Rozmiar tworzonego logu
  client.println("<div style='margin-bottom:7px;font-size:0.99em;'>");
  client.println("Rozmiar pliku <b>log.txt</b>: <span id='logFileSize' style='color:#e5e7eb;'>…</span>");
  client.println("</div>");
  //


  // Kontener na logi
  client.println("<div id='logsBox' style='max-height:400px; overflow-y:auto; border:1px solid #222b36; padding:10px; font-family:ui-monospace,Consolas,monospace; font-size:13px; border-radius:8px; background:#0f1216; color:#e5e7eb;'></div>");

  // Przyciski akcji
  client.println("<div style='margin-top:20px; display:flex; gap:10px;'>");
  client.println("<form method='POST' action='/confirmLogs'><button class='okb' type='submit'>Potwierdź przeczytanie</button></form>");
  client.println("<form method='POST' action='/clearLogs' onsubmit='return confirm(\"Czy na pewno chcesz wyczyścić wszystkie logi?\");'><button class='danger' type='submit'>Wyczyść logi</button></form>");
  client.println("</div>");

  // Skrypt do filtrowania i auto-refreshu
  client.println("<script>");
  client.println("let autoRefresh=true;");
  client.println("document.getElementById('autoRefreshCb').onchange=function(){autoRefresh=this.checked;};");
  // v2.05: wpisy logu jako tekst (encje HTML) - log moze zawierac fragmenty zapytan
  client.println("function esc(s){return s.replace(/&/g,'&amp;').replace(/</g,'&lt;').replace(/>/g,'&gt;').replace(/\"/g,'&quot;');}");
  client.println("function highlight(line){"
                 "if(line.includes('[ERROR]')||line.includes('[BŁĄD]'))return'<span style=\"color:#fca5a5;font-weight:bold;\">'+line+'</span>';"
                 "if(line.includes('[WARN]'))return'<span style=\"color:#fcd34d;font-weight:bold;\">'+line+'</span>';"
                 "if(line.includes('[INFO]'))return'<span style=\"color:#cbd5e1;\">'+line+'</span>';"
                 "return line;"
                 "}");
  client.println("function loadLogs(){"
                 "var xhr=new XMLHttpRequest();xhr.open('GET','/api/logs',true);"
                 "xhr.onerror=function(){prConn(false,0);};"
                 "xhr.onload=function(){"
                 "if(xhr.status!=200){prConn(false,xhr.status);return;}"
                 "prConn(true);"
                 "if(xhr.status==200){"
                 "let lines=xhr.responseText.split('\\n');"
                 "let filter=document.getElementById('logSearch').value.toLowerCase();"
                 "let infoOk=document.getElementById('infoCb').checked;"
                 "let warnOk=document.getElementById('warnCb').checked;"
                 "let errOk=document.getElementById('errCb').checked;"
                 "let html='';"
                 "lines.reverse().forEach(function(line){"
                 "let l=line.toLowerCase();"
                 "if(l){"
                 "if((l.includes('[info]')&&!infoOk)||(l.includes('[warn]')&&!warnOk)||((l.includes('[error]')||l.includes('[błąd]'))&&!errOk))return;"
                 "if(filter&&l.indexOf(filter)==-1)return;"
                 "html+=highlight(esc(line))+'<br>';"
                 "}"
                 "});"
                 "document.getElementById('logsBox').innerHTML=html;"
                 "}"
                 "};xhr.send();"
                 "}");
  // v2.06: co 5 s tylko rozmiar log.txt; caly log (do 16 KB) tylko gdy rozmiar sie zmienil
  client.println("var lastLogSize=-1;");
  client.println("function updateLogFileSize(){"
                 "var xhr=new XMLHttpRequest();"
                 "xhr.open('GET','/api/log_size',true);"
                 "xhr.onerror=function(){prConn(false,0);};"
                 "xhr.onload=function(){"
                 "if(xhr.status!=200){prConn(false,xhr.status);return;}"
                 "prConn(true);"
                 "if(xhr.status==200){"
                 "let s=parseInt(xhr.responseText);"
                 "if(lastLogSize>=0&&s!==lastLogSize&&autoRefresh)loadLogs();"
                 "lastLogSize=s;"
                 "let txt=s>1024*1024?(s/1024/1024).toFixed(2)+' MB':s>1024?(s/1024).toFixed(1)+' kB':s+' B';"
                 "document.getElementById('logFileSize').textContent=txt;"
                 "}"
                 "};"
                 "xhr.send();"
                 "}");
  client.println("prPoll(updateLogFileSize,5000);");  // v2.06
  client.println("document.getElementById('logSearch').oninput=loadLogs;");
  client.println("document.getElementById('infoCb').onchange=loadLogs;");
  client.println("document.getElementById('warnCb').onchange=loadLogs;");
  client.println("document.getElementById('errCb').onchange=loadLogs;");
  client.println("window.addEventListener('DOMContentLoaded',function(){loadLogs();updateLogFileSize();});");
  client.println("</script>");



  client.println("</div>");  // zamknięcie .container z sendMainContainerBegin
  sendCommonHtmlFooter(client);
}





// Funkcja pomocnicza (musi być zadeklarowana w tym samym pliku)

void sendInputsPage_GET(HttpConn &client) {
  // v2.43: "Wejscia" + dawny "Monitor systemu" w jednej stronie (stan wejsc, automat, proby, akcje, ostatnie zdarzenia).
  sendCommonHtmlHeader(client, "Wejścia i monitor");
  sendMainContainerBegin(client, "Wejścia i monitor");
  client.println("<style>.container{max-width:none!important}#diagTable th,#diagTable td{padding:9px 10px;text-align:left}</style>");

  // Tresc generowana tym samym kodem co odpowiedz AJAX /diagnostics_data (bez migotania po otwarciu strony)
  client.println("<div id='inputsLive'>");
  prInputsLiveBody(client);
  client.println("</div>");

  client.println("</div>");  // zamkniecie .container z sendMainContainerBegin
  client.println(R"rawliteral(
<script>
function updateInputsLive() {
  fetch('/diagnostics_data', {cache:'no-store'})
    .then(resp => { if (!resp.ok) { prConn(false, resp.status); throw 'http'; } return resp.text(); })
    .then(html => { prConn(true); var d = document.getElementById('inputsLive'); if (d) d.innerHTML = html; })
    .catch(e => { if (e !== 'http') prConn(false, 0); });
}
prPoll(updateInputsLive, 3000);  // v2.43: co 3 s, tylko w widocznej karcie
</script>
)rawliteral");

  sendCommonHtmlFooter(client);
}

void sendToggleRelayConfirmPage(HttpConn &client, int relayIndex) {
  sendCommonHtmlHeader(client, "Potwierdzenie przełączenia przekaźnika");
  sendMainContainerBegin(client, "Potwierdzenie przełączenia przekaźnika");

  client.print("<p>Czy na pewno chcesz przełączyć: <b>");
  client.print(prHtml(prRelayName(relayIndex)));  // v2.06: numeracja 1-4 + opis
  client.print("</b> (teraz: ");
  client.print(relayStates[relayIndex] == "ON" ? "ZAŁĄCZONY" : "WYŁĄCZONY");
  client.println(")?</p>");
  client.println("<div style='margin-top:25px;'>");
  client.print("<form method='POST' action='/toggle_confirm?relay=");
  client.print(relayIndex);
  client.println("' style='display:inline;'>");
  client.println("<button class='prim' type='submit' style='margin-right:10px;'>Tak, przełącz</button>");
  client.println("</form>");
  client.println("<button onclick=\"location.href='/'\">Anuluj</button>");
  client.println("</div>");
  client.println("</div>");  // zamknięcie .container z sendMainContainerBegin
  sendCommonHtmlFooter(client);
}








// ================= HTTP ERROR HELPERS (kompatybilne z String / F() / 1-arg) =================
static void sendHttpErrorResponse(HttpConn &client, const String &status, const String &msg) {
  client.print(F("HTTP/1.1 "));
  client.println(status);
  client.println(F("Content-Type: text/plain; charset=utf-8"));
  client.println(F("Connection: close"));
  client.println();
  client.println(msg);
}




// Precyzyjne przeciążenie dla dwóch literałów C – ROZWIĄZUJE "ambiguous"
static inline void sendHttpErrorResponse(HttpConn &client, const char *status, const char *msg) {
  sendHttpErrorResponse(client, String(status), String(msg));
}

// Jednoargumentowe aliasy (domyślnie 400 Bad Request)
static inline void sendHttpErrorResponse(HttpConn &client, const char *msg) {
  sendHttpErrorResponse(client, String(F("400 Bad Request")), String(msg));
}
static inline void sendHttpErrorResponse(HttpConn &client, const String &msg) {
  sendHttpErrorResponse(client, String(F("400 Bad Request")), msg);
}
static inline void sendHttpErrorResponse(HttpConn &client, const __FlashStringHelper *msg) {
  sendHttpErrorResponse(client, String(F("400 Bad Request")), String(msg));
}

// ================= H3: przekierowanie HTTP -> HTTPS =================
// Adres docelowy budowany z IP urzadzenia (nie z naglowka Host - brak
// "otwartego przekierowania"). Sciezka tylko ze znakow drukowalnych ASCII.
static String httpsRedirectPath(const String &requestLine) {
  int a = requestLine.indexOf(' ');
  int b = (a >= 0) ? requestLine.indexOf(' ', a + 1) : -1;
  String path = (a >= 0) ? (b > a ? requestLine.substring(a + 1, b) : requestLine.substring(a + 1)) : String("/");
  if (!path.startsWith("/") || path.startsWith("//") || path.length() > 512) return "/";
  for (size_t i = 0; i < path.length(); i++) {
    char c = path[i];
    if (c < 0x21 || c > 0x7E || c == '"' || c == '<' || c == '>' || c == '\\' || c == '\'') return "/";
  }
  return path;
}

static void sendHttpsRedirect(HttpConn &client, const String &requestLine) {
  String base = "https://" + Ethernet.localIP().toString();
  g_httpRedirects++;
  if (requestLine.startsWith("GET ") || requestLine.startsWith("HEAD ")) {
    String loc = base + httpsRedirectPath(requestLine);
    // 302 (nie 301): przegladarka nie zapamietuje na stale - gdyby HTTPS
    // kiedys nie wstal, zwykly HTTP znow zadziala bez czyszczenia pamieci.
    client.println(F("HTTP/1.1 302 Found"));
    client.print(F("Location: "));
    client.println(loc);
    client.println(F("Cache-Control: no-store"));
    client.println(F("Content-Type: text/html; charset=utf-8"));
    client.println(F("Connection: close"));
    client.println();
    if (!requestLine.startsWith("HEAD ")) {
      client.print(F("<a href='"));
      client.print(loc);
      client.println(F("'>Przejdz do HTTPS</a>"));
    }
    return;
  }
  // POST i inne: nie przyjmujemy danych po HTTP (haslo, ustawienia, firmware).
  client.println(F("HTTP/1.1 403 Forbidden"));
  client.println(F("Content-Type: text/plain; charset=utf-8"));
  client.println(F("Cache-Control: no-store"));
  client.println(F("Connection: close"));
  client.println();
  client.print(F("Uzyj HTTPS: "));
  client.println(base + "/");
}



// Pozostałe funkcje pomocnicze:

bool isValidNtpServer(const String &server) {
  // Sprawdza czy to IP (np. 192.168.1.1) lub domena (pool.ntp.org)
  // v2.05: tylko litery, cyfry, . - : (bez znakow HTML/JS)
  return server.length() >= 3 && prCleanHost(server) == server && (server.indexOf('.') != -1 || server == "pool.ntp.org");
}





void handleSyncTime_POST(HttpConn &client) {
  String timeStr = getTimeFromServer();  // tu pobierasz czas przez NTP

  prNtpNoteTry(timeStr != "ERROR_CONN" && timeStr != "ERROR_TIMEOUT", ntpServerAddress);  // v2.60
  if (timeStr != "ERROR_CONN" && timeStr != "ERROR_TIMEOUT") {
    setCurrentDateTime(timeStr);  // funkcja do ustawiania czasu
    ntpSyncSuccess = true;
    addLog("[SUCCESS] Ręczna synchronizacja czasu - sukces: " + timeStr);
  } else {
    ntpSyncSuccess = false;
    addLog("[INFO] Ręczna synchronizacja czasu - nieudana (serwer nie odpowiada).");
  }

  // Przekierowanie z powrotem na stronę główną
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /");
  client.println("Connection: close");
  client.println();
}
// Funkcja obsługująca żądanie synchronizacji czasu (endpoint /syncTime)

// v2.03: makeAuthBase64() usuniete (Basic Auth z jawnym haslem - nieuzywane)

//----------------------------------------------------------
// Funkcja: parseIpString
// Konwertuje ciąg reprezentujący IP do obiektu IPAddress
//----------------------------------------------------------
bool parseIpString(const String &str, IPAddress &ip) {
  // v2.04: scisle sprawdzanie (4 liczby 0-255). Stara wersja zawsze zwracala true,
  // a przy "1.2.3.4.5" zapisywala poza tablica.
  return prParseIPv4(str, ip);
}


//----------------------------------------------------------
// Funkcja: readHttpBody
// Odczytuje treść żądania HTTP
//----------------------------------------------------------
// R6: tresc zadania POST jest czytana RAZ, centralnie w handleHttpRequest(),
// z limitem rozmiaru i czasu. Handlery wolaja readHttpBody() jak dotad,
// ale dostaja gotowa, kompletna tresc z bufora.
static String g_httpBody;
static bool g_httpBodyReady = false;

// Czyta dokladnie contentLen bajtow. false = klient sie rozlaczyl albo
// przerwa w danych > HTTP_IDLE_TIMEOUT_MS (nigdy nie blokuje na zawsze).
static bool readHttpBodyStrict(HttpConn &client, int contentLen, String &out) {
  out = "";
  if (contentLen <= 0) return true;
  out.reserve(contentLen);
  unsigned long lastData = millis();
  const unsigned long started = lastData;
  while ((int)out.length() < contentLen) {
    if (millis() - started > HTTP_TOTAL_TIMEOUT_MS) return false;
    if (client.available()) {
      out += (char)client.read();
      lastData = millis();
      continue;
    }
    if (!client.connected()) return false;
    if (millis() - lastData > HTTP_IDLE_TIMEOUT_MS) return false;
    delay(1);
  }
  return true;
}

String readHttpBody(HttpConn &client, int contentLen) {
  if (g_httpBodyReady) return g_httpBody;
  String body;
  if (contentLen > HTTP_MAX_BODY) return "";
  if (!readHttpBodyStrict(client, contentLen, body)) return "";
  return body;
}

// R6: linia zadania z limitem dlugosci i czasu (zamiast readStringUntil bez limitu).
static bool readRequestLine(HttpConn &client, String &out) {
  out = "";
  out.reserve(128);
  unsigned long lastData = millis();
  const unsigned long started = lastData;
  while (true) {
    if (millis() - started > HTTP_TOTAL_TIMEOUT_MS) return false;
    if (client.available()) {
      char c = client.read();
      lastData = millis();
      if (c == '\r') {
        // skonsumuj '\n' jesli jest
        unsigned long t0 = millis();
        while (!client.available() && client.connected() && millis() - t0 < 200) delay(1);
        if (client.available() && client.peek() == '\n') client.read();
        return true;
      }
      if (c == '\n') return true;
      if (out.length() >= HTTP_MAX_REQUEST_LINE) return false;
      out += c;
      continue;
    }
    if (!client.connected()) return false;
    if (millis() - lastData > HTTP_IDLE_TIMEOUT_MS) return false;
    delay(1);
  }
}


// v2.03: checkAuth() (Basic Auth porownywane z jawnym haslem) usuniete - nieuzywane.
// Wymuszona autoryzacja – redirect do logowania




//----------------------------------------------------------
// Funkcja: toggleRelay
// Przełącza stan przekaźnika o danym indeksie (0-3)z info do LOG
//----------------------------------------------------------
// v2.06: nazwa przekaznika do logow i komunikatow - numeracja 1-4 jak na panelu
String prRelayName(int index) {
  String n = "Przekaźnik " + String(index + 1);
  if (index >= 0 && index < 4 && linkDescriptions[index].length()) n += " (" + linkDescriptions[index] + ")";
  return n;
}

// v2.14: "Liczba aktywnych przekaznikow" naprawde dziala.
// 4x1: aktywne kanaly 1..N (wejscie i -> przekaznik i).
// 2x2: liczy sie parami - 1-2 = para E1/E2 -> R1+R2, 3-4 = obie pary.
bool prChannelActive(int i) {
  if (i < 0 || i > 3) return false;
  if (relayMode == 1) return (i < 2) || ACTIVE_RELAYS >= 3;
  return i < ACTIVE_RELAYS;
}

int prActiveTiles() {
  if (relayMode == 1) return ACTIVE_RELAYS >= 3 ? 2 : 1;
  return ACTIVE_RELAYS;
}

// Nieaktywny kanal: przekaznik wylaczony, automat w spoczynku, licznik prob 0.
void prApplyActiveRelays(const String &who) {
  for (int i = 0; i < 4; i++) {
    if (prChannelActive(i)) continue;
    if (relayStates[i] == "ON" || digitalRead(relayPins[i]) == HIGH) {
      digitalWrite(relayPins[i], LOW);
      relayStates[i] = "OFF";
      addLog("[INFO] " + prRelayName(i) + " WYŁĄCZONY – kanał nieaktywny" + (who.length() ? " (" + who + ")" : String("")));
    }
    inputState[i] = IDLE;
    stateStartTime[i] = 0;
    resetAttempts[i] = 0;
    maxResetReached[i] = false;
  }
}

void prSavePairLinked() {
  preferences.begin("relay_mode", false);
  preferences.putBool("link0", relayPairLinked[0]);
  preferences.putBool("link1", relayPairLinked[1]);
  preferences.end();
}

// v2.14: odpowiedz na probe przelaczenia nieaktywnego przekaznika
void prSendInactiveRelay(HttpConn &client) {
  client.println("HTTP/1.1 409 Conflict");
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Connection: close");
  client.println();
  client.print("<!DOCTYPE html><html lang='pl'><head><title>Przekaźnik nieaktywny</title>"); prBareHead(client); client.println("</head><body><h2>Przekaźnik nieaktywny</h2>"
                 "<p>Ten kanał jest wyłączony w „Czasy i limity” (liczba aktywnych przekaźników).</p>"
                 "<p><a href='/' style='color:#7dd3fc;'>Powrót</a></p></body></html>");
}

void toggleRelay(int index, const String &who) {
  bool curr = (digitalRead(relayPins[index]) == HIGH);
  bool next = !curr;
  digitalWrite(relayPins[index], next ? HIGH : LOW);
  relayStates[index] = next ? "ON" : "OFF";
  if (next) relayOnTime[index] = millis();
  // v2.06: log z numerem 1-4, opisem i adresem osoby (wczesniej "Relay 0 turned ON")
  addLog("[INFO] " + prRelayName(index) + (next ? " ZAŁĄCZONY" : " WYŁĄCZONY") +
         " – ręcznie z panelu" + (who.length() ? ", " + who : String("")));
  Serial.printf("[INFO] Relay %d -> %s\n", index, relayStates[index].c_str());
}

// v2.02: kod wyswietlacza TFT usuniety (TFT nie jest montowany - decyzja D9).


int parseContentLength(const String &headers) {
  int index = headers.indexOf("Content-Length: ");
  if (index == -1) return 0;
  index += 16;  // długość "Content-Length: "
  int end = headers.indexOf("\r\n", index);
  return headers.substring(index, end).toInt();
}







// Załącza/wyłącza WSZYSTKIE przekaźniki (u Ciebie 4)


// v2.16: tryb parami - czy drugie wejscie pary (E1<->E2, E3<->E4) jest w trakcie resetu/rozruchu
bool prPartnerBusy(int i) {
  if (relayMode != 1) return false;
  int j = i ^ 1;
  // takze MAX_ATTEMPTS: para juz wykorzystala limit resetow - drugie wejscie nie zaczyna od nowa
  return inputState[j] == DO_RESET || inputState[j] == WAIT_START || inputState[j] == MAX_ATTEMPTS;
}

// v2.16: ile resetow juz wykonano - w trybie parami wspolnie dla obu wejsc pary
// (inaczej dwa wejscia w awarii resetowaly na zmiane: 2 x limit)
unsigned int prResetsUsed(int i) {
  return resetAttempts[i] + (relayMode == 1 ? resetAttempts[i ^ 1] : 0);
}

void handleAutoResetLogic() {
  for (int i = 0; i < 4; i++) {
    // Jeśli wyłączone monitorowanie ALBO wyłączony globalnie AutoReset – zawsze stan IDLE, reset timera itp.
    if (!inputMonitoringEnabled[i] || !autoResetEnabled || !prChannelActive(i)) {  // v2.14: + kanal nieaktywny
      inputState[i] = IDLE;
      stateStartTime[i] = 0;
      resetAttempts[i] = 0;
      maxResetReached[i] = false;
      continue;  // nie wykonuj automatu dla tego wejścia
    }
    //Jeśli osiągnięto limit prób, pomiń dalszą obsługę
    if (inputState[i] == MAX_ATTEMPTS) {
      // Opcjonalnie: tu można zrobić obsługę ręcznego resetowania blokady
      continue;
    }

    switch (inputState[i]) {
      case IDLE:
        // v2.16: tryb parami - gdy drugie wejscie pary wlasnie resetuje albo czeka na rozruch
        // urzadzenia, to wejscie nie zaczyna wlasnego odliczania (wczesniej po 120 s drugi
        // reset odcinal zasilanie w trakcie rozruchu - urzadzenie z podwojnym zasilaniem
        // wypadalo na kolejne ~15 min).
        if (prPartnerBusy(i)) break;
        if (digitalRead(inputPins[i]) == LOW) {
          inputState[i] = WAITING_1MIN;
          stateStartTime[i] = millis();
          addLog("[WARN] AutoReset: [input " + String(i + 1) + "] Przejście z IDLE do WAITING_1MIN (wejście LOW)");
        }
        break;

      case WAITING_1MIN:
        {
          // ZAWSZE NAJPIERW sprawdź, czy wejście wróciło do HIGH – natychmiast wracaj do IDLE
          if (digitalRead(inputPins[i]) == HIGH) {
            inputState[i] = IDLE;
            resetAttempts[i] = 0;
            addLog("[INFO] AutoReset: [input " + String(i + 1) + "] Wejście wróciło HIGH, powrót do IDLE");
            break;
          }

          if (prPartnerBusy(i)) {  // v2.16: druga strona pary juz resetuje - odpuszczamy
            inputState[i] = IDLE;
            addLog("[INFO] AutoReset: [input " + String(i + 1) + "] Para resetowana przez wejście " + String((i ^ 1) + 1) + " – to wejście czeka");
            break;
          }
          unsigned long elapsed = millis() - stateStartTime[i];
          if (elapsed >= prWaitMs(i)) {  // v2.17: czas kanalu
            // Sprawdź jeszcze raz – czy nadal LOW po upływie czasu
            if (digitalRead(inputPins[i]) == LOW) {
              // v2.14: limit z Ustawien; resetAttempts = liczba WYKONANYCH resetow
              // (wczesniej na sztywno: 2 resety, potem blokada)
              if (prResetsUsed(i) >= prMaxResets(i)) {
                inputState[i] = MAX_ATTEMPTS;
                maxResetReached[i] = true;
                addLog("[WARN] AutoReset: [input " + String(i + 1) + "] Wykonano " + String(prResetsUsed(i)) +
                       " z " + String(prMaxResets(i)) + " resetów, wejście nadal LOW – automat zatrzymany (odblokuj przyciskiem \"Reset prób\")");
              } else {
                resetAttempts[i]++;
                inputState[i] = DO_RESET;
                stateStartTime[i] = millis();
                addLog("[INFO] AutoReset: [input " + String(i + 1) + "] Przejście do DO_RESET");
              }
            } else {
              // Dodatkowa ochrona: nawet po przekroczeniu czasu, jeśli wróciło na HIGH – wracamy do IDLE
              inputState[i] = IDLE;
              resetAttempts[i] = 0;
              addLog("[INFO] AutoReset: [input " + String(i + 1) + "] Wejście wróciło HIGH (po odczekaniu), powrót do IDLE");
            }
          }
          break;
        }

      case DO_RESET:
        if (millis() - stateStartTime[i] < prResetMs(i)) {
          triggerRelay(i);  // kluczowa zmiana!
        } else {
          // Wyłącz te przekaźniki, które zostały załączone przez triggerRelay(i)
          if (relayMode == 0) {
            setRelayState(i, false);
          } else if (relayMode == 1) {
            if (i == 0 || i == 1) {
              setRelayState(0, false);
              setRelayState(1, false);
            } else if (i == 2 || i == 3) {
              setRelayState(2, false);
              setRelayState(3, false);
            }
          }
          inputState[i] = WAIT_START;
          stateStartTime[i] = millis();
          addLog("[INFO] AutoReset: [input " + String(i + 1) + "] Reset wykonany (" + String(prResetsUsed(i)) + " z " + String(prMaxResets(i)) + ") -> przejście do WAIT_START");
          //addLog("Załączone przekaźniki: " + String(relayPins...));
        }
        break;

      case WAIT_START:
        if (millis() - stateStartTime[i] >= prStartMs(i)) {
          inputState[i] = IDLE;
          maxResetReached[i] = false;
          // v2.14: urzadzenie wrocilo (HIGH) -> licznik od zera. Wczesniej licznik
          // przechodzil na nastepna awarie (np. za tydzien) i blokowal automat za wczesnie.
          if (digitalRead(inputPins[i]) == HIGH) {
            resetAttempts[i] = 0;
            if (relayMode == 1) resetAttempts[i ^ 1] = 0;  // v2.16: urzadzenie pary wrocilo - licznik pary od zera
            addLog("[INFO] AutoReset: [input " + String(i + 1) + "] Urządzenie uruchomione, wejście OK – powrót do IDLE");
          } else {
            addLog("[WARN] AutoReset: [input " + String(i + 1) + "] Po czasie rozruchu wejście nadal LOW (" + String(prResetsUsed(i)) + " z " + String(prMaxResets(i)) + " resetów)");
          }
        }
        break;

      case MAX_ATTEMPTS:
        // Tu można dodać obsługę ręcznego kasowania blokady przez użytkownika
        break;
    }
  }
  //  esp_task_wdt_reset(); // Jeśli używasz watchdog
}



String getTimeFromServer() {
  (F("\n=== PRÓBA POŁĄCZENIA (NTP przez UDP) ==="));
  Serial.print("Adres serwera czasu: ");
  Serial.println(ntpServerAddress);
  Serial.print("Port serwera czasu: ");
  Serial.println(ntpServerPort);

  byte packetBuffer[48];
  memset(packetBuffer, 0, 48);

  // Ustaw LI=0, VN=4, Mode=3 (klient) – wartość 0x23
  packetBuffer[0] = 0x23;  // binarnie: 0010 0011

  // Debug: Wyświetl wysyłany pakiet
  Serial.println(F("Wysyłany pakiet NTP:"));
  for (int i = 0; i < 48; i++) {
    if (packetBuffer[i] < 16) Serial.print("0");
    Serial.print(packetBuffer[i], HEX);
    Serial.print(" ");
  }
  Serial.println();

  // Wysłanie pakietu przez UDP na port ntpServerPort (np. 123)
  udp.beginPacket(ntpServerAddress.c_str(), ntpServerPort);
  udp.write(packetBuffer, 48);
  udp.endPacket();

  Serial.println(F("Oczekiwanie na odpowiedź..."));
  unsigned long start = millis();
  // Oczekiwanie na odpowiedź przez maksymalnie 2000 ms
  while (udp.parsePacket() < 48 && (millis() - start < 2000)) {
    delay(10);
  }

  if (udp.parsePacket() >= 48) {
    udp.read(packetBuffer, 48);

    // Debug: Wyświetl odebrany pakiet
    Serial.println(F("Odebrano pakiet NTP:"));
    for (int i = 0; i < 48; i++) {
      if (packetBuffer[i] < 16) Serial.print("0");
      Serial.print(packetBuffer[i], HEX);
      Serial.print(" ");
    }
    Serial.println();

    // Odczyt czasu – bajty 40-43 zawierają sekundy od 1900-01-01
    unsigned long secsSince1900 = ((unsigned long)packetBuffer[40] << 24) | ((unsigned long)packetBuffer[41] << 16) | ((unsigned long)packetBuffer[42] << 8) | ((unsigned long)packetBuffer[43]);
    const unsigned long seventyYears = 2208988800UL;
    unsigned long epoch = secsSince1900 - seventyYears;

    Serial.print("Otrzymano czas (Unix epoch): ");
    Serial.println(epoch);
    return String(epoch);
  } else {
    Serial.println(F("Brak odpowiedzi (timeout)"));
    return "ERROR_TIMEOUT";
  }
}

void sendChangeLinkPage_GET(HttpConn &client, int relayIndex) {
  sendCommonHtmlHeader(client, "Edytuj etykietę linku");
  sendMainContainerBegin(client, "Edytuj etykietę linku");

  client.println("<form method='POST' action='/changeLink?relay=" + String(relayIndex) + "'>");
  client.println("<div style='margin-bottom:18px;'>");
  client.println("<label for='newLink' style='display:block; margin-bottom:7px;'>Etykieta dla przekaźnika " + String(relayIndex) + ":</label>");
  client.print("<input type='text' maxlength='40' id='newLink' name='newLink' value='");
  client.print(linkDescriptions[relayIndex]);
  client.println("' style='width:100%;'>");
  client.println("</div>");
  client.println("<button class='prim' type='submit'>Zapisz</button>");
  client.println("</form>");
  client.println("<p style='margin-top:14px;'><a href='/' style='color:#7dd3fc;'>Powrót do strony głównej</a></p>");

  client.println("</div>");  // zamknięcie .container z sendMainContainerBegin
  sendCommonHtmlFooter(client);
}


void handleChangeLinkPage_POST(HttpConn &client, int relayIndex, const String &body) {
  int idx = body.indexOf("newLink=");
  if (idx < 0) {
    client.println("HTTP/1.1 400 Bad Request");
    client.println("Connection: close");
    client.println();
    client.println("<h2>Brak parametru newLink</h2>");
    return;
  }

  // Wyciągamy wartość parametru
  String newLink = body.substring(idx + 8);
  int amp = newLink.indexOf('&');
  if (amp >= 0) newLink = newLink.substring(0, amp);

  // Jeśli chcesz dekodować np. 'Zasilanie%C5%82' -> 'Zasilanieł', możesz tu dodać:
  newLink = urlDecode(newLink);

  // NIE wołamy removePolish(newLink)! Zostawiamy oryginalny tekst (z ogonkami).
  linkDescriptions[relayIndex] = prCleanText(newLink);  // v2.05

  // Zapis do Preferences
  preferences.begin("linkdesc", false);
  preferences.putString(("link" + String(relayIndex)).c_str(), linkDescriptions[relayIndex]);  // v2.15: zapis po oczyszczeniu
  preferences.end();

  addLog("[INFO] Zmieniono etykietę przekaźnika " + String(relayIndex) + " na: " + newLink);

  // Odpowiedź
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Connection: close");
  client.println();
  client.println("<!DOCTYPE html>");
  client.print("<!DOCTYPE html><html lang='pl'><head><title>Potwierdzenie</title>"); prBareHead(client); client.println("</head><body>");
  client.println("<h2>Etykieta została zaktualizowana!</h2>");
  client.println("<p><a href='/' style='color:#7dd3fc;'>Powrót do strony głównej</a></p>");
  client.println("</body></html>");
}

#include <Update.h>





#include <Update.h>
#include <FS.h>
#include <SPIFFS.h>



// v2.13: wartosc naglowka HTTP (bez rozrozniania wielkosci liter w nazwie)
static String prHeader(const String &headers, const char *name) {
  String h = headers; h.toLowerCase();
  String n = "\n" + String(name) + ":"; n.toLowerCase();
  int i = ("\n" + h).indexOf(n);
  if (i < 0) return "";
  int start = i + n.length() - 1;  // -1: dodany "\n"
  int end = headers.indexOf('\n', start);
  String v = headers.substring(start, end < 0 ? headers.length() : end);
  v.trim();
  return v;
}

// v2.56 (audyt A-03): POST z przegladarki musi pochodzic z tej samej strony (Origin albo Referer = Host urzadzenia).
// Brak obu naglowkow (curl, skrypty) - dozwolone; "Origin: null" i obca strona - odrzucone. Uzupelnia SameSite=Strict.
static bool prSameOriginOk(const String &headers) {
  String host = prHeader(headers, "Host");
  if (!host.length()) host = Ethernet.localIP().toString();
  String src = prHeader(headers, "Origin");
  if (!src.length()) src = prHeader(headers, "Referer");
  if (!src.length()) return true;
  int p = src.indexOf("://");
  if (p < 0) return false;  // m.in. "null"
  String hp = src.substring(p + 3);
  int sl = hp.indexOf('/');
  if (sl >= 0) hp = hp.substring(0, sl);
  return hp.equalsIgnoreCase(host);
}

static String g_otaComment;  // v2.13: opis zmian z pola "Poprawka błędów" (do logu)

// v2.13: POST /api/otaCheck (naglowek X-PR-Password) - strona Firmware sprawdza haslo, zanim
// wysle plik (odrzucenie w trakcie wysylania 1 MB przegladarka pokazalaby jako blad polaczenia).
void handleOtaCheck_POST(HttpConn &client, const String &headers) {
  IPAddress rip = client.remoteIP();
  uint32_t locked = prLoginLockedSecs(rip);
  int code = 200;
  String msg = "OK";
  if (locked) { code = 429; msg = "Zbyt wiele błędnych haseł. Spróbuj za " + String((locked + 59) / 60) + " min."; }
  else if (!prAuthCheck(prAuthUser(), urlDecode(prHeader(headers, "X-PR-Password")))) {
    prLoginFailed(rip);
    addLog("[FIRMWARE] Złe hasło przy aktualizacji (" + rip.toString() + ")");
    code = 403; msg = "Złe hasło – aktualizacja nie została rozpoczęta.";
  }
  client.println(code == 200 ? "HTTP/1.1 200 OK" : code == 403 ? "HTTP/1.1 403 Forbidden" : "HTTP/1.1 429 Too Many Requests");
  client.println("Content-Type: application/json; charset=utf-8");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println();
  client.println("{\"ok\":" + String(code == 200 ? "true" : "false") + ",\"msg\":\"" + msg + "\"}");
}

void handleUpdateFirmware_POST(HttpConn &client, const String &headers, int contentLength) {
  const size_t MIN_FW_SIZE = 480 * 1024;       // Minimalny rozmiar .bin ESP32
  const size_t MAX_FW_SIZE = 2 * 1024 * 1024;  // 2MB

#if PR_OTA_HTTPS_ONLY
  // H4: firmware tylko przez HTTPS. Wyjatek ratunkowy: HTTPS nie wstal (g_tlsReady=false).
  if (!client.isSecure() && g_tlsReady) {
    g_otaHttpRejected++;
    Serial.println(F("[OTA] Odrzucono aktualizacje przez HTTP - uzyj HTTPS"));
    logUpdateError("OTA przez HTTP odrzucone (tylko HTTPS)");
    sendHttpError(client, "403 Forbidden", "Aktualizacja firmware tylko przez HTTPS.");
    return;
  }
  if (!client.isSecure()) {
    Serial.println(F("[OTA] UWAGA: HTTPS niedostepne - OTA przez HTTP (tryb ratunkowy)"));
  }
#endif

  // v2.13: obecne haslo sprawdzane przez urzadzenie (wczesniej pole bylo tylko na stronie),
  // z ta sama blokada po bledach co przy logowaniu.
  {
    IPAddress rip = client.remoteIP();
    uint32_t locked = prLoginLockedSecs(rip);
    if (locked) {
      logUpdateError("Aktualizacja zablokowana po błędnych hasłach (" + rip.toString() + ")");
      sendHttpError(client, "429 Too Many Requests", "Zbyt wiele błędnych haseł. Spróbuj za " + String((locked + 59) / 60) + " min.");
      return;
    }
    String pass = urlDecode(prHeader(headers, "X-PR-Password"));
    if (!prAuthCheck(prAuthUser(), pass)) {
      prLoginFailed(rip);
      addLog("[FIRMWARE] Odrzucono aktualizację – złe hasło (" + rip.toString() + ")");
      logUpdateError("Złe hasło (" + rip.toString() + ")");
      sendHttpError(client, "403 Forbidden", "Złe hasło – aktualizacja nie została rozpoczęta.");
      return;
    }
    prLoginSucceeded(rip);
    g_otaComment = prCleanText(urlDecode(prHeader(headers, "X-PR-Comment")), 120);
  }

  // R6: watchdog zostaje aktywny, petla OTA karmi go na biezaco.
  bool wasWatchdogActive = hwWatchdogActive;

  Serial.println(F("\n=== Rozpoczęcie aktualizacji OTA ==="));
  Serial.printf("Content-Length: %d\n", contentLength);

  bool abortOTA = false;

  do {
    if (contentLength < MIN_FW_SIZE) {
      sendHttpError(client, "400 Bad Request", "Plik jest za mały. To raczej nie jest firmware.");
      abortOTA = true;
      break;
    }
    if (contentLength > MAX_FW_SIZE) {
      sendHttpError(client, "413 Payload Too Large", "Plik jest za duży.");
      abortOTA = true;
      break;
    }

    if (!Update.begin(contentLength)) {
      Serial.printf("❌ Błąd inicjalizacji OTA: %s\n", Update.errorString());
      sendHttpError(client, "500 Internal Server Error", "Błąd inicjalizacji aktualizacji.");
      abortOTA = true;
      break;
    }

    Serial.println(F("🔄 Rozpoczynam pobieranie danych firmware..."));
    uint8_t buff[1024];
    size_t totalWritten = 0;
    unsigned long lastData = millis();
    bool signatureChecked = false;

    while (totalWritten < contentLength) {
      // 🔁 Karmienie watchdog'a na początku każdej iteracji
      if (wasWatchdogActive) {
        esp_task_wdt_reset();
      }

      if (!client.connected()) {
        Serial.println(F("❌ Klient rozłączył się."));
        Update.abort();
        logUpdateError("Klient rozłączył się.");
        sendHttpError(client, "500 Internal Server Error", "Klient rozłączył się.");
        abortOTA = true;
        break;
      }

      if (client.available()) {
        lastData = millis();
        size_t toRead = min(sizeof(buff), contentLength - totalWritten);
        size_t bytesRead = client.readBytes(buff, toRead);

        if (bytesRead > 0) {
          if (!signatureChecked) {
            signatureChecked = true;

            // Sprawdzenie sygnatury pliku
            if (buff[0] != 0xE9 && buff[0] != 0xEA) {
              Update.abort();
              logUpdateError("Nieprawidłowa sygnatura pliku firmware.");
              sendHttpError(client, "400 Bad Request", "Plik nie wygląda na firmware ESP32.");
              abortOTA = true;
              break;
            }
            // v2.15 (R15): usunieta "kontrola tej samej wersji" - szukala numeru w pierwszych
            // bajtach jako tekstu, ktory konczy sie na 2. bajcie, wiec nigdy nie dzialala.
            // Wersje nowego programu odczytujemy po zapisie ze znacznika PRFWTAG (logUpdateSuccess);
            // ponowne wgranie tej samej wersji jest dozwolone (np. naprawa) i opisane w logu.
          }

          if (Update.write(buff, bytesRead) != bytesRead) {
            Serial.printf("❌ Błąd zapisu: %s\n", Update.errorString());
            Update.abort();
            logUpdateError("Błąd zapisu firmware.");
            sendHttpError(client, "500 Internal Server Error", "Błąd zapisu firmware.");
            abortOTA = true;
            break;
          }

          totalWritten += bytesRead;
          Serial.printf("📦 Zapisano: %d / %d (%.1f%%)\n", totalWritten, contentLength, 100.0 * totalWritten / contentLength);
        }
      } else {
        if (millis() - lastData > 15000) {
          Serial.println(F("\n❌ Timeout - brak danych przez 15s"));
          Update.abort();
          logUpdateError("Timeout podczas uploadu.");
          sendHttpError(client, "408 Request Timeout", "Brak danych.");
          abortOTA = true;
          break;
        }
        delay(1);
      }
    }

    if (abortOTA) break;

    if (Update.end(true)) {
      Serial.println(F("\n✅ Aktualizacja zakończona sukcesem."));
      logUpdateSuccess(contentLength);

      client.println("HTTP/1.1 200 OK");
      client.println("Content-Type: text/html; charset=UTF-8");
      client.println("Connection: close");
      client.println();
      client.println("<!DOCTYPE html>");
      client.print("<!DOCTYPE html><html lang='pl'><head><title>Aktualizacja udana</title>"); prBareHead(client); client.println("</head><body>");
      client.println("<h2>Aktualizacja udana! Urządzenie zostanie zrestartowane.</h2>");
      client.println("<script>setTimeout(function(){ window.location.href = '/'; }, 5000);</script>");
      client.println("<p><a href='/' style='color:#7dd3fc;'>Powrót do strony głównej</a></p>");
      client.println("</body></html>");
      client.flush();


      wdtFeed();
      delay(3000);
      ESP.restart();
    } else {
      Serial.printf("❌ Aktualizacja nieudana: %s\n", Update.errorString());
      logUpdateError("Update.end(false)");
      sendHttpError(client, "500 Internal Server Error", "Aktualizacja nieudana.");
      Update.abort();
    }
  } while (false);  // jednokrotna pętla dla wygodnego użycia break

  // R6: watchdog nie byl wylaczany - nic do przywracania.
  wdtFeed();
}



// Funkcje pomocnicze


void logUpdateSuccess(size_t size) {
  // v2.09: wpis zapisuje DOTYCHCZASOWA wersja (przed restartem) - mowi to wprost.
  // Wersje nowego programu potwierdza wpis "[FIRMWARE] Uruchomiono ..." po restarcie.
  // v2.15: wersja NOWEGO programu odczytana ze znacznika PRFWTAG na partycji, na ktora trafil
  String newTag = prFwTagOfPartition(esp_ota_get_next_update_partition(nullptr));
  String curTag = prFwTagOfPartition(esp_ota_get_running_partition());
  String logEntry = "[FIRMWARE] Wgrano nowy program " + newTag + ", " + String(size) + " bajtów" +
                    (newTag == curTag ? " (ta sama wersja i kompilacja co obecna)" : String("")) +
                    " – uruchomi się po restarcie. Wpis zapisała dotychczasowa wersja " + curTag;
  if (g_otaComment.length()) logEntry += ". Opis: " + g_otaComment;  // v2.13

  addLog(logEntry);  // Zapis do głównego logu log.txt

  File updateLog = SPIFFS.open("/update.log", FILE_APPEND);
  if (updateLog) {
    updateLog.println(logEntry);
    updateLog.close();
    prTrimTail("/update.log", PR_UPDATE_LOG_MAX, PR_UPDATE_LOG_KEEP);  // R7
  }
}


// Funkcja pomocnicza do pomijania nagłówków

// Funkcja wysyłająca odpowiedź sukcesu


// Przykładowa funkcja pomocnicza wczytująca i pomijająca linie


String getParamValue(const String &url, const String &key) {
  // v2.52: nazwa parametru tylko na poczatku, po '?' albo po '&' (nie w srodku innej nazwy)
  String pat = key + "=";
  int pos = -1;
  for (int from = 0;;) {
    int f = url.indexOf(pat, from);
    if (f < 0) break;
    if (f == 0 || url[f - 1] == '?' || url[f - 1] == '&') { pos = f; break; }
    from = f + 1;
  }
  if (pos < 0) return "";
  int begin = pos + key.length() + 1;
  int end = url.indexOf('&', begin);
  if (end == -1) end = url.length();
  return url.substring(begin, end);
}




String escapeJson(const String &str) {
  String out = "";
  for (size_t i = 0; i < str.length(); i++) {
    char c = str[i];
    switch (c) {
      case '\"': out += "\\\""; break;
      case '\\': out += "\\\\"; break;
      case '\b': out += "\\b"; break;
      case '\f': out += "\\f"; break;
      case '\n': out += "\\n"; break;
      case '\r': out += "\\r"; break;
      case '\t': out += "\\t"; break;
      default:
        // Uwaga: jeśli znak to polskie znaki, zostaw – przeglądarki je rozumieją w UTF-8
        if (c >= 32 && c <= 126) out += c;
        else out += c;  // Możesz rozbudować o \uXXXX jeśli chcesz być 100% poprawny dla ASCII
        break;
    }
  }
  return out;
}


// Wersja z parametrami – MUSI mieć identyczną sygnaturę jak w functions.h
String readHttpHeaders(HttpConn &client, uint32_t deadlineMs, size_t hardLimit) {
  String headers;
  headers.reserve(1024);

  // R6: porownanie odporne na przepelnienie millis()
  while ((int32_t)(deadlineMs - millis()) > 0) {
    while (client.available()) {
      char c = client.read();
      headers += c;
      if (headers.endsWith("\r\n\r\n")) return headers;       // koniec nagłówków
      if (headers.length() > (int)hardLimit) return headers;  // twardy limit
    }
    delay(1);  // yield dla ESP
  }
  return headers;  // może być puste przy timeout
}

// Wrapper bez parametrów – MUSI istnieć, bo tak jest wywoływany
String readHttpHeaders(HttpConn &client) {
  return readHttpHeaders(client, millis() + 2000, 8192);
}


// v2.13: przekierowanie po POST / na nowa strone
void sendRedirect303(HttpConn &client, const String &loc) {
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: " + loc);
  client.println("Connection: close");
  client.println();
}

// v2.13: zakladka "Czas i NTP" - jedno miejsce na strefe i serwery czasu.
// SNTP (configTzTime) dostaje serwer glowny + 2 zapasowe; NTPClient (NTPConfig) - serwer glowny.
static const char *PR_TZ_PL = "CET-1CEST,M3.5.0,M10.5.0/3";
void sendCzasPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Czas i NTP");
  sendMainContainerBegin(client, "Czas i NTP");
  const char *inp = "width:100%;";  // v2.20: kolory i ramka ze wspolnego stylu
  client.println("<div class='panel' style='padding:16px; margin-bottom:16px;'>");
  client.println("<p style='margin:4px 0;'>Czas urządzenia: <b>" + prTimeStatusLine() + "</b></p>");
  client.println("<p style='margin:4px 0;'>" + prNtpStatusHtml() + "</p>");
  client.println(prNtpDetailsHtml());  // v2.60: ostatnia proba i stan serwerow
  client.println("<p style='margin:4px 0; color:#9ca3af;'>Gdy NTP nie odpowiada, czas ustawia przeglądarka po zalogowaniu (źródło „przeglądarka”).</p>");
  client.println("<form method='POST' action='/czas/sync' style='margin-top:10px;'><button class='prim' type='submit'>Synchronizuj teraz</button></form>");
  client.println("</div>");

  bool pl = (timeZone == PR_TZ_PL), utc = (timeZone == "UTC0");
  client.println("<form method='POST' action='/czas' style='max-width:520px;'>");
  client.println("<label style='display:block; margin:6px 0;'>Strefa czasowa:</label>");
  client.println("<select name='tz' id='tz' style='" + String(inp) + "' onchange=\"document.getElementById('tzc').style.display=this.value=='custom'?'block':'none'\">");
  client.println(String("<option value='pl'") + (pl ? " selected" : "") + ">Polska – CET/CEST (zmiana czasu automatyczna)</option>");
  client.println(String("<option value='utc'") + (utc ? " selected" : "") + ">UTC (bez zmiany czasu)</option>");
  client.println(String("<option value='custom'") + (!pl && !utc ? " selected" : "") + ">Inna (zapis POSIX TZ)</option>");
  client.println("</select>");
  client.println("<input type='text' name='tzCustom' id='tzc' maxlength='60' value='" + prHtml(timeZone) + "' placeholder='np. CET-1CEST,M3.5.0,M10.5.0/3' style='" + String(inp) +
                 " margin-top:6px; display:" + String(!pl && !utc ? "block" : "none") + ";'>");
  client.println("<label style='display:block; margin:16px 0 6px;'>Serwer czasu – główny:</label>");
  client.println("<input type='text' name='ntpMain' required maxlength='64' value='" + prHtml(ntpServerAddress) + "' style='" + String(inp) + "'>");
  client.println("<label style='display:block; margin:12px 0 6px;'>Serwer zapasowy 1 (puste = brak):</label>");
  client.println("<input type='text' name='ntpB1' maxlength='64' value='" + prHtml(ntpServer1) + "' style='" + String(inp) + "'>");
  client.println("<label style='display:block; margin:12px 0 6px;'>Serwer zapasowy 2 (puste = brak):</label>");
  client.println("<input type='text' name='ntpB2' maxlength='64' value='" + prHtml(ntpServer4) + "' style='" + String(inp) + "'>");
  client.println("<p style='color:#9ca3af; font-size:0.9em;'>Adres IP albo nazwa (litery, cyfry, kropka, myślnik). Nazwy z internetu (np. pool.ntp.org) działają tylko przy dostępie do internetu i DNS. Port: 123.</p>");
  client.println("<label style='display:block; margin:12px 0 6px;'>Synchronizuj z serwerem czasu co:</label>");
  client.println("<select name='syncH' style='" + String(inp) + "'>");
  static const uint8_t syncOpts[] = { 1, 2, 3, 4, 6, 8, 12, 24 };
  for (uint8_t h : syncOpts)
    client.println(String("<option value='") + h + "'" + (g_ntpSyncH == h ? " selected" : "") + ">" + (h == 24 ? String("raz na dobę (24 h)") : h == 1 ? String("1 godzinę") : String(h) + " godz.") + "</option>");
  client.println("</select>");
  client.println("<p style='color:#9ca3af; font-size:0.9em;'>Rzadsza synchronizacja = mniej ruchu w sieci. Zegar urządzenia chodzi między synchronizacjami sam. Po nieudanej próbie urządzenie ponawia co 5 minut. Przycisk „Synchronizuj teraz” działa zawsze.</p>");
  client.println("<button class='prim' type='submit'>Zapisz</button>");
  client.println("</form>");
  client.println("</div>");
  sendCommonHtmlFooter(client);
}

void handleCzas_POST(HttpConn &client, const String &body) {
  String tzSel = urlDecode(getParamValue(body, "tz"));
  String tz = tzSel == "pl" ? String(PR_TZ_PL) : tzSel == "utc" ? String("UTC0")
            : prCleanTz(urlDecode(getParamValue(body, "tzCustom"))).substring(0, 60);
  String m = urlDecode(getParamValue(body, "ntpMain")); m.trim();
  String b1 = urlDecode(getParamValue(body, "ntpB1")); b1.trim();
  String b2 = urlDecode(getParamValue(body, "ntpB2")); b2.trim();
  uint32_t syncH = (uint32_t)urlDecode(getParamValue(body, "syncH")).toInt();
  if (!prNtpSyncHValid(syncH)) syncH = g_ntpSyncH;  // brak/zle pole - bez zmiany
  String err;
  if (tz.length() < 3) err = "Podaj strefę czasową.";
  else if (!isValidNtpServer(m)) err = "Nieprawidłowy serwer główny.";
  else if (b1.length() && !isValidNtpServer(b1)) err = "Nieprawidłowy serwer zapasowy 1.";
  else if (b2.length() && !isValidNtpServer(b2)) err = "Nieprawidłowy serwer zapasowy 2.";
  if (err.length()) { sendSimplePanelMessage(client, "Błąd", err + " Dozwolone: litery, cyfry, kropka, myślnik."); return; }
  if (!preferences.begin("ntp", false)) { sendSimplePanelMessage(client, "Błąd", "Błąd dostępu do pamięci."); return; }
  preferences.putString("timezone", tz);
  preferences.putString("ntpAddress", m);
  preferences.putString("ntp1", b1);
  preferences.putString("ntp2", b2);
  preferences.putUChar("syncH", (uint8_t)syncH);
  preferences.end();
  g_ntpSyncH = syncH;
  timeZone = tz; ntpServerAddress = m; ntpServer1 = b1; ntpServer4 = b2;
  prTimeStartSntp(timeZone, ntpServerAddress, ntpServer1, ntpServer4);  // od razu, bez restartu
  ntpConfig.setServer(ntpServerAddress);
  addLog("[CZAS] Ustawienia czasu: strefa " + tz + ", NTP " + m + (b1.length() ? ", " + b1 : String("")) +
         (b2.length() ? ", " + b2 : String("")) + ", synchronizacja co " + String(syncH) + " h – z " + client.remoteIP().toString());
  sendRedirect303(client, "/czas");
}

// v2.62-v2.64: wysylanie logow na serwery (syslog UDP / TCP, do 7 serwerow). Ustawienia w NVS "syslog".
void sendSyslogPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Serwery logów");
  sendMainContainerBegin(client, "Serwery logów");
  client.println("<div class='panel' style='padding:16px; margin-bottom:16px;'>");
  client.println("<form method='POST' action='/syslog'>");
  client.println("<table style='width:100%; border-collapse:collapse;'><tr style='text-align:left; color:#9ca3af;'>"
                 "<th>#</th><th>Włącz</th><th>Adres IP</th><th>Port</th><th>Protokół</th><th>Wpisy</th><th>Stan</th></tr>");
  const char *st = "width:100%; min-width:70px;";
  for (int i = 0; i < PR_SL_DEST; i++) {
    PrSlDest &d = g_sl[i];
    String n = String(i);
    client.println("<tr>");
    client.println("<td>" + String(i + 1) + "</td>");
    client.println(String("<td><input type='checkbox' name='en") + n + "' value='1'" + (d.en ? " checked" : "") + "></td>");
    client.println("<td><input type='text' name='ip" + n + "' maxlength='15' size='14' value='" + (d.ip[0] ? prSlIpStr(d) : String("")) + "' placeholder='10.227.0.50' style='" + st + "'></td>");
    client.println("<td><input type='number' name='port" + n + "' min='1' max='65535' value='" + String(d.port) + "' style='" + st + "'></td>");
    client.println("<td><select name='proto" + n + "' style='" + st + "'><option value='0'" + (d.proto == 0 ? " selected" : "") + ">UDP</option><option value='1'" + (d.proto == 1 ? " selected" : "") + ">TCP</option></select></td>");
    client.println("<td><select name='min" + n + "' style='" + st + "'><option value='0'" + (d.min == 0 ? " selected" : "") + ">wszystkie</option><option value='1'" + (d.min == 1 ? " selected" : "") + ">od ostrzeżeń</option><option value='2'" + (d.min == 2 ? " selected" : "") + ">tylko błędy</option></select></td>");
    String s2;
    if (!d.en) s2 = "—";
    else {
      if (d.proto) s2 = String(d.tcpState == 2 ? "połączono" : d.tcpState == 1 ? "łączenie…" : "brak połączenia") + " · ";
      s2 += "wysłano " + String(d.sent) + ", błędy " + String(d.failed);
      if (d.dropped) s2 += ", odrzucono " + String(d.dropped);
    }
    client.println("<td style='font-size:0.9em; color:#9ca3af;'>" + s2 + "</td>");
    client.println("</tr>");
  }
  client.println("</table>");
  client.println("<p style='color:#9ca3af; font-size:0.9em;'>Do 7 serwerów logów; każdy ma własny adres, port (domyślnie 514), protokół i poziom wpisów. Format syslog (RFC 5424). UDP nie potwierdza odbioru. TCP wie, czy serwer żyje, i przy chwilowej awarii dosyła wpisy z bufora (32 wpisy, nadmiar najstarszych jest odrzucany). Wpisy zapisują się też w urządzeniu. Wysyłka nie zatrzymuje pracy sterownika, także gdy serwer nie działa. Liczniki od ostatniego uruchomienia. Sieć (VLAN, firewall) musi przepuszczać ruch do serwerów.</p>");
  client.println("<button class='prim' type='submit'>Zapisz</button>");
  client.println("</form>");
  client.println("<form method='POST' action='/syslog/test' style='margin-top:12px;'><button type='submit'>Wyślij wpis testowy do wszystkich</button></form>");
  client.println("</div>");
  sendCommonHtmlFooter(client);
}

void handleSyslog_POST(HttpConn &client, const String &body) {
  struct PrSlCfg { bool en; uint8_t ip[4]; uint16_t port; uint8_t min; uint8_t proto; } nd[PR_SL_DEST];  // male: bez bufora (stos petli)
  String err, list;
  int cnt = 0;
  for (int i = 0; i < PR_SL_DEST && !err.length(); i++) {
    String n = String(i), row = "Pozycja " + String(i + 1) + ": ";
    PrSlCfg &d = nd[i];
    memset(&d, 0, sizeof(d));
    d.en = urlDecode(getParamValue(body, "en" + n)) == "1";
    String ipS = urlDecode(getParamValue(body, "ip" + n)); ipS.trim();
    uint32_t port = (uint32_t)urlDecode(getParamValue(body, "port" + n)).toInt();
    uint32_t mn = (uint32_t)urlDecode(getParamValue(body, "min" + n)).toInt();
    uint32_t pr = (uint32_t)urlDecode(getParamValue(body, "proto" + n)).toInt();
    bool ipOk = prSyslogParseIp(ipS.c_str(), d.ip) && prSyslogIpAllowed(d.ip);
    if (!ipOk) memset(d.ip, 0, 4);
    if (d.en && !ipOk) err = row + "podaj poprawny adres IP (cztery liczby 0–255; nie 0.x, 127.x ani 224 i wyżej).";
    else if (ipS.length() && !ipOk) err = row + "nieprawidłowy adres IP.";
    else if (port < 1 || port > 65535) err = row + "port musi być z zakresu 1–65535.";
    else if (mn > 2 || pr > 1) err = row + "nieprawidłowy wybór protokołu lub wpisów.";
    d.port = (uint16_t)port; d.min = (uint8_t)mn; d.proto = (uint8_t)pr;
    if (!err.length() && d.en) {
      for (int j = 0; j < i; j++)
        if (nd[j].en && !memcmp(nd[j].ip, d.ip, 4) && nd[j].port == d.port && nd[j].proto == d.proto) err = row + "ten sam adres, port i protokół są już na pozycji " + String(j + 1) + ".";
      cnt++;
      list += (list.length() ? ", " : "") + String(d.ip[0]) + "." + d.ip[1] + "." + d.ip[2] + "." + d.ip[3] + ":" + String(d.port) + (d.proto ? "/TCP" : "/UDP");
    }
  }
  if (err.length()) { sendSimplePanelMessage(client, "Błąd", err); return; }
  for (int i = 0; i < PR_SL_DEST; i++) {  // zachowaj liczniki i stan, zmien tylko ustawienia
    g_sl[i].en = nd[i].en; memcpy(g_sl[i].ip, nd[i].ip, 4);
    g_sl[i].port = nd[i].port; g_sl[i].min = nd[i].min; g_sl[i].proto = nd[i].proto;
  }
  if (!prSyslogSave()) { sendSimplePanelMessage(client, "Błąd", "Błąd dostępu do pamięci."); return; }
  addLog(String("[SYSLOG] Serwery logów: ") + (cnt ? String(cnt) + " włączonych (" + list + ")" : String("wszystkie wyłączone")) + " – z " + client.remoteIP().toString());
  sendRedirect303(client, "/syslog");
}

void handleSyslogTest_POST(HttpConn &client) {
  if (!prSyslogAnyEn()) { sendSimplePanelMessage(client, "Serwery logów", "Wysyłka jest wyłączona. Włącz co najmniej jeden serwer i zapisz ustawienia."); return; }
  prSyslogEnqueue("[SYSLOG] Wpis testowy z panelu – z " + client.remoteIP().toString(), true);
  sendRedirect303(client, "/syslog");
}

void handleCzasSync_POST(HttpConn &client) {
  ntpConfig.setServer(ntpServerAddress);
  bool ok = ntpConfig.forceUpdate();  // NTPClient, serwer glowny (do ok. 1 s)
  prNtpNoteTry(ok, ntpServerAddress);  // v2.60
  prTimeStartSntp(timeZone, ntpServerAddress, ntpServer1, ntpServer4);  // SNTP: nowa proba
  addLog(ok ? "[CZAS] Ręczna synchronizacja z " + ntpServerAddress + " – OK"
            : "[CZAS] Ręczna synchronizacja z " + ntpServerAddress + " – brak odpowiedzi (SNTP próbuje dalej, także zapasowych)");
  sendRedirect303(client, "/czas");
}

// v2.12: wgranie certyfikatu HTTPS podpisanego wspolnym urzedem CA (narzedzie PowerShell).
// Tresc: tekst z blokami PEM "CERTIFICATE" (certyfikat urzadzenia) i "EC PRIVATE KEY"/"PRIVATE KEY".
// Odpowiedz text/plain: "OK: …" (200) albo "BLAD: …" (400). Podmiana przed nastepnym polaczeniem.
void handleTlsInstall_POST(HttpConn &client) {
  String body = g_httpBodyReady ? g_httpBody : String("");
  String cert = tlsPemBlock(body, "CERTIFICATE");
  String key = tlsPemBlock(body, "EC PRIVATE KEY");
  if (!key.length()) key = tlsPemBlock(body, "PRIVATE KEY");
  IPAddress ip = Ethernet.localIP();
  String info, err;
  if (!cert.length() || !key.length()) err = "brak bloku CERTIFICATE albo PRIVATE KEY";
  else err = tlsCheckInstall(cert, key, ip, info);
  client.println(err.length() ? "HTTP/1.1 400 Bad Request" : "HTTP/1.1 200 OK");
  client.println("Content-Type: text/plain; charset=utf-8");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println();
  if (err.length()) {
    client.println("BLAD: " + err);
    addLog("[TLS] Odrzucono certyfikat z " + client.remoteIP().toString() + ": " + err);
    return;
  }
  tlsStoreInstalled(cert, key, ip, "ca");
  client.println("OK: zainstalowano certyfikat dla " + ip.toString() + " (" + info + ")");
  addLog("[TLS] Zainstalowano certyfikat HTTPS dla " + ip.toString() + " (" + info + ") – z " + client.remoteIP().toString());
}

// v2.12: powrot do wlasnego (samopodpisanego) certyfikatu urzadzenia
void handleTlsReset_POST(HttpConn &client) {
  IPAddress ip = Ethernet.localIP();
  String c, k;
  if (!tlsGenerateCert(ip, c, k)) { sendSimplePanelMessage(client, "Błąd", "Nie udało się wygenerować certyfikatu."); return; }
  tlsStoreInstalled(c, k, ip, "own");
  addLog("[TLS] Przywrócono własny certyfikat urządzenia – z " + client.remoteIP().toString());
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /changeNet");
  client.println("Connection: close");
  client.println();
}

// v2.06: zapytania wysylane przez skrypty stron (AJAX), a nie przez przegladarke
static bool prIsAjaxRequest(const String &requestLine) {
  return requestLine.startsWith("GET /api/") || requestLine.startsWith("POST /api/") ||
         requestLine.startsWith("GET /diagnostics_data");
}

void handleHttpRequest(HttpConn &client) {
  client.setTimeout(2000);  // 2 s na fragment
  g_httpBodyReady = false;
  g_httpBody = "";

  // R6: linia zadania z limitem dlugosci i czasu
  String requestLine;
  if (!readRequestLine(client, requestLine)) {
    if (requestLine.length() >= HTTP_MAX_REQUEST_LINE) {
      sendHttpErrorResponse(client, "414 URI Too Long", "Request line too long");
    }
    return;  // timeout / rozlaczenie: po prostu zamykamy polaczenie
  }
  if (prOtaGuardState() == PR_OTA_TRIAL) {  // v2.10/2.11: ktos dotarl do urzadzenia przez siec
    String rq = requestLine.substring(0, 60);
    int q = rq.indexOf('?'); if (q > 0) rq = rq.substring(0, q);   // bez parametrow
    int sp = rq.indexOf(' ', rq.indexOf(' ') + 1); if (sp > 0) rq = rq.substring(0, sp);  // bez "HTTP/1.1"
    prOtaGuardProof(rq + " z " + client.remoteIP().toString() + (client.isSecure() ? " (HTTPS)" : " (HTTP)"));
  }

  String headers = readHttpHeaders(client);
  if (headers.length() > HTTP_MAX_HEADERS) {  // twardy limit nagłówków
    sendHttpErrorResponse(client, "431 Request Header Fields Too Large", "Headers too large");
    return;
  }

#if PR_HTTP_REDIRECT
  // H3: po HTTP tylko przekierowanie (i certyfikat). Przed odczytem tresci POST
  // i przed sprawdzeniem sesji - nic poufnego nie jest przetwarzane po HTTP.
  if (!client.isSecure() && g_tlsReady && !requestLine.startsWith("GET /device.crt")) {
    sendHttpsRedirect(client, requestLine);
    return;
  }
#endif

  // R6: tresc POST czytana centralnie, z limitem rozmiaru i czasu.
  // OTA (/updateFirmware) czyta strumien samodzielnie.
  if (requestLine.startsWith("POST ") && !requestLine.startsWith("POST /updateFirmware")) {
    int cl = getContentLength(headers);
    if (cl < 0 || cl > HTTP_MAX_BODY) {
      sendHttpErrorResponse(client, "413 Payload Too Large", "Request body too large");
      return;
    }
    if (!readHttpBodyStrict(client, cl, g_httpBody)) {
      sendHttpErrorResponse(client, "408 Request Timeout", "Incomplete request body");
      return;
    }
    g_httpBodyReady = true;
  }
  if (requestLine.startsWith("POST ") && !prSameOriginOk(headers)) {  // v2.56
    addLog("[WARN] Odrzucono POST z obcej strony (Origin/Referer) z " + client.remoteIP().toString());
    sendHttpErrorResponse(client, "403 Forbidden", "Cross-site request blocked");
    return;
  }


  // H2: certyfikat urzadzenia - publiczny (bez logowania), do instalacji w Windows
  if (requestLine.startsWith("GET /device.crt")) {
    if (!g_tlsReady) { sendNotFound(client); return; }
    client.println("HTTP/1.1 200 OK");
    client.println("Content-Type: application/x-x509-ca-cert");
    client.println("Content-Disposition: attachment; filename=\"powerreset-device.crt\"");
    client.println("Connection: close");
    client.println();
    client.print(g_tlsCertPem);
    return;
  }

  if (requestLine.startsWith("GET /login")) {
    sendLoginPage(client, "");
    return;
  }
  if (requestLine.startsWith("POST /login")) {
    int cl = getContentLength(headers);
    String body = readHttpBody(client, cl);
    handleLogin_POST(client, body);
    return;
  }
  if (requestLine.startsWith("GET /logout")) {
    handleLogout(client, headers);
    return;
  }

  // Serial.println("=============== DEBUG SESJI ===============");
  // Serial.println("Nagłówki HTTP przy wejściu na stronę główną:");
  // Serial.println(headers);

  // String sid = getSessionIdFromCookie(headers);
  // Serial.print("SESSIONID z cookie: "); Serial.println(sid);
  // Serial.print("Czy SESSIONID jest w sessionMap: "); Serial.println(sessionMap.count(sid));

  // Serial.print("Ile sesji w sessionMap: "); Serial.println(sessionMap.size());
  // for (auto it = sessionMap.begin(); it != sessionMap.end(); ++it) {
  //     Serial.print("sessionMap: "); Serial.println(it->first);
  // }
  // Serial.println("===========================================");




  // 2. SPRAWDZENIE SESJI (ciasteczko 'session')
  // v2.55: odswiezanie w tle (AJAX GET) nie przedluza sesji - 30 min bez klikania wylogowuje
  // nawet przy otwartej karcie; klikniecie, zmiana strony czy zapis przedluza.
  bool prBgPoll = requestLine.startsWith("GET /api/") || requestLine.startsWith("GET /diagnostics_data");
  String loggedUser = checkSession(headers, !prBgPoll);
  if (loggedUser == "" && prIsAjaxRequest(requestLine)) {
    // v2.06: zapytania AJAX dostaja 401 zamiast przekierowania na /login - strona
    // pokazuje pasek "Sesja wygasla" zamiast po cichu wyswietlac stare dane.
    client.println("HTTP/1.1 401 Unauthorized");
    client.println("Content-Type: application/json");
    client.println("Cache-Control: no-store");
    client.println("Connection: close");
    client.println();
    client.println("{\"error\":\"session\"}");
    return;
  }
  if (loggedUser == "") {
    client.println("HTTP/1.1 302 Found");
    client.println("Location: /login");
    client.println("Connection: close");
    client.println();
    return;

    //     Serial.println("[checkSession] --- wejście ---");
    // Serial.println(headers);
    // String sid = getSessionIdFromCookie(headers);
    // Serial.print("[checkSession] SID: "); Serial.println(sid);
    // if (sid.length() && sessionMap.count(sid)) {
    //     Serial.println("[checkSession] SESJA ZNALEZIONA!");
    // } else {
    //     Serial.println("[checkSession] SESJA NIEZNANA!");
    // }
  }

  // ==============================
  // Obsługa GET
  // ==============================

  if (requestLine.startsWith("GET")) {

    // --- API do statystyk dla AJAX ---
    if (requestLine.indexOf("GET /api/stats") == 0) {
      sendStatsApiJson(client);
      return;
    }
    // --- API do logów ---

    else if (requestLine.indexOf("GET /api/log_size") != -1) {
      handleApiLogFileSize(client);
      return;
    }


    if (requestLine.indexOf("GET /api/logs") == 0) {
      client.println("HTTP/1.1 200 OK");
      client.println("Content-Type: text/plain; charset=UTF-8");
      client.println("X-Content-Type-Options: nosniff");  // v2.05
      client.println("Connection: close");
      client.println();
      File file = SPIFFS.open("/log.txt", FILE_READ);
      if (file) {
        streamFileToClient(client, file);
        file.close();
      }
      return;
    }

    // --- Strona kopii logów ---
    if (requestLine.indexOf("GET /logBackups") >= 0) {
      sendLogBackupsPage_GET(client);
      return;
    }

    // --- Pobieranie backupu ---
    if (requestLine.indexOf("GET /downloadLogBackup") >= 0) {
      String fileParam = getParamValue(requestLine, "file");
      handleDownloadLogBackup_GET(client, fileParam);
      return;
    }

    // --- Podgląd pojedynczego backupu ---
    if (requestLine.indexOf("GET /viewLogBackup") >= 0) {
      String fileParam = getParamValue(requestLine, "file");
      sendLogBackupViewPage(client, fileParam);
      return;
    }

    // --- Pobieranie głównego logu ---
    if (requestLine.indexOf("GET /downloadLog") >= 0) {
      handleDownloadLogFile(client, "/log.txt");
      return;
    }

    // --- Panel logów klasyczny ---
    if (requestLine.indexOf("GET /logs") >= 0) {
      sendLogPage_GET(client);
      return;
    }

    if (requestLine.indexOf("GET /diagnostics_data") == 0) {
      sendDiagnosticsData(client);
      return;
    }
    if (requestLine.indexOf("GET /diagnostics") == 0) {
      sendPanelDiagnostyczny(client);
      return;
    }
    if (requestLine.indexOf("GET /diagnostyka") == 0) {  // v2.15: bez /serialData i /ping
      sendDiagnosticPage(client);
      return;
    }
    if (requestLine.indexOf("GET /about") == 0) {
      sendAboutPage(client);
      return;
    }
    if (requestLine.indexOf("GET /stats") == 0) {
      sendStatsPage(client);
      return;
    }

    // Watchdog page
    if (requestLine.indexOf("GET /watchdog") == 0) {
      sendWatchdogPage_GET(client);
      return;
    }

    if (requestLine.startsWith("GET /logout")) {
      handleLogout(client);
      return;
    }
    if (requestLine.indexOf("GET /syslog") == 0) {   // v2.62: serwer logow
      sendSyslogPage_GET(client);
      return;
    }
    if (requestLine.indexOf("GET /activeSessions") == 0) {
      sendActiveSessionsPage(client);
      return;
    }
    if (requestLine.indexOf("GET /api/attention") == 0) {   // v2.50: pasek "Wymaga uwagi"
      sendApiAttention(client);
      return;
    }
    if (requestLine.indexOf("GET /api/mainStatus") == 0) {
      sendApiMainStatus(client);
      return;
    }
    if (requestLine.indexOf("GET /api/mdstats") == 0) {   // v2.46
      sendApiMdStats(client);
      return;
    }
    if (requestLine.indexOf("GET /api/modbus") == 0) {   // v2.24: stan MD20002 (odswiezanie strony)
      sendApiModbus(client);
      return;
    }
    if (requestLine.indexOf("GET /modbus/times") == 0) {  // v2.39: czasy i limity kanalow MD20002
      sendModbusTimesPage_GET(client);
      return;
    }
    if (requestLine.indexOf("GET /modbus/settings") == 0) {  // v2.37: ustawienia Modbus
      sendModbusSettingsPage_GET(client);
      return;
    }
    if (requestLine.indexOf("GET /modbus/edit") == 0) {  // v2.24: nazwa, opis, czasy kanalu
      sendModbusEditPage_GET(client, requestLine);
      return;
    }
    if (requestLine.indexOf("GET /api/ping") == 0) {     // v2.26: stan nadzoru ping
      sendApiPing(client);
      return;
    }
    if (requestLine.indexOf("GET /ping/edit") == 0) {    // v2.26: edycja pozycji
      sendPingEditPage_GET(client, requestLine);
      return;
    }
    // --- Klasyczne GET ---
    handleGetRequest(client, requestLine, headers);
    return;
  }

  // ==============================
  // Obsługa POST (AJAX + klasyczne)
  // ==============================

  if (requestLine.startsWith("POST")) {
    // --- Zarządzanie aktywnymi sesjami (wymaga poprawnej sesji WWW) ---
    if (requestLine.indexOf("POST /logoutSession") == 0) {
      int contentLength = getContentLength(headers);
      String body = readHttpBody(client, contentLength);
      handleLogoutSession_POST(client, body);
      return;
    }

    // --- R5: operacje zmieniające stan używają wyłącznie POST ---
    if (requestLine.indexOf("POST /toggle_confirm?pair=") == 0) {
      int pairIdx = getParamValue(requestLine, "pair").toInt();
      if (pairIdx >= 0 && pairIdx < 2 && !prChannelActive(pairIdx * 2)) {  // v2.14
        prSendInactiveRelay(client);
      } else if (pairIdx >= 0 && pairIdx < 2) {
        toggleRelay(pairIdx * 2, client.remoteIP().toString());
        toggleRelay(pairIdx * 2 + 1, client.remoteIP().toString());
        client.println("HTTP/1.1 303 See Other");
        client.println("Location: /");
        client.println("Connection: close");
        client.println();
      } else {
        sendNotFound(client);
      }
      return;
    }

    if (requestLine.indexOf("POST /toggle_confirm?relay=") == 0) {
      handleToggleRelayConfirm_POST(client, requestLine);
      return;
    }

    if (requestLine.indexOf("POST /togglePairLinked") == 0) {
      int pairIdx = getParamValue(requestLine, "pair").toInt();
      if (pairIdx >= 0 && pairIdx < 2) {
        relayPairLinked[pairIdx] = !relayPairLinked[pairIdx];
        prSavePairLinked();  // v2.14: pamietane po restarcie
        addLog("[INFO] Para " + String(pairIdx * 2 + 1) + "/" + String(pairIdx * 2 + 2) + ": połączone sterowanie " +
               (relayPairLinked[pairIdx] ? "włączone" : "wyłączone") + " – " + client.remoteIP().toString());
        client.println("HTTP/1.1 303 See Other");
        client.println("Location: /");
        client.println("Connection: close");
        client.println();
      } else {
        sendNotFound(client);
      }
      return;
    }

    if (requestLine.indexOf("POST /toggleAuto") == 0) {
      handleToggleAutoReset_POST(client);
      return;
    }

    if (requestLine.indexOf("POST /toggleInput") == 0) {
      handleToggleInput_POST(client, requestLine);
      return;
    }

    if (requestLine.indexOf("POST /resetAttempts") == 0) {
      handleResetAttempts_POST(client);
      return;
    }

    if (requestLine.indexOf("POST /reset_confirm") == 0) {
      handleResetESPConfirm_POST(client);
      return;
    }



    // --- API: tryb przekaźników ---
    if (requestLine.indexOf("POST /api/setRelayMode") == 0) {
      int contentLength = getContentLength(headers);
      String body = readHttpBody(client, contentLength);
      String mode = getParamValue(body, "mode");

      if (mode == "4x1") {
        relayMode = 0;
        saveRelayMode(0);
      } else if (mode == "2x2") {
        relayMode = 1;
        saveRelayMode(1);
      }
      prApplyActiveRelays("zmiana trybu");  // v2.14

      client.println("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nOK");
      return;
    }

    // --- API: AutoReset ---
    if (requestLine.indexOf("POST /api/AutoReset") == 0) {
      int contentLength = getContentLength(headers);
      String body = readHttpBody(client, contentLength);
      String en = getParamValue(body, "enabled");
      autoResetEnabled = (en == "1");
      saveSystemSettings();

      client.println("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nOK");
      return;
    }

    // --- API: monitorowanie wejść ---
    if (requestLine.indexOf("POST /api/setInputMonitoring") == 0) {
      int contentLength = getContentLength(headers);
      String body = readHttpBody(client, contentLength);
      int inputIdx = getParamValue(body, "input").toInt();
      String en = getParamValue(body, "enabled");

      if (inputIdx >= 0 && inputIdx < 4) {
        inputMonitoringEnabled[inputIdx] = (en == "1");
        saveSystemSettings();
        client.println("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nOK");
      } else {
        client.println("HTTP/1.1 400 Bad Request\r\nContent-Type: text/plain\r\nConnection: close\r\n\r\nERR");
      }
      return;
    }

    // --- Zerowanie statystyk AJAX ---
    if (requestLine.indexOf("POST /resetMdStats") == 0) {   // v2.46
      handleMdStatsReset_POST(client);
      return;
    }
    if (requestLine.indexOf("POST /resetStats") >= 0) {
      handleResetStats_POST(client);
      return;
    }
    if (requestLine.indexOf("POST /resetSettings") >= 0) {
      handleResetSettings_POST(client);
      return;
    }
    // --- Zerowanie liczby restartów AJAX ---
    if (requestLine.indexOf("POST /resetRestarts") >= 0) {
      deviceRestarts = 0;
      preferences.begin("stats", false);
      preferences.putUInt("restarts", 0);
      preferences.end();
      addLog("[INFO] Wyzerowano licznik restartów – " + client.remoteIP().toString());  // v2.15
      client.println("HTTP/1.1 200 OK");
      client.println("Content-Type: text/plain");
      client.println("Connection: close");
      client.println();
      client.println("OK");
      return;
    }
    if (requestLine.indexOf("POST /deleteSpiffsFile") != -1) {
      String requestBody = g_httpBody;  // R6: tresc juz odczytana centralnie
      handleDeleteSpiffsFile(client, requestBody);
      return;
    }
    //Zmiana trybu przekaźników ---
    if (requestLine.indexOf("POST /setRelayMode") >= 0) {
      int contentLength = parseContentLength(headers);
      String body = readHttpBody(client, contentLength);
      handleSetRelayMode_POST(client, body);
      return;
    }
    // --- Aktualizacja firmware ---
    if (requestLine.indexOf("POST /updateFirmware") >= 0) {
      int contentLength = parseContentLength(headers);
      handleUpdateFirmware_POST(client, headers, contentLength);
      return;
    }
    // --- v2.04: kopia ustawien w SPIFFS / przywracanie ---
    if (requestLine.indexOf("POST /configBackup") == 0) {
      bool ok = prConfigBackup("recznie z panelu, ip=" + client.remoteIP().toString());
      if (!ok) { sendSimplePanelMessage(client, "Błąd", "Nie udało się zapisać kopii ustawień."); return; }
      client.println("HTTP/1.1 303 See Other");
      client.println("Location: /updateFirmware");   // v2.48
      client.println("Connection: close");
      client.println();
      return;
    }
    if (requestLine.indexOf("POST /configRestore") == 0) {
      handleConfigRestore_POST(client);
      return;
    }
    // --- v2.12: certyfikat HTTPS z narzedzia PowerReset-Certyfikaty.ps1 / powrot do wlasnego ---
    if (requestLine.indexOf("POST /tlsInstall") == 0) {
      handleTlsInstall_POST(client);
      return;
    }
    if (requestLine.indexOf("POST /tlsReset") == 0) {
      handleTlsReset_POST(client);
      return;
    }
    // --- v2.13: wstepne sprawdzenie hasla przed wyslaniem pliku firmware ---
    if (requestLine.indexOf("POST /api/otaCheck") == 0) {
      handleOtaCheck_POST(client, headers);
      return;
    }
    // --- v2.01: czas z przegladarki (tylko po zalogowaniu, tylko POST) ---
    if (requestLine.indexOf("POST /api/time") == 0) {
      handleApiTime_POST(client);
      return;
    }
    // --- Zmiana etykiety wejścia przez AJAX ---
    if (requestLine.indexOf("POST /api/label") == 0) {
      int inputNum = getIntParam(requestLine, "input");
      int contentLength = parseContentLength(headers);
      String body = readHttpBody(client, contentLength);
      String value = getBodyParam(body, "value");
      if (inputNum >= 0 && inputNum < 4 && value.length() > 0) {
        inputLabels[inputNum] = prCleanText(value);  // v2.05
        // Zapisz do pliku lub preferencji jeśli chcesz trwałości!
        saveInputLabels();
        client.print("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=UTF-8\r\nConnection: close\r\n\r\n");
        client.print(inputLabels[inputNum]);  // v2.15: strona pokazuje to, co naprawde zapisano
      } else {
        client.println("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\nERR");
      }
      return;
    }

    // --- Zmiana opisu przekaźnika przez AJAX ---
    if (requestLine.indexOf("POST /api/desc") == 0) {
      int relayNum = getIntParam(requestLine, "relay");
      int contentLength = parseContentLength(headers);
      String body = readHttpBody(client, contentLength);
      String value = getBodyParam(body, "value");
      if (relayNum >= 0 && relayNum < 4 && value.length() > 0) {
        linkDescriptions[relayNum] = prCleanText(value);  // v2.05
        saveRelayDescriptions();
        client.print("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=UTF-8\r\nConnection: close\r\n\r\n");
        client.print(linkDescriptions[relayNum]);  // v2.15
      } else {
        client.println("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\nERR");
      }
      return;
    }
    if (requestLine.indexOf("POST /api/place") == 0) {
      int contentLength = parseContentLength(headers);
      String body = readHttpBody(client, contentLength);
      String value = getBodyParam(body, "value");
      if (value.length() > 0) {
        placeStr = prCleanText(value);  // v2.05
        preferences.begin("info", false);  // v2.15: tam, skad czyta start (wczesniej "settings"/placeStr - ginelo po restarcie)
        preferences.putString("place", placeStr);
        preferences.end();
        addLog("[INFO] Zmieniono nazwę miejsca: " + placeStr);
        client.print("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=UTF-8\r\nConnection: close\r\n\r\n");
        client.print(placeStr);  // v2.15
      } else {
        client.println("HTTP/1.1 400 Bad Request\r\nConnection: close\r\n\r\nERR");
      }
      return;
    }

    // --- Zapisywanie ustawień czasu ---
    // --- Logi ---
    if (requestLine.indexOf("POST /confirmLogs") >= 0) {
      handleConfirmLogs_POST(client);
      return;
    }
    if (requestLine.indexOf("POST /clearLogs") >= 0) {
      handleClearLogs_POST(client);
      return;
    }
    if (requestLine.indexOf("POST /deleteLogBackup") >= 0) {
      int contentLength = parseContentLength(headers);
      String body = readHttpBody(client, contentLength);
      handleDeleteLogBackup_POST(client, body);
      return;
    }
    if (requestLine.indexOf("POST /renameLogBackup") >= 0) {
      int contentLength = parseContentLength(headers);
      String body = readHttpBody(client, contentLength);
      handleRenameLogBackup_POST(client, body);
      return;
    }

    // --- Watchdog test endpoint ---
    if (requestLine.indexOf("POST /watchdog") == 0) {
      int contentLength = parseContentLength(headers);
      String body = readHttpBody(client, contentLength);
      if (body.indexOf("resetWDT=1") >= 0) {
        if (!hwWatchdogActive) {
          sendHttpErrorResponse(client, "503 Service Unavailable", "Watchdog nieaktywny - test przerwany");
          return;
        }
        addLog("[WARN] Test watchdoga uruchomiony z panelu WWW");
        client.println("HTTP/1.1 200 OK");
        client.println("Content-Type: text/html; charset=UTF-8");
        client.println("Connection: close");
        client.println();
        client.println("Test watchdoga: urządzenie zrestartuje się w ciągu ok. " + String(WDT_TIMEOUT / 1000) + " s.");
        client.flush();
        client.stop();
        // Celowo bez karmienia: watchdog musi zresetowac ESP.
        while (1) {
          delay(1000);
        }
      }
    }
    // --- Klasyczne POST ---
    int contentLength = parseContentLength(headers);
    String body = readHttpBody(client, contentLength);
    handlePostRequest(client, requestLine, body, headers);
    return;
  }

  // ==============================
  // Nieobsługiwane żądanie
  // ==============================

  sendNotFound(client);
}



int getContentLength(const String &headers) {
  int contentLength = 0;
  int start = headers.indexOf("Content-Length:");
  if (start != -1) {
    start += 15;  // Długość "Content-Length:"
    int end = headers.indexOf("\r\n", start);
    String lengthStr = headers.substring(start, end);
    lengthStr.trim();
    contentLength = lengthStr.toInt();
  }
  return contentLength;
}

void handleConfirmLogs_POST(HttpConn &client) {
  unreadLogs = false;        // Oznacz logi jako przeczytane
  errorLogsPresent = false;  // Resetuj flagę błędów

  addLog("[INFO] Użytkownik potwierdził przeczytanie logów.");
  // Przekieruj na stronę główną zamiast do /logs
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /");  // Przekierowanie do strony głównej
  client.println();
}


void handleClearLogs_POST(HttpConn &client) {
  // R7: kopia przez rename (bez podwajania miejsca), potem pusty log.txt.
  // Wczesniej przy wylaczonych logach handler wychodzil bez odpowiedzi HTTP.
  String backupName = enableLogFiles ? createLogsBackup() : String("");
  File file = SPIFFS.open("/log.txt", FILE_WRITE);
  if (file) {
    file.print("");
    file.close();
  }

  // Reset RAM-owych logów
  for (int i = 0; i < MAX_LOGS; i++) logHistory[i] = "";
  logIndex = 0;
  unreadLogs = false;
  errorLogsPresent = false;

  // Informacja do logu i na Serial
  if (backupName != "") {
    String infoMsg = "[INFO] Logi wyczyszczone, kopia: " + backupName;
    addLog(infoMsg);
    Serial.println(infoMsg);
  } else {
    String warnMsg = "[WARN] Logi wyczyszczone, ale kopia NIE powstała!";
    addLog(warnMsg);
    Serial.println(warnMsg);
  }

  // Wyświetl listę plików w SPIFFS na Serial (kontrola debugowania)
  listFilesInSPIFFS();

  // Przekieruj na /logs
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /logs");
  client.println();
}






void handlePostRequest(HttpConn &client, const String &requestLine, const String &body, const String &headers) {
  // v2.21: opcjonalny MD20002 - oddzielony od starych 4 przekaznikow PowerReset.
  if (requestLine.indexOf("POST /syslog/test") == 0) { handleSyslogTest_POST(client); return; }   // v2.62
  if (requestLine.indexOf("POST /syslog") == 0) { handleSyslog_POST(client, body); return; }       // v2.62
  if (requestLine.indexOf("POST /modbus/times/reset") >= 0) { handleModbusTimesReset_POST(client); return; }   // v2.39
  if (requestLine.indexOf("POST /modbus/times") >= 0) { handleModbusTimes_POST(client, body); return; }          // v2.39
  if (requestLine.indexOf("POST /modbus/settings") >= 0) { handleModbusSettings_POST(client, body); return; }
  if (requestLine.indexOf("POST /modbus/scan") >= 0) { handleModbusScan_POST(client, body); return; }       // v2.30
  if (requestLine.indexOf("POST /modbus/ch") >= 0) { handleModbusChannel_POST(client, body); return; }    // v2.24
  if (requestLine.indexOf("POST /modbus/edit") >= 0) { handleModbusEdit_POST(client, body); return; }  // v2.24
  if (requestLine.indexOf("POST /ping/settings") == 0) { handlePingSettings_POST(client, body); return; }  // v2.26
  if (requestLine.indexOf("POST /ping/edit") == 0) { handlePingEdit_POST(client, body); return; }          // v2.26
  if (requestLine.indexOf("POST /ping/net") == 0) { handlePingNet_POST(client, body); return; }            // v2.27: watchdog sieci
  if (requestLine.indexOf("POST /ping/act") == 0) { handlePingAction_POST(client, body); return; }         // v2.26
  if (debug) {
    Serial.println(F("Odebrano żądanie POST:"));
    Serial.println("Request Line: " + requestLine);
    Serial.println("Headers: " + headers);
    Serial.println("Body: " + body);
  }

  if (requestLine.indexOf("POST /saveSettings") >= 0) {
    handleSaveSettings_POST(client, body);
    return;
  } else if (requestLine.indexOf("POST /changeAuth") >= 0) {
    handleChangeAuthPage_POST(client, body);
    return;
  } else if (requestLine.indexOf("POST /changeNet") >= 0) {
    handleChangeNetPage_POST(client, body);
    return;
  } else if (requestLine.indexOf("POST /changePlace") >= 0) {
    handleChangePlacePage_POST(client, body);
    return;
  } else if (requestLine.indexOf("POST /changeLink") >= 0) {
    handleChangeLink_POST(client, requestLine, body);
    return;
  } else if (requestLine.indexOf("POST /changeAllLinks") >= 0) {
    handleChangeAllLinksPage_POST(client, body);
    return;
  } else if (requestLine.indexOf("POST /updateFirmware") >= 0) {
    int contentLength = parseContentLength(headers);
    handleUpdateFirmware_POST(client, headers, contentLength);
    return;
  } else if (requestLine.indexOf("POST /changeInput") >= 0) {
    handleChangeInputPage_POST(client, requestLine, body);
    return;
  } else if (requestLine.indexOf("POST /clearLogs") >= 0) {
    handleClearLogs_POST(client);
    return;
  } else if (requestLine.indexOf("POST /syncTime") >= 0) {
    handleSyncTime_POST(client);
    return;
  } else if (requestLine.indexOf("POST /czas/sync") == 0) {  // v2.13
    handleCzasSync_POST(client);
    return;
  } else if (requestLine.indexOf("POST /czas") == 0) {  // v2.13
    handleCzas_POST(client, body);
    return;
  }

  // Jeśli nie obsłużono powyżej:
  sendNotFound(client);
  return;
}






void sendHttpError(HttpConn &client, const String &status, const String &message) {
  client.println("HTTP/1.1 " + status);
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Connection: close");
  client.println();
  client.println("<!DOCTYPE html>");
  client.print("<!DOCTYPE html><html lang='pl'><head><title>Błąd</title>"); prBareHead(client); client.println("</head><body>");
  client.println("<h2>Błąd: " + status + "</h2>");
  client.println("<p>" + message + "</p>");
  client.println("<p><a href='/'>Powrót do strony głównej</a></p>");
  client.println("</body></html>");
}


void handleChangeAuthPage_POST(HttpConn &client, const String &body) {
  // v2.03: wszystkie pola dekodowane w calosci (wczesniej tylko "+" i "%40" -
  // dlatego haslo moglo miec tylko litery i cyfry), wymagane obecne haslo.
  auto getParam = [&](const String &name) -> String {
    int start = body.indexOf(name + "=");
    if (start < 0) return "";
    int end = body.indexOf('&', start);
    if (end < 0) end = body.length();
    return urlDecode(body.substring(start + name.length() + 1, end));
  };

  String oldPart = getParam("oldPass");
  String userPart = getParam("newUser");
  String passPart = getParam("newPass");
  String confirmPart = getParam("confirmPass");
  userPart.trim();
  IPAddress rip = client.remoteIP();

  if (oldPart == "" || userPart == "" || passPart == "" || confirmPart == "") {
    sendSimplePanelMessage(client, "Błąd", "Brak parametrów w formularzu.");
    return;
  }
  uint32_t locked = prLoginLockedSecs(rip);
  if (locked) {
    sendSimplePanelMessage(client, "Błąd", "Zbyt wiele błędnych haseł. Spróbuj ponownie za " + String((locked + 59) / 60) + " min.");
    return;
  }
  if (!prAuthCheck(prAuthUser(), oldPart)) {
    prLoginFailed(rip);  // zgadywanie obecnego hasla liczy sie jak nieudane logowanie
    addLog("[WARN] Zmiana hasla odrzucona - bledne obecne haslo, ip=" + rip.toString());
    sendSimplePanelMessage(client, "Błąd", "Obecne hasło jest nieprawidłowe.");
    return;
  }
  if (passPart != confirmPart) {
    sendSimplePanelMessage(client, "Błąd", "Hasła nie są zgodne!");
    return;
  }
  if (!isPasswordStrong(passPart)) {
    sendSimplePanelMessage(client, "Błąd", "Hasło musi mieć " + String(PR_PW_MIN_LEN) + "–64 znaki.");
    return;
  }
  if (userPart.length() < 3 || userPart.length() > 24 || prSafeUserName(userPart) != userPart) {
    sendSimplePanelMessage(client, "Błąd", "Login: 3–24 znaki, tylko litery, cyfry oraz . _ -");
    return;
  }

  if (!prAuthSet(userPart, passPart)) {
    sendSimplePanelMessage(client, "Błąd", "Nie udało się zapisać hasła.");
    return;
  }
  httpUser = userPart;
  addLog("[SYSTEM] Zmieniono login/hasło panelu (user=" + userPart + ", ip=" + rip.toString() + ")");

  // Wszystkie sesje wygasaja - logowanie od nowa nowym haslem.
  sessionMap.clear();
  client.println("HTTP/1.1 303 See Other");
  client.println("Set-Cookie: SESSIONID=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
  client.println("Location: /login");
  client.println("Connection: close");
  client.println();
}




void handleChangeNetPage_POST(HttpConn &client, const String &body) {
  auto getParam = [&](const String &name) {
    int start = body.indexOf(name + "=");
    if (start < 0) return String("");
    int end = body.indexOf("&", start);
    if (end < 0) end = body.length();
    return body.substring(start + name.length() + 1, end);
  };

  String newIp = getParam("ip");
  String newGateway = getParam("gateway");
  String newSubnet = getParam("subnet");
  String newDns = getParam("dns");
  String newMac = urlDecode(getParam("mac"));  // v2.00: ":" przychodzi jako %3A
  newMac.trim();
  newMac.toUpperCase();
  newMac.replace("-", ":");

  if (newIp == "" || newGateway == "" || newSubnet == "" || newDns == "") {
    sendSimplePanelMessage(client, "Błąd", "Brak wszystkich parametrów (ip, gateway, subnet, dns).");
    return;
  }

  // v2.04: scisle sprawdzenie adresow (format, maska ciagla, IP w podsieci, brama w podsieci)
  String netErr = prValidateNet(newIp, newSubnet, newGateway, newDns);
  if (netErr.length()) {
    sendSimplePanelMessage(client, "Błąd", netErr);
    return;
  }
  IPAddress t_ip, t_gw, t_sn, t_dn;
  prParseIPv4(newIp, t_ip);
  prParseIPv4(newGateway, t_gw);
  prParseIPv4(newSubnet, t_sn);
  prParseIPv4(newDns, t_dn);
  newIp = t_ip.toString();  // zapis w postaci kanonicznej (bez spacji / zer wiodacych)
  newGateway = t_gw.toString();
  newSubnet = t_sn.toString();
  newDns = t_dn.toString();
  prConfigBackup("przed zmiana ustawien sieci, ip=" + client.remoteIP().toString());

  // v2.07: MAC - puste = domyslny PR_LEGACY_MAC, inaczej XX:XX:XX:XX:XX:XX, unicast, nie 00/FF.
  if (newMac.length()) {
    uint8_t m[6];
    if (!prParseMac(newMac, m)) {
      sendSimplePanelMessage(client, "Błąd", "Nieprawidłowy format adresu MAC. Wpisz np. 02:50:57:01:01:76 albo zostaw puste (MAC domyślny " PR_LEGACY_MAC ").");
      return;
    }
    if (!prMacIsValid(m)) {
      sendSimplePanelMessage(client, "Błąd", "Ten adres MAC nie może być użyty (adres grupowy albo same 00/FF). Pierwszy bajt musi być parzysty, np. 02.");
      return;
    }
  }

  preferences.begin("net", false);
  preferences.putString("ip_str", newIp);
  preferences.putString("gw_str", newGateway);
  preferences.putString("subnet_str", newSubnet);
  preferences.putString("dns_str", newDns);
  if (newMac.length()) preferences.putString("mac_str", newMac);
  else preferences.remove("mac_str");  // v2.07: powrot do MAC domyslnego PR_LEGACY_MAC
  preferences.end();
  if (newMac != g_macStr) {
    addLog("[SYSTEM] Zmiana adresu MAC: " + String(g_macStr.length() ? g_macStr : "domyślny " PR_LEGACY_MAC) + " -> " + String(newMac.length() ? newMac : "domyślny " PR_LEGACY_MAC) + " (po restarcie)");
  }

  ipStr = newIp;
  gatewayStr = newGateway;
  subnetStr = newSubnet;
  dnsStr = newDns;

  ip = t_ip;
  gateway = t_gw;
  subnet = t_sn;
  dns = t_dn;

  // Ethernet.begin(mac, ip, dns, gateway, subnet);

  // Odpowiedź do klienta:
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /");
  client.println("Connection: close");
  client.println();

  delay(300);  // Czas na wysłanie odpowiedzi
  ESP.restart();
}

// v2.04: POST /configRestore  pass=<obecne haslo>
void handleConfigRestore_POST(HttpConn &client) {
  IPAddress rip = client.remoteIP();
  uint32_t locked = prLoginLockedSecs(rip);
  if (locked) {
    sendSimplePanelMessage(client, "Błąd", "Zbyt wiele błędnych haseł. Spróbuj ponownie za " + String((locked + 59) / 60) + " min.");
    return;
  }
  String pass = urlDecode(getBodyParam(g_httpBody, "pass"));
  if (!prAuthCheck(prAuthUser(), pass)) {
    prLoginFailed(rip);
    addLog("[WARN] Przywracanie ustawien odrzucone - bledne haslo, ip=" + rip.toString());
    sendSimplePanelMessage(client, "Błąd", "Nieprawidłowe hasło.");
    return;
  }
  String err;
  int n = prConfigRestore(err);
  if (n <= 0) {
    sendSimplePanelMessage(client, "Błąd", "Nie przywrócono ustawień. " + err);
    return;
  }
  Preferences p;
  p.begin("net", true);
  String newIp = p.getString("ip_str", ipStr);
  p.end();
  sendSimplePanelMessage(client, "Przywrócono ustawienia",
                         "Przywrócono " + String(n) + " ustawień" + (err.length() ? " (" + err + ")" : String("")) +
                         ". Urządzenie uruchomi się ponownie. Panel: <b>https://" + newIp + "/</b>");
  client.flush();
  delay(800);
  ESP.restart();
}

// Funkcja panelowego komunikatu — **wrzuć ją raz do helpersów!**
void sendSimplePanelMessage(HttpConn &client, const String &title, const String &msg) {
  sendCommonHtmlHeader(client, title);
  sendMainContainerBegin(client, title);
  bool isErr = title.startsWith("Błąd");
  client.print("<div style='padding:32px; text-align:center; font-size:1.15em; color:");
  client.print(isErr ? "#fca5a5" : "#86efac");
  client.println(";'>");
  client.println(msg);
  client.println("<p style='margin-top:18px;'><a href='javascript:history.back()'>Powrót</a></p>");
  client.println("</div>");
  client.println("</div>");
  sendCommonHtmlFooter(client);
}



void handleChangePlacePage_POST(HttpConn &client, const String &body) {
  int idx = body.indexOf("newPlace=");
  if (idx < 0) {
    sendSimplePanelMessage(client, "Błąd", "Brak parametru <b>newPlace</b> w formularzu.");
    return;
  }

  String val = body.substring(idx + 9);
  int amp = val.indexOf('&');
  if (amp >= 0) val = val.substring(0, amp);

  // Najpierw dekodujemy z %xx
  val = urlDecode(val);

  // Zapis do Preferences
  preferences.begin("info", false);
  preferences.putString("place", prCleanText(val));  // v2.15: zapis po oczyszczeniu
  preferences.end();

  placeStr = prCleanText(val);  // v2.05
  addLog("[INFO] Miejsce zmienione na: " + val);

  // Przekierowanie do strony głównej (żadnego HTML niżej!)
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /");
  client.println("Connection: close");
  client.println();

  Serial.println("Zapisano placeStr = " + placeStr);
}







void sendCombinedSettingsPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Opisy i nazwy");  // v2.19
  // Zmniejszamy szerokość kontenera centralnego!
  sendMainContainerBegin(client, "Opisy i nazwy");

  // Sekcja zmiany lokalizacji
  client.println("<div class='panel' style='margin-bottom:16px; background:#13171d; border:1px solid #222b36; border-radius:12px; padding:18px 20px; max-width:520px;'>");
  client.println("<h3 style='margin-top:0; color:#f3f4f6; font-size:1.12em;'>Zmiana nazwy miejsca</h3>");
  client.println("<form method='POST' action='/changePlace'>");
  client.println("<div style='margin-bottom:13px;'>");
  client.println("<label style='display:block; margin-bottom:5px;'>Nazwa miejsca (wyświetlana na stronie):</label>");
  client.print("<input type='text' maxlength='40' name='newPlace' value='");
  client.print(placeStr);
  client.println("' required style='width:100%;'>");
  client.println("</div>");
  client.println("<button class='prim' type='submit'>Zapisz nazwę</button>");
  client.println("</form>");
  client.println("</div>");

  // Sekcja etykiet przekaźników
  client.println("<div class='panel' style='background:#13171d; border:1px solid #222b36; border-radius:12px; padding:18px 20px; max-width:760px;'>");
  client.println("<h3 style='margin-top:0; color:#f3f4f6; font-size:1.12em;'>Nazwy i opisy przekaźników</h3>");
  client.println("<p style='color:#9ca3af; margin:0 0 14px 0; font-size:0.92em;'>Nazwa (krótka) jest tytułem kafelka na stronie głównej. Opis szczegółowy (do 200 znaków) pojawia się pod nim – np. co jest podłączone, gdzie stoi, kogo powiadomić.</p>");
  client.println("<form method='POST' action='/changeAllLinks'>");

  for (int i = 0; i < 4; i++) {
    client.println("<div style='margin-bottom:16px; padding-bottom:14px; border-bottom:1px solid #222b36;'>");
    client.print("<label style='display:block; margin-bottom:5px;'>Przekaźnik ");
    client.print(i + 1);  // v2.06: numeracja 1-4
    client.println(" – nazwa (do 40 znaków):</label>");
    client.print("<input type='text' maxlength='40' name='link");
    client.print(i);
    client.print("' value='");
    client.print(linkDescriptions[i]);
    client.println("' style='width:100%; margin-bottom:8px;'>");
    client.print("<label style='display:block; margin-bottom:5px; color:#9ca3af;'>Opis szczegółowy (do 200 znaków, nieobowiązkowy):</label>");
    client.print("<textarea maxlength='200' rows='3' name='det");
    client.print(i);
    client.print("' style='width:100%;'>");
    client.print(prHtml(linkDetails[i]));
    client.println("</textarea>");
    client.println("</div>");
  }

  client.println("<button class='prim' type='submit'>Zapisz nazwy i opisy</button>");
  client.println("</form>");
  client.println("</div>");  // .panel

  client.println("</div>");  // .container

  sendCommonHtmlFooter(client);
}
















void handleChangeAllLinksPage_POST(HttpConn &client, const String &body) {
  for (int i = 0; i < 4; i++) {
    String paramName = "link" + String(i) + "=";
    int start = body.indexOf(paramName);
    String newLink = "";

    if (start >= 0) {
      newLink = body.substring(start + paramName.length());
      int amp = newLink.indexOf('&');
      if (amp >= 0) {
        newLink = newLink.substring(0, amp);
      }
    }

    // Dekoduj ciągi URL-encoded
    newLink = urlDecode(newLink);

    // Jeśli pole jest puste, ustaw "Brak opisu"
    if (newLink.length() == 0) {
      linkDescriptions[i] = "Brak opisu";
    } else {
      linkDescriptions[i] = prCleanText(newLink);  // v2.05
    }

    // v2.38: dlugi opis szczegolowy (pole det0..det3, puste = brak)
    String paramDet = "det" + String(i) + "=";
    int ds = body.indexOf(paramDet);
    String newDet = "";
    if (ds >= 0) {
      newDet = body.substring(ds + paramDet.length());
      int amp2 = newDet.indexOf('&');
      if (amp2 >= 0) newDet = newDet.substring(0, amp2);
      newDet = urlDecode(newDet);
    }
    linkDetails[i] = prCleanText(newDet, PR_DETAIL_MAX);

    // Zapisz do Preferences
    preferences.begin("linkdesc", false);
    preferences.putString(("link" + String(i)).c_str(), linkDescriptions[i]);
    preferences.putString(("det" + String(i)).c_str(), linkDetails[i]);
    preferences.end();
  }

  addLog("[INFO] Zmieniono nazwy i opisy przekaźników.");

  // Przekierowanie do strony etykiet (możesz zmienić na "/settings" lub inną)
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /settings");
  client.println("Connection: close");
  client.println();
}


//----------------------------------------------------------
// Funkcja: urlDecode
// Dekoduje ciąg znaków w stylu URL-encode (np. %C4%85 -> ą).
//----------------------------------------------------------
// String urlDecode(const String &src) {
//   String decoded;
//   decoded.reserve(src.length());

//   for (size_t i = 0; i < src.length(); i++) {
//     char c = src[i];
//     if (c == '%') {
//       // Oczekujemy dwóch cyfr szesnastkowych
//       if (i + 2 < src.length()) {
//         String hex = src.substring(i + 1, i + 3);
//         char decodedChar = (char)strtol(hex.c_str(), NULL, 16);
//         decoded += decodedChar;
//         i += 2;  // pomijamy dwie kolejne cyfry
//       }
//     } else if (c == '+') {
//       // w URL encodingu '+' oznacza spację
//       decoded += ' ';
//     } else {
//       decoded += c;
//     }
//   }
//   return decoded;
// }
String urlDecode(const String &input) {
  String decoded = "";
  char temp[] = "0x00";
  unsigned int len = input.length();
  unsigned int i = 0;
  while (i < len) {
    char c = input.charAt(i);
    if (c == '+') {
      decoded += ' ';
    } else if (c == '%' && i + 2 < len && isxdigit((unsigned char)input.charAt(i + 1)) && isxdigit((unsigned char)input.charAt(i + 2))) {
      temp[2] = input.charAt(i + 1);  // v2.52: tylko poprawne cyfry hex, bez znaku NUL
      temp[3] = input.charAt(i + 2);
      char dc = char(strtol(temp, NULL, 16));
      if (dc) decoded += dc;
      i += 2;
    } else {
      decoded += c;
    }
    i++;
  }
  return decoded;
}

// R7: autoBackupLogIfNeeded() zastapione przez prRotateLogIfNeeded() (log_budget.h)
//=================================================================================//
// R7: autoCleanSpiffsIfNeeded() zastapione przez prEnforceSpiffsBudget() (log_budget.h)
//======================================== wersje przeciążeniowe ADDLOG ===========//

// Wersja dla tekstów z pamięci FLASH
// void addLog(const __FlashStringHelper *flashMsg) {
//   // Bezpośredni odczyt z FLASH bez kopiowania do RAM
//   Serial.print(F("[LOG] "));
//   Serial.println(reinterpret_cast<const char *>(flashMsg));
// }

void addLog(const __FlashStringHelper *flashMsg) {
  String msg(flashMsg);
  addLog(msg);
  Serial.print(F("[LOG] "));
  Serial.println(msg);
}

// Wersja dla zwykłych C-stringów
void addLog(const char *msg) {
  Serial.print(F("[LOG] "));
  Serial.println(msg);
}


void addLog(const String &eventMessage) {
  String timestamp = prNowStr();  // v2.01: zawsze zegar systemowy (YYYY-MM-DD HH:MM:SS)
  String logEntry = timestamp + " - " + eventMessage;
  logHistory[logIndex] = logEntry;
  logIndex = (logIndex + 1) % MAX_LOGS;
  Serial.println("Log: " + logEntry);

  prLogMaintenance();  // R7: kopia log.txt od 16 KB, bezpiecznik zajetosci SPIFFS 75%

  File file = SPIFFS.open("/log.txt", FILE_APPEND);
  if (file) {
    file.println(logEntry);
    file.close();
  } else {
    Serial.println(F("Błąd otwarcia log.txt"));
  }
  unreadLogs = true;
  prSyslogEnqueue(logEntry);  // v2.62: kopia na serwer logow (tylko kolejka, bez sieci)
  if (eventMessage.indexOf("ERROR") != -1 || eventMessage.indexOf("BŁĄD") != -1) {
    errorLogsPresent = true;
  }
}
//======================================== koniec ADDLOG ===========







void loadSettings() {
  prSyslogLoad();  // v2.62: serwer logow (NVS "syslog")
  // v2.17: czasy i limity wczytuje prChLoad() (NVS "chtimes"); tu tylko NTP i tryb
  preferences.begin("timings", true);
  ntpServerAddress = prCleanHost(preferences.getString("ntpAddr", ntpServerAddress));  // v2.05
  ntpServerPort = preferences.getInt("ntpPort", ntpServerPort);
  preferences.end();

  preferences.begin("relay_mode", true);
  relayMode = preferences.getInt("mode", 0);  // 0 jako domyślny tryb
  preferences.end();

  preferences.begin("system", true);
  autoResetEnabled = preferences.getBool("autoreset", false);

  Serial.printf("LOAD: autoreset = %s\n", autoResetEnabled ? "true" : "false");
  for (int i = 0; i < 4; i++) {
    String key = "monitor" + String(i);
    inputMonitoringEnabled[i] = preferences.getBool(key.c_str(), false);
    Serial.printf("LOAD: %s = %s\n", key.c_str(), inputMonitoringEnabled[i] ? "true" : "false");
  }
  preferences.end();

  preferences.begin("stats", false);
  preferences.putString("lastLoginTime", lastLoginTime);
  preferences.putString("lastLoginIP", lastLoginIP);
  preferences.end();

  // v2.03: usunieta nieuzywana lista 4 uzytkownikow z jawnymi haslami (user0..3/pass0..3)
}







void handleChangeInputPage_POST(HttpConn &client, int inputIndex, const String &body) {
  Serial.print("handleChangeInputPage_POST called for input index: ");
  Serial.println(inputIndex);

  int idx = body.indexOf("newInput=");
  if (idx < 0) {
    client.println("HTTP/1.1 400 Bad Request");
    client.println("Connection: close");
    client.println();
    client.println("<h2>Błąd - brak parametru newInput</h2>");
    return;
  }

  // Pobierz wartość parametru newInput
  String newInput = body.substring(idx + 9);
  int amp = newInput.indexOf('&');
  if (amp >= 0) {
    newInput = newInput.substring(0, amp);
  }

  // Dekodowanie URL-encoded
  newInput = urlDecode(newInput);

  // Ograniczenie długości etykiety do 32 znaków

  // Aktualizacja globalnej tablicy etykiet
  inputLabels[inputIndex] = prCleanText(newInput);  // v2.05

  saveInputLabels();  // v2.15: to samo miejsce, z ktorego czyta start

  Serial.print("Updated input label for input ");
  Serial.print(inputIndex);
  Serial.print(" to: ");
  Serial.println(newInput);

  addLog("[INFO] Zmieniono etykietę wejścia " + String(inputIndex) + " na: " + newInput);

  // Przekierowanie do strony ze stanem wejść
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /inputs");
  client.println("Connection: close");
  client.println();
}










// siła hasła
// bool isPasswordStrong(const String &password) {
//   if (password.length() < 8) return false;  // Minimalna długość 8 znaków
//   bool hasDigit = false;
//   bool hasSpecial = false;
//   for (size_t i = 0; i < password.length(); i++) {
//     char c = password[i];
//     if (isdigit(c)) {
//       hasDigit = true;
//     }
//     if (!isalnum(c)) {
//       hasSpecial = true;
//     }
//   }
//   return (hasDigit && hasSpecial);
// }

bool isPasswordStrong(const String &password) {
  return password.length() >= PR_PW_MIN_LEN && password.length() <= 64;  // v2.03 (bylo >= 4)
}









// void reconnectEthernet() {
//   static unsigned long ostatniaProba = 0;
//   static uint8_t liczbaProb = 0;
//   const uint8_t maksProb = 5;
//   const unsigned long interwal = 10000;  // 10 sekund między próbami

//   // Sprawdź status połączenia
//   EthernetLinkStatus status = Ethernet.linkStatus();
//   IPAddress aktualneIP = Ethernet.localIP();

//   // Jeśli wszystko OK - wyzeruj licznik prób
//   if (status == LinkON && aktualneIP != INADDR_NONE) {
//     if (liczbaProb > 0) {
//       liczbaProb = 0;
//       addLog(F("[INFO] Połączenie Ethernet przywrócone"));
//     }
//     return;
//   }

//   // Jeśli problem i czas na kolejną próbę
//   if (millis() - ostatniaProba > interwal) {
//     ostatniaProba = millis();
//     liczbaProb++;

//     // Logowanie stanu
//     String komunikat = "Problem z Ethernet: ";
//     if (status == LinkOFF) komunikat += "brak linku";
//     else if (aktualneIP == INADDR_NONE) komunikat += "brak adresu IP";
//     komunikat += ", próba " + String(liczbaProb) + "/" + String(maksProb);
//     addLog("[WARN] " + komunikat);

//     // Próba ponownego połączenia
//     Ethernet.begin(mac, ip, dns, gateway, subnet);

//     // Dodatkowe opóźnienie dla stabilizacji
//     delay(2000);

//     // Jeśli przekroczono maksymalną liczbę prób
//     if (liczbaProb >= maksProb) {
//       addLog(F("[WARN] Krytyczny błąd Ethernet - restart systemu"));
//       delay(1000);
//       ESP.restart();
//     }
//   }
// }
// ULEPSZONE: backoff, debounce po begin(), restart także gdy link=OFF po N próbach


// pozostaje void (zgodnie z functions.h)
void reconnectEthernet() {
  // H1: sterownik ETH (lwIP) sam obsluguje utrate i powrot linku oraz statyczny adres IP.
  // Tu tylko logujemy zmiany stanu. Brak restartu ESP z powodu sieci (K5).
  static int8_t lastState = -1;  // -1 = nieznany, 0 = brak, 1 = OK
  const bool ok = (Ethernet.linkStatus() == LinkON) && (Ethernet.localIP() != IPAddress((uint32_t)0));
  if ((int8_t)ok != lastState) {
    if (lastState != -1) {
      if (ok) addLog(String(F("[INFO] Ethernet OK, IP: ")) + Ethernet.localIP().toString());
      else addLog(F("[WARN] Ethernet: brak linku (czekam na powrot, bez restartu)"));
    }
    lastState = ok;
  }
}






void readStoredErrors() {
  Serial.println(F("Odczyt zapisanych błędów z pliku:"));

  File file = SPIFFS.open("/errors.log", FILE_READ);
  if (!file) {
    Serial.println(F("Nie udało się otworzyć pliku do odczytu!"));
    return;
  }

  while (file.available()) {
    String line = file.readStringUntil('\n');
    Serial.println(line);  // Wyświetl błąd
  }

  file.close();
}


void handleChangeLinkPage_GET(HttpConn &client, const String &requestLine) {
  int relayIndex = extractParamValue(requestLine, "relay");
  if (relayIndex >= 0 && relayIndex < 4) {
    sendChangeLinkPage_GET(client, relayIndex);
  } else {
    sendNotFound(client);
  }
}

void handleToggleRelayConfirmPage_GET(HttpConn &client, const String &requestLine) {
  int relayIndex = extractRelayIndex(requestLine);
  if (relayIndex >= 0 && relayIndex < 4 && !prChannelActive(relayIndex)) {  // v2.14
    prSendInactiveRelay(client);
  } else if (relayIndex >= 0 && relayIndex < 4) {
    sendToggleRelayConfirmPage(client, relayIndex);  // <- tu poprawnie
  } else {
    sendNotFound(client);
  }
}

void handleToggleRelayConfirm_POST(HttpConn &client, const String &requestLine) {
  int relayIndex = extractRelayIndex(requestLine);
  if (relayIndex >= 0 && relayIndex < 4 && !prChannelActive(relayIndex)) {  // v2.14
    prSendInactiveRelay(client);
  } else if (relayIndex >= 0 && relayIndex < 4) {
    toggleRelay(relayIndex, client.remoteIP().toString());
    client.println("HTTP/1.1 303 See Other");
    client.println("Location: /");
    client.println("Connection: close");
    client.println();
  } else {
    sendNotFound(client);
  }
}

int extractRelayIndex(const String &requestLine) {
  int startIndex = requestLine.indexOf("relay=");
  if (startIndex == -1) return -1;
  int endIndex = requestLine.indexOf(' ', startIndex);
  String numberStr = requestLine.substring(startIndex + 6, endIndex);
  return numberStr.toInt();
}

int extractInputIndex(const String &requestLine) {
  int startIndex = requestLine.indexOf("input=");
  if (startIndex == -1) return -1;
  int endIndex = requestLine.indexOf(' ', startIndex);
  String numberStr = requestLine.substring(startIndex + 6, endIndex);
  return numberStr.toInt();
}

void handleChangeInputPage_GET(HttpConn &client, const String &requestLine) {
  int inputIndex = extractInputIndex(requestLine);
  if (inputIndex >= 0 && inputIndex < 4) {
    sendChangeInputPage_GET(client, inputIndex);
  } else {
    sendNotFound(client);
  }
}

void handleChangeInputPage_POST(HttpConn &client, const String &requestLine, const String &body) {
  int inputIndex = extractInputIndex(requestLine);
  if (inputIndex >= 0 && inputIndex < 4) {
    handleChangeInputPage_POST(client, inputIndex, body);
  } else {
    sendNotFound(client);
  }
}

void handleChangeLink_POST(HttpConn &client, const String &requestLine, const String &body) {
  int relayIndex = extractRelayIndex(requestLine);
  if (relayIndex >= 0 && relayIndex < 4) {
    handleChangeLinkPage_POST(client, relayIndex, body);
  } else {
    sendNotFound(client);
  }
}

void handleToggleAutoReset_POST(HttpConn &client) {
  autoResetEnabled = !autoResetEnabled;
  saveSystemSettings();
  addLog(String("[INFO] Auto-reset ") + (autoResetEnabled ? "WŁĄCZONY" : "WYŁĄCZONY") + " – " + client.remoteIP().toString());  // v2.14
  if (!autoResetEnabled) currentState = IDLE;
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /");
  client.println("Connection: close");
  client.println();
}

void sendNotFound(HttpConn &client) {
  client.println("HTTP/1.1 404 Not Found");
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Connection: close");
  client.println();
  client.print("<!DOCTYPE html><html lang='pl'><head><title>Nie znaleziono</title>"); prBareHead(client); client.println("</head><body><h2>Nie znaleziono strony</h2><p><a href='/'>Strona główna</a></p></body></html>");
}

int extractParamValue(const String &requestLine, const String &param) {
  int startIndex = requestLine.indexOf(param + "=");
  if (startIndex == -1) return -1;
  int endIndex = requestLine.indexOf(' ', startIndex);
  String numberStr = requestLine.substring(startIndex + param.length() + 1, endIndex);
  return numberStr.toInt();
}







// Funkcja obsługująca potwierdzenie resetu ESP
void handleResetESPConfirm_POST(HttpConn &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Connection: close");
  client.println();

  client.println("<!DOCTYPE html>");
  client.println("<html><head>");
  client.println("<meta charset='UTF-8'>");
  client.println("<title>Resetowanie ESP</title>");
  client.println("<style>");
  client.println("body { font-family: " PR_UI_FONT "; background: #0f1216; color: #e5e7eb; margin: 0; padding: 20px; }");  // v2.20
  client.println(".container { max-width: 600px; margin: 40px auto; background: #161b22; border: 1px solid #222b36; padding: 22px 24px; border-radius: 12px; }");
  client.println("h2 { color: #f3f4f6; font-weight: 600; }");
  prUiCss(client);
  client.println("</style>");
  client.println("</head><body>");
  client.println("<div class='container'>");
  client.println("<h2>Resetowanie ESP</h2>");
  client.println("<p>Urządzenie zostanie zresetowane za 3 sekundy...</p>");
  client.println("</div>");
  client.println("</body></html>");

  delay(3000);    // Opóźnienie przed resetem
  ESP.restart();  // Resetowanie urządzenia
}




void handleResetAttempts_POST(HttpConn &client) {
  // Zerujemy liczniki prób i ustawiamy stan na IDLE dla wszystkich wejść
  for (int i = 0; i < ILOSC_WEJSC; i++) {
    resetAttempts[i] = 0;
    inputState[i] = IDLE;
    maxResetReached[i] = false;
  }

  addLog("[INFO] Odblokowano automat: wyzerowano liczniki resetów – " + client.remoteIP().toString());

  //   // Wysyłamy stronę z informacją i meta-refresh do strony głównej
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Connection: close");
  client.println();
  client.println("<!DOCTYPE html>");
  client.println("<html><head>");
  client.println("<script>window.location.href = '/';</script>");
  client.println("</head><body></body></html>");
  client.flush();
}
//inna wersja strony
// client.println("HTTP/1.1 302 Found");
// client.println("Location: /");
// client.println("Connection: close");
// client.println();
// client.flush();



// void handleToggleInput_POST(HttpConn &client, const String &requestLine) {
//   int inputIndex = extractInputIndex(requestLine);
//   if (inputIndex >= 0 && inputIndex < 4) {
//     // Przełącz stan monitorowania wejścia
//     inputMonitoringEnabled[inputIndex] = !inputMonitoringEnabled[inputIndex];

//     // Zapis do Preferences
//     preferences.begin("inputMon", false);
//     preferences.putBool(("inputMon" + String(inputIndex)).c_str(), inputMonitoringEnabled[inputIndex]);
//     preferences.end();

//     addLog(String("[INFO] Monitorowanie wejścia ") + (inputIndex + 1) + (inputMonitoringEnabled[inputIndex] ? " włączone" : " wyłączone") + " – " + client.remoteIP().toString());


//     //   // Wysyłamy stronę z informacją i meta-refresh do strony głównej
//     client.println("HTTP/1.1 200 OK");
//     client.println("Content-Type: text/html; charset=UTF-8");
//     client.println("Connection: close");
//     client.println();
//     client.println("<!DOCTYPE html>");
//     client.println("<html><head>");
//     client.println("<script>window.location.href = '/';</script>");
//     client.println("</head><body></body></html>");
//     client.flush();
//   }
//   // // Przekierowanie do strony ze stanem wejść
//   // client.println("HTTP/1.1 303 See Other");
//   // client.println("Location: /inputs");
//   // client.println("Connection: close");
//   // client.println();
//   // }
//   else {
//     sendNotFound(client);
//   }
// }
void handleToggleInput_POST(HttpConn &client, const String &requestLine) {
  int inputIndex = extractInputIndex(requestLine);
  if (inputIndex >= 0 && inputIndex < 4) {
    // Przełącz stan monitorowania wejścia
    inputMonitoringEnabled[inputIndex] = !inputMonitoringEnabled[inputIndex];

    saveSystemSettings();  // <<< Użyj swojej funkcji zapisującej WSZYSTKO!

    addLog(String("[INFO] Monitorowanie wejścia ") + (inputIndex + 1) + (inputMonitoringEnabled[inputIndex] ? " włączone" : " wyłączone"));

    client.println("HTTP/1.1 200 OK");
    client.println("Content-Type: text/html; charset=UTF-8");
    client.println("Connection: close");
    client.println();
    client.println("<!DOCTYPE html>");
    client.println("<html><head>");
    client.println(requestLine.indexOf("ret=inputs") >= 0 ? "<script>window.location.href = '/inputs';</script>"
                                                          : "<script>window.location.href = '/';</script>");  // v2.43
    client.println("</head><body></body></html>");
    client.flush();
  } else {
    sendNotFound(client);
  }
}



void sendResetESPConfirmPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "");
  sendMainContainerBegin(client, "Potwierdzenie resetu ESP");

  client.println("<div style='max-width:460px; margin:24px auto; background:#13171d; border:1px solid #222b36; border-radius:12px; padding:32px 30px 26px 30px; text-align:center;'>");
  client.println("<h2 style='color:#f3f4f6; margin-bottom:22px;'>Czy na pewno chcesz zresetować urządzenie?</h2>");
  client.println("<div style='display:flex; flex-wrap:wrap; gap:24px; justify-content:center;'>");

  // Przycisk potwierdzający reset
  client.println("<form method='POST' action='/reset_confirm' style='display:inline;'>");
  client.println("<button class='danger' type='submit'>Potwierdź reset</button>");
  client.println("</form>");

  // Przycisk anulujący
  client.println("<button onclick=\"location.href='/'\">Anuluj</button>");

  client.println("</div>");
  client.println("</div>");
  client.println("</div>");  // zamyka główny kontener panelu

  sendCommonHtmlFooter(client);
}


void syncTimeOnce() {
  // v2.01: SNTP bez blokowania startu. Pierwszy serwer = adres z ustawien
  // (np. 10.227.0.100 w sieci bez Internetu), potem pule z ustawien NTP.
  // Wynik synchronizacji przychodzi zdarzeniem (prTimeLoop -> "[CZAS] ... NTP").
  // Bez NTP czas pochodzi z prTimeBegin() albo z przegladarki - nigdy z 1970
  // i nigdy starszy niz czas kompilacji.
  prTimeStartSntp(timeZone, ntpServerAddress, ntpServer1, ntpServer4);
  ntpSyncSuccess = (g_timeSource == PR_TS_NTP);
  Serial.println("[CZAS] " + prTimeStatusLine());
}


// Funkcja pomocnicza do konwersji nazwy miesiąca (pozostaje bez zmian)





void handleGetRequest(HttpConn &client, const String &requestLine, const String &headers) {
  if (requestLine.indexOf("GET / ") >= 0) sendMainPage(client);
  else if (requestLine.indexOf("GET /log") >= 0) sendLogPage_GET(client);
  else if (requestLine.indexOf("GET /inputs") >= 0) sendInputsPage_GET(client);
  else if (requestLine.indexOf("GET /settings") >= 0) sendSettingsPage_GET(client);
  else if (requestLine.indexOf("GET /modbus") >= 0) sendModbusPage_GET(client);  // v2.21
  else if (requestLine.indexOf("GET /ping") == 0) sendPingPage_GET(client);  // v2.26
  else if (requestLine.indexOf("GET /changeAuth") >= 0) sendChangeAuthPage_GET(client);
  else if (requestLine.indexOf("GET /changeNet") >= 0) sendChangeNetPage_GET(client);
  else if (requestLine.indexOf("GET /changeAllLinks") >= 0) sendCombinedSettingsPage_GET(client);
  else if (requestLine.indexOf("GET /resetESP") >= 0) sendResetESPConfirmPage_GET(client);
  else if (requestLine.indexOf("GET /toggle?relay=") >= 0) handleToggleRelayConfirmPage_GET(client, requestLine);
  else if (requestLine.indexOf("GET /updateFirmware") >= 0) sendUpdateFirmwarePage_GET(client);
  else if (requestLine.indexOf("GET /changeLink") >= 0) handleChangeLinkPage_GET(client, requestLine);
  else if (requestLine.indexOf("GET /changeInput") >= 0) handleChangeInputPage_GET(client, requestLine);
  else if (requestLine.indexOf("GET /logout") >= 0) handleLogout(client);
  else if (requestLine.indexOf("GET /timeServerSettings") >= 0) sendRedirect303(client, "/czas");  // v2.13
  else if (requestLine.indexOf("GET /czas") >= 0) sendCzasPage_GET(client);                          // v2.13
  else sendNotFound(client);
}





//zmiana ustawień serwera ntp,portu i offsetu//

// Funkcja pomocnicza do pobierania inkrementalnego numeru backupu
int getNextBackupNumber() {
  Preferences preferences;
  preferences.begin("backupnum", false);
  int current = preferences.getInt("lastNum", 0);
  int next = current + 1;
  preferences.putInt("lastNum", next);
  preferences.end();
  return next;
}


// Konfiguracja Watchdoga
unsigned long WDT_FEED_INTERVAL = 5000;  // 10 sekund
unsigned long lastWatchdogFeed = 0;
bool hwWatchdogActive = false;
uint32_t wdtResets = 0;  // Licznik resetów z watchdoga

// --- Restart kosmetyczny po 48 dniach działania (zabezpieczenie przed przepełnieniem millis()) ---
#define MAX_UPTIME_BEFORE_RESTART (48UL * 24UL * 60UL * 60UL * 1000UL)  // 48 dni w ms
unsigned long bootMillis = 0;
unsigned long lastUptimeCheck = 0;

// v2.42: calkowity czas pracy (statystyki). Wczesniej nigdy nie byl liczony (zawsze 0 s).
// Zapisywany w NVS ("stats"/"totalUp") co 15 min i przed planowanym restartem; zerowany z reszta statystyk.
static unsigned long prTotalBase = 0;       // sekundy zebrane przed ostatnim zerem
static unsigned long prTotalZeroAt = 0;     // deviceUptime w chwili ostatniego zera / startu
static unsigned long prTotalSavedAt = 0;    // deviceUptime przy ostatnim zapisie
static void prSaveTotalUptime() {
  preferences.begin("stats", false);
  preferences.putULong("totalUp", totalUptime);
  preferences.end();
  prTotalSavedAt = deviceUptime;
}
static void prLoadTotalUptime() {
  preferences.begin("stats", true);
  prTotalBase = preferences.getULong("totalUp", 0);
  preferences.end();
  prTotalZeroAt = 0;
  prTotalSavedAt = 0;
  totalUptime = prTotalBase;
}
void prUpdateTotalUptime() {
  totalUptime = prTotalBase + (deviceUptime - prTotalZeroAt);
  if (deviceUptime - prTotalSavedAt >= 900UL) prSaveTotalUptime();
}
static void prZeroTotalUptime() {
  prTotalBase = 0;
  prTotalZeroAt = deviceUptime;
  totalUptime = 0;
  prSaveTotalUptime();
}

//==========================SETUP==================================
//=================================================================

// R6: wlaczenie sprzetowego watchdoga dla zadania loop().
// W rdzeniu 3.x TWDT jest juz zainicjalizowany przez system (pilnuje zadan idle),
// wiec najpierw probujemy reconfigure, a gdy nie byl zainicjalizowany - init.
void initLoopWatchdog() {
  esp_task_wdt_config_t cfg = {
    .timeout_ms = WDT_TIMEOUT,
    .idle_core_mask = (1 << 0),  // jak domyslnie w Arduino: zadanie idle rdzenia 0
    .trigger_panic = true
  };
  esp_err_t err = esp_task_wdt_reconfigure(&cfg);
  if (err == ESP_ERR_INVALID_STATE) err = esp_task_wdt_init(&cfg);
  if (err == ESP_OK) {
    esp_err_t addErr = esp_task_wdt_add(NULL);
    if (addErr == ESP_OK || addErr == ESP_ERR_INVALID_ARG) {  // INVALID_ARG = juz dodane
      hwWatchdogActive = true;
    }
  }
  extern bool watchdogEnabled;
  extern unsigned long watchdogTimeout;
  watchdogEnabled = hwWatchdogActive;
  watchdogTimeout = WDT_TIMEOUT / 1000;
  lastWatchdogFeed = millis();
  Serial.printf("[WDT] Watchdog petli glownej: %s (timeout %lu s, err=%d)\n",
                hwWatchdogActive ? "AKTYWNY" : "NIEAKTYWNY", (unsigned long)(WDT_TIMEOUT / 1000), (int)err);
  addLog(String(hwWatchdogActive ? "[INFO]" : "[ERROR]") + " Watchdog petli glownej " +
         (hwWatchdogActive ? "aktywny, timeout " + String(WDT_TIMEOUT / 1000) + " s" : "NIEAKTYWNY"));
}

// v2.09: po starcie z nowa wersja programu - wpis w logu, ktora wersja dziala i co bylo
// wczesniej. Zapis w NVS "prfw" (fw_ver, fw_build); starsze softy (v1.118, 1.99, v2.00-v2.08)
// tego nie zapisywaly -> "poprzednio: nieznana (starszy program)".
void prLogFirmwareStart() {
  const String build = String(__DATE__ " " __TIME__);
  Preferences p;
  if (!p.begin("prfw", false)) return;
  String oldVer = p.getString("fw_ver", "");
  String oldBuild = p.getString("fw_build", "");
  if (oldVer == PR_FW_VERSION && oldBuild == build) { p.end(); return; }  // zwykly restart
  const esp_partition_t *run = esp_ota_get_running_partition();
  String entry = "[FIRMWARE] Uruchomiono PowerReset v" PR_FW_VERSION " (kompilacja " + build;
  if (run) entry += ", partycja " + String(run->label);
  entry += "), poprzednio: ";
  if (oldVer.length()) entry += "v" + oldVer + " (kompilacja " + oldBuild + ")";
  else entry += "nieznana (starszy program bez zapisu wersji)";
  addLog(entry);
  File u = SPIFFS.open("/update.log", FILE_APPEND);
  if (u) { u.println(prNowStr() + " - " + entry); u.close(); prTrimTail("/update.log", PR_UPDATE_LOG_MAX, PR_UPDATE_LOG_KEEP); }
  p.putString("fw_ver", PR_FW_VERSION);
  p.putString("fw_build", build);
  p.end();
}

void setup() {
  Serial.begin(115200);
  delay(200);
  Serial.println(F("\n======== START SYSTEMU ========"));
  loadHttpAuthFromPrefs();
  loadSettings();
  prTimeBegin(timeZone);  // v2.01: odtworzenie czasu (nigdy wczesniej niz czas kompilacji)

  Serial.println(F("Start..."));
  Serial.printf("PowerReset v%s (%s), kompilacja: %s %s\n", PR_FW_VERSION, PR_FW_DATE, __DATE__, __TIME__);

  if (!SPIFFS.begin(true)) {
    Serial.println(F("Błąd inicjalizacji SPIFFS!"));
    return;
  }
  Serial.println(F("[INFO] SPIFFS gotowe"));
  prFactoryResetBegin();  // v2.04: przycisk BOOT 10 s = reset fabryczny

  // v2.15: usuniety zapis tymczasowego /about.html z PROGMEM (about_html.h) - plik nie byl
  // nigdzie wyswietlany (strona "O programie" powstaje w htmlpages.cpp). Stara kopia znika.
  if (SPIFFS.exists("/about.html")) {
    SPIFFS.remove("/about.html");
    Serial.println(F("[INFO] Usunieto nieuzywany plik /about.html"));
  }

  // Tworzenie log.txt, jeśli go nie ma
  if (!SPIFFS.exists("/log.txt")) {
    File f = SPIFFS.open("/log.txt", FILE_WRITE);
    f.close();
    Serial.println(F("Utworzono nowy plik log.txt"));
  }

  // (reszta setup)
  listSpiffsFiles();
  checkFilesystem();
  // R7: porzadek w logach po starcie (stare progi 100 KB / 800 KB nie pasowaly do 128 KB)
  prTrimSmallLogs();
  prLogMaintenance();
  prPruneLogBackups(PR_LOG_BACKUPS);
  prPrintLogBudget();
  readStoredErrors();


  // v2.01: czas odtworzony w prTimeBegin() (linia "[CZAS] Start: ..." wyzej).
  lastEpochTime = time(nullptr);

  preferences.begin("settings", true);
  enableLogFiles = preferences.getBool("logFilesEnabled", true);
  preferences.end();

  preferences.begin("timings", true);
  ACTIVE_RELAYS = preferences.getUInt("relayCount", 4);
  if (ACTIVE_RELAYS < 1 || ACTIVE_RELAYS > 4) ACTIVE_RELAYS = 4;
  preferences.end();
  prChLoad();  // v2.17: czasy i limity kazdego kanalu (pierwszy start: dotychczasowe wspolne wartosci)

  prLoadTotalUptime();  // v2.42

  // Licznik restartów
  lastRestartEpoch = time(nullptr);  // pobiera bieżący czas z RTC/NTP//1
  preferences.begin("stats", false);
  preferences.putULong("lastRestartEpoch", lastRestartEpoch);  //2
  deviceRestarts = preferences.getUInt("restarts", 0) + 1;
  preferences.putUInt("restarts", deviceRestarts);
  preferences.end();
  Serial.printf("Liczba restartów urządzenia: %lu\n", deviceRestarts);

  preferences.begin("relay_mode", true);
  relayMode = preferences.getInt("mode", 0);
  relayPairLinked[0] = preferences.getBool("link0", false);  // v2.14
  relayPairLinked[1] = preferences.getBool("link1", false);
  preferences.end();

  // Przekaźniki i wejścia – inicjalizacja
  // v2.14: wszystkie 4 piny jako wyjscia w stanie LOW (wczesniej tylko aktywne -
  // nieaktywny pin zostawal wejsciem i przekaznik mogl "plywac")
  for (int i = 0; i < NUM_RELAYS; i++) {
    pinMode(relayPins[i], OUTPUT);
    digitalWrite(relayPins[i], LOW);
    relayStates[i] = "OFF";
  }
  // v2.02: wejscia bez wewnetrznego podciagania. Na plytce po PC817 jest 20 k do GND;
  // z INPUT_PULLUP (~45 k do 3,3 V) stan "awaria" dawal ok. 1 V - strefa niepewnego
  // odczytu. Teraz awaria / brak sygnalu / przerwany przewod = pewne 0 V = LOW.
  // Wszystkie 4 wejscia zawsze (wczesniej tylko tyle, ile aktywnych przekaznikow).
  for (int i = 0; i < ILOSC_WEJSC; i++) {
    pinMode(inputPins[i], INPUT);
  }

  // v2.21: opcjonalny Modbus. Domyslnie OFF; przy OFF UART2/GPIO32/33/4 pozostaja nietkniete.
  prModbusBeginFromPrefs();
  prPingBegin();   // v2.26: nadzor ping (domyslnie wylaczony) + watchdog sieci (domyslnie wylaczony)

  // v2.03: login/haslo wczytane w loadHttpAuthFromPrefs() -> prAuthBegin() (skrot PBKDF2)
  Serial.println("Login WWW: " + httpUser + (prAuthIsDefault() ? "  (UWAGA: haslo fabryczne - zmien!)" : ""));

  // v2.03: Telnet usuniety; kopia hasla w NVS "telnet" kasowana w prAuthBegin().

  // Ustawienia sieciowe
  preferences.begin("ntp", true);
  // v2.05: wartosci czyszczone przy wczytaniu (ochrona przed XSS z wczesniejszych zapisow)
  timeZone = prCleanTz(preferences.getString("timezone", timeZone));
  ntpServer1 = prCleanHost(preferences.getString("ntp1", ntpServer1));
  ntpServer4 = prCleanHost(preferences.getString("ntp2", ntpServer4));
  ntpServer3 = prCleanHost(preferences.getString("ntp3", ntpServer3));
  ntpServerAddress = prCleanHost(preferences.getString("ntpAddress", "10.227.0.100"));
  ntpServerPort = preferences.getInt("ntpPort", 123);
  { uint32_t sh = preferences.getUChar("syncH", 1); g_ntpSyncH = prNtpSyncHValid(sh) ? sh : 1; }  // v2.57
  int savedOffset = preferences.getInt("ntpOffset", 3600);
  lastEpochTime = preferences.getULong("lastEpochTime", 0);
  preferences.end();
  //Ustawienia NTP
  preferences.begin("net", true);
  ipStr = preferences.getString("ip_str", "10.227.17.123");
  gatewayStr = preferences.getString("gw_str", "10.227.17.1");  // v2.07: jak v1.118 w urzadzeniach (bylo 192.168.0.1)
  subnetStr = preferences.getString("subnet_str", "255.255.255.0");  // v2.07: jak v1.118 w urzadzeniach (bylo .240)
  dnsStr = preferences.getString("dns_str", "8.8.8.8");
  String macStr = preferences.getString("mac_str", "");  // "" = MAC domyslny (v2.07)
  preferences.end();

  // v2.07: wlasny MAC, gdy zapisany i poprawny; inaczej domyslny PR_LEGACY_MAC - ten sam
  // co w starym sofcie, wiec aktualizacja nie zmienia MAC (wczesniej: fabryczny ESP32).
  g_macStr = macStr;
  g_macCustom = prParseMac(macStr, mac) && prMacIsValid(mac);
  if (macStr.length() && !g_macCustom) {
    Serial.println("[ETH] Zapisany MAC \"" + macStr + "\" jest niepoprawny - uzywam domyslnego " PR_LEGACY_MAC);
  }
  if (!g_macCustom) prParseMac(PR_LEGACY_MAC, mac);

  // Parsowanie adresów IP
  if (!parseIpString(ipStr, ip)) ip = IPAddress(192, 168, 0, 178);
  if (!parseIpString(gatewayStr, gateway)) gateway = IPAddress(192, 168, 0, 1);
  if (!parseIpString(subnetStr, subnet)) subnet = IPAddress(255, 255, 255, 0);
  if (!parseIpString(dnsStr, dns)) dns = IPAddress(8, 8, 8, 8);

  // Opisy przekaźników i nazwy wejść
  prLoadLabels();  // v2.15: jedno miejsce zapisu (NVS) + przeniesienie ze starych miejsc

  // Nazwa miejsca
  preferences.begin("info", false);
  placeStr = prCleanText(preferences.getString("place", "NieUstawione"));  // v2.05
  preferences.end();
  // v2.15: bez removePolish - nazwa po restarcie jest taka sama jak wpisana (wczesniej "Łódź" -> "Lodz")

  // H1: W5500 przez natywny sterownik ESP32 (ETH.h). Sterownik sam wykonuje
  // sprzetowy reset przez RST (GPIO21) i obsluguje INT (GPIO22).
  Ethernet.init(W5500_CS);
  Ethernet.begin(mac, ip, dns, gateway, subnet);  // v2.07: MAC z panelu albo domyslny PR_LEGACY_MAC
  Ethernet.MACAddress(mac);  // v2.00: mac[] = MAC faktycznie uzywany (do diagnostyki, /api, Telnet)

  unsigned long startWait = millis();
  while (Ethernet.linkStatus() != LinkON && millis() - startWait < 3000) {  // H2: max 3 s (bylo 20 s)
    Serial.println(F("Czekam na pojawienie się fizycznego linku Ethernet..."));
    delay(500);
  }

  bool ethOK = false;
  int maxAttempts = 1;   // H2: ETH sam podnosi siec, nie czekamy (bylo 8 prob)
  int delayMs = 300;
  for (int i = 0; i < maxAttempts; i++) {
    Ethernet.begin(mac, ip, dns, gateway, subnet);  // v2.07
    delay(delayMs);

    // Ustawienie trasy statycznej
    //secureServer.serveStatic("/about.html", SPIFFS, "/about.html");

    Serial.print("Próba inicjalizacji Ethernet, próba: ");
    Serial.println(i + 1);

    Serial.print("Link status: ");
    Serial.println(Ethernet.linkStatus() == LinkON ? "OK" : "OFF");

    Serial.print("IP: ");
    Serial.println(Ethernet.localIP());

    if (Ethernet.linkStatus() == LinkON && Ethernet.localIP() != IPAddress((uint32_t)0)) {
      (F("Ethernet OK! Przechodzę dalej."));
      ethOK = true;
      break;
    }
    delayMs += 1000;
  }
  if (!ethOK) {
    // H1: bez restartu - sterownik ETH sam podniesie siec, gdy pojawi sie link.
    // Automat auto-resetu musi dzialac takze bez sieci (K5).
    Serial.println(F("[ETH] Brak linku przy starcie - kontynuuje, siec wstanie automatycznie."));
  }

  udp.setTimeout(200);
  udp.begin(9000);
  ntpConfig.begin(udp, ntpServerAddress, ntpServerPort, savedOffset);
  ntpConfig.setDebugEnabled(true);
  delay(1000);

  server.begin();
  // H2: HTTPS - certyfikat (z NVS albo generowany ok. 0,3 s) i serwer na porcie 443
  g_tlsReady = tlsLoadOrCreateCert(ip);
  if (g_tlsReady) {
    httpsServer.begin();
    Serial.printf("[HTTPS] Serwer na https://%s/\n", ip.toString().c_str());
  } else {
    Serial.println(F("[HTTPS] Brak certyfikatu - HTTPS wylaczone"));
  }
  Serial.print("Adres IP: ");
  Serial.println(Ethernet.localIP());

  syncTimeOnce();  // Synchronizacja czasu raz

  // Ostatni restart
  lastRestartEpoch = time(nullptr);
  preferences.begin("stats", false);
  preferences.putULong("lastRestartEpoch", lastRestartEpoch);
  preferences.end();
  Serial.printf("Ostatni restart (epoch): %lu\n", lastRestartEpoch);

  addLog("[INFO] " PR_FACTORY_INFO);  // v2.04: informacja o resecie fabrycznym w logu
  prLogFirmwareStart();               // v2.09: "Uruchomiono vX (poprzednio: Y)" po zmianie wersji
  prOtaGuardBegin();                  // v2.10: po OTA tryb proby - potwierdzenie po ruchu z sieci
  addLog("[SYSTEM] Start systemu v" + String(PR_FW_VERSION) + ", czas: " + String(prTimeSourceName(g_timeSource)) + " - czeka na NTP albo przeglądarkę");

  Serial.println(F("\n================= DIAGNOSTYKA STARTU ================="));

  Serial.println(F("--- SIEC ---"));
  Serial.printf("Urządzenie: %s-%d\nMAC: %02X:%02X:%02X:%02X:%02X:%02X\nIP: %s\n",
                PRODUCT_NAME, DEVICE_NUMBER,
                mac[0], mac[1], mac[2], mac[3], mac[4], mac[5],
                ip.toString().c_str());
  Serial.print(F("Gateway: "));
  Serial.println(gatewayStr);
  Serial.print(F("Subnet: "));
  Serial.println(subnetStr);
  Serial.print(F("DNS: "));
  Serial.println(dnsStr);

  Serial.println(F("--- AUTORYZACJA ---"));

  Serial.println("Loaded WWW login: " + httpUser);
  Serial.println(F("Haslo: skrot PBKDF2-SHA256 (jawne haslo nie jest przechowywane)"));

  //Serial.println("[AUTH] Próba logowania: " + podanyLogin + "/" + podaneHaslo);

  // Serial.println(F("--- AUTORYZACJA ---"));
  // Serial.print(F("Login: ")); Serial.println(httpUser);

  Serial.println(F("--- KONFIGURACJA CZASÓW I RELAY ---"));
  Serial.print(F("Liczba przekaźników: "));
  Serial.println(ACTIVE_RELAYS);
  for (int k = 0; k < 4; k++)
    Serial.printf("Kanal %d: oczekiwanie %lu s, reset %lu s, rozruch %lu s, maks. %u, auto-off %lu s\n", k + 1,
                  (unsigned long)g_ch[k].wait, (unsigned long)g_ch[k].reset, (unsigned long)g_ch[k].start, g_ch[k].maxR, (unsigned long)g_ch[k].autoOff);

  Serial.println(F("--- OPISY PRZEKAŹNIKÓW ---"));
  for (int i = 0; i < 4; i++) {
    Serial.printf("Relay %d opis: %s\n", i + 1, linkDescriptions[i].c_str());
    if (linkDescriptions[i].isEmpty()) linkDescriptions[i] = "Przekaźnik " + String(i + 1);
  }

  Serial.println(F("--- OPISY I MONITORING WEJŚĆ ---"));
  for (int i = 0; i < ILOSC_WEJSC; i++) {
    Serial.printf("Input %d opis: %s | monitoring: %s\n",
                  i + 1, inputLabels[i].c_str(), inputMonitoringEnabled[i] ? "TAK" : "NIE");
    if (inputLabels[i] == "") inputLabels[i] = String("Wejście ") + String(i + 1);
  }

  Serial.println(F("--- USTAWIENIA NTP ---"));
  Serial.print(F("Strefa czasowa: "));
  Serial.println(timeZone);
  Serial.print(F("Offset (sek): "));
  Serial.println(timezoneOffset);
  Serial.print(F("Serwer NTP 1: "));
  Serial.println(ntpServer1);
  Serial.print(F("Serwer NTP 2: "));
  Serial.println(ntpServer4);
  Serial.print(F("Serwer NTP 3: "));
  Serial.println(ntpServer3);
  Serial.print(F("NTP (adres): "));
  Serial.println(ntpServerAddress);
  Serial.print(F("NTP (port): "));
  Serial.println(ntpServerPort);

  Serial.println(F("--- INNE ---"));
  Serial.print(F("placeStr: "));
  Serial.println(placeStr);
  Serial.printf("Ostatni restart (epoch): %lu\n", lastRestartEpoch);
  Serial.printf("Liczba restartów: %lu\n", deviceRestarts);

  // Możesz dodać:
  // Serial.print(F("Wersja firmware: ")); Serial.println(firmwareVersion);
  Serial.printf("Free heap: %lu bytes\n", ESP.getFreeHeap());

  Serial.println();
  Serial.println(F("--- LISTA PLIKÓW SPIFFS ---"));
  listSpiffsFiles();
  Serial.println("======== KONIEC DIAGNOSTYKI ========");
  Serial.println();

  bootMillis = millis();  // zapisujemy czas startu

  // R6: watchdog wlaczany na koncu setup() (setup moze trwac dlugo przy braku linku).
  initLoopWatchdog();
}

//==========KONIEC SETUP=================================
//=======================================================

unsigned long lastAutoOffCheck = 0;
unsigned long lastDisplay = 0;
unsigned long lastEthernetCheck = 0;
unsigned long lastSyncPrint = 0;  // Dla wypisywania czasu


//==========LOOP=========================================
//=======================================================

void loop() {
  loopCounter++;
  wdtFeed();  // R6: karmienie watchdoga w kazdej iteracji petli
  prFactoryResetLoop();  // v2.04: BOOT trzymany 10 s -> reset fabryczny
  prOtaGuardLoop(ETH.linkUp());  // v2.10: po OTA - potwierdzenie albo powrot do poprzedniej wersji

  // Karmienie Watchdoga co 10s
  if (millis() - lastWatchdogFeed >= WDT_FEED_INTERVAL) {
    feedWatchdog();
    lastWatchdogFeed = millis();
  }

  // --- stałe i zmienne statyczne do sterowania wymuszoną synchronizacją ---
  static bool firstSyncAttempt = true;                           // Flaga pierwszej próby
  static unsigned long lastForcedSync = 0;                       // Kiedy ostatnio wykonano forceUpdate()
  static unsigned long forcedSyncInterval = 0;                   // Odstęp między kolejnymi wymuszonymi synchronizacjami
  // v2.57: odstep wymuszonej synchronizacji = ustawienie "Synchronizuj co" (g_ntpSyncH godzin)
  const unsigned long FIVE_MIN_MS = 5UL * 60UL * 1000UL;         // 5 min w milisekundach

  prTimeLoop();  // v2.01: zdarzenia SNTP + zapis czasu do NVS co 10 min (bylo co minute)


  monitorInputsAndRelays();
  prPingLoop();    // v2.26: jeden ping naraz, bez blokowania
  prSyslogLoop();  // v2.62: wysylka logow na serwer (najwyzej 1 pakiet UDP na przebieg)
  prModbusLoop();  // v2.24: MD20002 - powroty czasowe, odczyt stanu, korekta (przy OFF nic nie robi)

  // 1) Jeśli to pierwsze przejście pętli, wymuś synchronizację natychmiast
  if (firstSyncAttempt) {
    firstSyncAttempt = false;

    bool success = ntpConfig.forceUpdate();  // Spróbuj od razu się zsynchronizować
    prNtpNoteTry(success, ntpServerAddress);  // v2.60
    if (success) {
      (F("Początkowa synchronizacja NTP udana. Następna za 24h."));
      forcedSyncInterval = (unsigned long)g_ntpSyncH * 3600000UL;
    } else {
      Serial.println(F("Początkowa synchronizacja NTP nieudana. Ponowienie za 5 minut."));
      forcedSyncInterval = FIVE_MIN_MS;
    }
    lastForcedSync = millis();
  }

  // 2) Sprawdzaj, czy minął ustalony interwał, aby wymusić synchronizację ponownie
  if (millis() - lastForcedSync >= forcedSyncInterval) {
    bool success = ntpConfig.forceUpdate();
    prNtpNoteTry(success, ntpServerAddress);  // v2.60
    if (success) {
      Serial.println("Synchronizacja NTP udana. Następna za " + String(g_ntpSyncH) + " h.");
      forcedSyncInterval = (unsigned long)g_ntpSyncH * 3600000UL;
    } else {
      Serial.println(F("Synchronizacja NTP nieudana. Ponowienie za 5 minut."));
      forcedSyncInterval = FIVE_MIN_MS;
    }
    lastForcedSync = millis();
  }

  // 3) Normalna aktualizacja klienta NTP (mniejszy narzut, może poprawiać czas co pewien czas)
  // v2.01: update() tylko po udanej synchronizacji. Bez niej NTPClient probowal przy
  // KAZDYM obiegu petli i za kazdym razem czekal do 1 s na odpowiedz (blokada panelu).
  if (ntpConfig.isTimeValid()) ntpConfig.update();

  // --------------------------------------------------------------------------
  // Poniżej reszta Twojego kodu loop:
  // --------------------------------------------------------------------------

  // Ustal aktualny czas w milisekundach
  static unsigned long lastSyncPrint = 0;
  unsigned long currentMillissync = millis();


  // Sprawdzenie połączenia Ethernet
  reconnectEthernet();

  // Obsługa nowych klientów HTTP
  // HTTP (port 80)
  EthernetClient client = server.accept();
  if (client) {
    PlainConn conn(client);
    g_reqIsTls = false;
    handleHttpRequest(conn);
    conn.flush();
    client.stop();
  }

  // H2: HTTPS (port 443) - te same handlery, polaczenie szyfrowane
  if (g_tlsPending) {  // v2.12: nowy certyfikat - podmiana poza polaczeniem TLS
    g_tlsCertPem = g_tlsPendingCert;
    g_tlsKeyPem = g_tlsPendingKey;
    g_tlsPendingCert = ""; g_tlsPendingKey = "";
    g_tlsPending = false;
    Serial.println("[TLS] Nowy certyfikat aktywny (" + g_tlsSource + ")");
  }
  if (g_tlsReady) {
    EthernetClient tlsSock = httpsServer.accept();
    if (tlsSock) {
      uint32_t t0 = millis();
      TlsConn tconn(tlsSock, g_tlsCertPem, g_tlsKeyPem, wdtFeedCb);
      if (tconn.begin(PR_TLS_HANDSHAKE_MS)) {  // v2.54: bylo 10 s
        g_tlsConnections++;
        g_tlsLastHandshakeMs = millis() - t0;
        g_reqIsTls = true;
        handleHttpRequest(tconn);
        tconn.flush();
        g_reqIsTls = false;
      } else {
        g_tlsHandshakeFail++;
      }
      tconn.close();
      tlsSock.stop();
    }
  }

  // Co 1 sekunda – auto-off przekaźników
  if (millis() - lastAutoOffCheck >= 1000) {
    lastAutoOffCheck = millis();
    for (int i = 0; i < 4; i++) {
      if (relayStates[i] == "ON") {
        if (millis() - relayOnTime[i] >= prAutoOffMs(i)) {  // v2.17: auto-off kanalu
          digitalWrite(relayPins[i], LOW);
          relayStates[i] = "OFF";
          addLog("[INFO] " + prRelayName(i) + " WYŁĄCZONY – auto-off po " + prFmtSec(prAutoOffMs(i) / 1000));  // v2.06/v2.17
        }
      }
    }
  }

  // Logika automatycznego resetu wejść
  if (autoResetEnabled) {
    handleAutoResetLogic();
  }


  // Co 5 sekund – sprawdzenie ponownej inicjalizacji Ethernet
  if (millis() - lastEthernetCheck >= 5000) {
    lastEthernetCheck = millis();
    reconnectEthernet();
  }

  // Co 5 sekund – wypisywanie czasu na Serial (debug)
  if (millis() - lastSyncPrint >= 60000) {
    lastSyncPrint = millis();
    Serial.println("[CZAS] " + prTimeStatusLine());  // v2.01
  }
  deviceUptime = millis() / 1000;
  prUpdateTotalUptime();  // v2.42: calkowity czas pracy (trwale, zapis co 15 min)


  //===========TEST WATCHDOGA SOFTWEROWEGO=============
  // testWatchdog();
  adjustFeedInterval();
  //printWatchdogStatus();

  // Serial.printf("[WDT] Aktualny interwał: %lums\n", WDT_FEED_INTERVAL);
  checkAndRestartIfNeeded();

  // R6: diagnostyka sieci co 10 s na porcie szeregowym (do czasu ustabilizowania sieci).
  static unsigned long lastEthDiag = 0;
  if (millis() - lastEthDiag >= 10000) {
    lastEthDiag = millis();
    EthernetLinkStatus ls = Ethernet.linkStatus();
    Serial.printf("[ETHDIAG] uptime=%lus link=%s ip=%s hw=%d tls=%lu/%lu/%lums redir=%lu otaHttpRej=%lu heap=%lu\n",
                  millis() / 1000,
                  ls == LinkON ? "ON" : (ls == LinkOFF ? "OFF" : "UNKNOWN"),
                  Ethernet.localIP().toString().c_str(),
                  (int)Ethernet.hardwareStatus(),
                  (unsigned long)g_tlsConnections, (unsigned long)g_tlsHandshakeFail, (unsigned long)g_tlsLastHandshakeMs,
                  (unsigned long)g_httpRedirects, (unsigned long)g_otaHttpRejected,
                  (unsigned long)ESP.getFreeHeap());
  }
}

//=========KONIEC LOOP===============================

void feedWatchdog() {
  if (hwWatchdogActive) {
    esp_err_t ret = esp_task_wdt_reset();
    wdtResets++;
    // Serial.println("[WDT] Wykryto reset z watchdoga!");
    if (ret != ESP_OK) {
      //   Serial.printf("Błąd karmienia HW Watchdoga: %d\n", ret);
      hwWatchdogActive = false;
    }
  }
  // Serial.println("Watchdog nakarmiony");
}


// void testWatchdog() {
//   if (millis() > 120000) {  // Po 2 minutach
//     Serial.println(F("TEST: Celowe zawieszenie..."));
//     while (1) {}  // Zawieś program
//   }
// }

// 2. Poprawna wersja funkcji:


void sendCommonHtmlHeader(HttpConn &client, const String &title) {
  client.println("HTTP/1.1 200 OK");
  client.println(PR_SEC_HDRS);  // v2.56
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Connection: close");
  client.println();
  client.println("<!DOCTYPE html>");
  client.println("<html><head>");
  client.println("<meta charset='UTF-8'>");
  client.println("<meta name='viewport' content='width=device-width, initial-scale=1.0'>");
  // v2.15: tytul karty = nazwa strony | PowerReset – miejsce (wczesniej najczesciej pusty)
  String pageTitle = "PowerReset";
  if (placeStr.length()) pageTitle += " – " + prHtml(placeStr);
  if (title.length()) pageTitle = prHtml(title) + " | " + pageTitle;
  client.println("<title>" + pageTitle + "</title>");
  client.println("<style>");

  // v2.18: kolory wariantu A ("Sterownia") - ciemne tlo, spokojne menu w grupach
  client.println("html, body { margin: 0; padding: 0; background: #0f1216; color: #e5e7eb; font-family: 'Segoe UI', system-ui, -apple-system, Roboto, Arial, sans-serif; }");
  client.println("body { font-size: 0.95em; }");
  client.println(".sidebar { position: fixed; top: 0; left: 0; width: 230px; height: 100vh; overflow-y: auto; background: #12161c; border-right: 1px solid #1f2630; padding: 20px 14px; box-sizing: border-box; }");
  client.println(".sidebar h2 { color: #f3f4f6; text-align: left; margin: 0 0 2px 8px; font-size: 1.15em; letter-spacing: 0.5px; }");
  client.println(".sidebar .mplace { text-align:left; color:#9ca3af; font-size:0.85em; margin:0 0 8px 8px; word-break:break-word; }");
  client.println(".sidebar .mgrp { color:#9ca3af; font-size:0.72em; font-weight:600; text-transform:uppercase; letter-spacing:1px; margin:14px 0 4px 8px; }");
  client.println(".sidebar a { display: block; color: #cbd5e1; text-decoration: none; margin-bottom: 1px; font-size: 0.98em; padding: 6px 10px; border-radius: 6px; transition: background 0.15s, color 0.15s; }");
  client.println(".sidebar a.sub { margin-left:14px; font-size:0.92em; padding:5px 10px; border-left:2px solid #222b36; border-radius:0 6px 6px 0; }");   // v2.45: podmenu Modbus
  client.println(".sidebar a.active { background: #1c2530; color: #f3f4f6; font-weight: 600; }");
  client.println(".sidebar a:hover { background: #1c2530; color: #f9fafb; }");
  client.println(".main-content { margin-left: 230px; padding: 24px 28px; box-sizing: border-box; min-height: 100vh; background: #0f1216; color: #e5e7eb; }");
  client.println(".container { max-width: 680px; margin: 0 auto; background: #161b22; border: 1px solid #222b36; padding: 18px 24px; border-radius: 12px; box-shadow: none; }");
  // v2.19: elementy wspolne w wariancie A (pola, przyciski, tabele) - dotyczy wszystkich stron
  client.println("h2 { margin-top: 0; font-size: 1.2em; color: #f3f4f6; font-weight: 600; }");
  client.println("h3 { color: #e5e7eb; font-weight: 600; }");
  client.println(".main-content > h3 { margin: 0 0 18px 0; font-size: 1.35em; color: #f9fafb; }");
  client.println(".main-content > h3:has(+ .container h2) { display: none; }");  // v2.19: bez podwojnego tytulu (karta ma wlasny)
  client.println(".status-message { padding: 10px; margin: 12px 0; text-align: center; border-left: 3px solid; font-size: 0.98em; background: #161b22; border-radius: 6px; }");
  client.println(".status-normal { color: #86efac; border-left-color: #15803d; }");
  client.println(".status-warning { color: #fdba74; border-left-color: #fdba74; }");
  client.println(".status-error   { color: #fca5a5; border-left-color: #b91c1c; }");
  client.println("table { width: 100%; border-collapse: collapse; margin: 12px 0; font-size: 0.97em; color: #e5e7eb; }");
  client.println("th { color: #e5e7eb; }");
  client.println("td { padding: 10px 8px; vertical-align: middle; border-bottom: 1px solid #222b36; }");
  client.println("tr:last-child td { border-bottom: none; }");
  client.println(".relay-on  { color: #fdba74; font-weight: bold; }");
  client.println(".relay-off { color: #9ca3af; font-weight: bold; }");
  client.println(".timeCell  { text-align: right; width: 70px; color: #9ca3af; font-size: 0.9em; }");
  prUiCss(client);  // v2.20: przyciski, pola, tabele, odnosniki - jak na stronie glownej (jedna kopia, ui_style.cpp)
  // v2.49: jedna szerokosc kart na wszystkich stronach (wyzsza specyficznosc niz style poszczegolnych stron)
  client.println(".main-content > .container { max-width: 1100px !important; margin: 0 0 24px 0 !important; box-sizing: border-box; }");
  // v2.49: telefon / waski ekran - menu zwijane (☰), tresc na cala szerokosc
  client.println(".mbar { display: none; }");
  client.println("@media (max-width: 800px) {");
  client.println(".mbar { display: flex; align-items: center; gap: 10px; position: fixed; top: 0; left: 0; right: 0; height: 44px; background: #12161c; border-bottom: 1px solid #1f2630; z-index: 60; padding: 0 12px; box-sizing: border-box; color: #f3f4f6; font-weight: 600; }");
  client.println(".mbar button { background: #1e2733; border: 1px solid #334155; color: #e5e7eb; border-radius: 6px; font-size: 1.25em; padding: 2px 11px; cursor: pointer; }");
  client.println(".sidebar { transform: translateX(-100%); transition: transform .2s; z-index: 70; width: 260px; }");
  client.println(".sidebar.open { transform: none; box-shadow: 0 0 0 100vmax rgba(0,0,0,.55); }");
  client.println(".main-content { margin-left: 0; padding: 56px 10px 16px 10px; }");
  client.println(".main-content > .container { padding: 14px 12px !important; overflow-x: auto; }");
  client.println("}");
  client.println(".footer { text-align: center; color: #9ca3af; margin-top: 24px; font-size: 0.9em; border-top: 1px solid #1f2630; padding-top: 14px; }");
  client.println(".checkbox-label { display: flex; align-items: center; gap: 8px; background: #1e2733; border: 1px solid #334155; padding: 6px 12px; border-radius: 7px; color: #e5e7eb; cursor: pointer; font-size: 0.95em; }");
  client.println(".checkbox-label input[type='checkbox'] { transform: scale(1.2); cursor: pointer; }");
  client.println(".checkbox-label.enabled { background: #14532d; border-color: #15803d; }");
  client.println(".checkbox-label.disabled { background: #450a0a; border-color: #b91c1c; }");
  client.println(".checkbox-label.disabled input[type='checkbox'] { cursor: not-allowed; }");

  // v2.06: dane nieaktualne (brak polaczenia / wygasla sesja) - wyszarzone
  client.println(".pr-stale .main-content { opacity: 0.55; }");
  client.println("#prConnBar { display:none; position:fixed; top:0; left:0; right:0; z-index:1000; padding:10px 14px; text-align:center; font-weight:bold; background:#450a0a; color:#fecaca; border-bottom:1px solid #b91c1c; }");
  client.println("#prConnBar a { color:#f9fafb; text-decoration:underline; }");
  client.println("</style>");
  // v2.06: wspolne funkcje stron z AJAX: pasek polaczenia i odswiezanie tylko w widocznej karcie
  client.println(F("<script>"
    "var prConnFails=0;"
    "function prConn(ok,status){var b=document.getElementById('prConnBar');if(!b)return;"
    "if(ok){prConnFails=0;b.style.display='none';document.body.classList.remove('pr-stale');return;}"
    "if(status===401){b.innerHTML='Sesja wygasła – dane na stronie są nieaktualne. <a href=\"/login\">Zaloguj się ponownie</a>';}"
    "else{prConnFails++;if(prConnFails<2)return;"
    "b.textContent='Brak połączenia z urządzeniem – dane na stronie mogą być nieaktualne. Ponawiam…';}"
    "b.style.display='block';document.body.classList.add('pr-stale');}"
    "function prVisible(){return document.visibilityState!=='hidden';}"
    "function prPoll(fn,ms){setInterval(function(){if(prVisible())fn();},ms);"
    "document.addEventListener('visibilitychange',function(){if(prVisible())fn();});}"
    "</script>"));
  client.println("</head><body>");
  client.println("<div id='prConnBar'></div>");
  client.println("<div class='mbar'><button type='button' id='mbarBtn' aria-label='Menu'>☰</button><span>PowerReset</span></div>");   // v2.49: menu na telefonie

  // v2.15: menu w grupach (Sterowanie / Logi / Ustawienia / System); nazwa miejsca pod tytulem
  client.println("<div class='sidebar'>");
  client.println("<h2>PowerReset</h2>");
  client.println("<div class='mplace'>" + (placeStr.length() ? prHtml(placeStr) + " · " : String("")) + "v" + String(firmwareVersion) + "</div>");  // v2.18
  // v2.49: grupy Sterowanie / Konfiguracja / Dziennik / System; Modbus z podmenu (v2.45), nazwy bez zbieznosci
  client.println("<div class='mgrp'>Sterowanie</div>");
  client.println("<a href='/'>Strona główna</a>");
  client.println("<a href='/inputs'>Wejścia i monitor</a>");  // v2.43
  client.println("<a href='/modbus'>Modbus RS485 (MODIG)</a>");  // v2.21 / v2.45
  // v2.45: jedna pozycja "Modbus RS485" z podmenu (widoczne na stronach /modbus* i /ping)
  client.println("<div id='mdSub' style='display:none'>"
                 "<a class='sub' href='/modbus/times'>Czasy i limity</a>"
                 "<a class='sub' href='/ping'>Nadzór ping</a>"
                 "<a class='sub' href='/modbus/settings'>Ustawienia</a></div>");   // v2.47: Nadzor ping pod MODIG
  client.println("<div class='mgrp'>Konfiguracja</div>");
  client.println("<a href='/changeAllLinks'>Opisy i nazwy</a>");
  client.println("<a href='/settings'>Czasy i limity przekaźników</a>");  // v2.17 / v2.49
  client.println("<a href='/czas'>Czas i NTP</a>");
  client.println("<a href='/changeNet'>Sieć i HTTPS</a>");   // v2.49
  client.println("<div class='mgrp'>Dziennik</div>");
  client.println("<a href='/logs'>Logi</a>");
  client.println("<a href='/logBackups'>Kopie logów</a>");
  client.println("<a href='/syslog'>Serwery logów</a>");   // v2.62
  client.println("<div class='mgrp'>System</div>");
  client.println("<a href='/changeAuth'>Konto i sesje</a>");   // v2.48
  client.println("<a href='/diagnostyka'>Stan systemu</a>");
  client.println("<a href='/updateFirmware'>Firmware i kopia ustawień</a>");   // v2.48
  client.println("<a href='/about'>O programie</a>");
  client.println("<hr style='margin:14px 0 10px 0; border-color:#222b36;'>");
  client.println("<div id='logoutTimer' style='color:#9ca3af; font-size:0.85em; margin:0 0 6px 10px;'></div>");
  client.println("<a href='/logout' style='color:#fca5a5; font-weight:600;'>Wyloguj</a>");
  client.println("</div>");

  // v2.06: podswietlenie biezacej zakladki (wczesniej zawsze "Strona glowna")
  client.println(F("<script>(function(){var p=location.pathname;var a=document.querySelectorAll('.sidebar a');"
                   "var best=-1,bl=-1;for(var i=0;i<a.length;i++){var h=a[i].getAttribute('href');"
                   "if(h===p||(h!=='/'&&h!=='/logout'&&p.indexOf(h)===0&&!/[A-Za-z]/.test(p.charAt(h.length)))){if(h.length>bl){bl=h.length;best=i;}}}"
                   "if(best>=0)a[best].classList.add('active');"
                   "if(p.indexOf('/modbus')===0||p.indexOf('/ping')===0){var s=document.getElementById('mdSub');if(s)s.style.display='block';}})();</script>"));
  // v2.49: przycisk menu na wąskich ekranach (klik poza menu je zamyka)
  client.println(F("<script>(function(){var b=document.getElementById('mbarBtn'),s=document.querySelector('.sidebar');if(!b||!s)return;"
                   "b.onclick=function(e){e.stopPropagation();s.classList.toggle('open');};"
                   "document.addEventListener('click',function(e){if(s.classList.contains('open')&&!s.contains(e.target))s.classList.remove('open');});})();</script>"));
  client.println("<script>");
  client.println("let logoutTimeout = null;");
  client.println("const AUTO_LOGOUT_MS = 30*60*1000;");  // 30 minut
  client.println("let timeLeft = AUTO_LOGOUT_MS / 1000;");
  client.println("function resetAutoLogout() {");
  client.println("  timeLeft = AUTO_LOGOUT_MS / 1000;");
  client.println("  if (logoutTimeout) clearTimeout(logoutTimeout);");
  client.println("  logoutTimeout = setTimeout(function() {");
  client.println("    alert('Z powodu bezczynności nastąpi automatyczne wylogowanie.');");
  client.println("    location.href = '/logout';");
  client.println("  }, AUTO_LOGOUT_MS);");
  client.println("}");
  client.println("function showTimer() {");
  client.println("  let min = Math.floor(timeLeft / 60);");
  client.println("  let sec = (timeLeft % 60).toString().padStart(2, '0');");
  client.println("  const el = document.getElementById('logoutTimer');");
  client.println("  if (el) el.innerText = 'Wylogowanie za: ' + min + 'm ' + sec + 's';");
  client.println("  if(timeLeft > 0) { timeLeft--; setTimeout(showTimer, 1000); }");
  client.println("}");
  client.println("['click', 'mousemove', 'keydown', 'touchstart'].forEach(ev => document.addEventListener(ev, resetAutoLogout));");
  client.println("resetAutoLogout();");
  client.println("showTimer();");
  client.println("</script>");


  // Początek głównej zawartości
  client.println("<div class='main-content'>");
  if (title.length()) client.println("<h3>" + title + "</h3>");

}



void sendCommonHtmlFooter(HttpConn &client) {
  //client.println("<p><a href='/' style='color:#7dd3fc;'><- powrót></a></p>");
  client.println("</div>");  // koniec .container
  // v2.15: strony bez tytulu biora go z pierwszego naglowka (karta przegladarki, historia)
  client.println(F("<script>(function(){if(document.title.indexOf(' | ')>=0)return;"
                   "var h=document.querySelector('.main-content h2,.main-content h1');"
                   "if(h&&h.textContent.trim())document.title=h.textContent.trim().substring(0,60)+' | '+document.title;})();</script>"));
  // v2.01: bez NTP panel podaje urzadzeniu czas komputera (UTC, niezalezny od strefy).
  if (g_timeSource != PR_TS_NTP) {
    client.println(F("<script>(function(){try{fetch('/api/time',{method:'POST',headers:{'Content-Type':'application/x-www-form-urlencoded'},"
                     "body:'epoch='+Math.floor(Date.now()/1000)});}catch(e){}})();</script>"));
  }
  client.println("</body></html>");
}

// v2.01: POST /api/time  epoch=<sekundy UTC>  (po zalogowaniu; tresc odczytana centralnie - R6)
void handleApiTime_POST(HttpConn &client) {
  String v = getBodyParam(g_httpBody, "epoch");
  long long e = atoll(v.c_str());
  bool ok = v.length() > 0 && prTimeSet((time_t)e, PR_TS_BROWSER, "przegladarka " + client.remoteIP().toString());
  client.println(ok ? "HTTP/1.1 200 OK" : "HTTP/1.1 409 Conflict");
  client.println("Content-Type: application/json");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println();
  client.print("{\"ok\":");
  client.print(ok ? "true" : "false");
  client.print(",\"time\":\"" + prNowStr() + "\",\"source\":\"" + String(prTimeSourceName(g_timeSource)) + "\"}");
}








// void handleClientConnection(HttpConn &client) {
//   Serial.println(F("Nowe połączenie HTTP"));

//   String request = client.readStringUntil('\r');
//   client.flush();

//   // Routing żądań
//   if (request.indexOf("GET / ") != -1) {
//     sendDiagnosticPage(client);
//   } else if (request.indexOf("GET /about") != -1) {
//     handleAboutSmart(client);
//   } else if (request.indexOf("GET /system.json") != -1) {
//     sendSystemJSON(client);
//   } else if (request.indexOf("GET /serial.txt") != -1) {
//     sendSerialText(client);
//   } else if (request.indexOf("GET /network.json") != -1) {
//     sendNetworkJSON(client);
//   } else if (request.indexOf("GET /command?") != -1) {
//     handleCommandRequest(client, request);
//   }

//   delay(10);  // Krótkie opóźnienie dla stabilności
//   client.stop();
//   Serial.println(F("Połączenie zamknięte"));
// }
// --- nowa, nieblokująca wersja z Twoim routingiem ---

// v2.06: jedna linia o stanie synchronizacji czasu (strona glowna, Diagnostyka)
// v2.60: ostatnia proba synchronizacji + osiagalnosc serwerow SNTP (ostatnie 8 zapytan kazdego serwera)
String prNtpDetailsHtml() {
  String h;
  String t = prNtpTryTime();
  if (t.length())
    h += "<p style='margin:4px 0; color:#9ca3af;'>Ostatnia próba wymuszona: " + prHtml(t) + " – " +
         (prNtpTryOk() ? "<span style='color:#86efac;'>OK</span>" : "<span style='color:#fdba74;'>brak odpowiedzi</span>") +
         " (serwer " + prHtml(prNtpTryServer()) + ")</p>";
  String rows;
  for (uint8_t i = 0; i < 3; i++) {
    const char *nm = esp_sntp_getservername(i);
    if (!nm || !nm[0]) continue;
    uint8_t r = esp_sntp_getreachability(i);
    int k = __builtin_popcount(r);
    rows += String("<li>") + prHtml(String(nm)) + " – " +
            (r ? "<span style='color:#86efac;'>odpowiada (" + String(k) + " z 8 ostatnich zapytań)</span>"
               : String("<span style='color:#fdba74;'>brak odpowiedzi</span>")) + "</li>";
  }
  if (rows.length())
    h += "<p style='margin:6px 0 2px; color:#9ca3af;'>Serwery czasu (SNTP):</p><ul style='margin:0 0 6px 18px; color:#9ca3af;'>" + rows + "</ul>";
  return h;
}

String prNtpStatusHtml() {
  String last = prTimeLastNtpStr();
  if (g_timeSource == PR_TS_NTP) {
    return "<span style='color:#86efac;'>Czas z NTP – ostatnia synchronizacja: " + last + "</span>";
  }
  String src = String(prTimeSourceName(g_timeSource));
  String txt = "<span style='color:#fdba74; font-weight:bold;'>Brak synchronizacji NTP</span>"
               "<span style='color:#9ca3af;'> – czas urządzenia: " + src;
  if (last.length()) txt += "; ostatnio NTP: " + last;
  txt += "</span>";
  return txt;
}

// v2.44: zakladka "Przeglad" strony "Stan systemu"
void prSysOverviewBody(HttpConn &client) {

  // --- AKTUALNY CZAS na górze pod nagłówkiem ---
  // --- Panel z czasem, synchronizacją NTP, przyciskiem i wersją ---
  client.println("<div style='margin:18px 0 0 0; background:#13171d; border:1px solid #222b36; padding:10px 18px; border-radius:12px; color:#e5e7eb;'>");

  String currentDateTime = getCurrentDateTime();  // Twoja funkcja zwracająca sformatowany czas
  client.print("<span id='currentTime' style='color:#e5e7eb;'>Aktualny czas: ");
  client.print(currentDateTime);
  client.println("</span>");

  // v2.06: stan NTP z zegara urzadzenia (lastSyncEpochTime nigdy nie byl ustawiany,
  // wiec zawsze bylo "Brak synchronizacji NTP!")
  client.println("<br>" + prNtpStatusHtml());

  // Przycisk synchronizacji
  client.println("<form method='POST' action='/syncTime' style='display:inline; margin-left:16px;'>"
                 "<button type='submit' class='btn-small' style='margin-left:16px;'>Synchronizuj teraz</button></form>");

  // Wersja firmware
  client.println("<span style='margin-left:30px; color:#9ca3af; font-size:0.92em;'>"
                 "Wersja: v<span id='firmwareVer'>"
                 + String(firmwareVersion) + "</span></span>");

  client.println("</div>");



  // --- Panel systemowy ---
  client.println("<div class='panel' style='margin-bottom:0px; padding:-4px 8px -10px 8px;'>");
  client.println("<style>.diagT td:first-child{color:#9ca3af;white-space:nowrap;width:150px}.diagT td{border-bottom:1px solid #1f2630}</style><table class='diagT' style='width:100%; background:#13171d; border:1px solid #222b36; color:#e5e7eb; border-radius:12px;'>");

  unsigned long uptimeSec = millis() / 1000UL;
  client.print("<tr><td>Czas pracy</td><td>");
  if (uptimeSec >= 86400UL) {  // v2.42: dni, gdy urzadzenie dziala dluzej niz dobe
    client.print(uptimeSec / 86400UL);
    client.print(" d ");
  }
  client.print((uptimeSec % 86400UL) / 3600);
  client.print(" h ");
  client.print((uptimeSec % 3600) / 60);
  client.print(" m ");
  client.print(uptimeSec % 60);
  client.println(" s</td></tr>");

  client.print("<tr><td>Wersja FW</td><td>");
  client.print(firmwareVersion);
  client.println("</td></tr>");

  client.print("<tr><td>RAM dostępna</td><td>");   // v2.42: w KB (wczesniej surowe bajty)
  client.printf("%.1f KB", ESP.getFreeHeap() / 1024.0);
  client.println("</td></tr>");
  client.print("<tr><td>RAM min.</td><td>");
  client.printf("%.1f KB", ESP.getMinFreeHeap() / 1024.0);
  client.println("</td></tr>");

  client.print("<tr><td>Wielkość Flash</td><td>");
  client.print(ESP.getFlashChipSize() / (1024UL * 1024UL));
  client.println(" MB</td></tr>");
  client.print("<tr><td>Tryb Flash</td><td>");
  client.print(ESP.getFlashChipMode() == FM_QIO ? "QIO" : ESP.getFlashChipMode() == FM_DIO ? "DIO"
                                                                                           : "Inny");
  client.println("</td></tr>");

  size_t total = SPIFFS.totalBytes(), used = SPIFFS.usedBytes();
  client.print("<tr><td>SPIFFS</td><td>");
  client.print(used / 1024);
  client.print(" KB / ");
  client.print(total / 1024);
  client.println(" KB</td></tr>");

  client.print("<tr><td>MAC Ethernet</td><td>");
  byte mac[6];
  Ethernet.MACAddress(mac);
  client.printf("%02X:%02X:%02X:%02X:%02X:%02X", mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  client.println("</td></tr>");

  client.print("<tr><td>Adres IP</td><td>");
  client.print(Ethernet.localIP());
  client.println("</td></tr>");

  client.println("</table>");
  client.println("</div>");

  // v2.13: ustawienia czasu przeniesione do zakladki "Czas i NTP" (stara lista UTC-2..UTC+3
  // i martwe "Ustawienia odswiezania stron" usuniete)
  client.println("<div class='panel' style='margin-bottom:14px; padding:16px 10px;'>");
  client.println("<div class='naglowek-panelu'>Synchronizacja czasu (NTP)</div>");
  client.println("<p style='margin:6px 0;'>" + prNtpStatusHtml() + "</p>");
  client.println("<p style='margin:6px 0;'><a href='/czas' style='color:#7dd3fc;'>Ustawienia: Czas i NTP →</a></p>");
  client.println("</div>");

  // --- Panel narzędzi ---
  // client.println("<div class='panel' style='margin-bottom:10px; padding:12px;'>");
  // client.println("<div class='naglowek-panelu'>Narzędzia</div>");
  // client.println("<script>");
  // client.println("function wykonajAkcje(akcja) {");
  // client.println("  if(akcja === 'restart' && !confirm('Na pewno zrestartować?')) return;");
  // client.println("  window.location.href = '/komenda?cmd=' + encodeURIComponent(akcja);");
  // client.println("}");
  // client.println("</script>");
  // client.println("<button class='prim' style='margin-right:10px;' onclick='location.reload()'>Odśwież</button>");
  // client.println("<button class='prim' style='margin-right:10px;' onclick='wykonajAkcje(\"restart\")'>Restart</button>");
  // client.println("</div>");

}

// v2.44: "Stan systemu" = Diagnostyka + Watchdog i pliki + Statystyki w zakladkach jednej strony
void sendDiagnosticPage(HttpConn &client) {
  sendCommonHtmlHeader(client, "");
  sendMainContainerBegin(client, "Stan systemu");
  client.println("<style>.sysTabs{display:flex;gap:8px;flex-wrap:wrap;margin:0 0 14px 0}"
                 ".sysTabs button{background:#1c2530;color:#9ca3af;border:1px solid #222b36;border-radius:8px;padding:8px 18px;cursor:pointer;font-size:1em}"
                 ".sysTabs button.on{background:#0e7490;color:#fff;border-color:#0e7490}</style>");
  client.println("<div class='sysTabs'>"
                 "<button type='button' data-t='over'>Przegląd</button>"
                 "<button type='button' data-t='watchdog'>Watchdog i pliki</button>"
                 "<button type='button' data-t='stats'>Statystyki</button>"
                 "<button type='button' data-t='modbus'>Modbus</button></div>");
  client.println("<div class='sysTab' id='tab-over'>");
  prSysOverviewBody(client);
  client.println("</div><div class='sysTab' id='tab-watchdog' style='display:none'>");
  prSysWatchdogBody(client);
  client.println("</div><div class='sysTab' id='tab-stats' style='display:none'>");
  prSysStatsBody(client);
  client.println("</div><div class='sysTab' id='tab-modbus' style='display:none'>");
  prSysModbusBody(client);
  client.println("</div>");
  client.println("<script>(function(){var T=['over','watchdog','stats','modbus'];"
                 "function show(t){if(T.indexOf(t)<0)t='over';"
                 "for(var i=0;i<T.length;i++){document.getElementById('tab-'+T[i]).style.display=T[i]==t?'':'none';}"
                 "if(t=='modbus'&&window.mdsUpd)window.mdsUpd();"
                 "var b=document.querySelectorAll('.sysTabs button');"
                 "for(var j=0;j<b.length;j++){b[j].className=b[j].getAttribute('data-t')==t?'on':'';}}"
                 "var b=document.querySelectorAll('.sysTabs button');"
                 "for(var j=0;j<b.length;j++){b[j].onclick=function(){var t=this.getAttribute('data-t');"
                 "history.replaceState(null,'',t=='over'?'#':'#'+t);show(t);};}"
                 "show(location.hash.replace('#',''));"
                 "window.addEventListener('hashchange',function(){show(location.hash.replace('#',''));});})();</script>");
  client.println("</div>");  // zamknięcie .container z sendMainContainerBegin
  sendCommonHtmlFooter(client);
}

//==================================================================================//
//                                                                                  //
//==================================================================================//


// Funkcje pomocnicze















// Funkcje pomocnicze






void logUpdateError(const String &reason) {
  File logFile = SPIFFS.open("/update.log", "a");
  if (logFile) {
    logFile.printf("Nieudana aktualizacja: %s\n", reason.c_str());
    logFile.close();
    prTrimTail("/update.log", PR_UPDATE_LOG_MAX, PR_UPDATE_LOG_KEEP);  // R7
  }
}

// R6: wysylanie pliku blokami po 512 B (szybciej niz bajt po bajcie) z karmieniem watchdoga.
void streamFileToClient(HttpConn &client, File &file) {
  uint8_t buf[512];
  while (file.available()) {
    size_t n = file.read(buf, sizeof(buf));
    if (n == 0) break;
    if (client.write(buf, n) != n) break;  // klient sie rozlaczyl
    wdtFeed();
  }
}



void sendLogBackupViewPage(HttpConn &client, const String &fileName) {
  String cleanFileName = fileName;
  int spaceIdx = cleanFileName.indexOf(' ');
  if (spaceIdx > 0) cleanFileName = cleanFileName.substring(0, spaceIdx);
  if (cleanFileName.startsWith("/")) cleanFileName = cleanFileName.substring(1);
  if (!prFileReadAllowed(cleanFileName)) {  // v2.52: tylko pliki tekstowe o bezpiecznej nazwie
    addLog("[WARN] Odrzucono podglad pliku spoza logow: " + prSafeUserName(cleanFileName) + " – " + client.remoteIP().toString());
    sendNotFound(client);
    return;
  }

  std::vector<String> backups = getSortedLogBackups();
  for (auto &f : backups)
    if (f.startsWith("/")) f = f.substring(1);

  int currentIndex = -1;
  for (int i = 0; i < backups.size(); ++i) {
    if (backups[i] == cleanFileName) {
      currentIndex = i;
      break;
    }
  }
  String path = "/" + cleanFileName;

  sendCommonHtmlHeader(client, "Kopia logu");
  sendMainContainerBegin(client, "Kopia logu");

  // --- Pasek nawigacji ---
  client.println("<div style='margin-bottom:16px; display:flex; gap:10px; flex-wrap:wrap;'>");
  client.println("<a class='btn prim' href='/logBackups'>← Wszystkie kopie logów</a>");
  client.println("<a class='btn' href='/logs'>Logi główne</a>");
  if (currentIndex > 0) {
    client.println("<a class='btn' href='/viewLogBackup?file=" + backups[currentIndex - 1] + "'>⟵ Poprzedni</a>");
  } else {
    client.println("<span class='btn' style='opacity:.45; pointer-events:none;'>⟵ Poprzedni</span>");
  }
  if (currentIndex >= 0 && currentIndex < (int)backups.size() - 1) {
    client.println("<a class='btn' href='/viewLogBackup?file=" + backups[currentIndex + 1] + "'>Następny ⟶</a>");
  } else {
    client.println("<span class='btn' style='opacity:.45; pointer-events:none;'>Następny ⟶</span>");
  }
  if (!backups.empty() && currentIndex != backups.size() - 1) {
    client.println("<a class='btn' href='/viewLogBackup?file=" + backups.back() + "'>Ostatni</a>");
  } else {
    client.println("<span class='btn' style='opacity:.45; pointer-events:none;'>Ostatni</span>");
  }
  client.println("</div>");

  // Nazwa i Download
  client.println("<p style='margin:0 0 12px 0; word-break:break-all; color:#9ca3af;'>Plik: <b style='color:#e5e7eb;'>" + cleanFileName + "</b></p>");
  client.println("<a class='btn okb' href='/downloadLogBackup?file=" + cleanFileName + "' style='display:inline-block; margin-bottom:16px;'>Pobierz plik</a>");

  // --- Zawartość loga ---
  File file = SPIFFS.open(path, FILE_READ);
  if (!file || file.size() == 0) {
    client.println("<p style='color:#fca5a5; font-size:1.2em;'>Błąd otwarcia pliku lub plik pusty!</p>");
    Serial.println("[DEBUG][sendLogBackupViewPage] Błąd otwarcia pliku lub plik pusty! path=" + path);
  } else {
    // Zwracamy zawartość pliku w stylowym pre
    client.println("<pre style='max-height:450px; min-height:140px; overflow-y:auto; background:#0f1216; color:#e5e7eb; padding:20px 18px; border-radius:8px; font-size:13px; border:1px solid #222b36;'>");
    while (file.available()) {
      String line = file.readStringUntil('\n');
      client.println(prHtml(line));  // v2.05: encje HTML; println - wczesniej linie sklejaly sie w jedna
    }
    client.println("</pre>");
    file.close();
  }

  client.println("</div>");
  sendCommonHtmlFooter(client);
}




void handleDownloadLogBackup_GET(HttpConn &client, const String &fileParamRaw) {
  String filename = fileParamRaw;
  filename.trim();
  int sp = filename.indexOf(' ');
  if (sp >= 0) filename = filename.substring(0, sp);
  if (!filename.startsWith("/")) filename = "/" + filename;
  if (!prFileReadAllowed(filename.substring(1))) {  // v2.52: tylko pliki tekstowe o bezpiecznej nazwie
    addLog("[WARN] Odrzucono pobieranie pliku spoza logow: " + prSafeUserName(filename.substring(1)) + " – " + client.remoteIP().toString());
    sendNotFound(client);
    return;
  }

  File file = SPIFFS.open(filename, FILE_READ);
  if (!file) {
    client.println("HTTP/1.1 404 Not Found\r\nContent-Type: text/html\r\n\r\n");
    client.println("<h2>Błąd: plik nie istnieje!</h2>");
    return;
  }

  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/plain; charset=UTF-8");
  client.println("X-Content-Type-Options: nosniff");  // v2.05
  client.println("Content-Disposition: attachment; filename=\"" + prCleanFileName(filename.substring(1)) + "\"");
  client.println();

  streamFileToClient(client, file);
  file.close();
}



// Obsługa POST kasowania pliku (działa dla backup, log.txt, login_history.txt itd.)
void handleDeleteLogBackup_POST(HttpConn &client, const String &body) {
  String fname = getParamValue(body, "file");
  fname = urlDecode(fname);  // Najważniejsze!
  if (!fname.startsWith("/")) fname = "/" + fname;
  if (!prLogFileAllowed(fname.substring(1))) {  // v2.52: tylko kopie logow i pliki logow
    addLog("[WARN] Odrzucono usuwanie pliku spoza logow: " + prSafeUserName(fname.substring(1)) + " – " + client.remoteIP().toString());
  } else if (SPIFFS.exists(fname)) {
    if (SPIFFS.remove(fname)) {
      addLog("[INFO] Usunięto plik logów: " + fname);
    } else {
      addLog("[WARN] Błąd usuwania pliku: " + fname);
    }
  } else {
    addLog("[WARN] Próba usunięcia nieistniejącego pliku: " + fname);
  }
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /logBackups");
  client.println();
}

void sendLogBackupsPage_GET(HttpConn &client) {
  prTrimSmallLogs();  // R7 (log.txt nie jest przycinany - ma swoja kopie przy 16 KB)

  sendCommonHtmlHeader(client, "Kopie logów");
  sendMainContainerBegin(client, "Kopie logów");

  client.println("<div style='margin-bottom:18px;display:flex;gap:10px;flex-wrap:wrap;'>");
  client.println("<a class='btn' href='/logs'>Logi główne</a>");
  client.println("</div>");

  client.println("<table style='width:100%; border-collapse:collapse; background:#13171d;'>");
  client.println("<tr style='background:#1c2530;'><th style='padding:8px;'>Nazwa pliku</th><th style='padding:8px;'>Rozmiar</th><th style='padding:8px;'>Podgląd</th><th style='padding:8px;'>Pobierz</th><th style='padding:8px;'>Usuń</th><th style='padding:8px;'>Zmień nazwę</th></tr>");

  // --- Wylistuj pliki backupów logów ---
  File root = SPIFFS.open("/");
  File file = root.openNextFile();
  bool found = false;
  while (file) {
    String name = file.name();
    if (name.startsWith("/")) name = name.substring(1);
    // v2.15: takze kopie historii logowan (login_history_backup_*) - wczesniej niewidoczne
    if ((name.startsWith("log_backup_") || name.startsWith("login_history_backup_")) && name.endsWith(".txt")) {
      found = true;
      client.println("<tr>");
      // Nazwa pliku
      client.print("<td style='padding:8px;word-break:break-all;'>");
      client.print(name);
      client.println("</td>");
      // Rozmiar pliku
      client.print("<td style='padding:8px; text-align:right; color:#cbd5e1;'>");
      client.print(file.size());
      client.println(" B</td>");
      // Podgląd jako przycisk
      client.print("<td style='padding:8px; text-align:center;'>");
      client.print("<form method='GET' action='/viewLogBackup' style='display:inline;'>");
      client.print("<input type='hidden' name='file' value=\"" + name + "\">");
      client.print("<button class='prim' type='submit'>Podgląd</button>");
      client.print("</form>");
      client.println("</td>");
      // Pobierz jako przycisk
      client.print("<td style='padding:8px; text-align:center;'>");
      client.print("<form method='GET' action='/downloadLogBackup' style='display:inline;'>");
      client.print("<input type='hidden' name='file' value=\"" + name + "\">");
      client.print("<button class='okb' type='submit'>Pobierz</button>");
      client.print("</form>");
      client.println("</td>");
      // Usuń jako przycisk
      client.print("<td style='padding:8px; text-align:center;'>");
      client.print("<form method='POST' action='/deleteLogBackup' style='display:inline;' onsubmit='return confirm(\"Na pewno usunąć kopię?\");'>");
      client.print("<input type='hidden' name='file' value=\"" + name + "\">");
      client.print("<button class='danger' type='submit'>Usuń</button>");
      client.print("</form>");
      client.println("</td>");
      // Zmień nazwę jako przycisk
      client.print("<td style='padding:8px; text-align:center;'>");
      client.print("<form method='POST' action='/renameLogBackup' style='display:inline;'>");
      client.print("<input type='hidden' name='oldfile' value=\"" + name + "\">");
      client.print("<input type='text' name='newfile' placeholder='Nowa nazwa' style='width:110px;' oninput=\"this.form.querySelector('button').disabled=!this.value.trim()\">");
      client.print("<button class='prim' type='submit' disabled style='margin-left:4px;'>Zmień</button>");
      client.print("</form>");
      client.println("</td>");
      client.println("</tr>");
    }
    file = root.openNextFile();
  }
  root.close();

  // --- Dodaj pliki główne logów z rozmiarem ---
  const char *extraFiles[] = { "/log.txt", "/login_history.txt", "/errors.log" };
  for (int i = 0; i < 3; i++) {
    String name = extraFiles[i];
    if (SPIFFS.exists(name)) {
      File f = SPIFFS.open(name, FILE_READ);
      size_t size = f ? f.size() : 0;
      if (f) f.close();
      client.println("<tr>");
      // Nazwa pliku
      client.print("<td style='padding:8px;word-break:break-all;'>");
      client.print(name.substring(1));  // bez ukośnika
      client.println("</td>");
      // Rozmiar pliku
      client.print("<td style='padding:8px; text-align:right; color:#cbd5e1;'>");
      client.print(size);
      client.println(" B</td>");
      // Podgląd jako przycisk
      client.print("<td style='padding:8px; text-align:center;'>");
      client.print("<form method='GET' action='/viewLogBackup' style='display:inline;'>");
      client.print("<input type='hidden' name='file' value=\"" + name.substring(1) + "\">");
      client.print("<button class='prim' type='submit'>Podgląd</button>");
      client.print("</form>");
      client.println("</td>");
      // Pobierz jako przycisk
      client.print("<td style='padding:8px; text-align:center;'>");
      client.print("<form method='GET' action='/downloadLogBackup' style='display:inline;'>");
      client.print("<input type='hidden' name='file' value=\"" + name.substring(1) + "\">");
      client.print("<button class='okb' type='submit'>Pobierz</button>");
      client.print("</form>");
      client.println("</td>");
      // Usuń jako przycisk
      client.print("<td style='padding:8px; text-align:center;'>");
      client.print("<form method='POST' action='/deleteLogBackup' style='display:inline;' ");
      client.print("onsubmit=\"return confirm('Na pewno usunąć plik " + name.substring(1) + "?') ");
      client.print("&& confirm('OSTRZEŻENIE: Ta operacja jest nieodwracalna!');\">");
      client.print("<input type='hidden' name='file' value='" + name + "'>");
      client.print("<button class='danger' type='submit'>Usuń</button>");
      client.print("</form>");
      client.println("</td>");
      // Zmień nazwę – nie pozwalamy na zmianę (wyłączone)
      client.print("<td style='padding:8px; text-align:center;'>-</td>");
      client.println("</tr>");
      found = true;
    }
  }

  if (!found) {
    client.println("<tr><td colspan='6' style='padding:18px;text-align:center;color:#9ca3af;'>Brak kopii logów.</td></tr>");
  }
  client.println("</table>");
  client.println("</div>");
  sendCommonHtmlFooter(client);
}




void handleRenameLogBackup_POST(HttpConn &client, const String &body) {
  // v2.05: nowa nazwa tylko z liter, cyfr, . _ - (nazwy plikow trafiaja na strone);
  // tylko kopie logow mozna zmieniac (nie log.txt, about.html, kopia ustawien).
  String oldFile = urlDecode(getParamValue(body, "oldfile"));
  String newFile = prCleanFileName(urlDecode(getParamValue(body, "newfile")));
  if (!oldFile.startsWith("/")) oldFile = "/" + oldFile;
  bool oldOk = oldFile.startsWith("/log_backup_") || oldFile.startsWith("/login_history_backup_");
  // v2.15: nowa nazwa zachowuje przedrostek kopii - inaczej plik znikal z listy "Kopie logow"
  String prefix = oldFile.startsWith("/login_history_backup_") ? "login_history_backup_" : "log_backup_";
  if (newFile.length() && !newFile.startsWith(prefix)) newFile = prefix + newFile;
  if (newFile.length() && !newFile.endsWith(".txt")) newFile += ".txt";
  if (oldOk && SPIFFS.exists(oldFile) && newFile.length() > 4 && newFile.endsWith(".txt") && !SPIFFS.exists("/" + newFile)) {
    if (SPIFFS.rename(oldFile, "/" + newFile))  // nowa nazwa zawsze zaczyna się od '/'
      addLog("[INFO] Zmieniono nazwę kopii logów: " + oldFile.substring(1) + " → " + newFile + " – " + client.remoteIP().toString());
  }
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /logBackups");
  client.println("Connection: close");
  client.println();
}


void handleDownloadLogFile(HttpConn &client, const String &filePath) {
  File file = SPIFFS.open(filePath, FILE_READ);
  if (!file) {
    client.println("HTTP/1.1 404 Not Found");
    client.println("Content-Type: text/plain");
    client.println();
    client.println("Nie znaleziono pliku!");
    return;
  }
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/plain");
  client.print("Content-Disposition: attachment; filename=\"");
  client.print(filePath.substring(1));  // "log.txt"
  client.println("\"");
  client.println("Connection: close");
  client.println();
  streamFileToClient(client, file);
  file.close();
}


// v2.43: dawny "Monitor systemu" jest czescia strony "Wejscia i monitor" (/inputs)
void sendPanelDiagnostyczny(HttpConn &client) {
  sendRedirect303(client, "/inputs");
}

void monitorInputsAndRelays() {
  static unsigned long lastUpdate = 0;
  unsigned long now = millis();

  // Aktualizuj co sekundę (lub dostosuj interwał do swoich potrzeb)
  if (now - lastUpdate >= 1000) {
    lastUpdate = now;

    // ----------- WEJŚCIA -----------
    for (int i = 0; i < ILOSC_WEJSC; i++) {
      int currentState = digitalRead(inputPins[i]);

      // Licz zmiany stanu
      if (currentState != prevInputStates[i]) {
        inputCycles[i]++;
        inputLastChange[i] = now;

        if (prevInputStates[i] == LOW && currentState == HIGH) {
          inputRisingEdges[i]++;
        }
        if (prevInputStates[i] == HIGH && currentState == LOW) {
          inputFallingEdges[i]++;
        }

        prevInputStates[i] = currentState;
      }

      // Licz czas aktywności i nieaktywności (w sekundach)
      if (currentState == HIGH) {
        inputActiveTime[i]++;
      } else {
        inputInactiveTime[i]++;
      }
    }

    // ----------- PRZEKAŹNIKI -----------
    for (int i = 0; i < NUM_RELAYS; i++) {
      int currentState = digitalRead(relayPins[i]);  // lub z tablicy stanów, jeśli nie używasz fizycznego odczytu

      // Licz zmiany stanu (cykle)
      if (currentState != prevRelayStates[i]) {
        if (currentState == HIGH) relayCycles[i]++;  // v2.15: liczba zalaczen (wczesniej kazda zmiana = 2 na cykl)
        relayLastChange[i] = now;

        prevRelayStates[i] = currentState;
      }

      // Licz czas aktywności i nieaktywności (w sekundach)
      if (currentState == HIGH) {
        relayActiveTime[i]++;
      } else {
        relayInactiveTime[i]++;
      }
    }
  }
}
const char *daysOfTheWeek[7] = { "Niedz", "Pon", "Wt", "Śr", "Czw", "Pt", "Sob" };

void logLoginAttemptToFile(const String &ip, bool success) {
  if (!enableLogFiles) return;  // Nie zapisuj jeśli flaga wyłączona!
  File file = SPIFFS.open("/login_history.txt", FILE_APPEND);
  if (file) {
    time_t now = time(nullptr);
    struct tm timeinfo;
    localtime_r(&now, &timeinfo);

    char buf[40];
    snprintf(buf, sizeof(buf), "%04d-%02d-%02d %02d:%02d:%02d",
             timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
             timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);

    String line = String(buf) + "|";
    line += daysOfTheWeek[timeinfo.tm_wday];
    line += "|admin|";  // zmień, jeśli masz różnych użytkowników!
    line += ip + "|";
    line += (success ? "OK" : "FAIL");
    line += "\n";
    file.print(line);
    file.close();  // R7: zamknij przed przycieciem
    backupAndClearLoginHistoryIfTooBig();
  }
}
void resetAllStats() {
  // Przekaźniki
  for (int i = 0; i < NUM_RELAYS; i++) {
    relayCycles[i] = 0;
    relayActiveTime[i] = 0;
    relayInactiveTime[i] = 0;
    relayLastChange[i] = 0;
  }
  // Wejścia
  for (int i = 0; i < ILOSC_WEJSC; i++) {
    inputCycles[i] = 0;
    inputRisingEdges[i] = 0;
    inputFallingEdges[i] = 0;
    inputActiveTime[i] = 0;
    inputInactiveTime[i] = 0;
    inputLastChange[i] = 0;
  }


  // Statystyki logowań
  loginAttempts = 0;
  failedLoginAttempts = 0;
  lastLoginTime = "-";
  lastLoginIP = "-";
  prZeroTotalUptime();  // v2.42
  prMdStatsReset();     // v2.46: statystyki Modbus
  // Dodatkowe statystyki? Dodaj tutaj!
}
///////////////////////--------------------------------------------------------------AJAX-----------
void handleResetStats_POST(HttpConn &client) {
  // v2.15: jedna funkcja zerujaca (wczesniej dwie rozne) i bez ruszania automatu resetu
  resetAllStats();
  addLog("[INFO] Wyzerowano statystyki – " + client.remoteIP().toString());
  client.println("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nOK");
}
void sendStatsApiJson(HttpConn &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: application/json; charset=UTF-8");
  client.println("Connection: close");
  client.println();

  client.print("{");

  client.print("\"deviceUptime\":");
  client.print(deviceUptime);
  client.print(",");
  client.print("\"totalUptime\":");
  client.print(totalUptime);
  client.print(",");
  client.print("\"deviceRestarts\":");
  client.print(deviceRestarts);
  client.print(",");
  client.print("\"lastRestartEpoch\":");
  // v2.42: moment startu = teraz - uptime (gdy czas znany); zapisana wartosc bywala nieaktualna lub z 1970
  client.print(prTimeIsValid() ? (unsigned long)time(nullptr) - deviceUptime : 0UL);
  client.print(",");

  // Przekaźniki
  client.print("\"relays\":[");
  for (int i = 0; i < NUM_RELAYS; i++) {
    if (i != 0) client.print(",");
    client.print("{\"name\":\"");
    client.print(escapeJson(prRelayName(i)));  // v2.15: numer + opis (wczesniej stale "Przekaznik N")
    client.print("\",\"cycles\":");
    client.print(relayCycles[i]);
    client.print(",\"active\":");
    client.print(relayActiveTime[i]);
    client.print("}");
  }
  client.print("],");

  // Wejścia
  client.print("\"inputs\":[");
  for (int i = 0; i < ILOSC_WEJSC; i++) {
    if (i != 0) client.print(",");
    client.print("{\"name\":\"");
    client.print(escapeJson(inputLabels[i]));
    client.print("\",\"cycles\":");
    client.print(inputCycles[i]);
    client.print(",\"active\":");
    client.print(inputActiveTime[i]);
    // v2.15: liczba awarii (spadkow HIGH->LOW) i czas w awarii
    client.print(",\"faults\":");
    client.print(inputFallingEdges[i]);
    client.print(",\"lowTime\":");
    client.print(inputInactiveTime[i]);
    client.print("}");
    // v2.15: USUNIETE "inputState[i] = currentState" - samo otwarcie Statystyk
    // przestawialo automat resetu wszystkich wejsc w spoczynek (przerywalo reset / blokade).
  }

  client.print("],");

  // Statystyki logowań
  client.print("\"loginAttempts\":");
  client.print(loginAttempts);
  client.print(",");
  client.print("\"failedLoginAttempts\":");
  client.print(failedLoginAttempts);
  client.print(",\"globalLocks\":");  // v2.59
  client.print(prGlobalLockCount());
  client.print(",");
  client.print("\"lastLoginTime\":\"");
  client.print(lastLoginTime);
  client.print("\",");
  client.print("\"lastLoginIP\":\"");
  client.print(lastLoginIP);
  client.print("\",");

  // Info system/sieć
  client.print("\"firmwareVersion\":\"");
  client.print(firmwareVersion);
  client.print("\",");
  client.print("\"firmwareDescription\":\"");
  client.print(firmwareDescription);
  client.print("\",");
  client.print("\"mac\":\"");
  client.print(formatMac(mac));
  client.print("\",");
  client.print("\"ip\":\"");
  client.print(ipToString(Ethernet.localIP()));
  client.print("\",");
  client.print("\"subnet\":\"");
  client.print(ipToString(Ethernet.subnetMask()));
  client.print("\",");
  client.print("\"gateway\":\"");
  client.print(ipToString(Ethernet.gatewayIP()));
  client.print("\",");
  client.print("\"dns\":\"");
  client.print(ipToString(Ethernet.dnsServerIP()));
  client.print("\"");

  client.print("}");
  client.println();
}

// Zwraca posortowaną listę backupów logów (najstarsze pierwsze)
std::vector<String> getSortedLogBackups() {
  // R7: ta sama kolejnosc co przy kasowaniu; nazwy bez "/" jak dotad (File::name()).
  std::vector<String> backups = prListLogBackups();
  for (auto &b : backups) b = b.substring(1);
  return backups;
}







// =============== LISTOWANIE PLIKÓW (POMOCNICZA) ===============
void listFilesInSPIFFS() {
  File root = SPIFFS.open("/");
  File file = root.openNextFile();
  while (file) {
    Serial.printf("  %s\t%d\n", file.name(), file.size());
    file.close();
    file = root.openNextFile();
  }
  root.close();
}


void backupAndClearLoginHistoryIfTooBig() {
  if (!enableLogFiles) return;  // Nie zapisuj jeśli flaga wyłączona!
  const char *filename = "/login_history.txt";
  File file = SPIFFS.open(filename, FILE_READ);

  if (!file) return;
  size_t size = file.size();
  file.close();

  if (size < LOGIN_HISTORY_MAX_SIZE) return;  // Plik nie za duży
  // R7: przyciecie w miejscu zamiast kolejnych plikow login_history_backup_*
  // (te nie byly nigdzie kasowane ani pokazywane).
  prTrimTail(filename, LOGIN_HISTORY_MAX_SIZE, PR_SMALL_LOG_KEEP);
  return;

  // Tworzymy nazwę backupu z datą/godziną lub kolejnym numerem
  time_t now = time(nullptr);
  struct tm timeinfo;
  localtime_r(&now, &timeinfo);
  char buf[40];
  snprintf(buf, sizeof(buf), "/login_history_backup_%04d%02d%02d_%02d%02d%02d.txt",
           timeinfo.tm_year + 1900, timeinfo.tm_mon + 1, timeinfo.tm_mday,
           timeinfo.tm_hour, timeinfo.tm_min, timeinfo.tm_sec);

  // Kopiujemy dane do backupu
  File src = SPIFFS.open(filename, FILE_READ);
  File dst = SPIFFS.open(buf, FILE_WRITE);
  if (src && dst) {
    uint8_t buffer[128];
    while (src.available()) {
      size_t n = src.read(buffer, sizeof(buffer));
      dst.write(buffer, n);
    }
    dst.close();
  }
  src.close();

  // Czyścimy plik główny
  SPIFFS.remove(filename);                           // usuń oryginał
  File cleared = SPIFFS.open(filename, FILE_WRITE);  // utwórz pusty plik
  cleared.close();

  Serial.printf("[LOGIN_HISTORY] Backup %s i wyczyszczenie login_history.txt (rozmiar był %d bajtów)\n", buf, size);
}





// void handleTestAlarm(HttpConn &client) {
//   addLog("[CRITICAL] Ręcznie wywołany testowy alarm!");

//   client.println("HTTP/1.1 200 OK");
//   client.println("Content-Type: text/html");
//   client.println("Connection: close");
//   client.println();
//   client.println("<html><body>");
//   client.println("<h1>Test alarmu wykonany pomyślnie</h1>");
//   client.println("<p>Za 5 sekund nastąpi przekierowanie...</p>");
//   client.println("<script>setTimeout(function(){ window.location='/'; }, 5000);</script>");
//   client.println("</body></html>");

//   // Symulacja krytycznego błędu (opcjonalne)
//   delay(30000);  // Celowe opóźnienie aby wywołać watchdog
// } //włącz do testów


void checkFilesystem() {
#ifdef ESP32
  if (!SPIFFS.begin(true)) {
    addLog("[CRITICAL] Błąd systemu plików!");
    ESP.restart();
  }
#endif
}

void saveRelayMode(int mode) {
  preferences.begin("relay_mode", false);
  preferences.putInt("mode", mode);
  preferences.end();
  relayMode = mode;
}

int getIntParam(const String &requestLine, const String &key) {
  int idx = requestLine.indexOf(key + "=");
  if (idx < 0) return -1;
  int start = idx + key.length() + 1;
  int end = requestLine.indexOf("&", start);
  if (end < 0) end = requestLine.length();
  return requestLine.substring(start, end).toInt();
}

String getBodyParam(const String &body, const String &key) {
  int idx = body.indexOf(key + "=");
  if (idx < 0) return "";
  int start = idx + key.length() + 1;
  int end = body.indexOf("&", start);
  if (end < 0) end = body.length();
  return urlDecode(body.substring(start, end));
}

// v2.15: opisy zapisywane w JEDNYM miejscu - NVS "inputdesc"/inputN i "linkdesc"/linkN
// (te, z ktorych czyta start). Wczesniej: edycja na stronie glownej -> pliki SPIFFS,
// strona "Wejscie" -> NVS "inputLabels", a start czytal "inputdesc" - nazwy wejsc ginely po restarcie.
void saveInputLabels() {
  preferences.begin("inputdesc", false);
  for (int i = 0; i < 4; i++) preferences.putString(("input" + String(i)).c_str(), inputLabels[i]);
  preferences.end();
}

void saveRelayDescriptions() {
  preferences.begin("linkdesc", false);
  for (int i = 0; i < 4; i++) {
    preferences.putString(("link" + String(i)).c_str(), linkDescriptions[i]);
    preferences.putString(("det" + String(i)).c_str(), linkDetails[i]);   // v2.38
  }
  preferences.end();
}

// Odczyt przy starcie. Kolejnosc: NVS (nowe miejsce) -> stare NVS "inputLabels" -> stare pliki
// SPIFFS -> wartosc domyslna. Znalezione w starym miejscu zapisujemy od razu w nowym.
static String prReadLine(File &f) { String l = f.readStringUntil('\n'); l.trim(); return l; }
void prLoadLabels() {
  String fileIn[4], fileLink[4];
  File f = SPIFFS.open("/inputLabels.txt", FILE_READ);
  if (f) { for (int i = 0; i < 4 && f.available(); i++) fileIn[i] = prReadLine(f); f.close(); }
  f = SPIFFS.open("/relayDescriptions.txt", FILE_READ);
  if (f) { for (int i = 0; i < 4 && f.available(); i++) fileLink[i] = prReadLine(f); f.close(); }

  bool migIn = false, migLink = false;
  Preferences old;
  old.begin("inputLabels", true);
  preferences.begin("inputdesc", true);
  for (int i = 0; i < 4; i++) {
    String k = "input" + String(i), ko = "inputLabel" + String(i), v;
    if (preferences.isKey(k.c_str())) v = preferences.getString(k.c_str(), "");
    else if (old.isKey(ko.c_str())) { v = old.getString(ko.c_str(), ""); migIn = true; }
    else if (fileIn[i].length()) { v = fileIn[i]; migIn = true; }
    v = prCleanText(v);
    inputLabels[i] = prCleanText(v.length() ? v : "Wejście " + String(i + 1));
  }
  preferences.end();
  old.end();

  preferences.begin("linkdesc", true);
  for (int i = 0; i < 4; i++) {
    String k = "link" + String(i), v;
    if (preferences.isKey(k.c_str())) v = preferences.getString(k.c_str(), "");
    else if (fileLink[i].length()) { v = fileLink[i]; migLink = true; }
    v = prCleanText(v);
    linkDescriptions[i] = prCleanText(v.length() ? v : String("Brak opisu"));
    linkDetails[i] = prCleanText(preferences.getString(("det" + String(i)).c_str(), ""), PR_DETAIL_MAX);   // v2.38
  }
  preferences.end();

  if (migIn) { saveInputLabels(); addLog("[INFO] Nazwy wejść przeniesione do pamięci ustawień (v2.15)"); }
  if (migLink) { saveRelayDescriptions(); addLog("[INFO] Opisy przekaźników przeniesione do pamięci ustawień (v2.15)"); }
}



void saveSystemSettings() {
  preferences.begin("system", false);  // tryb zapisu!
  preferences.putBool("autoreset", autoResetEnabled);

  for (int i = 0; i < 4; i++) {
    String key = "monitor" + String(i);
    preferences.putBool(key.c_str(), inputMonitoringEnabled[i]);
    Serial.printf("SAVE: %s = %s\n", key.c_str(), inputMonitoringEnabled[i] ? "true" : "false");
    Serial.printf("SAVE: autoreset = %s\n", autoResetEnabled ? "true" : "false");
  }
  preferences.end();
}

// v2.50: lista rzeczy wymagajacych uwagi (logika w attention.h)
void sendApiAttention(HttpConn &client) {
  PrAttIn in;
  in.nIn = 4;
  for (int i = 0; i < 4; i++) {
    in.inName[i] = inputLabels[i];
    in.inState[i] = 0;
    if (!prInputWatched(i)) continue;
    InputViewState v = getInputViewState(i);
    if (v == VIEW_MAX_ATTEMPTS) in.inState[i] = 2;
    else if (v == VIEW_WAITING_1MIN || v == VIEW_DO_RESET) in.inState[i] = 1;
  }
  bool pe; int pn, pb, pr;
  prPingCounts(pe, pn, pb, pr);
  in.pingEn = pe; in.pingBlocked = pb; in.pingRetry = pr;
  in.ntpOk = (g_timeSource == PR_TS_NTP);
  in.otaTrial = (prOtaGuardState() == PR_OTA_TRIAL);
  in.mdEn = prModbusEnabled();
  in.mdDown = in.mdEn && !prMdOnline() && prMdLinkState() == 2;
  esp_reset_reason_t rr = esp_reset_reason();
  in.recentCrash = (deviceUptime < 3600) && (rr == ESP_RST_PANIC || rr == ESP_RST_INT_WDT || rr == ESP_RST_TASK_WDT || rr == ESP_RST_WDT || rr == ESP_RST_BROWNOUT);
  in.crashReason = getResetReason();
  in.spiffsFull = SPIFFS.usedBytes() > 750UL * 1024UL;
  in.defPass = prAuthIsDefault();
  { uint8_t ips = 0; in.loginFails = prLoginFailsLastHour(&ips); in.loginIps = ips; in.globalLockSecs = prGlobalLockSecs(); }  // v2.59
  in.certDaysLeft = tlsCertDaysLeft(time(nullptr));  // v2.61
  std::vector<PrAttItem> v = prAttBuild(in);
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: application/json; charset=UTF-8");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println();
  client.println(prAttJson(v));
}

void sendApiMainStatus(HttpConn &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: application/json");
  client.println("Cache-Control: no-store");  // v2.06: bez CORS *
  client.println("Connection: close");
  client.println();

  client.print("{");
  for (int i = 0; i < 4; i++) {
    if (i > 0) client.print(",");
    client.print("\"in" + String(i) + "\":");
    int state = digitalRead(inputPins[i]);
    client.print(state == HIGH ? "1" : "0");
    client.print(String(",\"watch") + String(i) + "\":" + (prInputWatched(i) ? "1" : "0"));   // v2.35
    client.print(",\"relay" + String(i) + "\":");
    client.print(relayStates[i] == "ON" ? "\"ON\"" : "\"OFF\"");
    client.print(",\"label" + String(i) + "\":\"");
    client.print(escapeJson(inputLabels[i]));
    client.print("\",\"desc" + String(i) + "\":\"");
    client.print(escapeJson(linkDescriptions[i]));
    client.print("\"");
    client.print(",\"status" + String(i) + "\":\"");
    client.print(escapeJson(getInputStatusString(i)));
    client.print("\"");
    unsigned long remain = 0;
    if (relayStates[i] == "ON") {
      unsigned long elapsed = millis() - relayOnTime[i];
      if (elapsed < prAutoOffMs(i)) remain = (prAutoOffMs(i) - elapsed) / 1000;
    }
    client.print(",\"autoOffRemaining" + String(i) + "\":");
    client.print(remain);
    // v2.18: stan kafelka i postep odliczania (wariant A)
    int pct;
    const char *kind = prCardKind(i, pct);
    client.print(",\"kind" + String(i) + "\":\"" + String(kind) + "\",\"pct" + String(i) + "\":" + String(pct));
  }
  client.print(",\"placeStr\":\"" + escapeJson(placeStr) + "\"");
  client.print(String(",\"auto\":") + (autoResetEnabled ? "1" : "0"));  // v2.18
  String _currentTime = getCurrentDateTime();
  if (_currentTime == "brak synchronizacji" || _currentTime == "" || _currentTime == "N/A") {
#ifdef buildDateTime
    _currentTime = String("Kompilacja: ") + buildDateTime;
#else
    _currentTime = String("Kompilacja: ") + String(__DATE__) + " " + String(__TIME__);
#endif
  }
  client.print(",\"currentTime\":\"" + escapeJson(_currentTime) + "\"");
  client.print(",\"firmwareVersion\":\"" + String(firmwareVersion) + "\"");
  client.println("}");
}

//wyświetl
void listSpiffsFiles() {
  Serial.println(F("=== Zawartość SPIFFS ==="));
  File root = SPIFFS.open("/");
  if (!root || !root.isDirectory()) {
    Serial.println(F("[ERROR] Nie można otworzyć katalogu głównego SPIFFS!"));
    return;
  }

  File file = root.openNextFile();
  while (file) {
    Serial.printf("Plik: %-30s | Rozmiar: %8d B\n", file.name(), file.size());
    file = root.openNextFile();
  }
  Serial.println(F("========================="));
}


//funkcja sprawdzająca plik about.html w SPIFFS





// Prosty CRC32 (polinom 0xEDB88320)



void handleApiLogFileSize(HttpConn &client) {
  File f = SPIFFS.open("/log.txt", FILE_READ);
  size_t size = f ? f.size() : 0;
  if (f) f.close();
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/plain");
  client.println();
  client.println(size);
}


void checkAndRestartIfNeeded() {
  if (millis() - lastUptimeCheck >= 10000UL) {  // sprawdzaj co 10 sek
    lastUptimeCheck = millis();

    if (millis() - bootMillis >= MAX_UPTIME_BEFORE_RESTART) {
      String nowDateTime = getCurrentDateTime();
      String msg = "[SYSTEM] Restart po 48 dniach działania – zabezpieczenie millis(). Czas: " + nowDateTime;

      Serial.println(msg);
      addLog(msg);  // zapis do log.txt
      prSaveTotalUptime();  // v2.42

      delay(500);   // daj chwilę na zapis logów
      ESP.restart();
    }
  }
}


void adjustFeedInterval() {
  // static uint32_t lastAdjustment = 0;

  // if (millis() - lastAdjustment > 60000) {  // Co 60 sekund
  //   if (wdtResets > 0) {                    // Jeśli były resetu z watchdoga
  //     // Użyj funkcji max() z prawidłowymi typami
  //     WDT_FEED_INTERVAL = max((uint32_t)3000, WDT_FEED_INTERVAL - 1000);
  //     Serial.printf("[WDT] Skracam interwał do: %lums\n", WDT_FEED_INTERVAL);
  //   }
  //   wdtResets = 0;  // Wyzeruj licznik
  //   lastAdjustment = millis();
  // }
}
