// =====================================================================================
// log_budget.h - R7: budzet plikow logow dla SPIFFS 128 KB (Minimal SPIFFS)
// =====================================================================================
// Partycja SPIFFS ma 128 KB, z czego SPIFFS pokazuje ok. 100-110 KB, a pracuje dobrze
// tylko do ok. 75% zajetosci. Stare progi (log 100 KB, sprzatanie od 800 KB) nie
// pasowaly: log zapelnilby caly system plikow, a sprzatanie nigdy by nie ruszylo.
//
// Budzet (najgorszy przypadek, wszystko pelne):
//   log.txt              16 KB  + 2 kopie log_backup_NNNN.txt po 16 KB = 48 KB
//   login_history.txt     6 KB  (przycinany do ostatnich 3 KB)
//   errors.log            6 KB  (j.w.)
//   events.log            6 KB  (j.w.)
//   update.log            4 KB  (przycinany do ostatnich 2 KB)
//   about.html i drobne   ok. 8 KB
//   RAZEM                 ok. 78 KB
// Dodatkowo bezpiecznik: powyzej 75% zajetosci kasowane sa najstarsze kopie logow,
// potem przycinane male logi, az zajetosc spadnie ponizej 60%.
//
// Wazne (rdzen esp32 3.x): File::name() zwraca nazwe BEZ "/" na poczatku
// ("log.txt"), a SPIFFS.remove()/rename() wymagaja sciezki z "/". Stary kod
// porownywal name() z "/log_backup_..." - nic nie pasowalo, kopie nie byly
// kasowane, a sprzatanie moglo krecic sie w kolko do restartu z watchdoga.
// =====================================================================================
#pragma once

#include <Arduino.h>
#include <SPIFFS.h>
#include <vector>
#include <algorithm>
#include <memory>

#ifndef PR_LOG_MAX
#define PR_LOG_MAX (16 * 1024)        // log.txt -> kopia po przekroczeniu
#endif
#ifndef PR_LOG_BACKUPS
#define PR_LOG_BACKUPS 2              // ile kopii log_backup_NNNN.txt trzymac
#endif
#ifndef PR_SMALL_LOG_MAX
#define PR_SMALL_LOG_MAX (6 * 1024)   // login_history.txt, errors.log, events.log
#endif
#ifndef PR_SMALL_LOG_KEEP
#define PR_SMALL_LOG_KEEP (3 * 1024)  // po przycieciu zostaja ostatnie 3 KB
#endif
#ifndef PR_UPDATE_LOG_MAX
#define PR_UPDATE_LOG_MAX (4 * 1024)
#endif
#ifndef PR_UPDATE_LOG_KEEP
#define PR_UPDATE_LOG_KEEP (2 * 1024)
#endif
#ifndef PR_SPIFFS_HIGH_PCT
#define PR_SPIFFS_HIGH_PCT 75         // od tej zajetosci zaczyna sie sprzatanie
#endif
#ifndef PR_SPIFFS_LOW_PCT
#define PR_SPIFFS_LOW_PCT 60          // sprzatanie konczy sie ponizej tej zajetosci
#endif

#include "globals.h"  // wdtFeed(), getCurrentDateTime()

int getNextBackupNumber();

// Nazwa z File::name() -> pelna sciezka z "/".
static inline String prFullPath(const String &name) {
  return name.startsWith("/") ? name : ("/" + name);
}

static inline size_t prFileSize(const char *path) {
  if (!SPIFFS.exists(path)) return 0;
  File f = SPIFFS.open(path, FILE_READ);
  if (!f) return 0;
  size_t s = f.size();
  f.close();
  return s;
}

// Wpis systemowy dopisywany wprost do log.txt (bez addLog - brak rekurencji).
static inline void prSysNote(const String &msg) {
  Serial.println("[LOGS] " + msg);
  File f = SPIFFS.open("/log.txt", FILE_APPEND);
  if (f) {
    f.println(getCurrentDateTime() + " - [SYSTEM] " + msg);
    f.close();
  }
}

// Numer kopii z nazwy "log_backup_0007.txt" -> 7; inne (stare) nazwy -> -1.
static inline int prBackupSeq(const String &fullPath) {
  int p = fullPath.indexOf("log_backup_");
  if (p < 0) return -1;
  String mid = fullPath.substring(p + 11, fullPath.length() - 4);  // bez ".txt"
  if (mid.length() != 4) return -1;
  for (size_t i = 0; i < mid.length(); i++)
    if (!isDigit(mid[i])) return -1;
  return mid.toInt();
}


// Lista kopii log.txt (pelne sciezki), od najstarszej: najpierw stare nazwy
// (z data / NOSYNC), potem numerowane rosnaco.
static inline std::vector<String> prListLogBackups() {
  std::vector<String> v;
  File root = SPIFFS.open("/");
  if (!root) return v;
  File f = root.openNextFile();
  while (f) {
    String n = prFullPath(String(f.name()));
    f.close();
    if (n.startsWith("/log_backup_") && n.endsWith(".txt")) v.push_back(n);
    f = root.openNextFile();
  }
  root.close();
  std::sort(v.begin(), v.end(), [](const String &a, const String &b) {
    int sa = prBackupSeq(a), sb = prBackupSeq(b);
    if (sa != sb) return sa < sb;  // -1 (stare nazwy) zawsze pierwsze
    return a < b;
  });
  return v;
}

// Nowa nazwa kopii: /log_backup_NNNN.txt (licznik w NVS, niezalezny od zegara).
// Numer zawsze wiekszy od istniejacych kopii - inaczej po wyzerowaniu licznika
// (np. reset fabryczny) nowa kopia bylaby od razu kasowana jako "najstarsza".
static inline String prNewBackupName() {
  int maxSeq = -1;
  for (auto &b : prListLogBackups()) maxSeq = max(maxSeq, prBackupSeq(b));
  int seq = getNextBackupNumber();
  if (seq <= maxSeq) seq = maxSeq + 1;
  char buf[40];
  if (seq <= 9999) {
    snprintf(buf, sizeof(buf), "/log_backup_%04d.txt", seq);
    if (!SPIFFS.exists(buf)) return String(buf);
  }
  snprintf(buf, sizeof(buf), "/log_backup_x%lu.txt", (unsigned long)(millis() / 1000));
  return String(buf);
}

// Zostaw najwyzej maxKeep kopii log.txt; zwraca ile usunieto.
static inline int prPruneLogBackups(int maxKeep) {
  std::vector<String> v = prListLogBackups();
  int removed = 0;
  for (size_t i = 0; i + maxKeep < v.size(); i++) {
    if (SPIFFS.remove(v[i])) {
      removed++;
      Serial.println("[LOGS] Usunieto stara kopie " + v[i]);
    }
    wdtFeed();
  }
  return removed;
}

// Przytnij plik do ostatnich keepSize bajtow (od poczatku pelnej linii),
// gdy przekroczy maxSize. Bufor najwyzej keepSize (kilka KB).
static inline bool prTrimTail(const char *path, size_t maxSize, size_t keepSize) {
  size_t size = prFileSize(path);
  if (size <= maxSize || keepSize == 0 || keepSize >= size) return false;
  File in = SPIFFS.open(path, FILE_READ);
  if (!in) return false;
  std::unique_ptr<uint8_t[]> buf(new (std::nothrow) uint8_t[keepSize]);
  if (!buf) { in.close(); return false; }
  in.seek(size - keepSize, SeekSet);
  size_t n = in.read(buf.get(), keepSize);
  in.close();
  size_t start = 0;  // pomin urwana pierwsza linie
  while (start < n && buf[start] != '\n') start++;
  if (start < n) start++; else start = 0;
  File out = SPIFFS.open(path, FILE_WRITE);
  if (!out) return false;
  out.write(buf.get() + start, n - start);
  out.close();
  Serial.printf("[LOGS] %s przyciety: %u -> %u B\n", path, (unsigned)size, (unsigned)(n - start));
  return true;
}

static inline void prTrimSmallLogs(bool force = false) {
  size_t mx = force ? PR_SMALL_LOG_KEEP : PR_SMALL_LOG_MAX;
  prTrimTail("/login_history.txt", mx, PR_SMALL_LOG_KEEP / (force ? 2 : 1));
  prTrimTail("/errors.log", mx, PR_SMALL_LOG_KEEP / (force ? 2 : 1));
  prTrimTail("/events.log", mx, PR_SMALL_LOG_KEEP / (force ? 2 : 1));
  prTrimTail("/update.log", force ? PR_UPDATE_LOG_KEEP : PR_UPDATE_LOG_MAX, PR_UPDATE_LOG_KEEP / (force ? 2 : 1));
}

// log.txt >= PR_LOG_MAX -> przenies (rename, bez kopiowania) do kopii i zacznij nowy.
static inline void prRotateLogIfNeeded() {
  size_t size = prFileSize("/log.txt");
  if (size < PR_LOG_MAX) return;
  String bk = prNewBackupName();
  if (SPIFFS.rename("/log.txt", bk.c_str())) {
    File f = SPIFFS.open("/log.txt", FILE_WRITE);
    if (f) f.close();
    prPruneLogBackups(PR_LOG_BACKUPS);
    prSysNote("log.txt (" + String((unsigned)size / 1024) + " KB) przeniesiony do kopii " + bk);
  } else {
    // Brak miejsca na rename (nie powinno sie zdarzyc) - przytnij w miejscu.
    prTrimTail("/log.txt", PR_LOG_MAX, PR_LOG_MAX / 2);
    prSysNote("Nie udalo sie utworzyc kopii log.txt - przycieto plik");
  }
}

static inline uint8_t prSpiffsUsedPct() {
  size_t total = SPIFFS.totalBytes();
  if (total == 0) return 0;
  return (uint8_t)((SPIFFS.usedBytes() * 100ULL) / total);
}

// Bezpiecznik zajetosci: zawsze konczy sie po skonczonej liczbie krokow.
static inline void prEnforceSpiffsBudget() {
  if (prSpiffsUsedPct() < PR_SPIFFS_HIGH_PCT) return;
  uint8_t before = prSpiffsUsedPct();

  // 1. Pozostalosci starego kodu: login_history_backup_*.txt
  {
    std::vector<String> old;
    File root = SPIFFS.open("/");
    File f = root ? root.openNextFile() : File();
    while (f) {
      String n = prFullPath(String(f.name()));
      f.close();
      if (n.startsWith("/login_history_backup_")) old.push_back(n);
      f = root.openNextFile();
    }
    if (root) root.close();
    for (auto &n : old) {
      SPIFFS.remove(n);
      wdtFeed();
      if (prSpiffsUsedPct() < PR_SPIFFS_LOW_PCT) break;
    }
  }
  // 2. Najstarsze kopie log.txt, po jednej
  for (int keep = PR_LOG_BACKUPS - 1; keep >= 0 && prSpiffsUsedPct() >= PR_SPIFFS_LOW_PCT; keep--) {
    prPruneLogBackups(keep);
  }
  // 3. Male logi do polowy normalnego rozmiaru
  if (prSpiffsUsedPct() >= PR_SPIFFS_LOW_PCT) prTrimSmallLogs(true);
  // 4. Ostatecznie sam log.txt do 4 KB
  if (prSpiffsUsedPct() >= PR_SPIFFS_LOW_PCT) prTrimTail("/log.txt", 4 * 1024, 4 * 1024);

  prSysNote("Sprzatanie SPIFFS: zajetosc " + String(before) + "% -> " + String(prSpiffsUsedPct()) + "%");
}

// Pelna obsluga po starcie i przy kazdym wpisie do log.txt.
static inline void prLogMaintenance() {
  prRotateLogIfNeeded();
  prEnforceSpiffsBudget();
}

static_assert(MAX_LOG_FILE_SIZE == PR_LOG_MAX, "globals.h MAX_LOG_FILE_SIZE != PR_LOG_MAX");
static_assert(MAX_LOG_BACKUPS == PR_LOG_BACKUPS, "globals.h MAX_LOG_BACKUPS != PR_LOG_BACKUPS");

static inline void prPrintLogBudget() {
  Serial.printf("[LOGS] SPIFFS: %u / %u B (%u%%), limity: log %u KB + %d kopie, male logi %u KB, sprzatanie od %d%%\n",
                (unsigned)SPIFFS.usedBytes(), (unsigned)SPIFFS.totalBytes(), (unsigned)prSpiffsUsedPct(),
                (unsigned)(PR_LOG_MAX / 1024), PR_LOG_BACKUPS, (unsigned)(PR_SMALL_LOG_MAX / 1024), PR_SPIFFS_HIGH_PCT);
}
