// =====================================================================================
// text_safe.h - v2.05: ochrona przed XSS (wstrzyknieciem skryptu do panelu WWW)
// =====================================================================================
// Dwie warstwy:
//  1) Dane: teksty wpisywane w panelu (etykiety wejsc, opisy przekaznikow, nazwa
//     miejsca) sa czyszczone przy ZAPISIE i przy WCZYTANIU z pamieci - bez znakow
//     < > " ' ` & \ i znakow sterujacych, maks. dlugosc. Polskie litery zostaja.
//     Dzieki temu sa bezpieczne w kazdym miejscu strony (HTML, atrybut, JavaScript).
//  2) Wyjscie: wpisy logow i nazwy plikow sa zamieniane na encje HTML przy wyswietlaniu
//     (logi moga zawierac fragmenty zapytan, np. nazwe pliku).
// =====================================================================================
#pragma once
#include <Arduino.h>

#ifndef PR_DETAIL_MAX
#define PR_DETAIL_MAX 300  // v2.38: maks. dlugosc dlugiego opisu przekaznika w bajtach (ok. 200 znakow z polskimi literami)
#endif

#ifndef PR_LABEL_MAX
#define PR_LABEL_MAX 40   // maks. dlugosc etykiety/opisu w bajtach (UTF-8)
#endif

// Tekst do wyswietlenia: bez znakow niebezpiecznych dla HTML/JS, bez sterujacych,
// przyciety do maxLen bajtow bez rozcinania polskiej litery (UTF-8).
inline String prCleanText(const String &in, size_t maxLen = PR_LABEL_MAX) {
  String out;
  out.reserve(in.length());
  for (size_t i = 0; i < in.length(); i++) {
    uint8_t c = (uint8_t)in[i];
    if (c < 0x20 || c == 0x7F) { out += ' '; continue; }
    if (c == '<' || c == '>' || c == '"' || c == '\'' || c == '`' || c == '&' || c == '\\') continue;
    out += (char)c;
  }
  out.trim();
  if (out.length() > maxLen) {
    size_t n = maxLen;
    while (n > 0 && (((uint8_t)out[n]) & 0xC0) == 0x80) n--;  // nie rozcinaj znaku UTF-8
    out = out.substring(0, n);
    out.trim();
  }
  return out;
}

// Nazwa hosta / adres serwera: tylko litery, cyfry, . - :
inline String prCleanHost(const String &in, size_t maxLen = 64) {
  String out;
  for (size_t i = 0; i < in.length() && out.length() < maxLen; i++) {
    char c = in[i];
    if (isalnum((unsigned char)c) || c == '.' || c == '-' || c == ':') out += c;
  }
  return out;
}

// Strefa czasowa POSIX (np. CET-1CEST,M3.5.0,M10.5.0/3 albo <+03>-3)
inline String prCleanTz(const String &in, size_t maxLen = 48) {
  String out;
  for (size_t i = 0; i < in.length() && out.length() < maxLen; i++) {
    char c = in[i];
    if (isalnum((unsigned char)c) || strchr(",.+-/:<>", c)) out += c;
  }
  return out;
}

// Nazwa pliku w SPIFFS: litery, cyfry, . _ - ; maks. 28 znakow (limit SPIFFS 31 z "/")
inline String prCleanFileName(const String &in) {
  String out;
  for (size_t i = 0; i < in.length() && out.length() < 28; i++) {
    char c = in[i];
    if (isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-') out += c;
  }
  while (out.startsWith(".")) out.remove(0, 1);
  return out;
}

// v2.52: ktore pliki SPIFFS wolno podgladac/pobierac/usuwac przez /viewLogBackup, /downloadLogBackup,
// /deleteLogBackup: kopie logow i trzy pliki logow glownych (nazwa bez "/", bez znakow specjalnych).
inline bool prLogFileAllowed(const String &n) {
  if (n.length() < 5 || n.length() > 40) return false;
  for (size_t i = 0; i < n.length(); i++) {
    char c = n[i];
    if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-')) return false;
  }
  if (n.indexOf("..") >= 0) return false;
  if (n == "log.txt" || n == "login_history.txt" || n == "errors.log") return true;
  return (n.startsWith("log_backup_") || n.startsWith("login_history_backup_")) && n.substring(n.length() - 4) == ".txt";
}

// v2.52a: odczyt (podglad/pobieranie): dowolny plik tekstowy .txt/.log o bezpiecznej nazwie
// (log.txt, kopie logow, update.log, config_backup.txt - wszystko co lista plikow w panelu pokazuje).
inline bool prFileReadAllowed(const String &n) {
  if (n.length() < 5 || n.length() > 40) return false;
  for (size_t i = 0; i < n.length(); i++) {
    char c = n[i];
    if (!(isalnum((unsigned char)c) || c == '.' || c == '_' || c == '-')) return false;
  }
  if (n.indexOf("..") >= 0 || n.startsWith(".")) return false;
  String ext = n.substring(n.length() - 4);
  return ext == ".txt" || ext == ".log";
}

// Encje HTML (do wyswietlania dowolnego tekstu, np. wpisow logu)
inline String prHtml(const String &in) {
  String o;
  o.reserve(in.length() + 8);
  for (size_t i = 0; i < in.length(); i++) {
    char c = in[i];
    switch (c) {
      case '&': o += "&amp;"; break;
      case '<': o += "&lt;"; break;
      case '>': o += "&gt;"; break;
      case '"': o += "&quot;"; break;
      case '\'': o += "&#39;"; break;
      default: o += c;
    }
  }
  return o;
}

// v2.51: wlasny maly parser liczb zamiast sscanf (sscanf wciagal do programu ok. 16 KB kodu skanowania - a partycja OTA
// urzadzen ma tylko 1 310 720 B). Czyta n liczb calkowitych rozdzielonych znakami z seps (seps[i] po liczbie i;
// spacja w seps = dowolne bialych znakow). Zwraca ile liczb odczytano (jak sscanf); przy bledzie konczy.
static inline int prScanSeq(const char *s, const char *seps, long long *v, int n) {
  int got = 0;
  for (int i = 0; i < n; i++) {
    while (*s == ' ' || *s == '\t') s++;
    bool neg = false;
    if (*s == '-' || *s == '+') { neg = (*s == '-'); s++; }
    if (*s < '0' || *s > '9') break;
    long long x = 0;
    while (*s >= '0' && *s <= '9') { if (x < 100000000000000000LL) x = x * 10 + (*s - '0'); s++; }
    v[i] = neg ? -x : x;
    got++;
    if (i < n - 1) {
      char sep = seps[i];
      if (sep == ' ') { if (*s != ' ' && *s != '\t') break; }
      else if (*s != sep) break;
      if (sep != ' ') s++;
    }
  }
  return got;
}
