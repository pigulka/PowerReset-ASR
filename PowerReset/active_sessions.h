#ifndef ACTIVE_SESSIONS_H
#define ACTIVE_SESSIONS_H

#include "ui_style.h"  // v2.20
#include "channel_times.h"  // v2.20: prFmtSec
#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include <map>
#include <ctime>
#include "time_keeper.h"  // v2.06

// Deklaracje z globals.h/cpp
void addLog(const String &eventMessage);

extern std::map<String, UserSession> sessionMap;
extern const int MAX_LOGIN_HISTORY;
extern int loginHistoryIndex;
extern LoginEvent loginHistory[];

// ======================= Pomocnicze ========================
// v2.06: argument to millis() zdarzenia (nie epoka) - wczesniej czas pracy byl
// traktowany jak data z 1970 r. i zawsze wychodzilo "brak synchronizacji".
String millisToDate(unsigned long ms) {
    return prMillisToLocalStr((uint32_t)ms);
}

// =================== Rejestracja login fail ===================
inline void logLoginFail(const String& user, const String& ip) {
    loginHistory[loginHistoryIndex].username = user;
    loginHistory[loginHistoryIndex].ip = ip;
    loginHistory[loginHistoryIndex].time = millisToDate(millis());
    loginHistory[loginHistoryIndex].event = "login fail";
    loginHistory[loginHistoryIndex].status = "FAIL";
    loginHistory[loginHistoryIndex].durationSec = 0;
    loginHistoryIndex = (loginHistoryIndex + 1) % MAX_LOGIN_HISTORY;
    addLog("LOGIN FAIL: user=" + user + " ip=" + ip);
}

// ==================== Sprawdzanie timeoutów ====================
String checkSession(const String& headers, bool touch) {
    String sid = getSessionIdFromCookie(headers);
    if (sid.length() == 0 || sessionMap.count(sid) == 0) return "";
    UserSession &sess = sessionMap[sid];
    if (millis() - sess.lastActivity > SESSION_TIMEOUT) {
        // --- Dodaj wpis do historii z TIMEOUT ---
        loginHistory[loginHistoryIndex].username    = sess.username;
        loginHistory[loginHistoryIndex].ip          = sess.clientIp;
        loginHistory[loginHistoryIndex].time        = millisToDate(millis());
        loginHistory[loginHistoryIndex].event       = "logout";
        loginHistory[loginHistoryIndex].status      = "TIMEOUT";
        loginHistory[loginHistoryIndex].durationSec = (millis() - sess.loginTime) / 1000;
        loginHistoryIndex = (loginHistoryIndex + 1) % MAX_LOGIN_HISTORY;

        addLog("LOGOUT (timeout): user=" + sess.username + " ip=" + sess.clientIp +
               " czas_sesji=" + String((millis() - sess.loginTime) / 1000) + "s");
        sessionMap.erase(sid);
        return "";
    }
    if (touch) sess.lastActivity = millis();  // v2.55: tylko prawdziwa aktywnosc uzytkownika
    return sess.username;
}

// ============= Wyświetlanie aktywnych sesji i historii =============
void sendCommonHtmlHeader(HttpConn &client, const String &title);
void sendCommonHtmlFooter(HttpConn &client);
// v2.48: tresc zakladki "Sesje i historia" strony "Konto i sesje" (bez naglowka/stopki strony)
void prAccountSessionsBody(HttpConn &client) {
    client.println("<div id='acctSess'>");
    client.println(F("<style>"
        "#acctSess .panel{max-width:960px;margin:0 auto 22px auto;background:#161b22;border:1px solid #222b36;border-radius:12px;padding:22px 24px}"
        "#acctSess .panel h2{color:#f3f4f6;margin:0 0 14px 0;font-size:1.15em;font-weight:600}"
        "#acctSess .panel table{width:100%;margin:0}#acctSess .panel th{background:#1c2530;color:#e5e7eb;font-weight:600;text-align:left;padding:9px 10px;font-size:.9em}"
        "#acctSess .panel td{padding:9px 10px;color:#cbd5e1;font-size:.93em}"
        ".tblwrap{overflow-x:auto;border:1px solid #222b36;border-radius:9px}"
        ".st-ok{color:#86efac;font-weight:600}.st-to{color:#fdba74;font-weight:600}.st-fail{color:#fca5a5;font-weight:600}"
        "</style>"));

    // === PANEL 1: Aktywne sesje ===
    client.println("<div class='panel'>");
    client.println("<h2>Aktywne sesje</h2>");
    client.println("<div class='tblwrap'><table>");
    client.println("<tr>"
        "<th>Użytkownik</th><th>Adres IP</th><th>Data logowania</th>"
        "<th>Ostatnia aktywność</th><th>Czas sesji</th><th>Akcja</th></tr>");
    unsigned long now = millis();
    for (const auto &pair : sessionMap) {
        const UserSession &s = pair.second;
        client.print("<tr>");
        client.print("<td>"); client.print(s.username); client.print("</td>");
        client.print("<td>"); client.print(s.clientIp); client.print("</td>");
        client.print("<td>"); client.print(millisToDate(s.loginTime)); client.print("</td>");
        client.print("<td>"); client.print(millisToDate(s.lastActivity)); client.print("</td>");
        unsigned long duration = (now >= s.loginTime) ? (now - s.loginTime) / 1000 : 0;
        client.print("<td>" + prFmtSec(duration) + "</td>");  // v2.20
        client.print("<td>");
        client.print("<form method='POST' action='/logoutSession' style='display:inline;'>");
        client.print("<input type='hidden' name='sid' value='" + pair.first + "'>");
        client.print("<button type='submit' class='danger' onclick=\"return confirm('Wylogować tę sesję?');\">Wyloguj</button>");
        client.print("</form>");
        client.print("</td></tr>");
    }
    client.println("</table></div>");
    client.println("</div>");

    // === PANEL 2: Historia logowań ===
    client.println("<div class='panel'>");
    client.println("<h2>Historia logowań (ostatnie zdarzenia)</h2>");
    client.println("<div class='tblwrap'><table>");
    client.println("<tr>"
        "<th>Użytkownik</th>"
        "<th>Adres IP</th>"
        "<th>Data</th>"
        "<th>Zdarzenie</th>"
        "<th>Status</th>"
        "<th>Czas sesji</th>"
        "</tr>");
    for (int i = 0; i < MAX_LOGIN_HISTORY; ++i) {
        int idx = (loginHistoryIndex - 1 - i + MAX_LOGIN_HISTORY) % MAX_LOGIN_HISTORY;
        if (loginHistory[idx].username.length() == 0) continue;
        client.print("<tr>");
        client.print("<td>"); client.print(loginHistory[idx].username); client.print("</td>");
        client.print("<td>"); client.print(loginHistory[idx].ip); client.print("</td>");
        client.print("<td>"); client.print(loginHistory[idx].time); client.print("</td>");
        // Typ zdarzenia
        client.print("<td>");
        if (loginHistory[idx].event == "login") client.print("Logowanie");
        else if (loginHistory[idx].event == "logout") client.print("Wylogowanie");
        else client.print(loginHistory[idx].event);
        client.print("</td>");
        // Status
        client.print("<td>");
        if (loginHistory[idx].status == "OK")
            client.print("<span class='st-ok'>OK</span>");
        else if (loginHistory[idx].status == "TIMEOUT")
            client.print("<span class='st-to'>wygasła</span>");
        else if (loginHistory[idx].status == "FAIL")
            client.print("<span class='st-fail'>błąd</span>");
        else
            client.print("-");
        client.print("</td>");
        // Czas sesji
        if (loginHistory[idx].event == "logout") {
            client.print("<td>" + prFmtSec(loginHistory[idx].durationSec) + "</td>");  // v2.20
        } else {
            client.print("<td>-</td>");
        }
        client.println("</tr>");
    }
    client.println("</table></div>");
    client.println("</div>");
    client.println("</div>");   // #acctSess
}

// v2.48: stary adres /activeSessions prowadzi do zakladki "Sesje i historia" strony "Konto i sesje"
void sendActiveSessionsPage(HttpConn &client) {
    client.println("HTTP/1.1 303 See Other");
    client.println("Location: /changeAuth#sesje");
    client.println("Connection: close");
    client.println();
}


// ========== USUWANIE WYBRANEJ SESJI ==========

void handleLogoutSession_POST(HttpConn &client, const String &body) {
    String sid;
    int idx = body.indexOf("sid=");
    if (idx >= 0) {
        int end = body.indexOf('&', idx);
        if (end < 0) end = body.length();
        sid = body.substring(idx + 4, end);
    }

    // Zanim usuniesz sesję, zapisz do historii
    if (sessionMap.count(sid)) {
        const auto& s = sessionMap[sid];
        loginHistory[loginHistoryIndex].username = s.username;
        loginHistory[loginHistoryIndex].ip = s.clientIp;
        loginHistory[loginHistoryIndex].time = millisToDate(s.loginTime);  // czytelna data
        loginHistory[loginHistoryIndex].event = "logout";
        loginHistory[loginHistoryIndex].status = "OK";
        loginHistory[loginHistoryIndex].durationSec = (millis() - s.loginTime) / 1000;
        loginHistoryIndex = (loginHistoryIndex + 1) % MAX_LOGIN_HISTORY;
        addLog("LOGOUT: user=" + s.username + " ip=" + s.clientIp +
            " czas_sesji=" + String((millis() - s.loginTime) / 1000) + "s");

        sessionMap.erase(sid);

        client.println("HTTP/1.1 303 See Other");
        client.println("Location: /changeAuth#sesje");
        client.println("Connection: close");
        client.println();
        return;
    }
    client.println("HTTP/1.1 200 OK");
    client.println("Content-Type: text/html; charset=UTF-8");
    client.println();
    client.print("<!DOCTYPE html><html lang='pl'><head><title>PowerReset</title>"); prBareHead(client); client.println("</head><body>Błąd: nie znaleziono sesji.<br><a href='/activeSessions'>Powrót</a></body></html>");
}

#endif // ACTIVE_SESSIONS_H
