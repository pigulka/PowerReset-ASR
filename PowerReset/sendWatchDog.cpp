#ifndef MAIN_PAGE_HTML_H
#define MAIN_PAGE_HTML_H

#include "ui_style.h"  // v2.20
#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include "globals.h"
#include "functions.h"  // v2.15: urlDecode
#include <esp_system.h>
#include <FS.h>
#include <SPIFFS.h>

#ifndef LOG_HISTORY_SIZE
#define LOG_HISTORY_SIZE 10  // ilość ostatnich logów w Watchdog
#endif

void sendCommonHtmlHeader(HttpConn &client, const String &title);
void sendCommonHtmlFooter(HttpConn &client);
void addLog(const String &message);

// Formatowanie wpisu logu do HTML
String formatLogEntryForWeb(const String& logEntry) {
  String color;
  if (logEntry.startsWith("[CRITICAL]")) color = "#fca5a5; font-weight:bold";
  else if (logEntry.startsWith("[ERROR]")) color = "#fca5a5";
  else if (logEntry.startsWith("[WARN]")) color = "#fcd34d";
  else if (logEntry.startsWith("[INFO]")) color = "#cbd5e1";
  else color = "#9ca3af";
  return "<span style='color:" + color + "'>" + prHtml(logEntry) + "</span>";  // v2.05
}

// Powód restartu
String getResetReason() {
  esp_reset_reason_t reason = esp_reset_reason();
  switch(reason) {
    case ESP_RST_POWERON:    return "Power-On Reset";
    case ESP_RST_EXT:        return "External Reset";
    case ESP_RST_SW:         return "Software Reset";
    case ESP_RST_PANIC:      return "System Panic";
    case ESP_RST_INT_WDT:    return "Hardware Watchdog";
    case ESP_RST_TASK_WDT:   return "Task Watchdog";
    case ESP_RST_WDT:        return "Watchdog Timeout";
    case ESP_RST_DEEPSLEEP:  return "Deep Sleep Wake";
    case ESP_RST_BROWNOUT:   return "Brownout Protection";
    case ESP_RST_SDIO:       return "SDIO Reset";
    default:                 return "Unknown (" + String(reason) + ")";
  }
}

// Panel diagnostyczny SPIFFS
// void printSpiffsDiagnosticsHtml(HttpConn &client) {
//   size_t totalBytes = SPIFFS.totalBytes();
//   size_t usedBytes  = SPIFFS.usedBytes();

//   // Ostrzeżenie o zapełnieniu SPIFFS > 750kB
//   if (usedBytes > 750 * 1024) {
//     client.println("<div style='background:#3b2a0b; color:#fcd34d; border:1.5px solid #f59e0b; "
//                    "padding:10px 16px; border-radius:7px; margin-bottom:16px; font-size:1.08em;'>"
//                    "<b>⚠️ UWAGA:</b> Pamięć SPIFFS jest prawie pełna!<br>"
//                    "Aktualne użycie: <b>" + String(usedBytes / 1024) + " kB</b> z <b>" + String(totalBytes / 1024) + " kB</b>.<br>"
//                    "Rozważ usunięcie zbędnych plików lub pobranie kopii zapasowej."
//                    "</div>");
//   }

//   client.println("<div>");
//   client.println("<h3 style='color:#f3f4f6;margin-top:0;margin-bottom:20px;'>SPIFFS – Pamięć plików</h3>");
//   client.printf("<b>Rozmiar całkowity:</b> <span style='color:#e5e7eb;'>%.2f kB</span><br>", totalBytes / 1024.0);
//   client.printf("<b>Wykorzystane miejsce:</b> <span style='color:#e5e7eb;'>%.2f kB</span> (<span style='color:#e5e7eb;'>%.1f%%</span>)<br><br>",
//                 usedBytes / 1024.0, 100.0 * usedBytes / totalBytes);

//   // Lista plików
//   client.println("<table style='width:100%;border-collapse:collapse;font-size:1.03em;background:#161b22;border-radius:8px;'>");
//   client.println("<tr style='background:#1c2530;color:#9ca3af;'><th style='padding:8px 0;border-bottom:2px solid #222b36;'>Nazwa pliku</th><th style='padding:8px 0;border-bottom:2px solid #222b36;'>Rozmiar</th><th style='padding:8px 0;border-bottom:2px solid #222b36;'>Usuń</th></tr>");
//   File root = SPIFFS.open("/");
//   File file = root.openNextFile();
//   int fileCount = 0;
//   while (file) {
//     fileCount++;
//     String fname = file.name();
//     client.print("<tr style='border-bottom:1px solid #1f2630;'>");
//     client.print("<td style='padding:7px 2px;color:#e5e7eb;'>");
//     client.print(fname);
//     client.print("</td><td align='right' style='padding:7px 2px;color:#cbd5e1;'>");
//     client.print(file.size());
//     client.print(" B</td><td style='padding:7px 2px;'>");
//     // Zabezpiecz kluczowe pliki:
//     if (fname != "/config.ini" && fname != "/system.cfg") {
//       client.print("<form method='POST' action='/deleteSpiffsFile' style='display:inline;' "
//                    "onsubmit='return confirm(\"Usunąć plik ");
//       client.print(fname);
//       client.print("?\");'><input type='hidden' name='file' value=\"");
//       client.print(fname);
//       client.print("\"><button type='submit' style='color:#f9fafb;background:#450a0a;"
//                    "border:none;border-radius:5px;padding:5px 15px;cursor:pointer;'>Usuń</button></form>");
//     } else {
//       client.print("<span style='color:#9ca3af;'>—</span>");
//     }
//     client.println("</td></tr>");
//     file = root.openNextFile();
//   }
//   client.println("</table>");
//   client.printf("<div style='margin-top:12px;'><b>Liczba plików:</b> <span style='color:#e5e7eb;'>%d</span></div>", fileCount);
//   client.println("</div>");
// }

void printSpiffsDiagnosticsHtml(HttpConn &client) {
  size_t totalBytes = SPIFFS.totalBytes();
  size_t usedBytes  = SPIFFS.usedBytes();

  // Ostrzeżenie o zapełnieniu SPIFFS > 750kB
  if (usedBytes > 750 * 1024) {
    client.println("<div style='background:#3b2a0b; color:#fcd34d; border:1px solid #6b4a12; "
                   "padding:10px 16px; border-radius:12px; margin-bottom:16px; font-size:1.08em;'>"
                   "<b>⚠️ UWAGA:</b> Pamięć SPIFFS jest prawie pełna!<br>"
                   "Aktualne użycie: <b>" + String(usedBytes / 1024) + " kB</b> z <b>" + String(totalBytes / 1024) + " kB</b>.<br>"
                   "Rozważ usunięcie zbędnych plików lub pobranie kopii zapasowej."
                   "</div>");
  }

  client.println("<div>");
  client.println("<h3 style='color:#f3f4f6;margin-top:0;margin-bottom:20px;'>SPIFFS – Pamięć plików</h3>");
  client.printf("<b>Rozmiar całkowity:</b> <span style='color:#e5e7eb;'>%.2f kB</span><br>", totalBytes / 1024.0);
  client.printf("<b>Wykorzystane miejsce:</b> <span style='color:#e5e7eb;'>%.2f kB</span> (<span style='color:#e5e7eb;'>%.1f%%</span>)<br><br>",
                usedBytes / 1024.0, 100.0 * usedBytes / totalBytes);

  // Tabela z plikami SPIFFS
  client.println("<table style='width:100%;border-collapse:collapse;font-size:1.03em;background:#161b22;border-radius:8px;'>");
  client.println("<tr style='background:#1c2530;color:#9ca3af;'>"
                 "<th style='padding:8px 0;border-bottom:2px solid #222b36;'>Nazwa pliku</th>"
                 "<th style='padding:8px 0;border-bottom:2px solid #222b36;'>Rozmiar</th>"
                 "<th style='padding:8px 0;border-bottom:2px solid #222b36;'>Usuń</th>"
                 "<th style='padding:8px 0;border-bottom:2px solid #222b36;'>Pobierz</th>"
                 "</tr>");
  File root = SPIFFS.open("/");
  File file = root.openNextFile();
  int fileCount = 0;
  while (file) {
    fileCount++;
    // v2.15: w rdzeniu 3.x nazwa bez "/" - porownania na nazwie z ukosnikiem
    String fname = file.name();
    String fpath = fname.startsWith("/") ? fname : "/" + fname;
    String shown = prHtml(fpath.substring(1));
    bool isCfg = (fpath == "/config_backup.txt");
    client.print("<tr style='border-bottom:1px solid #1f2630;'>");
    client.print("<td style='padding:7px 2px;color:#e5e7eb;'>");
    client.print(shown);
    if (isCfg) client.print(" <small style='color:#9ca3af;'>(kopia ustawień)</small>");
    client.print("</td><td align='right' style='padding:7px 2px;color:#cbd5e1;'>");
    client.print(file.size());
    client.print(" B</td><td style='padding:7px 2px;'>");
    // Usuń (kopia ustawien - dodatkowe ostrzezenie)
    client.print("<form method='POST' action='/deleteSpiffsFile' style='display:inline;' onsubmit=\"return confirm('Usunąć plik " + shown + "?')");
    if (isCfg) client.print(" && confirm('To jest KOPIA USTAWIEŃ (sieć, opisy, czasy). Bez niej nie przywrócisz ustawień po resecie fabrycznym. Na pewno usunąć?')");
    client.print(";\"><input type='hidden' name='file' value='" + shown + "'>");
    client.print("<button class='danger' type='submit'>Usuń</button></form>");
    client.print("</td><td style='padding:7px 2px;'>");
    // Pobierz - kazdy plik (wczesniej przycisk tylko dla "/log.txt" i nigdy sie nie pokazywal)
    client.print("<a class='btn prim' href='/downloadLogBackup?file=" + shown + "' style='display:inline-block;'>Pobierz</a>");
    client.println("</td></tr>");
    file = root.openNextFile();
  }
  client.println("</table>");
  client.printf("<div style='margin-top:12px;'><b>Liczba plików:</b> <span style='color:#e5e7eb;'>%d</span></div>", fileCount);

  // --- Panel z przyciskami na dole ---
  client.println(
    "<div style='text-align:right; margin-top:18px;'>"
      // "<form method='POST' style='display:inline; margin-right:12px;'>"
      //   "<button class='danger' name='testAlarm' value='1'>Testowy alarm</button>"
      // "</form>"
      "<button type='button' onclick='location.reload()' style='margin-right:12px;'>Odśwież</button>"
      "<form method='GET' action='/downloadLog' style='display:inline;'>"
        "<button class='prim' type='submit'>Pobierz log.txt</button>"
      "</form>"
    "</div>"
  );

  client.println("</div>");  // zamknięcie głównego diva panelu SPIFFS
}




// Strona Watchdog & System – dodano przycisk pobierania log.txt
// v2.44: tresc zakladki "Watchdog i pliki" strony "Stan systemu" (bez naglowka/stopki strony)
void prSysWatchdogBody(HttpConn &client) {
  extern unsigned long deviceUptime;
  extern uint32_t deviceRestarts;
  extern int logIndex;
  extern String logHistory[];
  extern unsigned long lastWatchdogFeed;
  extern bool hwWatchdogActive;
  extern uint32_t wdtResets;
  extern volatile uint32_t loopCounter;
  extern const uint32_t WDT_TIMEOUT;

  client.println(R"(
  <style>
    .sys-box  { background:#13171d; color:#e5e7eb; border:1px solid #222b36; border-radius:12px; padding:20px 22px 12px 22px; margin:16px 0; }
    .sys-title { font-size:1.15em; color:#f3f4f6; font-weight:600; margin-bottom:10px; }
    .sys-table { width:100%; font-size:1em; border-spacing:0; border-collapse:collapse; margin-bottom:12px;}
    .sys-table td { padding:6px 9px; border-bottom:1px solid #1f2630; }
    .sys-label { color:#9ca3af; font-weight:500;}
    .sys-ok { color:#86efac; font-weight:bold;}
    .sys-bad { color:#fca5a5; font-weight:bold;}
    .spiffs-box { background:#13171d; color:#e5e7eb; border:1px solid #222b36; border-radius:12px; padding:20px 22px 12px 22px; margin:16px 0; }
    .spiffs-table { width:100%; font-size:0.99em; border-spacing:0; border-collapse:collapse;}
    .spiffs-table th, .spiffs-table td { padding:6px 10px; border-bottom:1px solid #222b36; }
    .spiffs-table th { background:#1c2530; color:#9ca3af; font-weight:normal;}
    .spiffs-del { background:#450a0a; color:#fecaca; border:1px solid #b91c1c; border-radius:6px; padding:3px 12px; cursor:pointer; font-size:1em;}
    .spiffs-del:hover { background:#450a0a; filter:brightness(1.3); }
  </style>
  )");

  client.println("<div class='sys-box'>");
  client.println("<div class='sys-title'>Status systemu Watchdog</div>");
  client.println("<table class='sys-table'>");

  // Przyczyna restartu
  String resetReason = getResetReason();
  client.print("<tr><td class='sys-label'>Przyczyna ostatniego restartu:</td><td>");
  esp_reset_reason_t reason = esp_reset_reason();
  if(reason == ESP_RST_PANIC || reason == ESP_RST_INT_WDT || 
     reason == ESP_RST_TASK_WDT || reason == ESP_RST_BROWNOUT)
    client.print("<span class='sys-bad'>" + resetReason + "</span>");
  else
    client.print("<span class='sys-ok'>" + resetReason + "</span>");
  client.println("</td></tr>");

  // SYSTEM INFO
  client.println("<tr><td class='sys-label'>Wersja firmware:</td><td>" + firmwareVersion + "</td></tr>");
  client.printf("<tr><td class='sys-label'>Liczba restartów urządzenia:</td><td>%lu</td></tr>", deviceRestarts);
  unsigned long uptimeSeconds = deviceUptime;   // v2.42: deviceUptime jest juz w sekundach (wczesniej dzielone drugi raz przez 1000)
  unsigned long uptimeMinutes = uptimeSeconds / 60;
  uptimeSeconds %= 60;
  unsigned long uptimeHours = uptimeMinutes / 60;
  uptimeMinutes %= 60;
  unsigned long uptimeDays = uptimeHours / 24;
  uptimeHours %= 24;
  if (uptimeDays) client.printf("<tr><td class='sys-label'>Czas działania od restartu:</td><td>%lu d %lu h %lu min %lu s</td></tr>", uptimeDays, uptimeHours, uptimeMinutes, uptimeSeconds);
  else client.printf("<tr><td class='sys-label'>Czas działania od restartu:</td><td>%lu h %lu min %lu s</td></tr>", uptimeHours, uptimeMinutes, uptimeSeconds);

  // WATCHDOG
  client.printf("<tr><td class='sys-label'>Watchdog hardware timeout:</td><td>%.1f s</td></tr>", WDT_TIMEOUT / 1000.0);
  client.printf("<tr><td class='sys-label'>Status hardware:</td><td>%s</td></tr>", hwWatchdogActive ? "<span class='sys-ok'>AKTYWNY</span>" : "<span class='sys-bad'>NIEAKTYWNY</span>");
  unsigned long timeSinceLastFeed = millis() - lastWatchdogFeed;
  bool wdtOK = (timeSinceLastFeed < (WDT_TIMEOUT / 2));
  client.printf("<tr><td class='sys-label'>Status pracy:</td><td><span style='color:%s; font-weight:bold'>%s</span></td></tr>",
               wdtOK ? "#86efac" : "#fca5a5", wdtOK ? "OK" : "BAD");
  client.printf("<tr><td class='sys-label'>Liczba karmień Watchdoga:</td><td>%lu</td></tr>", wdtResets % 10);
  unsigned long secondsSinceLastFeed = timeSinceLastFeed / 1000;
  unsigned long minutesSinceLastFeed = secondsSinceLastFeed / 60;
  secondsSinceLastFeed %= 60;
  client.printf("<tr><td class='sys-label'>Ostatnie karmienie:</td><td>%lu min %lu s temu</td></tr>", minutesSinceLastFeed, secondsSinceLastFeed);

  // ZASOBY SYSTEMOWE
  uint32_t freeHeap = ESP.getFreeHeap();
  if(freeHeap > 1000) client.printf("<tr><td class='sys-label'>Free heap:</td><td>%.2f kB</td></tr>", freeHeap / 1024.0);
  else client.printf("<tr><td class='sys-label'>Free heap:</td><td>%u B</td></tr>", freeHeap);
  uint32_t minFreeHeap = ESP.getMinFreeHeap();
  if(minFreeHeap > 1000) client.printf("<tr><td class='sys-label'>Minimum free heap:</td><td>%.2f kB</td></tr>", minFreeHeap / 1024.0);
  else client.printf("<tr><td class='sys-label'>Minimum free heap:</td><td>%u B</td></tr>", minFreeHeap);
  uint32_t freePsram = ESP.getFreePsram();
  if(freePsram > 1000) client.printf("<tr><td class='sys-label'>Free PSRAM:</td><td>%.2f kB</td></tr>", freePsram / 1024.0);
  else if(freePsram > 0) client.printf("<tr><td class='sys-label'>Free PSRAM:</td><td>%u B</td></tr>", freePsram);
  else client.print("<tr><td class='sys-label'>Free PSRAM:</td><td>0 B (brak PSRAM lub nieaktywne)</td></tr>");

  #ifdef ESP_IDF_VERSION
    TaskHandle_t handle = xTaskGetCurrentTaskHandle();
    uint32_t freeStack = uxTaskGetStackHighWaterMark(handle) * sizeof(StackType_t);
    if(freeStack > 1000) client.printf("<tr><td class='sys-label'>Free stack (task):</td><td>%.2f kB</td></tr>", freeStack / 1024.0);
    else client.printf("<tr><td class='sys-label'>Free stack (task):</td><td>%u B</td></tr>", freeStack);
  #else
    client.print("<tr><td class='sys-label'>Free stack:</td><td>Brak danych w tym środowisku</td></tr>");
  #endif

  // LICZNIK PETLI
  client.printf("<tr><td class='sys-label'>Licznik cykli loop():</td><td>%lu</td></tr>", loopCounter % 10);

  client.println("</table></div>");

  // LOGI
  client.println("<div class='sys-box'>");
  client.println("<div class='sys-title'>Logi zdarzeń (10 ostatnich)</div>");
  client.println("<div style='border:1px solid #334155; padding:10px; max-height:280px; overflow-y:auto; background:#161b22;'>");
  int printCount = min(logIndex, LOG_HISTORY_SIZE);
  for (int i = logIndex - printCount; i < logIndex; ++i) {
    int idx = i % LOG_HISTORY_SIZE;
    if (!logHistory[idx].isEmpty())
      client.println(formatLogEntryForWeb(logHistory[idx]) + "<br>");
  }
  if(logIndex == 0) client.println("Brak wpisów w logu");
  client.println("</div></div>");

  // PANEL SPIFFS
  client.println("<div class='spiffs-box'><div style='font-size:1.14em; color:#f3f4f6; margin-bottom:12px;'></div>");
  printSpiffsDiagnosticsHtml(client); // <-- funkcja generująca panel SPIFFS
  client.println("</div>");

}

void sendWatchdogPage_GET(HttpConn &client) {
  sendRedirect303(client, "/diagnostyka#watchdog");
}

// Obsługa kasowania pliku SPIFFS
void handleDeleteSpiffsFile(HttpConn &client, const String &request) {
  // Wyciągamy body POST
  int bodyStart = request.indexOf("\r\n\r\n");
  String body = (bodyStart != -1) ? request.substring(bodyStart + 4) : request;

  int start = body.indexOf("file=");
  if (start == -1) {
    client.println("HTTP/1.1 400 Bad Request\r\nContent-Type: text/html\r\n\r\n");
    client.print("<!DOCTYPE html><html lang='pl'><head><title>PowerReset</title>"); prBareHead(client); client.println("</head><body><p>Błędny parametr!</p></body></html>");
    return;
  }
  start += 5;
  int end = body.indexOf('&', start);
  if (end == -1) end = body.length();
  String fileParam = urlDecode(body.substring(start, end));  // v2.15: pelne dekodowanie

  // Zadbaj o ukośnik na początku
  if (!fileParam.startsWith("/")) fileParam = "/" + fileParam;

  Serial.print("[DEBUG] Kasuję plik: '"); Serial.print(fileParam); Serial.println("'");

  if (fileParam.isEmpty() || fileParam == "/config.ini" || fileParam == "/system.cfg") {
    client.println("HTTP/1.1 400 Bad Request\r\nContent-Type: text/html\r\n\r\n");
    client.print("<!DOCTYPE html><html lang='pl'><head><title>PowerReset</title>"); prBareHead(client); client.println("</head><body><p>Nie można usunąć tego pliku.</p></body></html>");
    return;
  }
  if (SPIFFS.exists(fileParam)) {
    bool ok = SPIFFS.remove(fileParam);
    // v2.15: wpis w logu (wczesniej usuwanie bylo "ciche")
    addLog(String(ok ? "[INFO] Usunięto plik " : "[WARN] Nie udało się usunąć pliku ") + fileParam + " (Watchdog i pliki) – " + client.remoteIP().toString());
    client.println("HTTP/1.1 303 See Other\r\nLocation: /diagnostyka#watchdog\r\n\r\n");
  } else {
    client.println("HTTP/1.1 404 Not Found\r\nContent-Type: text/html; charset=UTF-8\r\n\r\n");
    client.print("<!DOCTYPE html><html lang='pl'><head><title>PowerReset</title>"); prBareHead(client); client.print("</head><body><p>Plik nie istnieje: <b>");
    client.print(prHtml(fileParam));  // v2.15: bez wstrzykiwania HTML
    client.println("</b></p></body></html>");
  }
}

#endif
