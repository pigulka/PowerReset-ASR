// =====================================================================================
// syslog_core.h - v2.62: czysta logika wysylki logow na serwer (syslog UDP, RFC 5424)
// Bez zaleznosci od Arduino (testowane w g++): poziom wpisu, adres IPv4, ramka, skracanie UTF-8.
// =====================================================================================
#pragma once
#include <stdint.h>
#include <stddef.h>
#include <string.h>
#include <stdio.h>

#define PR_SL_MSG_MAX 255   // maks. dlugosc tresci wpisu w kolejce (bajty, bez zera)

// Poziom wg RFC 5424: 3 = blad, 4 = ostrzezenie, 6 = informacja
inline int prSyslogSeverity(const char *m) {
  if (strstr(m, "ERROR") || strstr(m, "[ERR]") || strstr(m, "BŁĄD") || strstr(m, "BLAD")) return 3;
  if (strstr(m, "[WARN]") || strstr(m, "AWARIA")) return 4;
  return 6;
}

// minLvl: 0 = wszystko, 1 = ostrzezenia i bledy, 2 = tylko bledy
inline bool prSyslogPasses(int sev, uint8_t minLvl) {
  if (minLvl == 0) return true;
  if (minLvl == 1) return sev <= 4;
  return sev <= 3;
}

// Adres IPv4 "a.b.c.d" (same cyfry, 0-255, bez spacji). Zwraca false przy bledzie.
inline bool prSyslogParseIp(const char *s, uint8_t out[4]) {
  if (!s) return false;
  for (int i = 0; i < 4; i++) {
    if (*s < '0' || *s > '9') return false;
    int v = 0, n = 0;
    while (*s >= '0' && *s <= '9') { v = v * 10 + (*s - '0'); s++; if (++n > 3 || v > 255) return false; }
    out[i] = (uint8_t)v;
    if (i < 3) { if (*s != '.') return false; s++; }
  }
  return *s == 0;
}

// Adres docelowy: nie 0.0.0.0, nie loopback, nie multicast/broadcast (224.0.0.0 i wyzej)
inline bool prSyslogIpAllowed(const uint8_t ip[4]) {
  if (ip[0] == 0 || ip[0] == 127 || ip[0] >= 224) return false;
  return true;
}

// Skraca do maxLen bajtow nie tnac znaku UTF-8; zamienia znaki sterujace na spacje.
inline size_t prSyslogCopy(char *dst, size_t dstSize, const char *src, size_t maxLen) {
  if (dstSize == 0) return 0;
  size_t n = strlen(src);
  if (n > maxLen) n = maxLen;
  if (n > dstSize - 1) n = dstSize - 1;
  while (n > 0 && n < strlen(src) && ((unsigned char)src[n] & 0xC0) == 0x80) n--;  // nie w srodku znaku
  for (size_t i = 0; i < n; i++) dst[i] = ((unsigned char)src[i] < 0x20) ? ' ' : src[i];
  dst[n] = 0;
  return n;
}

// v2.63: odstep miedzy probami polaczenia TCP po porazce: 5, 10, 20, 40, 60 s (potem stale 60 s)
inline uint32_t prSyslogBackoffMs(uint8_t fails) {
  uint32_t ms = 5000UL << (fails > 4 ? 4 : fails);
  return ms > 60000UL ? 60000UL : ms;
}

// Ramka RFC 5424: <PRI>1 - HOST PowerReset - - - TRESC  (PRI = local0*8 + poziom; czas w tresci wpisu)
inline size_t prSyslogFormat(char *out, size_t outSize, int sev, const char *host, const char *msg) {
  int n = snprintf(out, outSize, "<%d>1 - %s PowerReset - - - %s", 16 * 8 + sev, host, msg);
  if (n < 0) return 0;
  return (size_t)n >= outSize ? outSize - 1 : (size_t)n;
}
