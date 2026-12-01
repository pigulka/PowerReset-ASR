#ifndef SESSION_AUTH_H
#define SESSION_AUTH_H

#include <Arduino.h>
#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include <Preferences.h>
#include <map>
#include <vector>

// v2.03: usunieta nieuzywana lista uzytkownikow z jawnymi haslami w kodzie.
static constexpr size_t PR_MAX_SESSIONS = 8;  // v2.03: limit jednoczesnych sesji

// ====== Dane sesji ======
struct UserSession {
    String username;
    unsigned long lastActivity;  // millis()
    String clientIp;
    unsigned long loginTime;     // millis()
};

// DEKLARACJE GLOBALI (tylko extern!)
extern std::map<String, UserSession> sessionMap;
extern String httpUser;  // v2.03: tylko login (haslo jako skrot w auth_store)
extern Preferences preferences;
extern unsigned long SESSION_TIMEOUT;

// ====== Prototypy funkcji ======
String generateSessionId();
String getSessionIdFromCookie(const String& headers);
// v2.55: touch=false - odpytywanie w tle (GET /api/*, /diagnostics_data) NIE przedluza sesji
String checkSession(const String& headers, bool touch = true);
void handleLogin_POST(HttpConn & client, const String& body);
void handleLogout(HttpConn &client, const String& headers);
String decodeUrl(const String& s);
void loadHttpAuthFromPrefs();
String getCurrentDateTime();
void sendActiveSessionsPage(HttpConn &client);
void sendLoginPage(HttpConn & client, String msg);
void handleLogout(HttpConn &client);

#endif
