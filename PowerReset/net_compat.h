// =====================================================================================
// net_compat.h - H1: siec przez natywny sterownik W5500 rdzenia ESP32 (ETH.h + lwIP)
// =====================================================================================
// Zastepuje biblioteke Ethernet.h (Arduino Ethernet 2.0.2). Zachowuje te same nazwy
// (Ethernet.localIP(), EthernetClient, EthernetServer, EthernetUDP, LinkON...), wiec
// reszta programu dziala bez zmian. Pod spodem: ETH.h, NetworkClient/Server/UDP - tak
// samo jak w prototypie H0, ktory przeszedl testy na plytce.
//
// Piny W5500 wg schematu PowerReset v5: CS=IO5, INT=IO22, RST=IO21,
// SPI: SCK=IO18, MISO=IO19, MOSI=IO23.
// Uwagi:
//  - Polaczenia TCP obsluguje lwIP w ESP32 (nie 8 gniazd W5500) - koniec "Connection refused"
//    przy otwartym panelu.
//  - MAC: Panel -> Siec -> "Adres MAC" (NVS "net"/"mac_str"); puste = 02:50:57:01:01:75
//    (PR_LEGACY_MAC, jak v1.118).
//    v2.08: podawany sterownikowi przed startem (EthernetClass::startW5500).
// =====================================================================================
#pragma once

#include <Arduino.h>
#include <ETH.h>
#include <SPI.h>
#include <Network.h>
#include <NetworkClient.h>
#include <NetworkServer.h>
#include <NetworkUdp.h>
#include "http_conn.h"  // H2: HttpConn / PlainConn / TlsConn
#include "esp_eth.h"
#include "esp_mac.h"

// ---------------------------------------------------------------- MAC (v2.00)
// Poprawny MAC dla urzadzenia: unicast (bit 0 pierwszego bajtu = 0), nie same 00 / FF.
inline bool prMacIsValid(const uint8_t *m) {
  if (!m || (m[0] & 0x01)) return false;
  bool allZero = true, allFF = true;
  for (int i = 0; i < 6; i++) {
    if (m[i] != 0x00) allZero = false;
    if (m[i] != 0xFF) allFF = false;
  }
  return !allZero && !allFF;
}

// "02:50:57:01:01:82" albo "02-50-57-01-01-82" (wielkosc liter dowolna) -> 6 bajtow.
inline bool prParseMac(const String &in, uint8_t out[6]) {
  String s = in;
  s.trim();
  if (s.length() != 17) return false;
  for (int i = 0; i < 17; i++) {
    char c = s[i];
    if (i % 3 == 2) {
      if (c != ':' && c != '-') return false;
    } else if (!isxdigit((unsigned char)c)) {
      return false;
    }
  }
  for (int i = 0; i < 6; i++) out[i] = (uint8_t)strtoul(s.substring(i * 3, i * 3 + 2).c_str(), nullptr, 16);
  return true;
}

inline String prMacToString(const uint8_t *m) {
  char b[18];
  snprintf(b, sizeof(b), "%02X:%02X:%02X:%02X:%02X:%02X", m[0], m[1], m[2], m[3], m[4], m[5]);
  return String(b);
}

// MAC fabryczny - ten sam, ktory nadaje ETH.begin() (eFuse ESP_MAC_ETH -> adres lokalny).
inline void prFactoryMac(uint8_t out[6]) {
  uint8_t base[6] = { 0 };
  esp_read_mac(base, ESP_MAC_ETH);
  esp_derive_local_mac(out, base);
}

// v2.07: MAC domyslny = ten sam co w starym sofcie dzialajacym w urzadzeniach
// (PowerReset_v1_118_UI_TEXTS_min_spiffs.ino.bin, "1.99_Codex_v1_118": NVS "mac_str",
// gdy brak - MAC z kodu 02:50:57:01:01:75).
// Uzywany, gdy w NVS nie ma zapisanego MAC (Telnet "set mac" / panel).
// Wczesniej (v2.00-v2.06) domyslny byl MAC fabryczny ESP32 - po aktualizacji ze
// starego softu urzadzenie zmienialo MAC i znikalo z sieci (ARP / filtr MAC w przelaczniku).
#define PR_LEGACY_MAC "02:50:57:01:01:75"

#ifndef PR_ETH_CS
#define PR_ETH_CS 5
#endif
#ifndef PR_ETH_INT
#define PR_ETH_INT 22
#endif
#ifndef PR_ETH_RST
#define PR_ETH_RST 21
#endif
#define PR_ETH_SCK 18
#define PR_ETH_MISO 19
#define PR_ETH_MOSI 23
#define PR_ETH_SPI_MHZ 20

using EthernetClient = NetworkClient;
using EthernetServer = NetworkServer;
using EthernetUDP = NetworkUDP;

enum EthernetLinkStatus { Unknown, LinkON, LinkOFF };
enum EthernetHardwareStatus { EthernetNoHardware, EthernetW5100, EthernetW5200, EthernetW5500 };

// v2.08: ETHClass::beginSPI (z parametrem MAC) jest prywatny; ETH.h deklaruje
// "friend class EthernetClass" wlasnie po to, by warstwa zgodnosci mogla go wolac.
class EthernetClass {
public:
  static bool startW5500(uint8_t *mac) {
    return ETH.beginSPI(ETH_PHY_W5500, 1, mac, PR_ETH_CS, PR_ETH_INT, PR_ETH_RST, &SPI, -1, -1, -1, SPI2_HOST, PR_ETH_SPI_MHZ);
  }
};

class EthernetCompat {
public:
  // Zachowane dla zgodnosci: CS jest ustawiony na sztywno (PR_ETH_CS).
  void init(uint8_t /*cs*/) {}

  // Pierwsze wywolanie uruchamia sterownik W5500, kolejne tylko ponownie ustawiaja adresy.
  // mac == nullptr -> MAC fabryczny (eFuse ESP32); inaczej podany MAC.
  //
  // v2.08: MAC jest podawany sterownikowi PRZED startem (ETHClass::beginSPI z mac_addr),
  // wiec trafia jednoczesnie do W5500 (filtr ramek) i do stosu lwIP (esp_netif).
  // v2.00-v2.07 zmienialy MAC PO starcie (esp_eth_stop -> ETH_CMD_S_MAC_ADDR -> esp_eth_start):
  // W5500 przyjmowal ramki tylko dla nowego MAC, a lwIP dalej odpowiadal (ARP) starym,
  // fabrycznym MAC - urzadzenie z zapisanym MAC (np. po v1.118) znikalo z sieci.
  int begin(uint8_t *mac, IPAddress ip, IPAddress dns, IPAddress gateway, IPAddress subnet) {
    if (!_started) {
      SPI.begin(PR_ETH_SCK, PR_ETH_MISO, PR_ETH_MOSI);
      _started = EthernetClass::startW5500(mac);
      if (!_started) {
        Serial.println(F("[ETH] Start W5500 NIEUDANY - sprawdz modul"));
        return 0;
      }
      uint8_t cur[6] = { 0 };
      ETH.macAddress(cur);  // MAC w stosie lwIP (esp_netif)
      if (mac && memcmp(cur, mac, 6) != 0) {
        Serial.println("[ETH] UWAGA: MAC w stosie " + prMacToString(cur) + " rozny od zadanego " + prMacToString(mac));
      } else {
        Serial.println("[ETH] MAC: " + prMacToString(cur) + (mac ? "" : " (fabryczny ESP32)"));
      }
    }
    ETH.config(ip, gateway, subnet, dns);
    return 1;
  }

  EthernetLinkStatus linkStatus() {
    if (!_started) return Unknown;
    return ETH.linkUp() ? LinkON : LinkOFF;
  }
  EthernetHardwareStatus hardwareStatus() { return _started ? EthernetW5500 : EthernetNoHardware; }
  IPAddress localIP() { return _started ? ETH.localIP() : IPAddress(0, 0, 0, 0); }
  IPAddress subnetMask() { return ETH.subnetMask(); }
  IPAddress gatewayIP() { return ETH.gatewayIP(); }
  IPAddress dnsServerIP() { return ETH.dnsIP(); }
  void MACAddress(uint8_t *mac) { ETH.macAddress(mac); }
  bool started() const { return _started; }

private:
  bool _started = false;
};

extern EthernetCompat Ethernet;
