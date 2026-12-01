// auth_store.cpp - v2.03: login i haslo panelu WWW. Opis w auth_store.h.
#include "auth_store.h"
#include <Preferences.h>
#include <esp_system.h>
#include "mbedtls/pkcs5.h"
#include "mbedtls/md.h"

void addLog(const String &eventMessage);

static const char *DEFAULT_USER = "admin";
static const char *DEFAULT_PASS = "1234";  // tylko gdy w pamieci nie ma zadnego hasla
static const uint32_t PBKDF2_ITER = 4000;

static String s_user = DEFAULT_USER;
static uint8_t s_salt[16];
static uint8_t s_hash[32];
static uint32_t s_iter = PBKDF2_ITER;
static bool s_loaded = false;
static bool s_isDefault = false;

static bool pbkdf2(const String &pass, const uint8_t *salt, uint32_t iter, uint8_t out[32]) {
  int r = mbedtls_pkcs5_pbkdf2_hmac_ext(MBEDTLS_MD_SHA256,
                                        (const unsigned char *)pass.c_str(), pass.length(),
                                        salt, 16, iter, 32, out);
  return r == 0;
}

static bool ctEqual(const uint8_t *a, const uint8_t *b, size_t n) {
  uint8_t d = 0;
  for (size_t i = 0; i < n; i++) d |= a[i] ^ b[i];
  return d == 0;
}

static bool ctEqualStr(const String &a, const String &b) {
  size_t n = max(a.length(), b.length());
  uint8_t d = (a.length() != b.length()) ? 1 : 0;
  for (size_t i = 0; i < n; i++) {
    uint8_t x = i < a.length() ? (uint8_t)a[i] : 0;
    uint8_t y = i < b.length() ? (uint8_t)b[i] : 0;
    d |= x ^ y;
  }
  return d == 0;
}

static bool storeHash(const String &user, const String &pass) {
  uint8_t salt[16], hash[32];
  esp_fill_random(salt, sizeof(salt));
  uint32_t t0 = millis();
  if (!pbkdf2(pass, salt, PBKDF2_ITER, hash)) return false;
  Serial.printf("[AUTH] Skrot hasla PBKDF2-SHA256 (%lu iteracji) w %lu ms\n",
                (unsigned long)PBKDF2_ITER, (unsigned long)(millis() - t0));
  Preferences p;
  if (!p.begin("auth", false)) return false;
  bool ok = p.putString("login", user) > 0 &&
            p.putBytes("pw_salt", salt, 16) == 16 &&
            p.putBytes("pw_hash", hash, 32) == 32 &&
            p.putUInt("pw_iter", PBKDF2_ITER) > 0;
  if (ok) p.remove("password");  // jawne haslo znika z pamieci
  p.end();
  if (ok) {
    s_user = user;
    memcpy(s_salt, salt, 16);
    memcpy(s_hash, hash, 32);
    s_iter = PBKDF2_ITER;
    s_loaded = true;
    s_isDefault = (pass == DEFAULT_PASS);
  }
  return ok;
}

// Stary kod mial liste 4 uzytkownikow z jawnymi haslami (user0..3 / pass0..3) - kasujemy.
static void removeOldUserList() {
  Preferences q;
  if (!q.begin("auth", false)) return;
  bool any = false;
  for (int i = 0; i < 4; i++) {
    String u = "user" + String(i), pw = "pass" + String(i);
    if (q.isKey(u.c_str())) { q.remove(u.c_str()); any = true; }
    if (q.isKey(pw.c_str())) { q.remove(pw.c_str()); any = true; }
  }
  q.end();
  if (any) Serial.println(F("[AUTH] Usunieto stara liste uzytkownikow z jawnymi haslami"));
}

void prAuthBegin() {
  Preferences p;
  p.begin("auth", true);
  String user = p.getString("login", DEFAULT_USER);
  bool hasHash = p.getBytesLength("pw_hash") == 32 && p.getBytesLength("pw_salt") == 16;
  String plain = p.isKey("password") ? p.getString("password", "") : String("");
  if (hasHash) {
    p.getBytes("pw_salt", s_salt, 16);
    p.getBytes("pw_hash", s_hash, 32);
    s_iter = p.getUInt("pw_iter", PBKDF2_ITER);
  }
  p.end();
  s_user = user;

  if (hasHash) {
    s_loaded = true;
    uint8_t h[32];
    s_isDefault = pbkdf2(DEFAULT_PASS, s_salt, s_iter, h) && ctEqual(h, s_hash, 32) && user == DEFAULT_USER;
    if (plain.length()) {  // pozostalosc - na wszelki wypadek
      Preferences q;
      q.begin("auth", false);
      q.remove("password");
      q.end();
    }
    removeOldUserList();
    Serial.println("[AUTH] Login: " + s_user + " (haslo jako skrot PBKDF2)");
  } else {
    // Migracja: jawne haslo (albo fabryczne "1234", gdy brak) -> skrot
    String pass = plain.length() ? plain : String(DEFAULT_PASS);
    if (storeHash(user, pass)) {
      removeOldUserList();
      Serial.println(F("[AUTH] Haslo zamienione na skrot PBKDF2, jawne haslo usuniete z pamieci"));
    } else {
      Serial.println(F("[AUTH] BLAD zapisu skrotu hasla - logowanie haslem z pamieci RAM"));
      // awaryjnie: skrot tylko w RAM (logowanie dalej dziala)
      esp_fill_random(s_salt, 16);
      pbkdf2(pass, s_salt, PBKDF2_ITER, s_hash);
      s_iter = PBKDF2_ITER;
      s_loaded = true;
      s_isDefault = (pass == DEFAULT_PASS);
    }
  }

  // Stary Telnet trzymal kopie loginu i hasla jawnie w NVS "telnet" - kasujemy.
  Preferences t;
  if (t.begin("telnet", false)) {
    if (t.isKey("pass") || t.isKey("user")) {
      t.clear();
      Serial.println(F("[AUTH] Usunieto kopie hasla Telnetu z pamieci (NVS \"telnet\")"));
    }
    t.end();
  }
}

String prAuthUser() { return s_user; }
bool prAuthIsDefault() { return s_isDefault; }

bool prAuthCheck(const String &user, const String &pass) {
  if (!s_loaded || pass.length() == 0 || pass.length() > 64) return false;
  uint8_t h[32];
  bool okHash = pbkdf2(pass, s_salt, s_iter, h) && ctEqual(h, s_hash, 32);
  bool okUser = ctEqualStr(user, s_user);
  return okHash && okUser;
}

bool prAuthSet(const String &user, const String &pass) {
  return storeHash(user, pass);
}

// ---------------------------------------------------------------- limit prob
struct FailSlot {
  uint32_t ip = 0;
  uint8_t fails = 0;
  uint8_t locks = 0;
  uint32_t lockUntil = 0;  // millis()
  uint32_t lastFail = 0;
};
static FailSlot s_slots[8];

static FailSlot *slotFor(const IPAddress &ip, bool create) {
  uint32_t key = (uint32_t)ip;
  for (auto &s : s_slots)
    if (s.ip == key) return &s;
  if (!create) return nullptr;
  FailSlot *old = &s_slots[0];
  for (auto &s : s_slots) {
    if (s.ip == 0) { old = &s; break; }
    if (s.lastFail < old->lastFail) old = &s;
  }
  *old = FailSlot();
  old->ip = key;
  return old;
}

// v2.59: rejestr ostatnich nieudanych prob (wszystkie adresy) - do limitu globalnego i nadzoru
struct FailRec { uint32_t ms; uint32_t ip; };
static FailRec s_fails[64];
static uint8_t s_failN = 0;          // ile wpisow (maks. 64), najnowsze nadpisuja najstarsze
static uint8_t s_failHead = 0;
static uint32_t s_globalLockUntil = 0;
static uint32_t s_globalLocks = 0;
static uint32_t s_lastMultiWarn = 0;

static uint32_t perIpLockedSecs(const IPAddress &ip) {
  FailSlot *s = slotFor(ip, false);
  if (!s || !s->lockUntil) return 0;
  int32_t left = (int32_t)(s->lockUntil - millis());
  if (left <= 0) { s->lockUntil = 0; return 0; }
  return (uint32_t)(left + 999) / 1000;
}

uint32_t prGlobalLockSecs() {
  if (!s_globalLockUntil) return 0;
  int32_t left = (int32_t)(s_globalLockUntil - millis());
  if (left <= 0) { s_globalLockUntil = 0; return 0; }
  return (uint32_t)(left + 999) / 1000;
}

uint32_t prLoginLockedSecs(const IPAddress &ip) {
  uint32_t a = perIpLockedSecs(ip), b = prGlobalLockSecs();
  return a > b ? a : b;
}

uint16_t prLoginFailsLastHour(uint8_t *distinctIps) {
  uint32_t now = millis(), ips[64];
  uint16_t n = 0; uint8_t d = 0;
  for (uint8_t i = 0; i < s_failN; i++) {
    if (now - s_fails[i].ms > 3600UL * 1000UL) continue;
    n++;
    bool seen = false;
    for (uint8_t k = 0; k < d; k++) if (ips[k] == s_fails[i].ip) { seen = true; break; }
    if (!seen) ips[d++] = s_fails[i].ip;
  }
  if (distinctIps) *distinctIps = d;
  return n;
}

uint32_t prGlobalLockCount() { return s_globalLocks; }

static void recordFail(const IPAddress &ip) {
  uint32_t now = millis();
  s_fails[s_failHead] = { now, (uint32_t)ip };
  s_failHead = (s_failHead + 1) % 64;
  if (s_failN < 64) s_failN++;
  // limit globalny: PR_GLOBAL_FAILS prob w oknie PR_GLOBAL_WINDOW_S
  int inWin = 0;
  for (uint8_t i = 0; i < s_failN; i++)
    if (now - s_fails[i].ms <= PR_GLOBAL_WINDOW_S * 1000UL) inWin++;
  if (inWin >= PR_GLOBAL_FAILS && !prGlobalLockSecs()) {
    s_globalLockUntil = now + PR_GLOBAL_LOCK_S * 1000UL;
    if (!s_globalLockUntil) s_globalLockUntil = 1;
    s_globalLocks++;
    addLog("[WARN] BLOKADA GLOBALNA logowania na " + String(PR_GLOBAL_LOCK_S / 60) + " min: " + String(inWin) +
           " nieudanych prob w " + String(PR_GLOBAL_WINDOW_S / 60) + " min (z dowolnych adresow)");
  }
  // wiele roznych adresow w 10 min = podejrzenie rotacji adresow (log co najwyzej raz na 10 min)
  uint32_t ips[64]; uint8_t d = 0;
  for (uint8_t i = 0; i < s_failN; i++) {
    if (now - s_fails[i].ms > 600UL * 1000UL) continue;
    bool seen = false;
    for (uint8_t k = 0; k < d; k++) if (ips[k] == s_fails[i].ip) { seen = true; break; }
    if (!seen) ips[d++] = s_fails[i].ip;
  }
  if (d >= PR_MULTI_IP_MIN && (!s_lastMultiWarn || now - s_lastMultiWarn > 600UL * 1000UL)) {
    s_lastMultiWarn = now ? now : 1;
    addLog("[WARN] Nieudane proby logowania z " + String(d) + " roznych adresow w ciagu 10 min - mozliwe zgadywanie hasla");
  }
}

void prLoginFailed(const IPAddress &ip) {
  recordFail(ip);  // v2.59
  FailSlot *s = slotFor(ip, true);
  // po 30 min spokoju licznik zaczyna od nowa
  if (s->lastFail && millis() - s->lastFail > 30UL * 60UL * 1000UL) { s->fails = 0; s->locks = 0; }
  s->lastFail = millis();
  if (++s->fails >= PR_LOGIN_FAILS_BEFORE_LOCK) {
    uint32_t secs = 60UL << min<uint8_t>(s->locks, 4);  // 1, 2, 4, 8, 16 -> maks. 15 min
    if (secs > 900) secs = 900;
    s->lockUntil = millis() + secs * 1000UL;
    if (s->locks < 10) s->locks++;
    s->fails = 0;
    addLog("[WARN] Blokada logowania dla " + ip.toString() + " na " + String(secs / 60) +
           " min (" + String(PR_LOGIN_FAILS_BEFORE_LOCK) + " nieudanych prob)");
  }
}

void prLoginSucceeded(const IPAddress &ip) {
  FailSlot *s = slotFor(ip, false);
  if (s) *s = FailSlot();
}

String prSafeUserName(const String &in) {
  String out;
  for (size_t i = 0; i < in.length() && out.length() < 24; i++) {
    char c = in[i];
    if (isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-') out += c;
    else out += '?';
  }
  return out;
}
