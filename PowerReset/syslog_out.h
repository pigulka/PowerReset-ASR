// =====================================================================================
// syslog_out.h - v2.62..v2.64: wysylanie wpisow dziennika na serwery logow (syslog UDP / TCP)
// =====================================================================================
// v2.64: do 7 serwerow (PR_SL_DEST). Kazdy ma wlasny adres IP, port, protokol (UDP/TCP) i poziom.
// Wspolny bufor kolowy 32 wpisow; kazdy serwer ma swoj kursor (d.next) - wpis czeka, az kazdy
// wlaczony serwer go odbierze albo zostanie nadpisany nowszym (odrzucenie najstarszych, liczone).
// addLog() tylko kopiuje wpis do bufora (bez sieci). prSyslogLoop() obsluguje JEDEN serwer na
// przebieg petli (po kolei) - najwyzej jeden pakiet UDP / jeden krok TCP, bez czekania.
// TCP: gniazdo NIEBLOKUJACE (connect w tle, select 0 ms, limit 3 s, przerwy 5-60 s po porazce),
// ramki konczone znakiem nowej linii. Wysylka sama nic nie loguje (brak petli).
// Ustawienia w NVS "syslog": e/i/p/m/t + numer serwera 0..6 (wlaczony, adres, port, poziom, protokol);
// stary pojedynczy serwer (klucze en/ip/port/min/proto) jest przeniesiony na pozycje 1.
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
#define PR_SL_DEST 7

struct PrSlDest {
  bool en;
  uint8_t ip[4];
  uint16_t port;
  uint8_t min;     // 0 = wszystko, 1 = od ostrzezen, 2 = tylko bledy
  uint8_t proto;   // 0 = UDP, 1 = TCP
  uint32_t next;   // numer nastepnego wpisu do wyslania
  uint32_t sent, failed, conns, dropped;
  int fd;
  uint8_t tcpState;  // 0 = brak polaczenia, 1 = laczenie, 2 = polaczono
  uint8_t fails;
  uint32_t nextTry, connT, chkT;
  uint32_t bufSeq;
  uint16_t bufLen, bufOff;
  char buf[PR_SL_MSG_MAX + 100];
};

inline PrSlDest g_sl[PR_SL_DEST];
inline char g_slQ[PR_SL_QUEUE][PR_SL_MSG_MAX + 1];
inline bool g_slForce[PR_SL_QUEUE];
inline uint32_t g_slSeq = 0, g_slLastMs = 0;
inline uint8_t g_slRR = 0;
inline EthernetUDP g_slUdp;

inline String prSlIpStr(const PrSlDest &d) {
  return String(d.ip[0]) + "." + d.ip[1] + "." + d.ip[2] + "." + d.ip[3];
}

inline bool prSyslogAnyEn() {
  for (int i = 0; i < PR_SL_DEST; i++) if (g_sl[i].en) return true;
  return false;
}

inline void prSlTcpClose(PrSlDest &d) {
  if (d.fd >= 0) close(d.fd);
  d.fd = -1; d.tcpState = 0; d.bufLen = 0; d.bufOff = 0;
}

inline void prSyslogLoad() {
  for (int i = 0; i < PR_SL_DEST; i++) { memset(&g_sl[i], 0, sizeof(PrSlDest)); g_sl[i].fd = -1; g_sl[i].port = 514; }
  Preferences p;
  if (!p.begin("syslog", true)) return;
  bool old = !p.isKey("e0") && p.isKey("ip");  // v2.62/2.63: jeden serwer
  for (int i = 0; i < PR_SL_DEST; i++) {
    PrSlDest &d = g_sl[i];
    char k[8];
    String ip; uint32_t port, mn, pr; bool en;
    if (old) {
      if (i != 0) break;
      ip = p.getString("ip", ""); en = p.getBool("en", false); port = p.getUShort("port", 514);
      mn = p.getUChar("min", 0); pr = p.getUChar("proto", 0);
    } else {
      snprintf(k, sizeof(k), "i%d", i); ip = p.getString(k, "");
      snprintf(k, sizeof(k), "e%d", i); en = p.getBool(k, false);
      snprintf(k, sizeof(k), "p%d", i); port = p.getUShort(k, 514);
      snprintf(k, sizeof(k), "m%d", i); mn = p.getUChar(k, 0);
      snprintf(k, sizeof(k), "t%d", i); pr = p.getUChar(k, 0);
    }
    uint8_t b[4];
    if (prSyslogParseIp(ip.c_str(), b) && prSyslogIpAllowed(b)) memcpy(d.ip, b, 4);
    d.en = en && d.ip[0] != 0;
    d.port = (port >= 1 && port <= 65535) ? (uint16_t)port : 514;
    d.min = mn <= 2 ? (uint8_t)mn : 0;
    d.proto = pr == 1 ? 1 : 0;
  }
  p.end();
}

// zapisuje wszystkie pozycje z g_sl[] (wywolujacy ustawia pola wczesniej)
inline bool prSyslogSave() {
  Preferences p;
  if (!p.begin("syslog", false)) return false;
  for (int i = 0; i < PR_SL_DEST; i++) {
    PrSlDest &d = g_sl[i];
    char k[8];
    snprintf(k, sizeof(k), "e%d", i); p.putBool(k, d.en);
    snprintf(k, sizeof(k), "i%d", i); p.putString(k, d.ip[0] ? prSlIpStr(d) : String(""));
    snprintf(k, sizeof(k), "p%d", i); p.putUShort(k, d.port);
    snprintf(k, sizeof(k), "m%d", i); p.putUChar(k, d.min);
    snprintf(k, sizeof(k), "t%d", i); p.putUChar(k, d.proto);
    prSlTcpClose(d);  // nowe ustawienia: polaczenie od nowa, bez starych zaleglosci
    d.fails = 0; d.nextTry = 0; d.next = g_slSeq;
  }
  p.remove("ip"); p.remove("en"); p.remove("port"); p.remove("min"); p.remove("proto");  // stary format
  p.end();
  return true;
}

// Wywolywane z addLog(): tylko kopiuje wpis do bufora kolowego
inline void prSyslogEnqueue(const String &line, bool force = false) {
  if (!prSyslogAnyEn()) return;
  uint8_t pos = g_slSeq % PR_SL_QUEUE;
  prSyslogCopy(g_slQ[pos], sizeof(g_slQ[pos]), line.c_str(), PR_SL_MSG_MAX);
  g_slForce[pos] = force;
  g_slSeq++;
}

// Pomija wpisy odfiltrowane poziomem i nadpisane; true = jest wpis do wyslania (d.next)
inline bool prSlPending(PrSlDest &d) {
  if (g_slSeq - d.next > PR_SL_QUEUE) { d.dropped += (g_slSeq - d.next) - PR_SL_QUEUE; d.next = g_slSeq - PR_SL_QUEUE; }
  while (d.next != g_slSeq) {
    uint8_t pos = d.next % PR_SL_QUEUE;
    if (g_slForce[pos] || prSyslogPasses(prSyslogSeverity(g_slQ[pos]), d.min)) return true;
    d.next++;
  }
  return false;
}

inline void prSlTcpFail(PrSlDest &d, uint32_t now) {
  prSlTcpClose(d);
  d.failed++;
  d.nextTry = now + prSyslogBackoffMs(d.fails);
  if (d.fails < 250) d.fails++;
}

inline void prSlTcp(PrSlDest &d, uint32_t now) {
  if (d.tcpState == 0) {
    if (!prSlPending(d) || (int32_t)(now - d.nextTry) < 0) return;  // lacz tylko gdy jest co wyslac
    if (!ETH.linkUp() || ETH.localIP() == IPAddress(0, 0, 0, 0)) return;
    int fd = socket(AF_INET, SOCK_STREAM, IPPROTO_IP);
    if (fd < 0) { prSlTcpFail(d, now); return; }
    fcntl(fd, F_SETFL, fcntl(fd, F_GETFL, 0) | O_NONBLOCK);
    int one = 1;
    setsockopt(fd, SOL_SOCKET, SO_KEEPALIVE, &one, sizeof(one));
    struct sockaddr_in sa;
    memset(&sa, 0, sizeof(sa));
    sa.sin_family = AF_INET;
    sa.sin_port = htons(d.port);
    sa.sin_addr.s_addr = (uint32_t)d.ip[0] | ((uint32_t)d.ip[1] << 8) | ((uint32_t)d.ip[2] << 16) | ((uint32_t)d.ip[3] << 24);
    d.fd = fd;
    int r = connect(fd, (struct sockaddr *)&sa, sizeof(sa));
    if (r == 0) { d.tcpState = 2; d.fails = 0; d.conns++; }
    else if (errno == EINPROGRESS) { d.tcpState = 1; d.connT = now; }
    else prSlTcpFail(d, now);
    return;
  }
  if (d.tcpState == 1) {
    fd_set w;
    FD_ZERO(&w);
    FD_SET(d.fd, &w);
    struct timeval tv = { 0, 0 };
    int r = select(d.fd + 1, NULL, &w, NULL, &tv);
    if (r > 0) {
      int err = 0;
      socklen_t l = sizeof(err);
      getsockopt(d.fd, SOL_SOCKET, SO_ERROR, &err, &l);
      if (err == 0) { d.tcpState = 2; d.fails = 0; d.conns++; }
      else prSlTcpFail(d, now);
    } else if (now - d.connT > 3000) prSlTcpFail(d, now);
    return;
  }
  // polaczono: co 1 s sprawdz, czy serwer nie zamknal polaczenia
  if (now - d.chkT > 1000) {
    d.chkT = now;
    char c;
    int r = recv(d.fd, &c, 1, MSG_DONTWAIT);
    if (r == 0 || (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK)) { prSlTcpFail(d, now); return; }
  }
  if (d.bufLen == 0) {
    if (!prSlPending(d) || now - g_slLastMs < 10) return;
    g_slLastMs = now;
    char *msg = g_slQ[d.next % PR_SL_QUEUE];
    String host = ETH.localIP().toString();
    size_t n = prSyslogFormat(d.buf, PR_SL_MSG_MAX + 90, prSyslogSeverity(msg), host.c_str(), msg);
    d.buf[n++] = '\n';
    d.bufLen = n; d.bufOff = 0; d.bufSeq = d.next;
  }
  int r = send(d.fd, d.buf + d.bufOff, d.bufLen - d.bufOff, MSG_DONTWAIT);
  if (r > 0) {
    d.bufOff += (uint16_t)r;
    if (d.bufOff >= d.bufLen) {  // wpis wyslany w calosci - dopiero teraz przesun kursor
      d.sent++;
      if (d.next == d.bufSeq) d.next++;
      d.bufLen = 0; d.bufOff = 0;
    }
  } else if (r < 0 && errno != EAGAIN && errno != EWOULDBLOCK) {
    prSlTcpFail(d, now);  // wpis zostaje i pojdzie po ponownym polaczeniu
  }
}

inline void prSlUdp(PrSlDest &d, uint32_t now) {
  if (!prSlPending(d) || now - g_slLastMs < 10) return;
  if (!ETH.linkUp() || ETH.localIP() == IPAddress(0, 0, 0, 0)) return;  // wpisy czekaja w buforze
  g_slLastMs = now;
  char *msg = g_slQ[d.next % PR_SL_QUEUE];
  char frame[PR_SL_MSG_MAX + 80];
  String host = ETH.localIP().toString();
  size_t n = prSyslogFormat(frame, sizeof(frame), prSyslogSeverity(msg), host.c_str(), msg);
  bool ok = g_slUdp.beginPacket(IPAddress(d.ip[0], d.ip[1], d.ip[2], d.ip[3]), d.port);
  if (ok) { g_slUdp.write((const uint8_t *)frame, n); ok = g_slUdp.endPacket(); }
  if (ok) d.sent++; else d.failed++;
  d.next++;
}

// Z loop(): jeden serwer na przebieg (po kolei), bez czekania
inline void prSyslogLoop() {
  PrSlDest &d = g_sl[g_slRR];
  g_slRR = (g_slRR + 1) % PR_SL_DEST;
  uint32_t now = millis();
  if (!d.en) { if (d.fd >= 0) prSlTcpClose(d); return; }
  if (d.proto == 1) prSlTcp(d, now); else prSlUdp(d, now);
}
