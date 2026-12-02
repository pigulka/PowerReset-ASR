// =====================================================================================
// syslog_out.h - v2.62/v2.63: wysylanie wpisow dziennika na serwer logow (syslog UDP albo TCP)
// =====================================================================================
// Wpis trafia do malej kolejki w addLog() (bez sieci), a wysyla go prSyslogLoop() w petli
// glownej: najwyzej jeden pakiet na przebieg, bez czekania na serwer (UDP bez potwierdzenia).
// Gdy serwer lub siec nie dziala, nic sie nie blokuje - nadmiar wpisow jest odrzucany i liczony.
// v2.63: TCP (ramki konczone znakiem nowej linii) przez gniazdo NIEBLOKUJACE: laczenie i wysylka
// bez czekania, po porazce rosnace przerwy (5-60 s), wpisy czekaja w kolejce. Nie zatrzymuje petli.
// Ustawienia w NVS "syslog": en, ip, port, min, proto (0 = UDP, 1 = TCP). Nowy pakiet nie powstaje w trakcie wysylki
// (wysylka sama nic nie loguje), wiec nie ma petli.
// =====================================================================================
#pragma once
#include <Arduino.h>
#include <Preferences.h>
#include "net_compat.h"
#include "syslog_core.h"
#include <lwip/sockets.h>
#include <errno.h>
#include <fcntl.h>

#define PR_SL_QUEUE 32

inline bool g_slEn = false;
inline uint8_t g_slIp[4] = { 0, 0, 0, 0 };
inline uint16_t g_slPort = 514;
inline uint8_t g_slMin = 0;          // 0 = wszystko, 1 = od ostrzezen, 2 = tylko bledy
inline uint8_t g_slProto = 0;        // 0 = UDP, 1 = TCP
inline uint32_t g_slSent = 0, g_slDropped = 0, g_slFailed = 0, g_slConns = 0;
inline int g_slFd = -1;
inline uint8_t g_slTcpState = 0;     // 0 = brak polaczenia, 1 = laczenie, 2 = polaczono
inline uint8_t g_slFails = 0;
inline uint32_t g_slNextTry = 0, g_slConnT = 0, g_slChkT = 0;
inline char g_slBuf[PR_SL_MSG_MAX + 100];
inline size_t g_slBufLen = 0, g_slBufOff = 0;
inline char g_slQ[PR_SL_QUEUE][PR_SL_MSG_MAX + 1];
inline uint8_t g_slHead = 0, g_slCount = 0;
inline uint32_t g_slLastMs = 0;
inline EthernetUDP g_slUdp;

inline String prSyslogIpStr() {
  return String(g_slIp[0]) + "." + g_slIp[1] + "." + g_slIp[2] + "." + g_slIp[3];
}

inline void prSyslogLoad() {
  Preferences p;
  if (!p.begin("syslog", true)) return;
  String ip = p.getString("ip", "");
  uint8_t b[4];
  if (prSyslogParseIp(ip.c_str(), b) && prSyslogIpAllowed(b)) memcpy(g_slIp, b, 4);
  g_slEn = p.getBool("en", false) && (g_slIp[0] != 0);
  uint32_t port = p.getUShort("port", 514);
  g_slPort = (port >= 1 && port <= 65535) ? (uint16_t)port : 514;
  uint8_t m = p.getUChar("min", 0);
  g_slMin = m <= 2 ? m : 0;
  g_slProto = p.getUChar("proto", 0) == 1 ? 1 : 0;
  p.end();
}

inline void prSyslogTcpClose() {
  if (g_slFd >= 0) close(g_slFd);
  g_slFd = -1; g_slTcpState = 0; g_slBufLen = 0; g_slBufOff = 0;
}

inline bool prSyslogSave(bool en, const uint8_t ip[4], uint16_t port, uint8_t minLvl, uint8_t proto) {
  Preferences p;
  if (!p.begin("syslog", false)) return false;
  p.putBool("en", en);
  p.putString("ip", String(ip[0]) + "." + ip[1] + "." + ip[2] + "." + ip[3]);
  p.putUShort("port", port);
  p.putUChar("min", minLvl);
  p.putUChar("proto", proto);
  p.end();
  g_slEn = en; memcpy(g_slIp, ip, 4); g_slPort = port; g_slMin = minLvl; g_slProto = proto;
  prSyslogTcpClose();  // nowe ustawienia: polaczenie TCP od nowa, bez czekania
  g_slFails = 0; g_slNextTry = 0;
  return true;
}

// Wywolywane z addLog(): tylko kopiuje wpis do kolejki
inline void prSyslogEnqueue(const String &line, bool force = false) {
  if (!g_slEn) return;
  int sev = prSyslogSeverity(line.c_str());
  if (!force && !prSyslogPasses(sev, g_slMin)) return;
  if (g_slCount >= PR_SL_QUEUE) { g_slDropped++; return; }
  uint8_t pos = (g_slHead + g_slCount) % PR_SL_QUEUE;
  prSyslogCopy(g_slQ[pos], sizeof(g_slQ[pos]), line.c_str(), PR_SL_MSG_MAX);
  g_slCount++;
}

// TCP: jedna czynnosc na przebieg petli, wszystko nieblokujace
inline void prSyslogTcpFail(uint32_t now) {
  prSyslogTcpClose();
  g_slFailed++;
  g_slNextTry = now + prSyslogBackoffMs(g_slFails);
  if (g_slFails < 250) g_slFails++;
}

inline void prSyslogTcpLoop() {
  uint32_t now = millis();
  if (g_slTcpState == 0) {
    if (g_slCount == 0 || (int32_t)(now - g_slNextTry) < 0) return;  // lacz tylko gdy jest co wyslac
    if (!ETH.linkUp() || ETH.localIP() == IPAddress(0, 0, 0, 0)) return;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (fd < 0) { prSyslogTcpFail(now); return; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(g_slPort);
    sa.sin_addr.s_addr = (uint32_t)g_slIp[0] | ((uint32_t)g_slIp[1] << 8) | ((uint32_t)g_slIp[2] << 16) | ((uint32_t)g_slIp[3] << 24);
    g_slFd = fd;
    int r = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    if (r == 0) { g_slTcpState = 2; g_slFails = 0; g_slConns++; }
    else if (errno == EINPROGRESS) { g_slTcpState = 1; g_slConnT = now; }
    else prSyslogTcpFail(now);
    return;
  }
  if (g_slTcpState == 1) {
    fd_set w;
    FD_ZERO(&w);
    FD_SET(g_slFd, &w);
    struct timeval tv = { 0, 0 };
    int r = select(g_slFd + 1, NULL, &w, NULL, &tv);
    if (r > 0) {
      int err = 0;
      socklen_t l = sizeof(err);
      getsockopt(g_slFd, SOL_SOCKET, SO_ERROR, &err, &l);
      if (err == 0) { g_slTcpState = 2; g_slFails = 0; g_slConns++; }
      else prSyslogTcpFail(now);
    } else if (now - g_slConnT > 3000) prSyslogTcpFail(now);
    return;
  }
  // polaczono: co 1 s sprawdz, czy serwer nie zamknal polaczenia
  if (now - g_slChkT > 1000) {
    g_slChkT = now;
    char c;
    int r = recv(g_slFd, &c, 1, MSG_DONTWAIT);
    if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) { prSyslogTcpFail(now); return; }
  }
  if (g_slBufLen == 0) {
    if (g_slCount == 0 || now - g_slLastMs < 10) return;
    g_slLastMs = now;
    char *msg = g_slQ[g_slHead];
    String host = ETH.localIP().toString();
    size_t n = prSyslogFormat(g_slBuf, PR_SL_MSG_MAX + 90, prSyslogSeverity(msg), host.c_str(), msg);
    g_slBuf[n++] = '\n';
    g_slBufLen = n; g_slBufOff = 0;
  }
  int r = send(g_slFd, g_slBuf + g_slBufOff, g_slBufLen - g_slBufOff, MSG_DONTWAIT);
  if (r > 0) {
    g_slBufOff += (size_t)r;
    if (g_slBufOff >= g_slBufLen) {  // wpis wyslany w calosci - dopiero teraz zdejmij z kolejki
      g_slSent++;
      g_slHead = (g_slHead + 1) % PR_SL_QUEUE; g_slCount--;
      g_slBufLen = 0; g_slBufOff = 0;
    }
  } else if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
    prSyslogTcpFail(now);  // wpis zostaje w kolejce i pojdzie po ponownym polaczeniu
  }
}

// Z loop(): UDP najwyzej jeden pakiet co 10 ms; TCP patrz wyzej
inline void prSyslogLoop() {
  if (!g_slEn) { if (g_slFd >= 0) prSyslogTcpClose(); return; }
  if (g_slProto == 1) { prSyslogTcpLoop(); return; }
  if (g_slCount == 0) return;
  if (millis() - g_slLastMs < 10) return;
  if (!ETH.linkUp() || ETH.localIP() == IPAddress(0, 0, 0, 0)) return;  // wpisy czekaja w kolejce
  g_slLastMs = millis();
  char *msg = g_slQ[g_slHead];
  char frame[PR_SL_MSG_MAX + 80];
  String host = ETH.localIP().toString();
  size_t n = prSyslogFormat(frame, sizeof(frame), prSyslogSeverity(msg), host.c_str(), msg);
  bool ok = g_slUdp.beginPacket(IPAddress(g_slIp[0], g_slIp[1], g_slIp[2], g_slIp[3]), g_slPort);
  if (ok) { g_slUdp.write((const uint8_t *)frame, n); ok = g_slUdp.endPacket(); }
  if (ok) g_slSent++; else g_slFailed++;
  g_slHead = (g_slHead + 1) % PR_SL_QUEUE;
  g_slCount--;
}
