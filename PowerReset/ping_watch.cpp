#include "globals.h"
#include "ping_watch.h"
#include "md20002.h"
#include "functions.h"
#include "htmlpages.h"
#include <Preferences.h>
#include "text_safe.h"
#include "time_keeper.h"
#include "channel_times.h"

void sendCommonHtmlHeader(HttpConn &client, const String &title);
void sendCommonHtmlFooter(HttpConn &client);

// ---------------------------------------------------------------- konfiguracja
struct PwCfg {                                  // zapis w NVS jako tekst "t0".."t15"
  uint8_t en;
  uint32_t ip;          // a.b.c.d -> (a<<24)|(b<<16)|(c<<8)|d
  uint8_t ch;           // 0 = tylko log, 1..16 = kanal MD20002
  uint16_t ivMin;       // co ile minut sprawdzac (gdy odpowiada)
  uint16_t retrySec;    // powtorka po braku odpowiedzi
  uint8_t fails;        // ile nieudanych sprawdzen pod rzad -> reset
  uint16_t startMin;    // bezczynnosc po resecie [min]; 0 = do nastepnego planowego sprawdzenia (ivMin)
  uint8_t maxRes;       // maks. resetow pod rzad -> BLOKADA
};
static const PwCfg PW_DEF = {0, 0, 0, 5, 60, 3, 0, 3};   // v2.28: po resecie domyslnie do nastepnego sprawdzenia

enum PwState : uint8_t { PW_OK = 0, PW_RETRY, PW_AFTER_RESET, PW_BLOCKED, PW_PAUSED, PW_ALARM, PW_WAIT };

struct PwT {
  PwCfg c;
  String name;
  uint8_t st = PW_WAIT;
  unsigned long due = 0;
  uint8_t failCnt = 0;
  uint8_t resInRow = 0;
  String lastOk;
  uint16_t rtt = 0;
  int8_t lastRes = -1;       // -1 brak, 0 brak odpowiedzi, 1 odpowiada
  uint32_t okN = 0, failN = 0, resets = 0;
  String note;               // np. "kanał wyłączony"
  bool phased = false;       // v2.29: po pierwszym udanym sprawdzeniu termin przesuniety na swoje miejsce w kolejce
};
static PwT g_pw[PR_PW_MAX];

// ustawienia ogolne
static bool g_pwEn = false;
static uint16_t g_pwFrom = 0, g_pwTo = 1440;   // okno [min doby]; from==0 && to==1440 = cala doba
static uint8_t g_pwGapSec = 2;                 // przerwa miedzy pingami
static uint8_t g_pwCount = 2;                  // zapytan na jedno sprawdzenie
static bool g_pwSpread = true;                 // v2.29: rozkladaj sprawdzenia rowno w czasie

// watchdog sieci
struct PwNet { uint8_t en; uint32_t ip; uint16_t ivMin; uint16_t retrySec; uint8_t fails; uint8_t maxRestarts; };
static PwNet g_net = {0, 0, 5, 60, 3, 3};
static uint8_t g_netCnt = 0;                   // restarty pod rzad (NVS)
static uint8_t g_netFail = 0;
static unsigned long g_netDue = 0;
static int8_t g_netLast = -1;
static String g_netLastOk;
static uint16_t g_netRtt = 0;
static bool g_netLimitLogged = false;

// silnik
static int g_busy = -2;                        // -2 wolny, -1 watchdog sieci, 0..15 adres
static unsigned long g_lastEnd = 0;
static int g_rr = 0;
static const unsigned long PW_BOOT_GRACE_MS = 120000UL;   // 2 min po starcie na podniesienie sieci
static String g_pwWindowNote;

// ---------------------------------------------------------------- pomocnicze
static String pwIpStr(uint32_t ip) {
  if (!ip) return "";
  return String((ip >> 24) & 255) + "." + String((ip >> 16) & 255) + "." + String((ip >> 8) & 255) + "." + String(ip & 255);
}

static bool pwIpParse(const String &s, uint32_t &out) {
  uint32_t v = 0; int parts = 0; int cur = -1;
  for (size_t i = 0; i <= s.length(); i++) {
    char ch = i < s.length() ? s[i] : '.';
    if (ch >= '0' && ch <= '9') {
      cur = (cur < 0 ? 0 : cur) * 10 + (ch - '0');
      if (cur > 255) return false;
    } else if (ch == '.') {
      if (cur < 0) return false;
      v = (v << 8) | (uint32_t)cur; parts++; cur = -1;
      if (parts > 4) return false;
    } else return false;
  }
  if (parts != 4 || v == 0 || v == 0xFFFFFFFFUL) return false;
  out = v;
  return true;
}

static String pwKey(char p, int i) { return String(p) + String(i); }

// v2.28: bezczynnosc po resecie (zadnego sprawdzania); 0 = do nastepnego planowego sprawdzenia
static uint16_t pwIdleMin(const PwCfg &c) { return c.startMin ? c.startMin : c.ivMin; }

// zapis w NVS jako tekst (kopia ustawien config_backup obejmuje tylko liczby i tekst, bez blobow)
static String pwCfgStr(const PwCfg &c) {
  return String(c.en) + "," + String(c.ip) + "," + String(c.ch) + "," + String(c.ivMin) + "," + String(c.retrySec) + "," +
         String(c.fails) + "," + String(c.startMin) + "," + String(c.maxRes);
}
static bool pwCsv(const String &s, uint32_t *v, int n) {
  int p = 0;
  for (int k = 0; k < n; k++) {
    int e = s.indexOf(',', p);
    if (e < 0) { if (k != n - 1) return false; e = s.length(); }
    String part = s.substring(p, e);
    if (!part.length()) return false;
    v[k] = (uint32_t)strtoul(part.c_str(), nullptr, 10);
    p = e + 1;
  }
  return true;
}
static bool pwCfgParse(const String &s, PwCfg &c) {
  uint32_t v[8];
  if (!pwCsv(s, v, 8)) return false;
  c.en = v[0] ? 1 : 0; c.ip = v[1]; c.ch = (uint8_t)v[2]; c.ivMin = (uint16_t)v[3]; c.retrySec = (uint16_t)v[4];
  c.fails = (uint8_t)v[5]; c.startMin = (uint16_t)v[6]; c.maxRes = (uint8_t)v[7];
  return true;
}

static String mdDurPw(uint32_t s) {   // "60 s", "5 min", "2 h"
  if (s >= 3600) { uint32_t h = s / 3600, m = (s % 3600) / 60; return String(h) + " h" + (m ? " " + String(m) + " min" : String("")); }
  return prFmtSec(s);
}

static String pwIdleTxt(const PwCfg &c) {
  return c.startMin ? mdDurPw((uint32_t)c.startMin * 60UL) : "do nast. sprawdzenia (" + mdDurPw((uint32_t)c.ivMin * 60UL) + ")";
}

static String pwFmtMin(uint16_t m) {
  char b[8];
  snprintf(b, sizeof(b), "%02u:%02u", (unsigned)((m / 60) % 24), (unsigned)(m % 60));
  return String(b);
}

static bool pwInWindow(String &why) {
  if (!prTimeIsValid()) { why = "czekam na czas (NTP / przeglądarka)"; return false; }
  if (g_pwFrom == 0 && g_pwTo >= 1440) { why = "całą dobę"; return true; }
  int m = prLocalMinOfDay();
  bool in = (g_pwFrom <= g_pwTo) ? (m >= g_pwFrom && m < g_pwTo) : (m >= g_pwFrom || m < g_pwTo);
  why = String(in ? "w oknie " : "poza oknem ") + pwFmtMin(g_pwFrom) + "–" + pwFmtMin(g_pwTo);
  return in;
}

static String pwLabel(int i) {
  String s = "PING " + String(i + 1);
  if (g_pw[i].name.length()) s += " (" + g_pw[i].name + ")";
  return s + " " + pwIpStr(g_pw[i].c.ip);
}

static void pwSaveTarget(int i) {
  Preferences p;
  p.begin("ping", false);
  p.putString(pwKey('t', i).c_str(), pwCfgStr(g_pw[i].c));
  p.putString(pwKey('n', i).c_str(), g_pw[i].name);
  p.end();
}

static void pwSaveNetCnt() {
  Preferences p;
  p.begin("ping", false);
  p.putUChar("wcnt", g_netCnt);
  p.end();
}

static void pwClamp(PwCfg &c) {
  c.ch = c.ch > 16 ? 0 : c.ch;
  c.ivMin = constrain(c.ivMin, (uint16_t)1, (uint16_t)1440);
  c.retrySec = constrain(c.retrySec, (uint16_t)10, (uint16_t)3600);
  c.fails = constrain(c.fails, (uint8_t)1, (uint8_t)10);
  c.startMin = constrain(c.startMin, (uint16_t)0, (uint16_t)1440);   // v2.28: 0 = do nastepnego planowego sprawdzenia
  c.maxRes = constrain(c.maxRes, (uint8_t)1, (uint8_t)10);
}

void prPingBegin() {
  Preferences p;
  p.begin("ping", true);
  g_pwEn = p.getBool("en", false);
  g_pwFrom = p.getUShort("from", 0);
  g_pwTo = p.getUShort("to", 1440);
  g_pwGapSec = constrain(p.getUChar("gap", 2), (uint8_t)1, (uint8_t)60);
  g_pwCount = constrain(p.getUChar("cnt", 2), (uint8_t)1, (uint8_t)5);
  g_pwSpread = p.getBool("spread", true);
  {
    uint32_t v[6];
    if (pwCsv(p.getString("net", ""), v, 6)) {
      g_net.en = v[0] ? 1 : 0; g_net.ip = v[1]; g_net.ivMin = (uint16_t)v[2]; g_net.retrySec = (uint16_t)v[3];
      g_net.fails = (uint8_t)v[4]; g_net.maxRestarts = (uint8_t)v[5];
    }
  }
  g_netCnt = p.getUChar("wcnt", 0);
  for (int i = 0; i < PR_PW_MAX; i++) {
    PwT &t = g_pw[i];
    t.c = PW_DEF;
    PwCfg tmp;
    if (pwCfgParse(p.getString(pwKey('t', i).c_str(), ""), tmp)) t.c = tmp;
    pwClamp(t.c);
    t.name = prCleanText(p.getString(pwKey('n', i).c_str(), ""), 64);
    t.st = PW_WAIT; t.due = 0; t.failCnt = 0; t.resInRow = 0; t.phased = false;
  }
  p.end();
  if (g_pwFrom > 1440) g_pwFrom = 0;
  if (g_pwTo > 1440 || g_pwTo == 0) g_pwTo = 1440;
  g_net.ivMin = constrain(g_net.ivMin, (uint16_t)1, (uint16_t)1440);
  g_net.retrySec = constrain(g_net.retrySec, (uint16_t)10, (uint16_t)3600);
  g_net.fails = constrain(g_net.fails, (uint8_t)2, (uint8_t)20);
  g_net.maxRestarts = constrain(g_net.maxRestarts, (uint8_t)1, (uint8_t)10);
  g_netDue = 0;
  if (g_netCnt) addLog("[INFO] Watchdog sieci: start po restarcie z braku sieci (" + String(g_netCnt) + " pod rząd)");
}

static uint32_t pwNetIp() {
  if (g_net.ip) return g_net.ip;
  uint32_t gw = 0;
  pwIpParse(gatewayStr, gw);
  return gw;
}

// ---------------------------------------------------------------- wynik sprawdzenia
// v2.29: po pierwszym udanym sprawdzeniu (start, wlaczenie, dodanie, edycja) kazdy adres dostaje swoje
// miejsce w interwale: adres nr k z N sprawdzanych -> nastepne sprawdzenie za interwal*(k+1)/N.
// Potem zwykly interwal - sprawdzenia zostaja rozlozone rowno, zamiast wszystkie w tej samej minucie.
static unsigned long pwNextOkMs(int i) {
  PwT &t = g_pw[i];
  unsigned long iv = (unsigned long)t.c.ivMin * 60000UL;
  if (!g_pwSpread || t.phased) return iv;
  t.phased = true;
  int n = 0, rank = 0;
  for (int k = 0; k < PR_PW_MAX; k++) {
    if (!g_pw[k].c.en || !g_pw[k].c.ip) continue;
    if (k < i) rank++;
    n++;
  }
  if (n <= 1) return iv;
  return iv / (unsigned long)n * (unsigned long)(rank + 1);
}

static void pwOnResult(int i, bool ok, uint16_t rtt) {
  PwT &t = g_pw[i];
  unsigned long now = millis();
  t.lastRes = ok ? 1 : 0;
  if (ok) {
    t.okN++;
    t.rtt = rtt;
    t.lastOk = prNowStr();
    if (t.st == PW_RETRY || t.st == PW_AFTER_RESET || t.st == PW_BLOCKED || t.st == PW_ALARM)
      addLog("[INFO] " + pwLabel(i) + ": odpowiada (" + String(rtt) + " ms)" +
             (t.st == PW_BLOCKED ? " - blokada zdjeta" : t.st == PW_AFTER_RESET ? " - po resecie OK" : ""));
    t.st = PW_OK;
    t.failCnt = 0;
    t.resInRow = 0;
    t.note = "";
    t.due = now + pwNextOkMs(i);
    return;
  }
  t.failN++;
  if (t.st == PW_BLOCKED) {              // w blokadzie tylko sprawdzamy rzadko
    t.due = now + (unsigned long)t.c.ivMin * 60000UL;
    return;
  }
  if (t.failCnt < 255) t.failCnt++;
  if (t.failCnt < t.c.fails) {
    t.st = PW_RETRY;
    t.due = now + (unsigned long)t.c.retrySec * 1000UL;
    addLog("[WARN] " + pwLabel(i) + ": brak odpowiedzi " + String(t.failCnt) + "/" + String(t.c.fails) +
           " - powtórka za " + prFmtSec(t.c.retrySec));
    return;
  }
  // limit nieudanych sprawdzen osiagniety
  t.failCnt = 0;
  if (t.c.ch == 0) {
    if (t.st != PW_ALARM) addLog("[ERROR] " + pwLabel(i) + ": brak odpowiedzi " + String(t.c.fails) + "× - ALARM (bez resetu, tylko log)");
    t.st = PW_ALARM;
    t.due = now + (unsigned long)t.c.ivMin * 60000UL;
    return;
  }
  if (t.resInRow >= t.c.maxRes) {
    t.st = PW_BLOCKED;
    t.due = now + (unsigned long)t.c.ivMin * 60000UL;
    addLog("[ERROR] " + pwLabel(i) + ": BLOKADA - " + String(t.resInRow) + " resetów " + prMdChannelName(t.c.ch) +
           " bez skutku; dalej tylko sprawdzam co " + prFmtSec((uint32_t)t.c.ivMin * 60UL));
    return;
  }
  if (prMdChannelAutoReset(t.c.ch, "ping " + pwIpStr(t.c.ip) + " brak odpowiedzi " + String(t.c.fails) + "×")) {
    t.resInRow++;
    t.resets++;
    t.st = PW_AFTER_RESET;
    t.due = now + (unsigned long)pwIdleMin(t.c) * 60000UL;   // v2.28: po resecie nic nie robimy do tego czasu
    addLog("[INFO] " + pwLabel(i) + ": po resecie bez sprawdzania przez " + mdDurPw((uint32_t)pwIdleMin(t.c) * 60UL) +
           " (reset " + String(t.resInRow) + "/" + String(t.c.maxRes) + ")");
  } else {
    t.st = PW_RETRY;
    t.note = "reset niemożliwy (moduł/kanał)";
    t.due = now + (unsigned long)t.c.retrySec * 1000UL;
    addLog("[ERROR] " + pwLabel(i) + ": reset " + prMdChannelName(t.c.ch) + " niemożliwy (MD20002 nie odpowiada lub kanał wyłączony)");
  }
}

static void pwOnNetResult(bool ok, uint16_t rtt) {
  unsigned long now = millis();
  g_netLast = ok ? 1 : 0;
  if (ok) {
    g_netRtt = rtt;
    g_netLastOk = prNowStr();
    if (g_netFail) addLog("[INFO] Watchdog sieci: " + pwIpStr(pwNetIp()) + " odpowiada");
    g_netFail = 0;
    g_netLimitLogged = false;
    if (g_netCnt) { g_netCnt = 0; pwSaveNetCnt(); }
    g_netDue = now + (unsigned long)g_net.ivMin * 60000UL;
    return;
  }
  if (g_netFail < 255) g_netFail++;
  if (g_netFail < g_net.fails) {
    addLog("[WARN] Watchdog sieci: " + pwIpStr(pwNetIp()) + " brak odpowiedzi " + String(g_netFail) + "/" + String(g_net.fails));
    g_netDue = now + (unsigned long)g_net.retrySec * 1000UL;
    return;
  }
  if (g_netCnt >= g_net.maxRestarts) {
    if (!g_netLimitLogged)
      addLog("[ERROR] Watchdog sieci: brak sieci, ale już " + String(g_netCnt) + " restartów pod rząd - kolejny pominięty (czekam na sieć)");
    g_netLimitLogged = true;
    g_netFail = 0;
    g_netDue = now + (unsigned long)g_net.ivMin * 60000UL;
    return;
  }
  g_netCnt++;
  pwSaveNetCnt();
  addLog("[ERROR] Watchdog sieci: " + pwIpStr(pwNetIp()) + " nie odpowiada " + String(g_net.fails) + "× - RESTART PowerReset (" +
         String(g_netCnt) + "/" + String(g_net.maxRestarts) + ")");
  g_netFail = 0;
  g_netDue = now + (unsigned long)g_net.ivMin * 60000UL;
  prPwRestartEsp();
}

// ---------------------------------------------------------------- petla
void prPingLoop() {
  unsigned long now = millis();
  if (g_busy != -2) {
    uint8_t rep = 0; uint16_t rtt = 0;
    int r = prIcmpPoll(rep, rtt);
    if (r == 0) return;
    int who = g_busy;
    g_busy = -2;
    g_lastEnd = now;
    if (r == 1) {
      if (who == -1) pwOnNetResult(rep > 0, rtt);
      else if (who >= 0) pwOnResult(who, rep > 0, rtt);
    }
    return;
  }
  if (now < PW_BOOT_GRACE_MS) return;
  if (now - g_lastEnd < (unsigned long)g_pwGapSec * 1000UL) return;

  // 1) watchdog sieci - cala doba
  if (g_net.en && pwNetIp() && (long)(now - g_netDue) >= 0) {
    if (prIcmpStart(pwNetIp(), g_pwCount, 1000)) { g_busy = -1; return; }
    g_netDue = now + 10000UL;
  }

  // 2) adresy - tylko w oknie godzin
  if (!g_pwEn) { g_pwWindowNote = "nadzór wyłączony"; return; }
  if (!pwInWindow(g_pwWindowNote)) return;
  for (int k = 0; k < PR_PW_MAX; k++) {
    int i = (g_rr + k) % PR_PW_MAX;
    PwT &t = g_pw[i];
    if (!t.c.en || !t.c.ip) continue;
    if ((long)(now - t.due) < 0) continue;
    if (t.c.ch) {
      uint8_t m = prMdChannelMode(t.c.ch);
      if (m != MD_POWERED) {   // kanal swiadomie wylaczony albo w resecie - nie sprawdzamy
        if (t.st != PW_PAUSED && t.st != PW_AFTER_RESET) t.st = PW_PAUSED;
        t.note = (m == MD_RESET) ? "kanał w resecie" : "kanał wyłączony";
        t.failCnt = 0;
        t.due = now + 60000UL;
        continue;
      }
      if (t.st == PW_PAUSED) { t.st = PW_WAIT; t.note = ""; }
    }
    if (prIcmpStart(t.c.ip, g_pwCount, 1000)) {
      g_busy = i;
      g_rr = (i + 1) % PR_PW_MAX;
    } else {
      t.due = now + 10000UL;
    }
    return;
  }
}

// ---------------------------------------------------------------- HTTP
static String pwParam(const String &body, const String &name) {
  String key = name + "=";
  int p = 0;
  while (true) {
    p = body.indexOf(key, p);
    if (p < 0) return "";
    if (p == 0 || body[p - 1] == '&') break;
    p += key.length();
  }
  p += key.length();
  int e = body.indexOf('&', p);
  if (e < 0) e = body.length();
  return urlDecode(body.substring(p, e));
}

static uint16_t pwParseHHMM(const String &s, uint16_t def) {
  int c = s.indexOf(':');
  if (c < 1) return def;
  int h = s.substring(0, c).toInt(), m = s.substring(c + 1).toInt();
  if (h < 0 || h > 24 || m < 0 || m > 59 || (h == 24 && m)) return def;
  return (uint16_t)(h * 60 + m);
}

static void pwRedirect(HttpConn &client) {
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /ping");
  client.println("Connection: close");
  client.println();
}

static void pwSaveNet() {
  Preferences p;
  p.begin("ping", false);
  p.putString("net", String(g_net.en) + "," + String(g_net.ip) + "," + String(g_net.ivMin) + "," + String(g_net.retrySec) + "," +
                       String(g_net.fails) + "," + String(g_net.maxRestarts));
  p.end();
}

// v2.27: ustawienia ogolne nadzoru (bez watchdoga sieci - osobny formularz)
void handlePingSettings_POST(HttpConn &client, const String &body) {
  String who = client.remoteIP().toString();
  bool en = pwParam(body, "en") == "1";
  uint16_t from = pwParseHHMM(pwParam(body, "from"), 0), to = pwParseHHMM(pwParam(body, "to"), 1440);
  if (to == 0) to = 1440;
  uint8_t gap = constrain(pwParam(body, "gap").toInt(), 1, 60);
  uint8_t cnt = constrain(pwParam(body, "cnt").toInt(), 1, 5);
  bool spread = pwParam(body, "spread") == "1";
  bool wasEn = g_pwEn;
  bool wasSpread = g_pwSpread;
  g_pwEn = en; g_pwFrom = from; g_pwTo = to; g_pwGapSec = gap; g_pwCount = cnt; g_pwSpread = spread;
  Preferences p;
  p.begin("ping", false);
  p.putBool("en", en); p.putUShort("from", from); p.putUShort("to", to);
  p.putUChar("gap", gap); p.putUChar("cnt", cnt); p.putBool("spread", spread);
  p.end();
  int used = 0;
  for (int i = 0; i < PR_PW_MAX; i++) if (g_pw[i].c.ip && g_pw[i].c.en) used++;
  addLog("[SYSTEM] Nadzór ping: " + String(en ? "WŁĄCZONY" : "wyłączony") + ", okno " + pwFmtMin(from) + "–" + pwFmtMin(to) +
         ", " + String(cnt) + " ping/sprawdzenie, przerwa " + String(gap) + " s, adresów: " + String(used) + " - " + who);
  if (!wasEn && en) for (int i = 0; i < PR_PW_MAX; i++) { g_pw[i].due = millis(); g_pw[i].st = PW_WAIT; g_pw[i].phased = false; }
  if (spread && !wasSpread) for (int i = 0; i < PR_PW_MAX; i++) g_pw[i].phased = false;   // przy nastepnym OK - na swoje miejsce
  pwRedirect(client);
}

// v2.27: watchdog sieci - osobny formularz
void handlePingNet_POST(HttpConn &client, const String &body) {
  String who = client.remoteIP().toString();
  PwNet n = g_net;
  n.en = pwParam(body, "wen") == "1";
  uint32_t ip = 0;
  String wip = pwParam(body, "wip");
  wip.trim();
  if (wip.length() && !pwIpParse(wip, ip)) { sendHttpError(client, "400 Bad Request", "Zły adres IP watchdoga sieci."); return; }
  n.ip = ip;
  n.ivMin = constrain(pwParam(body, "wiv").toInt(), 1, 1440);
  n.retrySec = constrain(pwParam(body, "wrs").toInt(), 10, 3600);
  n.fails = constrain(pwParam(body, "wf").toInt(), 2, 20);
  n.maxRestarts = constrain(pwParam(body, "wmx").toInt(), 1, 10);
  bool wasNet = g_net.en;
  g_net = n;
  pwSaveNet();
  if (!wasNet && n.en) { g_netCnt = 0; pwSaveNetCnt(); g_netFail = 0; g_netDue = millis(); }
  addLog("[SYSTEM] Watchdog sieci: " + (n.en ? "WŁĄCZONY (" + pwIpStr(pwNetIp()) + ", co " + String(n.ivMin) + " min, " + String(n.fails) +
                                               "× → restart, maks. " + String(n.maxRestarts) + " pod rząd)" : String("wyłączony")) + " - " + who);
  pwRedirect(client);
}

void handlePingEdit_POST(HttpConn &client, const String &body) {
  int n = pwParam(body, "t").toInt();
  if (n < 1 || n > PR_PW_MAX) { sendHttpError(client, "400 Bad Request", "Zły numer pozycji."); return; }
  PwT &t = g_pw[n - 1];
  PwCfg c = t.c;
  String ips = pwParam(body, "ip");
  ips.trim();
  uint32_t ip = 0;
  if (ips.length() && !pwIpParse(ips, ip)) { sendHttpError(client, "400 Bad Request", "Zły adres IP (np. 10.227.17.50)."); return; }
  c.ip = ip;
  c.en = (pwParam(body, "en") == "1" && ip) ? 1 : 0;
  c.ch = (uint8_t)constrain(pwParam(body, "ch").toInt(), 0, 16);
  if (c.ch > prModbusChannelCount()) { sendHttpError(client, "400 Bad Request", "Ten moduł ma tylko " + String(prModbusChannelCount()) + " kanałów."); return; }   // v2.51
  c.ivMin = pwParam(body, "iv").toInt();
  c.retrySec = pwParam(body, "rs").toInt();
  c.fails = pwParam(body, "f").toInt();
  c.startMin = pwParam(body, "sm").toInt();
  c.maxRes = pwParam(body, "mr").toInt();
  pwClamp(c);
  t.c = c;
  t.name = prCleanText(pwParam(body, "name"), 64);
  t.st = PW_WAIT; t.failCnt = 0; t.resInRow = 0; t.note = ""; t.due = millis(); t.phased = false;
  pwSaveTarget(n - 1);
  addLog("[INFO] Nadzór ping " + String(n) + ": " + (t.name.length() ? t.name : String("-")) + ", " + (ip ? pwIpStr(ip) : String("brak IP")) +
         ", " + (c.ch ? prMdChannelName(c.ch) : String("tylko log")) + ", co " + String(c.ivMin) + " min, powtórka " + String(c.retrySec) +
         " s, limit " + String(c.fails) + ", po resecie bez sprawdzania " + pwIdleTxt(c) + ", maks. resetów " + String(c.maxRes) +
         (c.en ? "" : " (wyłączony)") + " - " + client.remoteIP().toString());
  pwRedirect(client);
}

void handlePingAction_POST(HttpConn &client, const String &body) {
  int n = pwParam(body, "t").toInt();
  String a = pwParam(body, "a");
  String who = client.remoteIP().toString();
  if (a == "netreset") {
    g_netCnt = 0; g_netFail = 0; g_netLimitLogged = false; pwSaveNetCnt();
    addLog("[INFO] Watchdog sieci: licznik restartów wyzerowany - " + who);
    pwRedirect(client);
    return;
  }
  if (a == "add") {   // v2.27: szybkie dodanie adresu z domyslnymi czasami
    String ips = pwParam(body, "ip");
    ips.trim();
    uint32_t ip = 0;
    if (!pwIpParse(ips, ip)) { sendHttpError(client, "400 Bad Request", "Zły adres IP (np. 10.227.17.50)."); return; }
    int k = -1;
    for (int i = 0; i < PR_PW_MAX; i++) if (!g_pw[i].c.ip) { k = i; break; }
    if (k < 0) { sendHttpError(client, "409 Conflict", "Wszystkie 16 pozycji zajęte – usuń albo edytuj istniejącą."); return; }
    PwT &t = g_pw[k];
    t.c = PW_DEF;
    t.c.en = 1;
    t.c.ip = ip;
    t.c.ch = (uint8_t)constrain(pwParam(body, "ch").toInt(), 0, 16);
    if (t.c.ch > prModbusChannelCount()) { sendHttpError(client, "400 Bad Request", "Ten moduł ma tylko " + String(prModbusChannelCount()) + " kanałów."); return; }   // v2.51
    t.name = prCleanText(pwParam(body, "name"), 64);
    t.st = PW_WAIT; t.failCnt = 0; t.resInRow = 0; t.note = ""; t.due = millis(); t.lastOk = ""; t.lastRes = -1; t.phased = false;
    pwSaveTarget(k);
    addLog("[INFO] Nadzór ping " + String(k + 1) + ": dodano " + (t.name.length() ? t.name + " " : String("")) + pwIpStr(ip) + ", " +
           (t.c.ch ? prMdChannelName(t.c.ch) : String("tylko log")) + " - " + who);
    pwRedirect(client);
    return;
  }
  if (n < 1 || n > PR_PW_MAX) { sendHttpError(client, "400 Bad Request", "Zły numer pozycji."); return; }
  PwT &t = g_pw[n - 1];
  if (a == "del") {
    addLog("[INFO] " + pwLabel(n - 1) + ": usunięto z nadzoru - " + who);
    t.c = PW_DEF; t.name = ""; t.st = PW_WAIT; t.failCnt = 0; t.resInRow = 0; t.note = ""; t.lastOk = ""; t.lastRes = -1;
    pwSaveTarget(n - 1);
    pwRedirect(client);
    return;
  }
  if (a == "now") {
    t.due = millis();
    if (t.st == PW_BLOCKED) t.st = PW_BLOCKED;   // sprawdzenie nie zdejmuje blokady - tylko odpowiedz
  } else if (a == "unblock") {
    t.st = PW_WAIT; t.failCnt = 0; t.resInRow = 0; t.due = millis();
    addLog("[INFO] " + pwLabel(n - 1) + ": blokada zdjęta ręcznie - " + who);
  } else { sendHttpError(client, "400 Bad Request", "Nieznana akcja."); return; }
  pwRedirect(client);
}

void sendApiPing(HttpConn &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: application/json");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println();
  String w;
  pwInWindow(w);
  if (!g_pwEn) w = "nadzór wyłączony";
  client.print("{\"en\":" + String(g_pwEn ? 1 : 0) + ",\"sp\":" + String(g_pwSpread ? 1 : 0) + ",\"win\":\"" + w + "\",\"busy\":" + String(g_busy) +
               ",\"net\":{\"en\":" + String(g_net.en) + ",\"ip\":\"" + pwIpStr(pwNetIp()) + "\",\"last\":" + String(g_netLast) +
               ",\"fail\":" + String(g_netFail) + ",\"cnt\":" + String(g_netCnt) + ",\"max\":" + String(g_net.maxRestarts) +
               ",\"rtt\":" + String(g_netRtt) + ",\"ok\":\"" + g_netLastOk + "\"},\"t\":[");
  unsigned long now = millis();
  for (int i = 0; i < PR_PW_MAX; i++) {
    const PwT &t = g_pw[i];
    long due = (long)(t.due - now) / 1000;
    client.print(String(i ? "," : "") + "{\"en\":" + String(t.c.en) + ",\"st\":" + String(t.st) + ",\"f\":" + String(t.failCnt) +
                 ",\"rr\":" + String(t.resInRow) + ",\"rtt\":" + String(t.rtt) + ",\"lr\":" + String(t.lastRes) +
                 ",\"ok\":\"" + t.lastOk + "\",\"due\":" + String(due > 0 ? due : 0) + ",\"n\":\"" + t.note + "\",\"res\":" + String(t.resets) + "}");
  }
  client.println("]}");
}

static const char *PW_BOX = "background:#13171d;border:1px solid #222b36;border-radius:12px;padding:18px 20px;margin-bottom:16px;";

static void pwNum(HttpConn &client, const char *label, const char *name, int val, int mn, int mx, const char *unit) {
  client.print("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>");
  client.print(label);
  client.print("</label><input type='number' name='"); client.print(name);
  client.print("' min='" + String(mn) + "' max='" + String(mx) + "' value='" + String(val) + "' style='width:96px;'> <span style='color:#9ca3af;font-size:12px;'>");
  client.print(unit);
  client.println("</span></div>");
}

static void pwChSelect(HttpConn &client, uint8_t cur) {
  client.println("<select name='ch'>");
  client.println(String("<option value='0'") + (cur == 0 ? " selected" : "") + ">tylko wpis w logu (bez resetu)</option>");
  if (prModbusEnabled() || cur) {
    const int maxC = prModbusChannelCount() > (int)cur ? prModbusChannelCount() : (int)cur;   // v2.51: tyle kanalow, ile ma modul
    for (int c = 1; c <= maxC; c++)
      client.println("<option value='" + String(c) + "'" + (cur == c ? " selected" : "") + ">reset modułu " + prHtml(c <= prModbusChannelCount() ? prMdChannelName(c) : String("CH" + String(c) + " (poza liczbą kanałów modułu)")) + "</option>");
  }
  client.println("</select>");
}

void sendPingPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Nadzór ping");
  sendMainContainerBegin(client, "Nadzór ping");
  int used = 0, free = -1;
  for (int i = 0; i < PR_PW_MAX; i++) { if (g_pw[i].c.ip) used++; else if (free < 0) free = i; }

  // --- 1. Adresy ---
  client.print("<div style='"); client.print(PW_BOX); client.println("'>");
  client.println("<div style='display:flex;justify-content:space-between;align-items:center;gap:12px;flex-wrap:wrap;margin-bottom:10px;'>"
                 "<h3 style='margin:0;color:#f3f4f6;'>1. Adresy do sprawdzania (" + String(used) + " z " + String(PR_PW_MAX) + ")</h3>"
                 "<span id='pwWin' style='color:#9ca3af;font-size:13px;'>…</span></div>");
  if (free >= 0) {
    client.println("<form method='POST' action='/ping/act' onsubmit=\"return confirm('Dodać adres '+this.ip.value+' do nadzoru?');\" "
                   "style='display:flex;gap:10px;align-items:flex-end;flex-wrap:wrap;background:#161b22;border:1px solid #222b36;border-radius:10px;padding:12px 14px;margin-bottom:12px;'>"
                   "<input type='hidden' name='a' value='add'>"
                   "<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>Nazwa</label><input type='text' name='name' maxlength='40' placeholder='np. NVR szafa A' style='width:200px;'></div>"
                   "<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>Adres IP</label><input type='text' name='ip' maxlength='15' required placeholder='10.227.17.50' style='width:150px;'></div>"
                   "<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>Gdy nie odpowiada</label>");
    pwChSelect(client, 0);
    client.println("</div><button class='prim' type='submit'>Dodaj adres</button></form>");
    if (!prModbusEnabled())
      client.println("<p style='color:#9ca3af;font-size:12px;margin:-4px 0 12px 0;'>Modbus MD20002 wyłączony – na razie tylko „wpis w logu”. Reset kanału wybierzesz w „Edytuj”, gdy moduł będzie podłączony.</p>");
    client.println("<p style='color:#9ca3af;font-size:12px;margin:-4px 0 12px 0;'>Nowy adres: co 5 min, powtórka po 60 s, 3× bez odpowiedzi → akcja; po resecie bez sprawdzania do następnego planowego sprawdzenia; maks. 3 resety pod rząd. Zmienisz w „Edytuj”.</p>");
  }
  if (!used) {
    client.println("<p style='color:#9ca3af;margin:0;'>Brak adresów – dodaj pierwszy powyżej.</p>");
  } else {
    client.println("<div style='overflow-x:auto;'><table style='width:100%;font-size:13px;'><tr><th>#</th><th>Nazwa / IP</th><th>Gdy nie odpowiada</th><th>Co ile · powtórka · limit</th><th>Stan</th><th>Ostatnio OK</th><th></th></tr>");
    for (int i = 0; i < PR_PW_MAX; i++) {
      const PwT &t = g_pw[i];
      if (!t.c.ip) continue;
      String n = String(i + 1);
      client.print("<tr><td>" + n + "</td><td><b style='color:#f3f4f6;'>" + (t.name.length() ? prHtml(t.name) : String("–")) + "</b><br><span style='color:#9ca3af;'>" + pwIpStr(t.c.ip) + "</span></td>");
      client.print("<td>" + (t.c.ch ? "reset " + prHtml(prMdChannelName(t.c.ch)) : String("tylko log")) + "</td><td>");
      client.print(mdDurPw((uint32_t)t.c.ivMin * 60UL) + " · " + mdDurPw(t.c.retrySec) + " · " + String(t.c.fails) + "×" +
                   (t.c.ch ? "<br><span style='color:#9ca3af;'>po resecie bez sprawdzania: " + pwIdleTxt(t.c) + " · maks. " + String(t.c.maxRes) + " resetów</span>" : String("")));
      client.print("</td><td><span id='pws" + n + "'>" + (t.c.en ? "…" : "wyłączony") + "</span></td><td id='pwo" + n + "' style='color:#9ca3af;'></td><td style='white-space:nowrap;'>");
      client.print("<a class='btn' href='/ping/edit?t=" + n + "' style='padding:5px 9px;font-size:12px;'>Edytuj</a>");
      if (t.c.en) {
        client.print(" <form method='POST' action='/ping/act' style='display:inline'><input type='hidden' name='t' value='" + n + "'><button name='a' value='now' style='padding:5px 9px;font-size:12px;'>Sprawdź</button></form>");
        client.print(" <form method='POST' action='/ping/act' style='display:inline' onsubmit=\"return confirm('Zdjąć blokadę pozycji " + n + "? Nadzór zacznie od nowa (z resetami).');\"><input type='hidden' name='t' value='" + n +
                     "'><button id='pwu" + n + "' name='a' value='unblock' class='danger' style='padding:5px 9px;font-size:12px;display:none;'>Odblokuj</button></form>");
      }
      client.print(" <form method='POST' action='/ping/act' style='display:inline' onsubmit=\"return confirm('Usunąć " + pwIpStr(t.c.ip) + " z nadzoru?');\"><input type='hidden' name='t' value='" + n +
                   "'><button name='a' value='del' class='danger' style='padding:5px 9px;font-size:12px;'>Usuń</button></form>");
      client.println("</td></tr>");
    }
    client.println("</table></div>");
  }
  client.println("</div>");

  // --- 2. Ustawienia nadzoru ---
  client.print("<div style='"); client.print(PW_BOX); client.println("'>");
  client.println("<h3 style='margin:0 0 6px 0;color:#f3f4f6;'>2. Kiedy i jak często</h3>");
  client.println("<p style='color:#9ca3af;margin:0 0 12px 0;font-size:13px;'>Brak odpowiedzi → powtórka → po „limicie” pod rząd: reset kanału MD20002 albo wpis w logu. "
                 "Pingi idą po kolei, z przerwą – bez obciążania sieci. Sprawdzanie tylko w oknie godzin i przy znanym czasie urządzenia.</p>");
  client.println("<form method='POST' action='/ping/settings' onsubmit=\"return confirm('Zapisać ustawienia nadzoru ping?');\">");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:12px;'><input type='checkbox' name='en' value='1'");
  if (g_pwEn) client.print(" checked");
  client.println("> <b>Nadzór ping włączony</b></label>");
  client.println("<div style='display:flex;gap:18px;flex-wrap:wrap;margin-bottom:14px;'>");
  client.println("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>Sprawdzaj od</label><input type='time' name='from' value='" + pwFmtMin(g_pwFrom) + "'></div>");
  client.println("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>do</label><input type='time' name='to' value='" + (g_pwTo >= 1440 ? String("00:00") : pwFmtMin(g_pwTo)) +
                 "'> <span style='color:#9ca3af;font-size:12px;'>00:00–00:00 = cała doba</span></div>");
  pwNum(client, "Pingów na sprawdzenie", "cnt", g_pwCount, 1, 5, "(1–5)");
  pwNum(client, "Przerwa między pingami", "gap", g_pwGapSec, 1, 60, "s");
  client.println("</div>");
  client.print("<label style='display:flex;gap:10px;align-items:flex-start;margin-bottom:12px;'><input type='checkbox' name='spread' value='1'");
  if (g_pwSpread) client.print(" checked");
  client.println("> <span><b>Rozkładaj sprawdzenia równo w czasie</b><br><span style='color:#9ca3af;font-size:13px;'>Po pierwszym sprawdzeniu każdy adres dostaje swoje miejsce w interwale "
                 "(np. 12 adresów co 12 h → jedno sprawdzenie mniej więcej co godzinę zamiast wszystkich w tej samej minucie). Odświeżanie strony nie wysyła pingów.</span></span></label>");
  client.println("<button class='prim' type='submit'>Zapisz</button></form></div>");

  // --- 3. Watchdog sieci ---
  client.print("<div style='"); client.print(PW_BOX); client.println("'>");
  client.println("<h3 style='margin:0 0 6px 0;color:#f3f4f6;'>3. Watchdog sieci – restart PowerReset</h3>");
  client.println("<p style='color:#9ca3af;margin:0 0 12px 0;font-size:13px;'>Niezależny od adresów powyżej. Pinguje bramę (albo podany adres) przez całą dobę; po „limicie” nieudanych sprawdzeń restartuje PowerReset "
                 "(urządzenia zostają zasilone). Maks. restartów pod rząd – potem tylko czeka na sieć (np. gdy padł switch).</p>");
  client.println("<form method='POST' action='/ping/net' onsubmit=\"return confirm('Zapisać ustawienia watchdoga sieci?');\">");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:12px;'><input type='checkbox' name='wen' value='1'");
  if (g_net.en) client.print(" checked");
  client.println("> <b>Watchdog sieci włączony</b></label>");
  client.println("<div style='display:flex;gap:18px;flex-wrap:wrap;margin-bottom:12px;'>");
  client.println("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>Sprawdzany adres (puste = brama " + gatewayStr + ")</label><input type='text' name='wip' maxlength='15' value='" +
                 pwIpStr(g_net.ip) + "' placeholder='" + gatewayStr + "' style='width:150px;'></div>");
  pwNum(client, "Co ile", "wiv", g_net.ivMin, 1, 1440, "min");
  pwNum(client, "Powtórka po", "wrs", g_net.retrySec, 10, 3600, "s");
  pwNum(client, "Limit", "wf", g_net.fails, 2, 20, "nieudanych");
  pwNum(client, "Maks. restartów pod rząd", "wmx", g_net.maxRestarts, 1, 10, "");
  client.println("</div><p id='pwNet' style='color:#9ca3af;font-size:13px;margin:0 0 12px 0;'>…</p>");
  client.println("<button class='prim' type='submit'>Zapisz</button></form>");
  if (g_netCnt)
    client.println("<form method='POST' action='/ping/act' style='margin-top:8px;' onsubmit=\"return confirm('Wyzerować licznik restartów watchdoga sieci?');\"><input type='hidden' name='a' value='netreset'><button>Wyzeruj licznik restartów (" +
                   String(g_netCnt) + ")</button></form>");
  client.println("</div>");

  client.println(F("<script>"
    "var PWS=[['OK','#12301f','#86efac'],['BRAK ODPOWIEDZI','#3b2a0b','#fcd34d'],['PO RESECIE – bez sprawdzania','#13294a','#93c5fd'],['BLOKADA','#450a0a','#fca5a5'],['PAUZA','#1c2530','#9ca3af'],['ALARM','#450a0a','#fca5a5'],['CZEKA','#1c2530','#9ca3af']];"
    "function pwT(s){s=Math.max(0,s|0);if(s<120)return s+' s';var h=Math.floor(s/3600),m=Math.floor(s%3600/60);return h?h+' h '+m+' min':m+' min';}"
    "function pwUpd(){fetch('/api/ping',{cache:'no-store'}).then(function(r){return r.json();}).then(function(d){"
    "var q=[];(d.t||[]).forEach(function(t,i){if(t.en)q.push([t.due,i+1]);});q.sort(function(a,b){return a[0]-b[0];});var Q={};q.forEach(function(x,k){Q[x[1]]=k+1;});"
    "var w=document.getElementById('pwWin');if(w)w.textContent=d.en?('Nadzór: '+d.win+(q.length?' · następne: poz. '+q[0][1]+' za '+pwT(q[0][0]):'')+(d.sp?' · rozłożone':'')):'Nadzór WYŁĄCZONY – włącz w punkcie 2';"
    "var n=d.net,e=document.getElementById('pwNet');if(e)e.textContent=n.en?('Watchdog sieci: '+n.ip+' · '+(n.last<0?'jeszcze nie sprawdzano':n.last?('odpowiada '+n.rtt+' ms, ostatnio OK '+n.ok):('brak odpowiedzi '+n.fail+'×'))+' · restartów pod rząd: '+n.cnt+'/'+n.max):'Watchdog sieci wyłączony.';"
    "(d.t||[]).forEach(function(t,i){var k=i+1,s=document.getElementById('pws'+k);if(!s||!t.en)return;var c=PWS[t.st]||PWS[6],x=c[0];"
    "if(t.st==1)x+=' '+t.f+'×';if(t.st==2||t.st==1||t.st==6||t.st==0)x+=' · za '+pwT(t.due);if(t.rr)x+=' · resetów '+t.rr;if(t.n)x+=' · '+t.n;if(d.en&&Q[k])x+=' · #'+Q[k];"
    "s.textContent=x;s.style.cssText='padding:2px 8px;border-radius:999px;font-size:12px;font-weight:600;background:'+c[1]+';color:'+c[2];"
    "var o=document.getElementById('pwo'+k);if(o)o.textContent=t.ok?(t.ok.slice(5,16)+(t.lr==1?' · '+t.rtt+' ms':'')):'–';"
    "var u=document.getElementById('pwu'+k);if(u)u.style.display=t.st==3?'':'none';});"
    "}).catch(function(){});}"
    "pwUpd();setInterval(pwUpd,3000);</script>"));
  client.println("</div>");
  sendCommonHtmlFooter(client);
}

void sendPingEditPage_GET(HttpConn &client, const String &requestLine) {
  int n = getParamValue(requestLine, "t").toInt();
  if (n < 1 || n > PR_PW_MAX) { sendHttpError(client, "400 Bad Request", "Zły numer pozycji."); return; }
  const PwT &t = g_pw[n - 1];
  String s = String(n);
  sendCommonHtmlHeader(client, "Nadzór ping – " + s);
  sendMainContainerBegin(client, "Nadzór ping – pozycja " + s);
  client.println("<form method='POST' action='/ping/edit' onsubmit=\"return confirm('Zapisać pozycję " + s + "?');\" style='max-width:640px;'>");
  client.println("<input type='hidden' name='t' value='" + s + "'>");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:12px;'><input type='checkbox' name='en' value='1'");
  if (t.c.en) client.print(" checked");
  client.println("> <b>Sprawdzaj ten adres</b></label>");
  client.println("<div style='display:flex;gap:18px;flex-wrap:wrap;margin-bottom:14px;'>");
  client.println("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>Nazwa</label><input type='text' name='name' maxlength='40' value='" + prHtml(t.name) + "' style='width:260px;'></div>");
  client.println("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>Adres IP</label><input type='text' name='ip' maxlength='15' value='" + pwIpStr(t.c.ip) + "' placeholder='10.227.17.50' style='width:150px;'></div>");
  client.println("</div>");
  client.println("<label style='display:block;margin-bottom:4px;color:#cbd5e1;font-size:13px;'>Gdy nie odpowiada</label><div style='margin-bottom:14px;'>");
  pwChSelect(client, t.c.ch);
  if (!prModbusEnabled()) client.println("<div style='color:#9ca3af;font-size:12px;margin-top:4px;'>Modbus MD20002 wyłączony – reset kanału będzie możliwy po włączeniu modułu.</div>");
  client.println("</div>");
  client.println("<div style='display:flex;gap:18px;flex-wrap:wrap;margin-bottom:16px;'>");
  pwNum(client, "Sprawdzaj co", "iv", t.c.ivMin, 1, 1440, "min");
  pwNum(client, "Powtórka po braku odp.", "rs", t.c.retrySec, 10, 3600, "s");
  pwNum(client, "Limit nieudanych", "f", t.c.fails, 1, 10, "→ reset");
  pwNum(client, "Po resecie nie sprawdzaj przez", "sm", t.c.startMin, 0, 1440, "min (0 = do następnego planowego sprawdzenia)");
  pwNum(client, "Maks. resetów pod rząd", "mr", t.c.maxRes, 1, 10, "→ blokada");
  client.println("</div>");
  client.println("<p style='color:#9ca3af;font-size:13px;margin:0 0 14px 0;'>Przykład: sprawdzaj co 720 min (12 h); brak odpowiedzi → powtórka po 60 s; 3× bez odpowiedzi → reset kanału; "
                 "po resecie urządzenie zostaje w spokoju do następnego planowego sprawdzenia (0) – bez sprawdzania „czy wstało”; "
                 "jeśli przy kolejnych sprawdzeniach dalej nie odpowiada – po „maks. resetów” blokada (tylko wpis w logu, odblokowanie gdy odpowie).</p>");
  client.println("<button class='prim' type='submit'>Zapisz</button> <a class='btn' href='/ping'>Anuluj</a></form>");
  client.println("</div>");
  sendCommonHtmlFooter(client);
}


// =====================================================================================
// v2.50: skrot nadzoru ping na stronie glownej + liczniki dla paska "Wymaga uwagi"
// =====================================================================================
void prPingCounts(bool &enabled, int &entries, int &blocked, int &retry) {
  enabled = g_pwEn; entries = blocked = retry = 0;
  if (!g_pwEn) return;
  for (int i = 0; i < PR_PW_MAX; i++) {
    if (!g_pw[i].c.en) continue;
    entries++;
    if (g_pw[i].st == PW_BLOCKED) blocked++;
    else if (g_pw[i].st == PW_RETRY || g_pw[i].st == PW_ALARM) retry++;
  }
}

void prPingMainSection(HttpConn &client) {
  int entries = 0;
  for (int i = 0; i < PR_PW_MAX; i++) if (g_pw[i].c.en) entries++;
  client.println("<section style='margin-top:16px;background:#161b22;border:1px solid #222b36;border-radius:12px;padding:14px 18px;'>");
  client.print("<div style='display:flex;align-items:center;gap:10px;flex-wrap:wrap;'><b style='color:#f3f4f6;font-size:15px;'>Nadzór ping</b>");
  client.print(String("<span id='pmChip' style='padding:2px 8px;border-radius:999px;font-size:12px;font-weight:600;background:") +
               (g_pwEn ? "#12301f;color:#86efac'>WŁĄCZONY" : "#1c2530;color:#9ca3af'>WYŁĄCZONY") + "</span>");
  if (!g_pwEn || entries == 0) {
    client.println(String("<span style='color:#6b7280;font-size:13px;'>") + (g_pwEn ? "Brak skonfigurowanych adresów." : "Nadzór nie jest używany.") +
                   "</span><a href='/ping' style='margin-left:auto;font-size:13px;'>Nadzór ping →</a></div></section>");
    return;
  }
  client.println("<span id='pmSum' style='color:#9ca3af;font-size:13px;'></span><a href='/ping' style='margin-left:auto;font-size:13px;'>Nadzór ping →</a></div>");
  client.println("<div id='pmDots' style='display:flex;flex-wrap:wrap;gap:6px;margin-top:10px;'></div>");
  client.println("<div style='color:#6b7280;font-size:11px;margin-top:6px;display:flex;flex-wrap:wrap;gap:4px 14px;'>"
                 "<span><b style='color:#4ade80'>■</b> odpowiada</span><span><b style='color:#fbbf24'>■</b> brak odpowiedzi</span>"
                 "<span><b style='color:#93c5fd'>■</b> po resecie</span><span><b style='color:#f87171'>■</b> blokada</span>"
                 "<span><b style='color:#6b7280'>■</b> pauza / czeka</span></div>");
  client.println("<div id='pmNames' hidden>");
  for (int i = 0; i < PR_PW_MAX; i++) {
    if (!g_pw[i].c.en) continue;
    client.print("<i data-n='" + String(i + 1) + "'>" + prHtml(g_pw[i].name.length() ? g_pw[i].name : String("Poz. ") + String(i + 1)) + "</i>");
  }
  client.println("</div></section>");
  client.println(F(R"JS(<script>
(function(){
var nm={};var l=document.querySelectorAll('#pmNames i');for(var i=0;i<l.length;i++)nm[l[i].getAttribute('data-n')]=l[i].textContent;
var K=[['odpowiada','#14532d','#4ade80'],['brak odpowiedzi','#78350f','#fbbf24'],['po resecie','#13294a','#93c5fd'],['BLOKADA','#7f1d1d','#f87171'],['pauza','#1c2530','#6b7280'],['alarm','#7f1d1d','#f87171'],['czeka','#1c2530','#6b7280']];
function upd(){fetch('/api/ping',{cache:'no-store'}).then(function(r){return r.json();}).then(function(d){
var box=document.getElementById('pmDots');if(!box)return;while(box.firstChild)box.removeChild(box.firstChild);
var c=[0,0,0,0,0];
for(var i=0;i<d.t.length;i++){var t=d.t[i];if(!t.en)continue;var k=K[t.st]||K[6];
var a=document.createElement('a');a.href='/ping';a.title=(nm[i+1]||('Poz. '+(i+1)))+': '+k[0];
a.style.cssText='display:inline-flex;align-items:center;justify-content:center;min-width:32px;height:32px;padding:0 6px;box-sizing:border-box;border-radius:8px;text-decoration:none;font-size:12px;font-weight:700;background:'+k[1]+';color:'+k[2]+';';
a.textContent=String(i+1);box.appendChild(a);
if(t.st==0)c[0]++;else if(t.st==1||t.st==5)c[1]++;else if(t.st==3)c[2]++;else c[3]++;}
var s=document.getElementById('pmSum');if(s)s.textContent='odpowiada '+c[0]+(c[1]?' · brak odp. '+c[1]:'')+(c[2]?' · blokada '+c[2]:'')+(c[3]?' · pauza/czeka '+c[3]:'');
var ch=document.getElementById('pmChip');if(ch){ch.textContent=d.en?'WŁĄCZONY':'WYŁĄCZONY';}
}).catch(function(){});}
upd();if(typeof prPoll==='function')prPoll(upd,5000);
})();
</script>)JS"));
}
