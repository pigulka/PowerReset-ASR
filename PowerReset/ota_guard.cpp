// ota_guard.cpp - v2.10: bezpieczna aktualizacja zdalna. Opis w ota_guard.h.
#include "ota_guard.h"
#include "esp_ota_ops.h"
#include "esp_app_desc.h"
#include <SPIFFS.h>
#include "time_keeper.h"

void addLog(const String &eventMessage);

// Arduino (esp32-hal-misc.c): true = nie potwierdzaj nowej wersji w initArduino.
extern "C" bool verifyRollbackLater() { return true; }

static PrGuardCore s_core;
static PrOtaGuardState s_state = PR_OTA_NO_INFO;
static volatile bool s_proof = false;
static String s_proofReason;
static uint32_t s_lastMs = 0;
static String s_runLabel;

// v2.11: znacznik wersji PowerReset w obrazie programu. Data w esp_app_desc_t to data
// bibliotek rdzenia (np. "Jun 2 2026"), a nie naszej kompilacji - dlatego wlasny znacznik.
#include "version.h"
#include "esp_partition.h"
#define PR_TAG_PREFIX "PRFWTAG:"
extern "C" __attribute__((used)) const char PR_FW_TAG[] = PR_TAG_PREFIX "v" PR_FW_VERSION " (kompilacja " __DATE__ " " __TIME__ ")";

// Szuka znacznika w obrazie na partycji (do ~1,9 MB, odczyt po 4 KB, ok. 0,1-0,2 s).
String prFwTagOfPartition(const void *partition) {
  const esp_partition_t *p = (const esp_partition_t *)partition;
  if (!p) return "?";
  if (p == esp_ota_get_running_partition()) return String(PR_FW_TAG + strlen(PR_TAG_PREFIX));
  const size_t CH = 4096, PL = strlen(PR_TAG_PREFIX), MAXT = 80;
  static uint8_t buf[4096 + 96];
  size_t keep = 0;
  for (size_t off = 0; off < p->size; off += CH) {
    size_t n = (p->size - off) < CH ? (p->size - off) : CH;
    if (esp_partition_read(p, off, buf + keep, n) != ESP_OK) break;
    size_t len = keep + n;
    for (size_t i = 0; i + PL <= len; i++) {
      if (buf[i] == 'P' && memcmp(buf + i, PR_TAG_PREFIX, PL) == 0) {
        size_t j = i + PL, e = j;
        while (e < len && e - j < MAXT && buf[e] >= 0x20 && buf[e] < 0x7f) e++;
        if (e > j && e < len && buf[e] == 0) return String((const char *)buf + j).substring(0, e - j);  // pomija sam prefiks
      }
    }
    keep = len < 96 ? len : 96;  // zakladka na znacznik przeciety granica bloku
    memmove(buf, buf + len - keep, keep);
    if (off > 0x1F0000) break;
  }
  return "starsza wersja (bez znacznika, przed v2.11)";
}

static String prPartDesc(const esp_partition_t *p) {
  if (!p) return "?";
  return String(p->label) + ": " + prFwTagOfPartition(p);
}

void prOtaGuardBegin() {
  const esp_partition_t *run = esp_ota_get_running_partition();
  s_runLabel = run ? String(run->label) : String("?");

  // Poprzednia proba nieudana (bootloader albo my wycofalismy wersje) - informacja w logu.
  const esp_partition_t *bad = esp_ota_get_last_invalid_partition();
  if (bad) {
    addLog("[FIRMWARE] Wersja na partycji " + prPartDesc(bad) +
           " została wycofana (brak potwierdzenia albo restart w trakcie próby). Działa " + prPartDesc(run) + ".");
  }

  esp_ota_img_states_t st;
  if (!run || esp_ota_get_state_partition(run, &st) != ESP_OK) {
    s_state = PR_OTA_NO_INFO;  // USB / brak otadata - nic do potwierdzania
    return;
  }
  if (st == ESP_OTA_IMG_PENDING_VERIFY) {
    s_state = PR_OTA_TRIAL;
    s_core.trial = true;
    s_core.linkMs = 0;
    s_lastMs = millis();
    addLog("[FIRMWARE] Nowa wersja " + prFwTagOfPartition(run) + " w trybie próby (partycja " + s_runLabel + "). Potwierdzi się sama po "
           "ruchu z sieci (panel albo NTP). Bez tego przez 15 min przy włączonym linku – powrót do poprzedniej wersji.");
    // NTP mogl odpowiedziec jeszcze w setup(), zanim wlaczylismy probe.
    if (prTimeLastNtpStr().length()) prOtaGuardProof("odpowiedź NTP");
  } else {
    s_state = PR_OTA_CONFIRMED;
  }
}

void prOtaGuardProof(const String &reason) {
  if (s_state != PR_OTA_TRIAL || s_proof) return;
  s_proofReason = reason;
  s_proof = true;
}

void prOtaGuardLoop(bool linkUp) {
  if (s_state != PR_OTA_TRIAL) return;
  uint32_t now = millis();
  uint32_t dt = now - s_lastMs;
  s_lastMs = now;
  PrGuardAction a = s_core.step(linkUp, dt, s_proof, PR_OTA_TRIAL_MS);
  if (a == PR_G_CONFIRM) {
    esp_err_t e = esp_ota_mark_app_valid_cancel_rollback();
    s_state = PR_OTA_CONFIRMED;
    addLog(String("[FIRMWARE] Nowa wersja v" PR_FW_VERSION " potwierdzona – sieć działa (") + s_proofReason + ")" +
           (e == ESP_OK ? String("") : String(", blad zapisu stanu: ") + esp_err_to_name(e)));
  } else if (a == PR_G_ROLLBACK) {
    addLog("[FIRMWARE] WYCOFANIE: przez 15 min przy włączonym linku nie przyszedł żaden ruch z sieci "
           "(panel, NTP). Powrót do poprzedniej wersji i restart.");
    delay(300);  // log na SPIFFS zapisany synchronicznie; chwila na Serial
    esp_err_t e = esp_ota_mark_app_invalid_rollback_and_reboot();  // przy powodzeniu nie wraca
    // Brak poprawnej poprzedniej wersji - zostajemy na tej (lepsze niz nic).
    addLog(String("[FIRMWARE] Powrót niemożliwy (") + esp_err_to_name(e) + ") – zostaje obecna wersja.");
    esp_ota_mark_app_valid_cancel_rollback();
    s_state = PR_OTA_CONFIRMED;
  }
}

PrOtaGuardState prOtaGuardState() { return s_state; }

String prOtaGuardStatusText() {
  switch (s_state) {
    case PR_OTA_TRIAL: {
      uint32_t left = s_core.linkMs >= PR_OTA_TRIAL_MS ? 0 : (PR_OTA_TRIAL_MS - s_core.linkMs) / 1000;
      return "W trakcie próby (partycja " + s_runLabel + ") – potwierdzi się po ruchu z sieci; "
             "bez niego powrót do poprzedniej wersji za ok. " + String(left / 60) + " min " + String(left % 60) + " s (licząc czas z linkiem).";
    }
    case PR_OTA_CONFIRMED:
      return "Potwierdzona (partycja " + s_runLabel + ").";
    default:
      return "Wgrana przez USB / brak informacji (partycja " + s_runLabel + ") – bez trybu próby.";
  }
}
