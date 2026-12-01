#ifndef DIAGNOSTICS_AJAX_H
#define DIAGNOSTICS_AJAX_H

#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include "globals.h"  // jeśli korzystasz z globalnych zmiennych
#include "channel_times.h"  // v2.17

// v2.43: jedna tresc dla strony "Wejscia i monitor" (/inputs) i odpowiedzi AJAX /diagnostics_data.
// Laczy dawne strony "Wejscia" (akcje) i "Monitor systemu" (stan automatu, proby, pozostaly czas, ostatnie logi).
void prInputsLiveBody(HttpConn &client) {
  // Tryb automatyczny (jedna linia nad tabela)
  if (autoResetEnabled)
    client.println("<div style='margin:0 0 12px 0;'><span style='color:#86efac;font-weight:bold;'>Tryb automatyczny: WŁĄCZONY</span></div>");
  else
    client.println("<div style='margin:0 0 12px 0;'><span style='color:#fca5a5;font-weight:bold;'>Tryb automatyczny: WYŁĄCZONY</span>"
                   " <span style='color:#9ca3af;font-size:13px;'>– wejścia nie są pilnowane, żaden reset nie zostanie wykonany</span></div>");

  client.println("<div style='overflow-x:auto;'><table id='diagTable' style='width:100%; margin-bottom:6px; border-collapse:collapse;'>");
  client.println("<tr style='background:#1c2530;'><th>Wejście</th><th>Stan wejścia</th><th>Monitorowanie</th><th>Przekaźnik</th><th>Stan automatu</th><th>Próby</th><th>Pozostały czas</th><th></th></tr>");

  for (int i = 0; i < 4; i++) {
    client.print("<tr style='border-top:1px solid #222b36;'>");
    client.print("<td style='font-weight:600;'>" + String(i + 1) + ". " + prHtml(inputLabels[i]) + "</td>");  // v2.06
    // Stan wejscia
    // v2.06: zawsze rzeczywisty stan (monitorowanie pokazuje kolumna obok), slowami
    if (digitalRead(inputPins[i]) == HIGH) {
      client.print("<td style='color:#86efac;'>OK <small style='opacity:.6'>(HIGH)</small></td>");
    } else if (prInputWatched(i)) {
      client.print("<td style='color:#fcd34d;font-weight:bold;'>AWARIA <small style='opacity:.6'>(LOW)</small></td>");
    } else {
      // v2.35: bez monitorowania LOW to nie awaria
      client.print("<td style='color:#9ca3af;'>NIEOKREŚLONE <small style='opacity:.6'>(LOW)</small></td>");
    }
    // Monitorowanie
    if (inputMonitoringEnabled[i])
      client.print("<td style='color:#86efac;'>TAK</td>");
    else
      client.print("<td style='color:#9ca3af;'>NIE</td>");
    // Przekaznik
    if (relayStates[i] == "ON")
      client.print("<td style='color:#86efac;'>R" + String(i + 1) + " ON</td>");
    else
      client.print("<td style='color:#9ca3af;'>R" + String(i + 1) + " OFF</td>");
    // Stan maszyny stanow
    String stanStr = "";
    String kolorStan = "#9ca3af";
    switch (inputState[i]) {
      // v2.20: nazwy i kolory jak znaczniki na stronie glownej
      case IDLE: stanStr = "spoczynek"; kolorStan="#9ca3af"; break;
      case WAITING_1MIN: stanStr = "AWARIA – oczekiwanie"; kolorStan="#fcd34d"; break;
      case DO_RESET: stanStr = "RESET"; kolorStan="#fdba74"; break;
      case WAIT_START: stanStr = "ROZRUCH"; kolorStan="#93c5fd"; break;
      case MAX_ATTEMPTS: stanStr = "ZABLOKOWANY"; kolorStan="#fca5a5"; break;
    }
    client.print("<td style='color:" + kolorStan + "; font-weight:bold;'>" + stanStr + "</td>");
    // Proby resetu
    client.print("<td>"); client.print(resetAttempts[i]); client.print("</td>");
    // Pozostaly czas
    // v2.17: czasy wlasciwe dla kanalu, powyzej 120 s w minutach
    long rem = prStateRemainSec(i);
    String czasStr = rem < 0 ? String("-") : prFmtSec((uint32_t)rem);
    client.print("<td style='color:#cbd5e1;'>"); client.print(czasStr); client.print("</td>");
    // Akcje (v2.43: z dawnej strony "Wejscia")
    client.print("<td style='text-align:right;white-space:nowrap;'>");
    client.print("<a class='btn' href='/changeInput?input=" + String(i) + "' style='padding:5px 9px;font-size:12px;margin-right:6px;'>Edytuj</a>");
    client.print("<form method='POST' action='/toggleInput?input=" + String(i) + "&ret=inputs' style='display:inline;'>");
    if (inputMonitoringEnabled[i])
      client.print("<button class='danger' type='submit' style='padding:5px 9px;font-size:12px;'>Wyłącz monitorowanie</button></form>");
    else
      client.print("<button class='okb' type='submit' style='padding:5px 9px;font-size:12px;'>Włącz monitorowanie</button></form>");
    client.println("</td></tr>");
  }
  client.println("</table></div>");

  // Ostatnie zdarzenia (skrot; pelna lista na stronie Logi)
  client.println("<div style='display:flex;align-items:baseline;gap:12px;margin-top:22px;'>"
                 "<h3 style='margin:0;color:#f3f4f6;'>Ostatnie zdarzenia</h3>"
                 "<a href='/logs' style='font-size:13px;'>Wszystkie logi →</a></div>");
  client.println("<ul id='diagLogs' style='list-style:none; padding-left:0; max-height:220px; overflow:auto; margin-top:10px;'>");
  int startIdx = logIndex - 1;
  if (startIdx < 0) startIdx = MAX_LOGS - 1;
  for (int j = 0, idx = startIdx; j < 10; j++) {
    if (logHistory[idx].length() > 0)
      client.println("<li style='margin-bottom:4px;'>" + prHtml(logHistory[idx]) + "</li>");  // v2.05
    idx--;
    if (idx < 0) idx = MAX_LOGS - 1;
  }
  client.println("</ul>");
}

void sendDiagnosticsData(HttpConn &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Cache-Control: no-cache");
  client.println("Connection: close");
  client.println();
  prInputsLiveBody(client);
}

#endif
