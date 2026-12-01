// =====================================================================================
// ota_guard.h - v2.10: bezpieczna aktualizacja zdalna (automatyczny powrot do poprzedniej)
// =====================================================================================
// Rdzen esp32 3.3.10 ma wlaczone CONFIG_BOOTLOADER_APP_ROLLBACK_ENABLE: po OTA nowa wersja
// startuje w stanie "do weryfikacji" (ESP_OTA_IMG_PENDING_VERIFY). Arduino domyslnie
// potwierdza ja od razu (initArduino). Tu potwierdzenie jest odlozone (verifyRollbackLater)
// do chwili, gdy urzadzenie DOSTANIE cos z sieci:
//   - dowolne zapytanie HTTP/HTTPS do panelu (takze /login, takze bez sesji), albo
//   - odpowiedz serwera czasu (NTP).
// Gdy przez PR_OTA_TRIAL_MS (15 min) przy WLACZONYM linku nic nie przyjdzie -> powrot do
// poprzedniej wersji (esp_ota_mark_app_invalid_rollback_and_reboot) z wpisem w logu.
// Kazdy restart w trakcie proby (zawieszenie, watchdog, zanik zasilania) -> bootloader sam
// wraca do poprzedniej wersji.
// Wersja wgrana przez USB nie ma stanu "do weryfikacji" -> bez trybu proby.
// =====================================================================================
#pragma once
#include <Arduino.h>

#define PR_OTA_TRIAL_MS (15UL * 60UL * 1000UL)  // czas proby liczony tylko przy wlaczonym linku

// Stan wersji do wyswietlenia (Firmware, Diagnostyka)
enum PrOtaGuardState {
  PR_OTA_NO_INFO = 0,   // wgrana przez USB / brak informacji w otadata
  PR_OTA_TRIAL,         // po OTA, czeka na ruch z sieci
  PR_OTA_CONFIRMED,     // potwierdzona (w tej sesji albo wczesniej)
};

void prOtaGuardBegin();                       // w setup(), po SPIFFS i addLog
void prOtaGuardLoop(bool linkUp);             // w loop()
void prOtaGuardProof(const String &reason);   // np. "GET /login z 10.227.17.9", "NTP 10.227.0.100"
String prFwTagOfPartition(const void *partition);  // v2.11: "v2.10 (kompilacja ...)" z obrazu na partycji
PrOtaGuardState prOtaGuardState();
String prOtaGuardStatusText();                // opis dla panelu

// --- logika bez zaleznosci od sprzetu (testowana na komputerze) ---
enum PrGuardAction { PR_G_NONE = 0, PR_G_CONFIRM, PR_G_ROLLBACK };
struct PrGuardCore {
  bool trial = false;
  uint32_t linkMs = 0;
  // dt = czas od poprzedniego wywolania; link = czy jest link; proof = przyszedl ruch z sieci
  PrGuardAction step(bool link, uint32_t dt, bool proof, uint32_t limitMs) {
    if (!trial) return PR_G_NONE;
    if (proof) { trial = false; return PR_G_CONFIRM; }
    if (link) linkMs += dt;
    if (linkMs >= limitMs) { trial = false; return PR_G_ROLLBACK; }
    return PR_G_NONE;
  }
};
