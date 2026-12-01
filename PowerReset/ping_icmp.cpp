// PowerReset v2.26 - ICMP echo (ping) przez lwIP (esp_ping), dziala na interfejsie ETH (W5500).
// Jedna sesja naraz; wynik odbierany w loop() przez prIcmpPoll() (bez blokowania serwera WWW).
#include <Arduino.h>
#include "ping_watch.h"
#include "ping/ping_sock.h"
#include "lwip/ip_addr.h"
#include <time.h>

static esp_ping_handle_t s_ping = nullptr;
static volatile bool s_done = false;
static volatile uint8_t s_replies = 0;
static volatile uint32_t s_rttSum = 0;

static void onSuccess(esp_ping_handle_t hdl, void *) {
  uint32_t t = 0;
  esp_ping_get_profile(hdl, ESP_PING_PROF_TIMEGAP, &t, sizeof(t));
  s_replies = s_replies + 1;
  s_rttSum = s_rttSum + t;
}
static void onTimeout(esp_ping_handle_t, void *) {}
static void onEnd(esp_ping_handle_t, void *) { s_done = true; }

bool prIcmpStart(uint32_t ipBE, uint8_t count, uint16_t timeoutMs) {
  if (s_ping) return false;
  esp_ping_config_t cfg = ESP_PING_DEFAULT_CONFIG();
  cfg.count = count ? count : 1;
  cfg.interval_ms = 1000;
  cfg.timeout_ms = timeoutMs;
  cfg.data_size = 32;
  cfg.task_stack_size = 3072;
  IP_ADDR4(&cfg.target_addr, (ipBE >> 24) & 0xFF, (ipBE >> 16) & 0xFF, (ipBE >> 8) & 0xFF, ipBE & 0xFF);
  esp_ping_callbacks_t cbs = {};
  cbs.on_ping_success = onSuccess;
  cbs.on_ping_timeout = onTimeout;
  cbs.on_ping_end = onEnd;
  s_done = false;
  s_replies = 0;
  s_rttSum = 0;
  if (esp_ping_new_session(&cfg, &cbs, &s_ping) != ESP_OK) { s_ping = nullptr; return false; }
  if (esp_ping_start(s_ping) != ESP_OK) {
    esp_ping_delete_session(s_ping);
    s_ping = nullptr;
    return false;
  }
  return true;
}

int prIcmpPoll(uint8_t &replies, uint16_t &rttMs) {
  if (!s_ping) return -1;
  if (!s_done) return 0;
  replies = s_replies;
  rttMs = s_replies ? (uint16_t)(s_rttSum / s_replies) : 0;
  esp_ping_stop(s_ping);
  esp_ping_delete_session(s_ping);
  s_ping = nullptr;
  return 1;
}

void prPwRestartEsp() {
  delay(500);  // czas na zapis logu
  ESP.restart();
}

int prLocalMinOfDay() {
  time_t now = time(nullptr);
  struct tm t;
  localtime_r(&now, &t);
  return t.tm_hour * 60 + t.tm_min;
}
