// channel_times.cpp - v2.17: czasy i limity osobno dla kazdego kanalu + strona "Czasy i limity"
#include "ui_style.h"  // v2.20
#include "channel_times.h"
#include "globals.h"
#include "functions.h"
#include "htmlpages.h"
#include <Preferences.h>

extern Preferences preferences;
void sendCommonHtmlHeader(HttpConn &client, const String &title);
void sendCommonHtmlFooter(HttpConn &client);

PrChTimes g_ch[4];

int prChOf(int i) {
  if (i < 0 || i > 3) return 0;
  return relayMode == 1 ? (i & 2) : i;  // parami: E1/E2 -> kanal 1, E3/E4 -> kanal 3
}

void prChDefaults(PrChTimes &t) {
  t.wait = PR_DEF_WAIT_S; t.reset = PR_DEF_RESET_S; t.start = PR_DEF_START_S;
  t.autoOff = PR_DEF_AUTOOFF_S; t.maxR = PR_DEF_MAX_RESETS;
}

static uint32_t clampU(uint32_t v, uint32_t lo, uint32_t hi) { return v < lo ? lo : (v > hi ? hi : v); }

String prFmtSec(uint32_t s) {
  if (s <= 120) return String(s) + " s";
  uint32_t m = s / 60, r = s % 60;
  return String(m) + " min" + (r ? " " + String(r) + " s" : String(""));
}

// v2.17: od awarii do blokady, gdy urzadzenie w ogole nie wstaje: maks x (oczekiwanie + reset + rozruch) + oczekiwanie
uint32_t prFullCycleSec(int i) {
  const PrChTimes &t = g_ch[prChOf(i)];
  return (uint32_t)t.maxR * (t.wait + t.reset + t.start) + t.wait;
}

String prChTimesLine(int i) {
  const PrChTimes &t = g_ch[prChOf(i)];
  return "oczekiwanie <b>" + prFmtSec(t.wait) + "</b> · reset <b>" + prFmtSec(t.reset) + "</b> · rozruch <b>" + prFmtSec(t.start) +
         "</b> · maks. <b>" + String(t.maxR) + "</b> · auto-off <b>" + prFmtSec(t.autoOff) + "</b>" +
         " · pełny cykl ok. <b>" + prFmtSec(prFullCycleSec(i)) + "</b>";
}

long prStateRemainSec(int i) {
  if (i < 0 || i > 3) return -1;
  uint32_t lim;
  switch (inputState[i]) {
    case WAITING_1MIN: lim = prWaitMs(i); break;
    case DO_RESET: lim = prResetMs(i); break;
    case WAIT_START: lim = prStartMs(i); break;
    default: return -1;
  }
  uint32_t el = millis() - stateStartTime[i];
  return el >= lim ? 0 : (long)((lim - el + 999) / 1000);
}

// ---------------------------------------------------------------- v2.18: stan kafelka
bool prPartnerBusy(int i);  // PowerReset.ino (v2.16)

static int prPct(int i) {
  uint32_t lim;
  switch (inputState[i]) {
    case WAITING_1MIN: lim = prWaitMs(i); break;
    case DO_RESET: lim = prResetMs(i); break;
    case WAIT_START: lim = prStartMs(i); break;
    default: return -1;
  }
  uint32_t el = millis() - stateStartTime[i];
  if (!lim || el >= lim) return 100;
  return (int)((uint64_t)el * 100 / lim);
}

// v2.35: "AWARIA" ma sens tylko dla wejscia pilnowanego - ta sama regula na stronie glownej, w Wejsciach i Diagnostyce
bool prInputWatched(int i) { return i >= 0 && i < 4 && autoResetEnabled && inputMonitoringEnabled[i]; }

static const char *prInputKind(int i, int &pct) {
  pct = -1;
  if (!prInputWatched(i)) return "off";
  switch (inputState[i]) {
    case MAX_ATTEMPTS: return "blok";
    case DO_RESET: pct = prPct(i); return "reset";
    case WAIT_START: pct = prPct(i); return "rozruch";
    case WAITING_1MIN: pct = prPct(i); return "awaria";
    default: break;
  }
  if (relayMode == 1 && prPartnerBusy(i)) return "czeka";
  return digitalRead(inputPins[i]) == HIGH ? "ok" : "awaria";
}

static int prKindRank(const char *k) {
  static const char *order[] = { "off", "ok", "czeka", "awaria", "rozruch", "reset", "blok" };
  for (int r = 0; r < 7; r++) if (!strcmp(k, order[r])) return r;
  return 0;
}

const char *prCardKind(int c, int &pct) {
  if (c < 0 || c > 3) { pct = -1; return "off"; }
  if (relayMode != 1) return prInputKind(c, pct);
  int b = c & 2, p1, p2;
  const char *k1 = prInputKind(b, p1), *k2 = prInputKind(b + 1, p2);
  if (prKindRank(k2) > prKindRank(k1)) { pct = p2; return k2; }
  pct = p1;
  return k1;
}

const char *prKindLabel(const char *k) {
  if (!strcmp(k, "ok")) return "OK";
  if (!strcmp(k, "awaria")) return "AWARIA";
  if (!strcmp(k, "rozruch")) return "ROZRUCH";
  if (!strcmp(k, "reset")) return "RESET";
  if (!strcmp(k, "blok")) return "ZABLOKOWANY";
  if (!strcmp(k, "czeka")) return "CZEKA";
  return "NIEPILNOWANY";
}

static String key(char f, int k) { return String(f) + String(k); }

void prChSave() {
  Preferences p;
  if (!p.begin("chtimes", false)) return;
  for (int k = 0; k < 4; k++) {
    p.putUInt(key('w', k).c_str(), g_ch[k].wait);
    p.putUInt(key('r', k).c_str(), g_ch[k].reset);
    p.putUInt(key('s', k).c_str(), g_ch[k].start);
    p.putUInt(key('a', k).c_str(), g_ch[k].autoOff);
    p.putUChar(key('m', k).c_str(), g_ch[k].maxR);
  }
  p.end();
}

void prChLoad() {
  // dotychczasowe wspolne wartosci (v2.16 i starsze) - punkt wyjscia dla kazdego kanalu
  PrChTimes old;
  prChDefaults(old);
  Preferences p;
  if (p.begin("timings", true)) {
    old.reset = p.getULong("resetDur", old.reset * 1000UL) / 1000UL;
    old.start = p.getULong("devStart", old.start * 1000UL) / 1000UL;
    old.wait = p.getULong("waitTime", old.wait * 1000UL) / 1000UL;
    old.maxR = p.getUChar("maxResets", old.maxR);
    p.end();
  }
  if (p.begin("autooff", true)) {
    old.autoOff = p.getUInt("autoOffSec", old.autoOff);
    p.end();
  }
  bool migrated = false;
  p.begin("chtimes", true);
  for (int k = 0; k < 4; k++) {
    PrChTimes t = old;
    if (p.isKey(key('w', k).c_str())) {
      t.wait = p.getUInt(key('w', k).c_str(), t.wait);
      t.reset = p.getUInt(key('r', k).c_str(), t.reset);
      t.start = p.getUInt(key('s', k).c_str(), t.start);
      t.autoOff = p.getUInt(key('a', k).c_str(), t.autoOff);
      t.maxR = p.getUChar(key('m', k).c_str(), t.maxR);
    } else {
      migrated = true;
    }
    t.wait = clampU(t.wait, PR_WAIT_MIN, PR_WAIT_MAX);
    t.reset = clampU(t.reset, PR_RESET_MIN, PR_RESET_MAX);
    t.start = clampU(t.start, PR_START_MIN, PR_START_MAX);
    t.autoOff = clampU(t.autoOff, PR_AUTOOFF_MIN, PR_AUTOOFF_MAX);
    t.maxR = (uint8_t)clampU(t.maxR, PR_MAXR_MIN, PR_MAXR_MAX);
    g_ch[k] = t;
  }
  p.end();
  if (migrated) {
    prChSave();
    addLog("[INFO] Czasy i limity: każdy kanał dostał dotychczasowe wspólne wartości (oczekiwanie " + prFmtSec(g_ch[0].wait) +
           ", reset " + prFmtSec(g_ch[0].reset) + ", rozruch " + prFmtSec(g_ch[0].start) + ", maks. " + String(g_ch[0].maxR) +
           ", auto-off " + prFmtSec(g_ch[0].autoOff) + ") – v2.17");
  }
}

// ---------------------------------------------------------------- strona "Czasy i limity"
struct PrField { char f; const char *label; const char *range; uint32_t lo, hi; bool sec; };
static const PrField FIELDS[] = {
  { 'w', "Czas oczekiwania na powrót sygnału", "10 s – 60 min", PR_WAIT_MIN, PR_WAIT_MAX, true },
  { 'r', "Czas trwania resetu", "10 s – 10 min", PR_RESET_MIN, PR_RESET_MAX, true },
  { 's', "Czas rozruchu urządzenia", "30 s – 60 min", PR_START_MIN, PR_START_MAX, true },
  { 'm', "Maks. liczba resetów przy jednej awarii", "1 – 10", PR_MAXR_MIN, PR_MAXR_MAX, false },
  { 'a', "Auto-off po ręcznym załączeniu", "30 s – 60 min", PR_AUTOOFF_MIN, PR_AUTOOFF_MAX, true },
};
static uint32_t fieldVal(const PrChTimes &t, char f) {
  switch (f) { case 'w': return t.wait; case 'r': return t.reset; case 's': return t.start; case 'm': return t.maxR; default: return t.autoOff; }
}
static void setField(PrChTimes &t, char f, uint32_t v) {
  switch (f) { case 'w': t.wait = v; break; case 'r': t.reset = v; break; case 's': t.start = v; break; case 'm': t.maxR = (uint8_t)v; break; default: t.autoOff = v; }
}
static uint32_t fieldDef(char f) {
  PrChTimes d; prChDefaults(d); return fieldVal(d, f);
}
static const char *fieldShort(char f) {
  switch (f) { case 'w': return "oczekiwanie"; case 'r': return "reset"; case 's': return "rozruch"; case 'm': return "maks. resetów"; default: return "auto-off"; }
}

// kanaly widoczne w tabeli: osobno 0..N-1; parami 0 (i 2 przy 3-4 aktywnych)
static int visibleChannels(int out[4]) {
  int n = 0;
  if (relayMode == 1) { out[n++] = 0; if (ACTIVE_RELAYS >= 3) out[n++] = 2; }
  else for (int k = 0; k < ACTIVE_RELAYS && k < 4; k++) out[n++] = k;
  return n;
}
static String chTitle(int k) {
  if (relayMode == 1) return "Para " + String(k / 2 + 1);
  return "Kanał " + String(k + 1);
}
static String chSub(int k) {
  String s = relayMode == 1 ? "E" + String(k + 1) + "/E" + String(k + 2) + " → R" + String(k + 1) + "+R" + String(k + 2)
                            : "E" + String(k + 1) + " → R" + String(k + 1);
  if (linkDescriptions[k].length() && linkDescriptions[k] != "Brak opisu") s += " · " + prHtml(linkDescriptions[k]);
  return s;
}


void sendSettingsPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Czasy i limity");
  int ch[4]; int n = visibleChannels(ch);
  const char *inp = "width:86px;";  // v2.20: kolory i ramka ze wspolnego stylu

  client.println("<div style='max-width:1100px; margin:0; display:flex; flex-direction:column; gap:22px;'>");
  client.println("<form method='POST' action='/saveSettings' onsubmit=\"return confirm('Zapisać czasy i limity?');\" style='display:flex; flex-direction:column; gap:22px;'>");

  client.println("<section style='background:#161b22; border-radius:12px; padding:24px 26px; display:flex; flex-direction:column; gap:14px;'>");
  client.println("<div style='display:flex; justify-content:space-between; align-items:baseline; flex-wrap:wrap; gap:8px;'>");
  client.println(String("<h2 style='margin:0; font-size:18px; color:#f3f4f6;'>Czasy i limity – osobno dla ") + (relayMode == 1 ? "każdej pary" : "każdego kanału") + "</h2>");
  client.println(String("<span style='color:#9ca3af; font-size:13px;'>Tryb pracy: ") + (relayMode == 1 ? "parami" : "osobno") + " · aktywne kanały: " + String(ACTIVE_RELAYS) + "</span></div>");
  if (relayMode == 1)
    client.println("<p style='margin:0; color:#9ca3af; font-size:13px; line-height:1.5;'>Reset pary wyłącza oba przekaźniki, więc para ma jeden komplet czasów i wspólny limit resetów – bez względu na to, które wejście pary wykryło awarię.</p>");
  else
    client.println("<p style='margin:0; color:#9ca3af; font-size:13px; line-height:1.5;'>Każdy kanał działa jak osobne urządzenie: wejście E1 resetuje przekaźnik R1 według czasów z kolumny „Kanał 1” itd. Widoczne są tylko aktywne kanały.</p>");

  client.println("<div style='overflow-x:auto; border:1px solid #222b36; border-radius:9px;'>");
  client.println("<table style='width:100%; min-width:" + String(190 + n * 135) + "px; border-collapse:collapse; font-size:14px; margin:0;'>");
  client.print("<thead><tr style='background:#1c2530;'><th scope='col' style='text-align:left; padding:10px 12px; color:#f3f4f6; width:260px;'>Parametr</th>");
  for (int c = 0; c < n; c++) {
    int k = ch[c];
    client.print("<th scope='col' style='text-align:left; padding:10px 12px; color:#f3f4f6;'>" + chTitle(k) +
                 "<div style='font-weight:400; color:#9ca3af; font-size:12px;'>" + chSub(k) + "</div></th>");
  }
  client.println("</tr></thead><tbody>");
  for (unsigned fi = 0; fi < sizeof(FIELDS) / sizeof(FIELDS[0]); fi++) {
    const PrField &F = FIELDS[fi];
    client.print(String("<tr style='border-top:1px solid #222b36;") + (fi % 2 ? " background:#12161c;" : "") + "'>");
    client.print(String("<th scope='row' style='text-align:left; padding:9px 12px; font-weight:400; min-width:170px;'>") + F.label +
                 "<div style='color:#9ca3af; font-size:12px;'>" + F.range + "</div></th>");
    for (int c = 0; c < n; c++) {
      int k = ch[c];
      String nm = "ch_" + String(F.f) + String(k);
      client.print("<td style='padding:7px 12px;'><input type='number' name='" + nm + "' value='" + String(fieldVal(g_ch[k], F.f)) +
                   "' min='" + String(F.lo) + "' max='" + String(F.hi) + "' required data-def='" + String(fieldDef(F.f)) + "'" +
                   (F.sec ? " data-sec='1'" : "") + " aria-label='" + chTitle(k) + " – " + fieldShort(F.f) + "' style='" + inp + "'>" +
                   (F.sec ? " <span style='color:#9ca3af; font-size:12px;'>s</span><div id='h_" + nm + "' style='color:#fcd34d; font-size:12px; min-height:15px; margin-top:2px;'></div>" : "") + "</td>");
    }
    client.println("</tr>");
  }
  client.print("<tr style='border-top:1px solid #222b36; background:#12161c;'><th scope='row' style='text-align:left; padding:9px 12px; font-weight:400; color:#9ca3af; min-width:170px;'>Pełny cykl martwego urządzenia</th>");
  for (int c = 0; c < n; c++) client.print("<td style='padding:9px 12px; color:#9ca3af;' id='cyc" + String(ch[c]) + "'></td>");
  client.println("</tr></tbody></table></div>");
  client.println("<p style='margin:0; color:#9ca3af; font-size:13px;'>Pola z żółtą ramką różnią się od wartości domyślnych (oczekiwanie " + prFmtSec(PR_DEF_WAIT_S) + ", reset " +
                 prFmtSec(PR_DEF_RESET_S) + ", rozruch " + prFmtSec(PR_DEF_START_S) + ", maks. " + String(PR_DEF_MAX_RESETS) + ", auto-off " + prFmtSec(PR_DEF_AUTOOFF_S) +
                 "). Czasy wpisuje się w sekundach – powyżej 120 s obok widać przeliczenie na minuty. „Pełny cykl” = od awarii do blokady, gdy urządzenie w ogóle nie wstaje.</p>");
  client.println("<div style='display:flex; flex-wrap:wrap; gap:10px; align-items:center;'>");
  client.println("<button class='prim' type='submit'>Zapisz ustawienia</button>");
  if (n > 1)
    client.println(String("<button type='button' onclick='prCopy1()'>") +
                   (relayMode == 1 ? "Kopiuj parę 1 do pary 2" : "Kopiuj kanał 1 do wszystkich") + "</button>");
  client.println("<span id='copyMsg' style='color:#fcd34d; font-size:13px;'></span></div>");
  client.println("</section>");

  // Ogolne (w tym samym formularzu)
  client.println("<section style='background:#161b22; border-radius:12px; padding:22px 26px; display:flex; flex-direction:column; gap:14px;'>");
  client.println("<h2 style='margin:0; font-size:18px; color:#f3f4f6;'>Ogólne</h2>");
  client.println("<div style='display:flex; flex-wrap:wrap; gap:28px; align-items:flex-end;'>");
  client.print("<label style='display:flex; flex-direction:column; gap:6px;'>Liczba aktywnych przekaźników<select name='relayCount' style='width:180px;'>");
  for (int i = 1; i <= 4; i++) client.print("<option value='" + String(i) + "'" + (ACTIVE_RELAYS == i ? " selected" : "") + ">" + String(i) + "</option>");
  client.println("</select></label>");
  client.println(String("<label style='display:flex; gap:8px; align-items:center; padding-bottom:9px;'><input type='checkbox' name='logFilesEnabled' value='1'") +
                 (enableLogFiles ? " checked" : "") + "> Zapisuj pliki logów i historii logowań</label></div>");
  client.println("<small style='color:#9ca3af; line-height:1.5;'>Na stronie głównej widać tylko aktywne kanały; nieaktywne przekaźniki są wyłączone i nie biorą udziału w auto-resecie. "
                 "Tryb „osobno”: 1 = tylko Wejście 1 → Przekaźnik 1, 2 = kanały 1–2 itd. Tryb „parami”: 1–2 = para E1/E2 → R1+R2, 3–4 = obie pary.</small>");
  client.println("</section>");
  client.println("</form>");

  client.println("<form method='POST' action='/resetSettings' onsubmit=\"return confirm('Przywrócić wartości domyślne we WSZYSTKICH kanałach?\\n\\nOczekiwanie: " + prFmtSec(PR_DEF_WAIT_S) +
                 "\\nReset: " + prFmtSec(PR_DEF_RESET_S) + "\\nRozruch: " + prFmtSec(PR_DEF_START_S) + "\\nMaks. resetów: " + String(PR_DEF_MAX_RESETS) + "\\nAuto-off: " +
                 prFmtSec(PR_DEF_AUTOOFF_S) + "\\n\\nLiczba aktywnych przekaźników i zapis logów zostają bez zmian.');\">");
  client.println("<button class='danger' type='submit'>Przywróć domyślne wartości</button></form>");

  // skrypt: przeliczenie na minuty, zolta ramka, pelny cykl, kopiowanie
  client.print("<script>var CH=[");
  for (int c = 0; c < n; c++) client.print(String(c ? "," : "") + String(ch[c]));
  client.println("];");
  client.println(F("function prFmt(s){s=parseInt(s)||0;if(s<=120)return s+' s';var m=Math.floor(s/60),r=s%60;return m+' min'+(r?' '+r+' s':'');}"
                   "function prV(f,k){var e=document.getElementsByName('ch_'+f+k)[0];return e?(parseInt(e.value)||0):0;}"
                   "function prUpd(){var a=document.querySelectorAll('input[data-def]');for(var i=0;i<a.length;i++){var e=a[i],v=parseInt(e.value)||0,d=v!=parseInt(e.getAttribute('data-def'));"
                   "var bad=(e.value==='')||v<parseInt(e.min)||v>parseInt(e.max);"
                   "e.style.borderColor=bad?'#b91c1c':(d?'#f59e0b':'#334155');e.style.color=d?'#fcd34d':'#e5e7eb';"
                   "var h=document.getElementById('h_'+e.name);if(h)h.textContent=v>120?'= '+prFmt(v):'';}"
                   "for(var j=0;j<CH.length;j++){var k=CH[j],c=document.getElementById('cyc'+k);"
                   "if(c)c.textContent='ok. '+prFmt(prV('m',k)*(prV('w',k)+prV('r',k)+prV('s',k))+prV('w',k));}}"
                   "function prCopy1(){if(CH.length<2)return;if(!confirm('Skopiować wartości z pierwszej kolumny do pozostałych? (zapis dopiero po kliknięciu Zapisz)'))return;"
                   "var f=['w','r','s','m','a'];for(var i=0;i<f.length;i++){var v=document.getElementsByName('ch_'+f[i]+CH[0])[0].value;"
                   "for(var j=1;j<CH.length;j++){var e=document.getElementsByName('ch_'+f[i]+CH[j])[0];if(e)e.value=v;}}"
                   "prUpd();document.getElementById('copyMsg').textContent='Skopiowano – kliknij „Zapisz ustawienia”.';}"
                   "document.addEventListener('input',prUpd);prUpd();</script>"));
  client.println("</div>");

  // v2.48: kopia ustawien i reset fabryczny przeniesione na strone "Firmware i kopia ustawien"
  sendCommonHtmlFooter(client);
}

static void sendSettingsError(HttpConn &client, const String &msg) {
  client.println("HTTP/1.1 400 Bad Request");
  client.println("Content-Type: text/html; charset=UTF-8");
  client.println("Connection: close");
  client.println();
  client.print("<!DOCTYPE html><html lang='pl'><head><title>Błąd ustawień</title>"); prBareHead(client); client.println("</head><body>");
  client.println("<h2 style='color:#fca5a5;'>Nic nie zapisano – popraw wartości</h2><ul>" + msg + "</ul>");
  client.println("<p><a href='/settings' style='color:#7dd3fc;'>Powrót do „Czasy i limity”</a></p></body></html>");
}



void handleSaveSettings_POST(HttpConn &client, const String &body) {
  PrChTimes nw[4];
  for (int k = 0; k < 4; k++) nw[k] = g_ch[k];
  String err;
  for (int k = 0; k < 4; k++) {
    for (unsigned fi = 0; fi < sizeof(FIELDS) / sizeof(FIELDS[0]); fi++) {
      const PrField &F = FIELDS[fi];
      String raw = getParamValue(body, "ch_" + String(F.f) + String(k));
      if (!raw.length()) continue;  // kolumna niewidoczna - bez zmian
      long v = raw.toInt();
      if (v < (long)F.lo || v > (long)F.hi) {
        err += "<li>" + chTitle(k) + ": " + fieldShort(F.f) + " = " + prHtml(raw) + " – dozwolone " + F.range + "</li>";
        continue;
      }
      setField(nw[k], F.f, (uint32_t)v);
    }
  }
  int relayCount = getParamValue(body, "relayCount").toInt();
  if (relayCount < 1 || relayCount > 4) err += "<li>Liczba aktywnych przekaźników – dozwolone 1–4</li>";
  if (err.length()) { sendSettingsError(client, err); return; }

  // wpis w logu: tylko to, co sie zmienilo
  String chg;
  for (int k = 0; k < 4; k++)
    for (unsigned fi = 0; fi < sizeof(FIELDS) / sizeof(FIELDS[0]); fi++) {
      const PrField &F = FIELDS[fi];
      uint32_t a = fieldVal(g_ch[k], F.f), b = fieldVal(nw[k], F.f);
      if (a != b) chg += String(chg.length() ? "; " : "") + chTitle(k) + " " + fieldShort(F.f) + " " +
                         (F.sec ? prFmtSec(a) + " → " + prFmtSec(b) : String(a) + " → " + String(b));
    }
  bool logs = getParamValue(body, "logFilesEnabled") == "1";
  if (relayCount != ACTIVE_RELAYS) chg += String(chg.length() ? "; " : "") + "aktywne przekaźniki " + String(ACTIVE_RELAYS) + " → " + String(relayCount);
  if (logs != enableLogFiles) chg += String(chg.length() ? "; " : "") + "zapis logów " + (logs ? "włączony" : "wyłączony");

  for (int k = 0; k < 4; k++) g_ch[k] = nw[k];
  prChSave();
  ACTIVE_RELAYS = relayCount;
  enableLogFiles = logs;
  preferences.begin("timings", false);
  preferences.putUInt("relayCount", relayCount);
  preferences.end();
  preferences.begin("settings", false);
  preferences.putBool("logFilesEnabled", enableLogFiles);
  preferences.end();
  prApplyActiveRelays("zmiana ustawień");

  addLog("[INFO] Czasy i limity zapisane – " + client.remoteIP().toString() + (chg.length() ? ": " + chg : String(" (bez zmian)")));
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /settings");
  client.println("Connection: close");
  client.println();
}

void handleResetSettings_POST(HttpConn &client) {
  for (int k = 0; k < 4; k++) prChDefaults(g_ch[k]);
  prChSave();
  addLog("[INFO] Przywrócono domyślne czasy i limity we wszystkich kanałach (oczekiwanie " + prFmtSec(PR_DEF_WAIT_S) + ", reset " + prFmtSec(PR_DEF_RESET_S) +
         ", rozruch " + prFmtSec(PR_DEF_START_S) + ", maks. " + String(PR_DEF_MAX_RESETS) + ", auto-off " + prFmtSec(PR_DEF_AUTOOFF_S) + ") – " + client.remoteIP().toString());
  client.println("HTTP/1.1 303 See Other");
  client.println("Location: /settings");
  client.println("Connection: close");
  client.println();
}
