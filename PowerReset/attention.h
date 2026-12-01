#pragma once
// PowerReset v2.50 - pasek "Wymaga uwagi" na stronie glownej (czysta logika, bez dostepu do globalnych - testowalna w g++).
#include <Arduino.h>
#include <vector>

struct PrAttItem { char lvl; String txt; String href; };   // lvl: 'r' = pilne, 'y' = ostrzezenie

struct PrAttIn {
  int nIn = 0;
  uint8_t inState[4] = {0, 0, 0, 0};   // 0 = ok / niepilnowane, 1 = awaria, trwa reset/odliczanie, 2 = zablokowany (maks. resetow)
  String inName[4];
  bool pingEn = false;
  int pingBlocked = 0, pingRetry = 0;
  bool ntpOk = true;
  bool otaTrial = false;
  bool mdEn = false, mdDown = false;
  bool recentCrash = false;            // restart z powodu watchdoga / panic / brownout w ostatniej godzinie
  String crashReason;
  bool spiffsFull = false;
  bool defPass = false;
  int loginFails = 0, loginIps = 0;    // v2.59: nieudane logowania w ostatniej godzinie i liczba roznych adresow
  uint32_t globalLockSecs = 0;         // v2.59: blokada globalna logowania (s)
  long certDaysLeft = 100000;          // v2.61: dni do konca waznosci certyfikatu HTTPS (100000 = nieznane)
};

inline std::vector<PrAttItem> prAttBuild(const PrAttIn &in) {
  std::vector<PrAttItem> v;
  // pilne
  for (int i = 0; i < in.nIn && i < 4; i++)
    if (in.inState[i] == 2) v.push_back({'r', "Wejście " + String(i + 1) + " (" + in.inName[i] + "): wykonano maks. liczbę resetów, automat zablokowany", "/"});
  if (in.pingBlocked > 0) v.push_back({'r', "Nadzór ping: zablokowane pozycje (" + String(in.pingBlocked) + ")", "/ping"});
  if (in.mdEn && in.mdDown) v.push_back({'r', "MODIG MD20002 nie odpowiada – sprawdź zasilanie modułu i przewody RS485", "/modbus"});
  if (in.defPass) v.push_back({'r', "Ustawione hasło fabryczne – zmień je", "/changeAuth"});
  if (in.globalLockSecs > 0) v.push_back({'r', "Blokada logowania: zbyt wiele nieudanych prób (jeszcze " + String((in.globalLockSecs + 59) / 60) + " min)", "/activeSessions"});
  if (in.certDaysLeft <= 0) v.push_back({'r', "Certyfikat HTTPS wygasł – odnów go (Sieć → Certyfikat HTTPS)", "/changeNet"});
  // ostrzezenia
  if (in.certDaysLeft > 0 && in.certDaysLeft <= 90) v.push_back({'y', "Certyfikat HTTPS wygaśnie za " + String(in.certDaysLeft) + " dni – odnów go (Sieć → Certyfikat HTTPS)", "/changeNet"});
  for (int i = 0; i < in.nIn && i < 4; i++)
    if (in.inState[i] == 1) v.push_back({'y', "Wejście " + String(i + 1) + " (" + in.inName[i] + ") w awarii – trwa odliczanie lub reset", "/inputs"});
  if (in.globalLockSecs == 0 && in.loginFails >= 5) v.push_back({'y', "Nieudane logowania w ostatniej godzinie: " + String(in.loginFails) + " (z " + String(in.loginIps) + " adresów)", "/activeSessions"});
  if (in.pingRetry > 0) v.push_back({'y', "Nadzór ping: brak odpowiedzi (" + String(in.pingRetry) + ")", "/ping"});
  if (in.recentCrash) v.push_back({'y', "Niedawny restart urządzenia: " + in.crashReason, "/diagnostyka#watchdog"});
  if (in.spiffsFull) v.push_back({'y', "Pamięć plików prawie pełna – usuń zbędne pliki", "/diagnostyka#watchdog"});
  if (!in.ntpOk) v.push_back({'y', "Brak synchronizacji NTP – czas z przeglądarki", "/czas"});
  if (in.otaTrial) v.push_back({'y', "Nowa wersja programu w trybie próby – potwierdzi się sama po ruchu z sieci", "/updateFirmware"});
  return v;
}

inline String prAttEsc(const String &s) {
  String o;
  for (unsigned i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '"' || c == '\\') { o += '\\'; o += c; }
    else if ((unsigned char)c < 0x20) o += ' ';
    else o += c;
  }
  return o;
}

inline String prAttJson(const std::vector<PrAttItem> &v) {
  String j = "{\"i\":[";
  for (size_t k = 0; k < v.size(); k++) {
    if (k) j += ",";
    j += String("{\"l\":\"") + String(v[k].lvl) + "\",\"t\":\"" + prAttEsc(v[k].txt) + "\",\"h\":\"" + prAttEsc(v[k].href) + "\"}";
  }
  return j + "]}";
}
