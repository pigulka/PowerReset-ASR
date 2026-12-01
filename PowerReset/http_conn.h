// =====================================================================================
// http_conn.h - H2: wspolny typ polaczenia HTTP/HTTPS dla handlerow PowerReset
// =====================================================================================
// Handlery stron przyjmuja "HttpConn &client" i uzywaja go jak dawniej EthernetClient:
// print/println/printf/write/read/available/readStringUntil/readBytes/setTimeout,
// remoteIP(), connected(), stop().
//  - PlainConn: zwykle HTTP (port 80) - opakowanie NetworkClient.
//  - TlsConn:   HTTPS (port 443) - TLS przez esp-tls na gniezdzie NetworkClient
//               (ta sama klasa co w prototypie H0, przetestowana na plytce).
// =====================================================================================
#pragma once

#include <Arduino.h>
#include <NetworkClient.h>
#include <fcntl.h>
#include <lwip/sockets.h>
#include "esp_tls.h"

class HttpConn : public Stream {
public:
  virtual IPAddress remoteIP() = 0;
  virtual uint8_t connected() = 0;
  virtual void stop() = 0;
  virtual bool isSecure() const = 0;
  operator bool() { return connected(); }
  using Print::write;
};

// ---------------------------------------------------------------- HTTP
class PlainConn : public HttpConn {
public:
  explicit PlainConn(NetworkClient &c) : _c(c) {}
  int available() override { return _c.available(); }
  int read() override { return _c.read(); }
  int peek() override { return _c.peek(); }
  size_t write(uint8_t b) override { return _c.write(b); }
  size_t write(const uint8_t *buf, size_t len) override { return _c.write(buf, len); }
  void flush() override { _c.flush(); }
  IPAddress remoteIP() override { return _c.remoteIP(); }
  uint8_t connected() override { return _c.connected(); }
  void stop() override { _c.stop(); }
  bool isSecure() const override { return false; }

private:
  NetworkClient &_c;
};

// ---------------------------------------------------------------- HTTPS
class TlsConn : public HttpConn {
public:
  // certPem/keyPem musza zyc dluzej niz polaczenie (globalne Stringi).
  TlsConn(NetworkClient &sock, const String &certPem, const String &keyPem, void (*feed)() = nullptr)
    : _sock(sock), _cert(certPem), _key(keyPem), _feed(feed) {}
  ~TlsConn() { close(); }

  // Handshake TLS z limitem czasu (gniazdo nieblokujace, karmienie watchdoga).
  bool begin(uint32_t handshakeTimeoutMs = 10000) {
    _fd = _sock.fd();
    if (_fd < 0 || _cert.length() < 100 || _key.length() < 100) return false;
    int flags = fcntl(_fd, F_GETFL, 0);
    fcntl(_fd, F_SETFL, flags | O_NONBLOCK);

    _tls = esp_tls_init();
    if (!_tls) return false;
    esp_tls_cfg_server_t cfg = {};
    cfg.servercert_buf = (const unsigned char *)_cert.c_str();
    cfg.servercert_bytes = _cert.length() + 1;
    cfg.serverkey_buf = (const unsigned char *)_key.c_str();
    cfg.serverkey_bytes = _key.length() + 1;

    if (esp_tls_server_session_init(&cfg, _fd, _tls) != ESP_OK) { close(); return false; }
    uint32_t t0 = millis();
    while (true) {
      int r = esp_tls_server_session_continue_async(_tls);
      if (r == 0) break;
      if (r != ESP_TLS_ERR_SSL_WANT_READ && r != ESP_TLS_ERR_SSL_WANT_WRITE) { close(); return false; }
      if (millis() - t0 > handshakeTimeoutMs) { close(); return false; }
      if (!_sock.connected()) { close(); return false; }
      if (_feed) _feed();
      delay(1);
    }
    _open = true;
    return true;
  }

  int available() override {
    if (_rxLen > _rxPos) return _rxLen - _rxPos;
    if (!_open) return 0;
    fill();
    return _rxLen - _rxPos;
  }
  int read() override {
    if (!available()) return -1;
    return _rx[_rxPos++];
  }
  int peek() override {
    if (!available()) return -1;
    return _rx[_rxPos];
  }
  size_t write(uint8_t c) override { return write(&c, 1); }
  size_t write(const uint8_t *buf, size_t len) override {
    if (!_open) return 0;
    size_t done = 0;
    while (done < len) {
      size_t n = min(len - done, sizeof(_tx) - _txLen);
      memcpy(_tx + _txLen, buf + done, n);
      _txLen += n;
      done += n;
      if (_txLen == sizeof(_tx) && !flushTx()) return done;
    }
    return len;
  }
  void flush() override { flushTx(); }
  IPAddress remoteIP() override { return _sock.remoteIP(); }
  uint8_t connected() override { return (_open || _rxLen > _rxPos) && _sock.connected(); }
  void stop() override { close(); _sock.stop(); }
  bool isSecure() const override { return true; }

  void close() {
    if (_tls) {
      if (_open) flushTx();
      esp_tls_server_session_delete(_tls);  // zwalnia TLS, nie zamyka gniazda
      _tls = nullptr;
    }
    _open = false;
  }

private:
  void fill() {
    _rxPos = _rxLen = 0;
    int r = esp_tls_conn_read(_tls, _rx, sizeof(_rx));
    if (r > 0) { _rxLen = r; return; }
    if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) return;
    _open = false;  // blad albo zamkniecie przez klienta
  }
  bool flushTx() {
    if (!_tls) { _txLen = 0; return false; }
    size_t off = 0;
    uint32_t t0 = millis();
    while (off < _txLen) {
      int r = esp_tls_conn_write(_tls, _tx + off, _txLen - off);
      if (r > 0) { off += r; continue; }
      if (r == ESP_TLS_ERR_SSL_WANT_READ || r == ESP_TLS_ERR_SSL_WANT_WRITE) {
        if (millis() - t0 > 5000) { _open = false; _txLen = 0; return false; }
        if (_feed) _feed();
        delay(1);
        continue;
      }
      _open = false;
      _txLen = 0;
      return false;
    }
    _txLen = 0;
    return true;
  }

  NetworkClient &_sock;
  const String &_cert;
  const String &_key;
  void (*_feed)();
  esp_tls_t *_tls = nullptr;
  int _fd = -1;
  bool _open = false;
  uint8_t _rx[512];
  int _rxLen = 0, _rxPos = 0;
  uint8_t _tx[1024];
  size_t _txLen = 0;
};
