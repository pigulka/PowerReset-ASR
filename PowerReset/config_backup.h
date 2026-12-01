// =====================================================================================
// config_backup.h - v2.04: kopia ustawien w SPIFFS, reset fabryczny (BOOT 10 s),
//                   sprawdzanie adresow IP
// =====================================================================================
// RESET FABRYCZNY: przytrzymaj przycisk BOOT (GPIO0) przez 10 s podczas pracy.
//   - adres IP -> 10.227.1.1 (brama, maska, DNS, MAC bez zmian),
//   - login / haslo -> admin / 1234,
//   - pozostale ustawienia (opisy, czasy, NTP) bez zmian,
//   - PRZED resetem ustawienia sa zapisywane do /config_backup.txt w SPIFFS,
//   - urzadzenie restartuje sie samo.
// KOPIA USTAWIEN (/config_backup.txt): tekst "przestrzen|klucz|typ|wartosc".
//   Zawiera ustawienia z NVS (siec, NTP, opisy, czasy, monitoring wejsc).
//   NIE zawiera hasla (ani skrotu), certyfikatu, licznikow i statystyk.
//   Tworzona: przed resetem fabrycznym, przed zmiana ustawien sieci, z panelu.
//   Przywracanie z panelu (Ustawienia -> Kopia ustawien) + restart.
// =====================================================================================
#pragma once

#include <Arduino.h>
#include <IPAddress.h>

#define PR_FACTORY_IP "10.227.1.1"
#define PR_FACTORY_USER "admin"
#define PR_FACTORY_PASS "1234"
#define PR_FACTORY_HOLD_MS 10000UL
#define PR_FACTORY_PIN 0            // przycisk BOOT na plytce ESP32
#define PR_CONFIG_BACKUP_PATH "/config_backup.txt"

// Opis do logu / panelu / pomocy (jedno zrodlo tekstu)
#define PR_FACTORY_INFO "Reset fabryczny: przytrzymaj przycisk BOOT 10 s -> IP " PR_FACTORY_IP \
                        ", login " PR_FACTORY_USER " / haslo " PR_FACTORY_PASS \
                        " (pozostale ustawienia bez zmian, kopia w " PR_CONFIG_BACKUP_PATH ")"

bool prConfigBackup(const String &reason);   // zapis kopii do SPIFFS
int prConfigRestore(String &err);            // ile wpisow przywrocono; <0 = blad
bool prConfigBackupInfo(String &when, size_t &bytes);  // data kopii z naglowka
void prFactoryResetBegin();                  // setup(): GPIO0 jako wejscie
void prFactoryResetLoop();                   // loop(): pilnowanie przycisku BOOT

// Scisle sprawdzanie adresow (zwraca opis bledu albo "" gdy OK)
bool prParseIPv4(const String &s, IPAddress &out);
String prValidateNet(const String &ip, const String &mask, const String &gw, const String &dns);
