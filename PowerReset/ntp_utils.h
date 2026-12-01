#ifndef NTP_UTILS_H
#define NTP_UTILS_H

#include <Arduino.h>

// Jeśli masz swój obiekt NTPConfig np. ntpConfig (globalnie):
// extern NTPConfig ntpConfig;

// Pomocnicze – jeśli nie masz własnych funkcji, możesz podać date/time w argumencie
inline String getSafeDate(const String& ntpDate) {
    if (ntpDate == "1970-01-01" || ntpDate == "" || ntpDate == "brak synchronizacji")
        return String(__DATE__); // Np. "Jun 25 2025"
    return ntpDate;
}

inline String getSafeTime(const String& ntpTime) {
    if (ntpTime == "00:00:00" || ntpTime == "" || ntpTime == "brak synchronizacji")
        return String(__TIME__); // Np. "21:38:42"
    return ntpTime;
}

// Funkcja wygodna do logów lub backupów: zawsze bez „1970-01-01”
inline String getLogTimestamp(const String& ntpDate, const String& ntpTime) {
    String date = getSafeDate(ntpDate);
    String time = getSafeTime(ntpTime);
    return date + " " + time;
}

// Przykład użycia (np. w addLog):
/*
#include "ntp_utils.h"

void addLog(const String &eventMessage) {
    String dateStr = getSafeDate(ntpConfig.getFormattedDate());
    String timeStr = getSafeTime(ntpConfig.getFormattedTime());
    String timestamp = dateStr + " " + timeStr;

    // Dalej jak zawsze...
}
*/

#endif // NTP_UTILS_H
