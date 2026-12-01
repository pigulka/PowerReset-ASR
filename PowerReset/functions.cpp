#include <SPIFFS.h>
#include <FS.h>
#include "globals.h"
#include <Arduino.h>
#include <time.h>
#include "functions.h"
#include "log_budget.h"  // R7

void addLog(const String &);

#include <Preferences.h>
extern Preferences preferences;
extern ResetState inputState[];
//InputViewState getInputViewState(int i);

//void cleanupOldLogBackups(int maxFiles = 10);
int getNextBackupNumber();  

// Zwraca sformatowany czas jako string: "YYYY-MM-DD HH:MM:SS"

// DODAJ DEKLARACJĘ FUNKCJI PRZED createLogsBackup


// R7: kopia przez rename (bez kopiowania - nie potrzeba drugiego miejsca na SPIFFS),
// nazwa /log_backup_NNNN.txt z licznika (zegar bywa niezsynchronizowany).
// Po wywolaniu log.txt istnieje i jest pusty (wolajacy i tak go czyscili).
String createLogsBackup() {
    if (!SPIFFS.exists("/log.txt") || prFileSize("/log.txt") == 0) {
        Serial.println("[createLogsBackup] Brak log.txt do backupu!");
        return "";
    }
    String backupFile = prNewBackupName();
    if (!SPIFFS.rename("/log.txt", backupFile.c_str())) {
        Serial.println("[createLogsBackup] Nie mogę utworzyć backupu: " + backupFile);
        return "";
    }
    File f = SPIFFS.open("/log.txt", FILE_WRITE);
    if (f) f.close();
    Serial.println("[createLogsBackup] Utworzono backup: " + backupFile);
    prPruneLogBackups(PR_LOG_BACKUPS);
    return backupFile;
}



String formatMac(const byte* mac, size_t len) {
  char buf[18];
  snprintf(buf, sizeof(buf), "%02X:%02X:%02X:%02X:%02X:%02X",
           mac[0], mac[1], mac[2], mac[3], mac[4], mac[5]);
  return String(buf);
}

String ipToString(IPAddress ip) {
    return String(ip[0]) + "." + String(ip[1]) + "." + String(ip[2]) + "." + String(ip[3]);
}

void triggerRelay(int inputIndex) {
  if (relayMode == 0) {
    // 4x1 – jedno wejście steruje jednym przekaźnikiem
    setRelayState(inputIndex, true);
  } else if (relayMode == 1) {
    // 2x2 – E1/E2 sterują R1/R2, E3/E4 sterują R3/R4
    if (inputIndex == 0 || inputIndex == 1) {
      setRelayState(0, true);
      setRelayState(1, true);
    } else if (inputIndex == 2 || inputIndex == 3) {
      setRelayState(2, true);
      setRelayState(3, true);
    }
  }
}

void setRelayState(int relayIndex, bool state) {
  if (relayIndex >= 0 && relayIndex < 4) {
    digitalWrite(relayPins[relayIndex], state ? HIGH : LOW);
    relayStates[relayIndex] = state ? "ON" : "OFF";
    if (state) {
      relayOnTime[relayIndex] = millis();
    }
  }
}

void handleSetRelayMode_POST(HttpConn &client, const String &body) {
    String mode = getParamValue(body, "relayMode");
    if (mode == "4x1") {
        relayMode = 0;
        addLog("[INFO] Zmieniono tryb pracy przekaźników: osobno (każde wejście swój przekaźnik)");
    } else if (mode == "2x2") {
        relayMode = 1;
        addLog("[INFO] Zmieniono tryb pracy przekaźników: parami (E1/E2→R1+R2, E3/E4→R3+R4)");
    } else {
        addLog("Próba ustawienia nieznanego trybu pracy przekaźników: " + mode);
    }
    saveRelayMode(relayMode);
    prApplyActiveRelays("zmiana trybu");  // v2.14: w 2x2 liczy sie parami

    client.println("HTTP/1.1 303 See Other");
    client.println("Location: /");
    client.println("Connection: close");
    client.println();
}


// Zwraca stan dla wyświetlania na stronie
InputViewState getInputViewState(int i) {
    // Standardowo zwracamy prawdziwy stan
    if (relayMode == 0) {
        switch (inputState[i]) {
            case IDLE: return VIEW_IDLE;
            case WAITING_1MIN: return VIEW_WAITING_1MIN;
            case DO_RESET: return VIEW_DO_RESET;
            case WAIT_START: return VIEW_WAIT_START;
            case MAX_ATTEMPTS: return VIEW_MAX_ATTEMPTS;
        }
    } else if (relayMode == 1) {
        // W trybie 2x2 – jeśli para ma awarię, pokaż na obu!
        int pairStart = (i < 2) ? 0 : 2;
        int j = (i == pairStart) ? pairStart+1 : pairStart;
        if (inputState[i] != IDLE) {
            switch (inputState[i]) {
                case WAITING_1MIN: return VIEW_WAITING_1MIN;
                case DO_RESET: return VIEW_DO_RESET;
                case WAIT_START: return VIEW_WAIT_START;
                case MAX_ATTEMPTS: return VIEW_MAX_ATTEMPTS;
                default: return VIEW_IDLE;
            }
        } else if (inputState[j] == DO_RESET || inputState[j] == WAIT_START || inputState[j] == MAX_ATTEMPTS) {  // v2.16
            // Para jest aktywna, ale "to wejście" nie – pokaż status pary
            return VIEW_PAIR_ACTIVE;
        }
    }
    return VIEW_IDLE;
}


// Funkcja zwraca czytelny opis dla pary wejść (dla trybu 2x2)


