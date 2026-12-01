// =====================================================================================
// auth_store.h - v2.03: login i haslo panelu WWW
// =====================================================================================
// - Haslo NIE jest juz przechowywane jawnie. W NVS ("auth"): login, pw_salt (16 B
//   losowe), pw_hash (PBKDF2-HMAC-SHA256, 32 B), pw_iter. Przy pierwszym starcie
//   v2.03 stare jawne haslo ("password") jest zamieniane na skrot i kasowane.
// - Kopia hasla w NVS "telnet" (stary kod Telnetu) jest kasowana.
// - Limit prob logowania na adres IP: po 5 nieudanych probach blokada 1 min,
//   kazda kolejna blokada 2x dluzsza (maks. 15 min). Udane logowanie zeruje licznik.
// =====================================================================================
#pragma once

#include <Arduino.h>
#include <IPAddress.h>

static constexpr int PR_PW_MIN_LEN = 8;          // minimalna dlugosc NOWEGO hasla
static constexpr int PR_LOGIN_FAILS_BEFORE_LOCK = 5;

void prAuthBegin();                                       // migracja + wczytanie loginu
String prAuthUser();                                      // aktualny login
bool prAuthCheck(const String &user, const String &pass); // stale-czasowe porownanie
bool prAuthSet(const String &user, const String &pass);   // nowy login + haslo (skrot)
bool prAuthIsDefault();                                   // haslo fabryczne "1234"?

// Limit prob logowania (na adres IP)
uint32_t prLoginLockedSecs(const IPAddress &ip);          // >0: zablokowane jeszcze N s
void prLoginFailed(const IPAddress &ip);
void prLoginSucceeded(const IPAddress &ip);

// v2.59: globalny limit nieudanych prob (niezaleznie od adresu IP) i nadzor nad probami logowania.
// PR_GLOBAL_FAILS nieudanych prob w ciagu PR_GLOBAL_WINDOW_S sekund -> wszystkie logowania (takze OTA,
// zmiana hasla, przywracanie) zablokowane na PR_GLOBAL_LOCK_S sekund. Zalogowane sesje dzialaja dalej.
static constexpr int PR_GLOBAL_FAILS = 20;
static constexpr uint32_t PR_GLOBAL_WINDOW_S = 300;   // 5 min
static constexpr uint32_t PR_GLOBAL_LOCK_S = 300;     // 5 min
static constexpr int PR_MULTI_IP_MIN = 4;             // tyle roznych adresow w 10 min = ostrzezenie "wiele adresow"
uint32_t prGlobalLockSecs();                          // >0: blokada globalna jeszcze N s
uint16_t prLoginFailsLastHour(uint8_t *distinctIps);  // nieudane proby w ostatniej godzinie (maks. 64) i liczba roznych adresow
uint32_t prGlobalLockCount();                         // ile razy zalozono blokade globalna od startu

// Nazwa uzytkownika bezpieczna do logow / HTML (tylko A-Z a-z 0-9 . _ -, maks. 24)
String prSafeUserName(const String &s);
