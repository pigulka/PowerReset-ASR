#include "session_auth.h"
#include "globals.h"
#include <esp_system.h>  // esp_random() - sprzetowy RNG ESP32
#include "auth_store.h"  // v2.03: skrot hasla + limit prob
#include "ui_style.h"   // v2.20: kolorystyka okna logowania
#include "version.h"
void logLoginAttemptToFile(const String &ip, bool success);
String getParamValue(const String &body, const String &param);

std::map<String, UserSession> sessionMap;
//String httpUser = "admin";
//String httpPass = "1234";
unsigned long SESSION_TIMEOUT = 30 * 60 * 1000UL; // 30 minut
extern Preferences preferences;

// Wczytaj login/hasło z Preferences
void loadHttpAuthFromPrefs() {
    // v2.03: migracja jawnego hasla na skrot PBKDF2 + wczytanie loginu
    prAuthBegin();
    httpUser = prAuthUser();
}

// Generuj 128-bitowy identyfikator sesji z uzyciem sprzetowego RNG ESP32.
// Zachowujemy dlugosc 32 znakow, aby nie zmieniac kontraktu z reszta aplikacji.
String generateSessionId() {
    static const char HEX_DIGITS[] = "0123456789abcdef";
    String sid;
    sid.reserve(32);

    for (int block = 0; block < 4; ++block) {
        uint32_t value = esp_random();
        for (int nibble = 0; nibble < 8; ++nibble) {
            sid += HEX_DIGITS[value & 0x0F];
            value >>= 4;
        }
    }

    return sid;
}

// Parsowanie SESSIONID z nagłówków
String getSessionIdFromCookie(const String& headers) {
    int idx = headers.indexOf("Cookie:");
    if (idx < 0) return "";
    int sidIdx = -1, searchFrom = idx;
    while (true) {
        int found = headers.indexOf("SESSIONID=", searchFrom);
        if (found < 0) break;
        sidIdx = found;
        searchFrom = found + 1;
    }
    if (sidIdx < 0) return "";
    sidIdx += 10;
    int endIdx = headers.indexOf(';', sidIdx);
    if (endIdx == -1) endIdx = headers.indexOf('\r', sidIdx);
    if (endIdx == -1) endIdx = headers.length();
    return headers.substring(sidIdx, endIdx);
}

// // Sprawdź ważność sesji
// String checkSession(const String& headers) {
//     String sid = getSessionIdFromCookie(headers);
//     if (sid.length() == 0 || sessionMap.count(sid) == 0) return "";
//     UserSession &sess = sessionMap[sid];
//     if (millis() - sess.lastActivity > SESSION_TIMEOUT) {
//         sessionMap.erase(sid);
//         return "";
//     }
//     sess.lastActivity = millis();
//     return sess.username;
// }


void sendLoginPage(HttpConn & client, String msg = "") {
    // v2.20: okno logowania w kolorystyce strony glownej (wariant A)
    client.println("HTTP/1.1 200 OK");
    client.println(PR_SEC_HDRS);  // v2.56
    client.println("Content-Type: text/html; charset=UTF-8");
    client.println("Connection: close");
    client.println();
    client.println("<!DOCTYPE html><html lang='pl'><head>");
    client.println(String("<title>Logowanie | PowerReset") + (placeStr.length() ? " – " + prHtml(placeStr) : String("")) + "</title>");
    client.println(F("<meta charset='UTF-8'><meta name='viewport' content='width=device-width,initial-scale=1'><style>"
                     "html,body{margin:0;background:#0f1216;color:#e5e7eb;font-family:" PR_UI_FONT ";}"
                     "body{min-height:100vh;display:flex;align-items:center;justify-content:center;padding:20px;box-sizing:border-box}"));
    prUiCss(client);
    client.println(F(                     ".login{width:100%;max-width:360px;background:#161b22;border:1px solid #222b36;border-radius:12px;padding:28px 26px 24px 26px;box-sizing:border-box}"
                     ".brand{font-size:20px;font-weight:700;color:#f3f4f6;letter-spacing:.5px}"
                     ".place{color:#9ca3af;font-size:13px;margin:2px 0 22px 0}"
                     ".login label{display:block;color:#cbd5e1;font-size:13px;margin:0 0 6px 0}"
                     ".login input[type=text],.login input[type=password]{width:100%;margin:0 0 16px 0;padding:10px 12px;font-size:15px}"
                     ".login button{width:100%;margin:6px 0 0 0;padding:11px;font-size:15px}"
                     ".msg{display:flex;gap:8px;align-items:flex-start;color:#fecaca;background:#450a0a;border:1px solid #b91c1c;border-radius:8px;padding:10px 12px;margin:0 0 18px 0;font-size:14px;line-height:1.4}"
                     ".foot{margin-top:18px;color:#9ca3af;font-size:12px;text-align:center}"
                     "</style></head><body>"));
    client.println("<main class='login'>");
    client.println("<div class='brand'>PowerReset</div>");
    client.println("<div class='place'>" + (placeStr.length() ? prHtml(placeStr) + " · " : String("")) + "logowanie do panelu</div>");
    if (msg.length())
        client.println("<div class='msg' role='alert'><b>!</b><span>" + msg + "</span></div>");
    client.println("<form method='POST' action='/login'>");
    client.println("<label for='user'>Login</label><input id='user' name='user' type='text' autocomplete='username' autofocus>");
    client.println("<label for='pass'>Hasło</label><input id='pass' name='pass' type='password' autocomplete='current-password'>");
    client.println("<button type='submit' class='prim'>Zaloguj</button>");
    client.println("</form>");
    client.println("<div class='foot'>PowerReset v" + String(PR_FW_VERSION) + "</div>");
    client.println("</main></body></html>");
}


void handleLogin_POST(HttpConn & client, const String& body) {
    String user, pass;
    user = getParamValue(body, "user");  // v2.52: nazwa tylko na poczatku/po '&'
    pass = getParamValue(body, "pass");
    user = decodeUrl(user);
    pass = decodeUrl(pass);
    IPAddress rip = client.remoteIP();
    String ipStr = rip.toString();

    // v2.03: blokada po kolejnych nieudanych probach z tego adresu
    uint32_t locked = prLoginLockedSecs(rip);
    if (locked) {
        sendLoginPage(client, "Zbyt wiele nieudanych prób. Spróbuj ponownie za " +
                      String((locked + 59) / 60) + " min.");
        return;
    }

    loginAttempts++;
    // v2.03: haslo porownywane jako skrot PBKDF2 (w pamieci nie ma jawnego hasla)
    bool ok = prAuthCheck(user, pass);

    if (!ok) {
        failedLoginAttempts++;
        prLoginFailed(rip);
        addLog("[WARN] LOGIN FAIL: user=" + prSafeUserName(user) + " ip=" + ipStr);
        logLoginAttemptToFile(ipStr, false);
        loginHistory[loginHistoryIndex].username = prSafeUserName(user);
        loginHistory[loginHistoryIndex].ip = ipStr;
        loginHistory[loginHistoryIndex].time = getCurrentDateTime();
        loginHistory[loginHistoryIndex].event = "fail";
        loginHistory[loginHistoryIndex].durationSec = 0;
        loginHistory[loginHistoryIndex].status = "FAIL";
        loginHistoryIndex = (loginHistoryIndex + 1) % MAX_LOGIN_HISTORY;
        sendLoginPage(client, "Błędny login lub hasło!");
        return;
    }
    prLoginSucceeded(rip);

    // v2.03: limit sesji - przy komplecie usuwana najdawniej uzywana
    while (sessionMap.size() >= PR_MAX_SESSIONS) {
        auto oldest = sessionMap.begin();
        for (auto it = sessionMap.begin(); it != sessionMap.end(); ++it)
            if (it->second.lastActivity < oldest->second.lastActivity) oldest = it;
        sessionMap.erase(oldest);
    }

    String sid = generateSessionId();
    UserSession s;
    s.username = prAuthUser();
    s.lastActivity = millis();
    s.loginTime = millis();
    s.clientIp = ipStr;
    sessionMap[sid] = s;

    // Dodaj wpis do historii logowań
    loginHistory[loginHistoryIndex].username = s.username;
    loginHistory[loginHistoryIndex].ip = ipStr;
    loginHistory[loginHistoryIndex].time = getCurrentDateTime();
    loginHistory[loginHistoryIndex].event = "login";
    loginHistory[loginHistoryIndex].durationSec = 0;
    loginHistory[loginHistoryIndex].status = "OK";
    addLog("LOGIN: user=" + s.username + " ip=" + ipStr);
    logLoginAttemptToFile(ipStr, true);
    loginHistoryIndex = (loginHistoryIndex + 1) % MAX_LOGIN_HISTORY;

    // Przekierowanie do strony głównej i ustawienie cookie
    client.println("HTTP/1.1 302 Found");
    // H2: przez HTTPS ciasteczko dostaje atrybut Secure
    // v2.06: ciasteczko sesyjne (bez Max-Age). Wczesniej Max-Age=1800 od chwili logowania
    // wyrzucalo uzytkownika po 30 min nawet w trakcie pracy. O wygasnieciu decyduje
    // urzadzenie: 30 min bez zadnego zapytania (SESSION_TIMEOUT) albo restart.
    client.println("Set-Cookie: SESSIONID=" + sid + "; Path=/; HttpOnly; SameSite=Strict" + String(client.isSecure() ? "; Secure" : ""));
    client.println("Location: /");
    client.println("Connection: close");
    client.println();
}


// Wylogowanie
void handleLogout(HttpConn &client, const String& headers) {
    String sid = getSessionIdFromCookie(headers);
    if (sid.length()) sessionMap.erase(sid);
    client.println("HTTP/1.1 302 Found");
    client.println("Set-Cookie: SESSIONID=; Path=/; Max-Age=0; HttpOnly; SameSite=Strict");
    client.println("Location: /login");
    client.println("Connection: close");
    client.println();
}
   
void handleLogout(HttpConn &client) {
    // Jeśli nie masz nagłówków, możesz przekazać pusty string
    handleLogout(client, "");
}


// Dekodowanie x-www-form-urlencoded
String decodeUrl(const String& s) {
    String out = "";
    for (int i = 0; i < s.length(); ++i) {
        char c = s[i];
        if (c == '+') out += ' ';
        else if (c == '%' && i + 2 < s.length() && isxdigit((unsigned char)s[i+1]) && isxdigit((unsigned char)s[i+2])) {
            char h1 = s[i+1], h2 = s[i+2];
            int hi = (h1 >= 'A') ? (h1 & ~0x20) - 'A' + 10 : h1 - '0';
            int lo = (h2 >= 'A') ? (h2 & ~0x20) - 'A' + 10 : h2 - '0';
            if (hi * 16 + lo) out += (char)(hi * 16 + lo);  // v2.52: bez znaku NUL
            i += 2;
        } else out += c;
    }
    return out;
}

