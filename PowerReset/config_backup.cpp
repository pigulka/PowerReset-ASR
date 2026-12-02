// config_backup.cpp - v2.04. Opis w config_backup.h.
#include "config_backup.h"
#include <SPIFFS.h>
#include <Preferences.h>
#include "nvs.h"
#include "nvs_flash.h"
#include "auth_store.h"
#include "time_keeper.h"
#include "version.h"

#include "globals.h"  // wdtFeed()

void addLog(const String &eventMessage);

// Przestrzenie NVS z ustawieniami (bez "auth", "tls", "prtime", "stats", "backupnum").
static const char *BACKUP_NS[] = { "net", "ntp", "info", "linkdesc", "inputLabels", "inputdesc",
                                   "inputMon", "inputMonitor", "settings", "timings", "autooff",
                                   "relay_mode", "system", "chtimes", "modbus", "mdch", "ping", "syslog" };  // v2.17: chtimes, v2.23: modbus, v2.24: mdch, v2.26: ping
// Klucze pomijane (liczniki, nie ustawienia)
static bool skipKey(const char *ns, const char *key) {
  return (!strcmp(ns, "system") && (!strcmp(key, "restarts") || !strcmp(key, "lastRestartEpoch")));
}

static String esc(const String &s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '\\') o += "\\\\";
    else if (c == '\n') o += "\\n";
    else if (c == '\r') o += "\\r";
    else if (c == '|') o += "\\p";
    else o += c;
  }
  return o;
}

static String unesc(const String &s) {
  String o;
  for (size_t i = 0; i < s.length(); i++) {
    char c = s[i];
    if (c == '\\' && i + 1 < s.length()) {
      char n = s[++i];
      o += (n == 'n') ? '\n' : (n == 'r') ? '\r' : (n == 'p') ? '|' : n;
    } else {
      o += c;
    }
  }
  return o;
}

static const char *typeName(nvs_type_t t) {
  switch (t) {
    case NVS_TYPE_U8: return "u8";
    case NVS_TYPE_I8: return "i8";
    case NVS_TYPE_U16: return "u16";
    case NVS_TYPE_I16: return "i16";
    case NVS_TYPE_U32: return "u32";
    case NVS_TYPE_I32: return "i32";
    case NVS_TYPE_U64: return "u64";
    case NVS_TYPE_I64: return "i64";
    case NVS_TYPE_STR: return "str";
    default: return nullptr;  // BLOB i inne - pomijane
  }
}

static bool readValue(nvs_handle_t h, const char *key, nvs_type_t t, String &out) {
  esp_err_t e = ESP_FAIL;
  switch (t) {
    case NVS_TYPE_U8: { uint8_t v; e = nvs_get_u8(h, key, &v); out = String(v); break; }
    case NVS_TYPE_I8: { int8_t v; e = nvs_get_i8(h, key, &v); out = String(v); break; }
    case NVS_TYPE_U16: { uint16_t v; e = nvs_get_u16(h, key, &v); out = String(v); break; }
    case NVS_TYPE_I16: { int16_t v; e = nvs_get_i16(h, key, &v); out = String(v); break; }
    case NVS_TYPE_U32: { uint32_t v; e = nvs_get_u32(h, key, &v); out = String(v); break; }
    case NVS_TYPE_I32: { int32_t v; e = nvs_get_i32(h, key, &v); out = String(v); break; }
    case NVS_TYPE_U64: { uint64_t v; e = nvs_get_u64(h, key, &v); char b[24]; snprintf(b, sizeof(b), "%llu", (unsigned long long)v); out = b; break; }
    case NVS_TYPE_I64: { int64_t v; e = nvs_get_i64(h, key, &v); char b[24]; snprintf(b, sizeof(b), "%lld", (long long)v); out = b; break; }
    case NVS_TYPE_STR: {
      size_t len = 0;
      e = nvs_get_str(h, key, nullptr, &len);
      if (e == ESP_OK && len > 0 && len < 1024) {
        std::unique_ptr<char[]> buf(new (std::nothrow) char[len]);
        if (!buf) return false;
        e = nvs_get_str(h, key, buf.get(), &len);
        out = String(buf.get());
      } else if (e == ESP_OK) {
        e = ESP_FAIL;
      }
      break;
    }
    default: return false;
  }
  return e == ESP_OK;
}

bool prConfigBackup(const String &reason) {
  String tmp = String(PR_CONFIG_BACKUP_PATH) + ".new";
  File f = SPIFFS.open(tmp, FILE_WRITE);
  if (!f) return false;
  f.println("# PowerReset - kopia ustawien (bez hasla). Format: przestrzen|klucz|typ|wartosc");
  f.println("# data: " + prNowStr() + "  wersja: " + String(PR_FW_VERSION) + "  powod: " + reason);
  int n = 0;
  for (const char *ns : BACKUP_NS) {
    nvs_iterator_t it = nullptr;
    esp_err_t r = nvs_entry_find("nvs", ns, NVS_TYPE_ANY, &it);
    nvs_handle_t h;
    bool open = (r == ESP_OK) && nvs_open(ns, NVS_READONLY, &h) == ESP_OK;
    while (r == ESP_OK) {
      nvs_entry_info_t info;
      nvs_entry_info(it, &info);
      const char *tn = typeName(info.type);
      String val;
      if (open && tn && !skipKey(ns, info.key) && readValue(h, info.key, info.type, val)) {
        f.print(ns); f.print('|'); f.print(info.key); f.print('|'); f.print(tn); f.print('|');
        f.println(esc(val));
        n++;
      }
      r = nvs_entry_next(&it);
      wdtFeed();
    }
    nvs_release_iterator(it);
    if (open) nvs_close(h);
  }
  f.close();
  SPIFFS.remove(PR_CONFIG_BACKUP_PATH);
  bool ok = SPIFFS.rename(tmp, PR_CONFIG_BACKUP_PATH);
  addLog(String(ok ? "[INFO]" : "[ERROR]") + " Kopia ustawien " + PR_CONFIG_BACKUP_PATH + ": " +
         String(n) + " wpisow (" + reason + ")");
  return ok;
}

bool prConfigBackupInfo(String &when, size_t &bytes) {
  if (!SPIFFS.exists(PR_CONFIG_BACKUP_PATH)) return false;
  File f = SPIFFS.open(PR_CONFIG_BACKUP_PATH, FILE_READ);
  if (!f) return false;
  bytes = f.size();
  f.readStringUntil('\n');
  String l2 = f.readStringUntil('\n');
  f.close();
  int a = l2.indexOf("data: ");
  when = (a >= 0) ? l2.substring(a + 6) : String("?");
  when.trim();
  return true;
}

static bool nsAllowed(const String &ns) {
  for (const char *n : BACKUP_NS)
    if (ns == n) return true;
  return false;
}

int prConfigRestore(String &err) {
  File f = SPIFFS.open(PR_CONFIG_BACKUP_PATH, FILE_READ);
  if (!f) { err = "Brak pliku kopii " PR_CONFIG_BACKUP_PATH; return -1; }
  int n = 0, bad = 0;
  while (f.available()) {
    String line = f.readStringUntil('\n');
    line.trim();
    if (!line.length() || line[0] == '#') continue;
    int p1 = line.indexOf('|'), p2 = line.indexOf('|', p1 + 1), p3 = line.indexOf('|', p2 + 1);
    if (p1 <= 0 || p2 <= p1 || p3 <= p2) { bad++; continue; }
    String ns = line.substring(0, p1), key = line.substring(p1 + 1, p2), t = line.substring(p2 + 1, p3);
    String val = unesc(line.substring(p3 + 1));
    if (!nsAllowed(ns) || key.length() == 0 || key.length() > 15) { bad++; continue; }  // nigdy "auth"/"tls"
    Preferences p;
    if (!p.begin(ns.c_str(), false)) { bad++; continue; }
    size_t w = 0;
    if (t == "str") w = p.putString(key.c_str(), val);
    else if (t == "u8") w = p.putUChar(key.c_str(), (uint8_t)val.toInt());
    else if (t == "i8") w = p.putChar(key.c_str(), (int8_t)val.toInt());
    else if (t == "u16") w = p.putUShort(key.c_str(), (uint16_t)val.toInt());
    else if (t == "i16") w = p.putShort(key.c_str(), (int16_t)val.toInt());
    else if (t == "u32") w = p.putUInt(key.c_str(), (uint32_t)strtoul(val.c_str(), nullptr, 10));
    else if (t == "i32") w = p.putInt(key.c_str(), (int32_t)strtol(val.c_str(), nullptr, 10));
    else if (t == "u64") w = p.putULong64(key.c_str(), strtoull(val.c_str(), nullptr, 10));
    else if (t == "i64") w = p.putLong64(key.c_str(), strtoll(val.c_str(), nullptr, 10));
    p.end();
    if (w) n++; else bad++;
    wdtFeed();
  }
  f.close();
  if (bad) err = String(bad) + " wpisow pominietych";
  addLog("[SYSTEM] Przywrocono ustawienia z " PR_CONFIG_BACKUP_PATH ": " + String(n) + " wpisow" +
         (bad ? ", pominieto " + String(bad) : String("")));
  return n;
}

// ---------------------------------------------------------------- reset fabryczny
static uint32_t s_pressStart = 0;
static uint32_t s_lastInfo = 0;

void prFactoryResetBegin() {
  pinMode(PR_FACTORY_PIN, INPUT_PULLUP);  // BOOT zwiera GPIO0 do GND
  Serial.println("[RESET] " PR_FACTORY_INFO);
}

static void doFactoryReset() {
  Serial.println(F("[RESET] RESET FABRYCZNY - zapis kopii ustawien..."));
  prConfigBackup("przed resetem fabrycznym (BOOT 10 s)");
  Preferences p;
  if (p.begin("net", false)) {
    p.putString("ip_str", PR_FACTORY_IP);
    p.end();
  }
  bool authOk = prAuthSet(PR_FACTORY_USER, PR_FACTORY_PASS);
  addLog("[SYSTEM] RESET FABRYCZNY (przycisk BOOT 10 s): IP -> " PR_FACTORY_IP ", login " PR_FACTORY_USER
         " / haslo " PR_FACTORY_PASS + String(authOk ? "" : " (BLAD zapisu hasla)") +
         ". Poprzednie ustawienia: " PR_CONFIG_BACKUP_PATH);
  Serial.println(F("[RESET] Gotowe - restart. Panel: https://" PR_FACTORY_IP "/  (admin / 1234)"));
  delay(500);
  ESP.restart();
}

static bool s_armed = false;  // przycisk liczony dopiero po zobaczeniu stanu HIGH

void prFactoryResetLoop() {
  bool pressed = digitalRead(PR_FACTORY_PIN) == LOW;
  // Zabezpieczenie: GPIO0 trzymany na LOW od startu (np. przejsciowka USB z obwodem
  // auto-reset przy otwartym monitorze portu) nie moze wywolac resetu fabrycznego.
  // Liczymy dopiero, gdy po starcie przycisk byl choc raz puszczony (HIGH).
  if (!s_armed) {
    if (!pressed) s_armed = true;
    else {
      static bool warned = false;
      if (!warned) { warned = true; Serial.println(F("[RESET] GPIO0 (BOOT) w stanie LOW od startu - reset fabryczny nieaktywny, dopoki nie zostanie puszczony")); }
    }
    return;
  }
  if (!pressed) {
    if (s_pressStart) Serial.println(F("[RESET] Przycisk BOOT puszczony - reset anulowany"));
    s_pressStart = 0;
    return;
  }
  uint32_t now = millis();
  if (!s_pressStart) {
    s_pressStart = now ? now : 1;
    s_lastInfo = now;
    Serial.println(F("[RESET] Przycisk BOOT wcisniety - trzymaj 10 s, aby wykonac reset fabryczny"));
    return;
  }
  if (now - s_lastInfo >= 1000) {
    s_lastInfo = now;
    Serial.printf("[RESET] BOOT: %lu / 10 s\n", (unsigned long)((now - s_pressStart) / 1000));
  }
  if (now - s_pressStart >= PR_FACTORY_HOLD_MS) doFactoryReset();
}

// ---------------------------------------------------------------- adresy IP
bool prParseIPv4(const String &sIn, IPAddress &out) {
  String s = sIn;
  s.trim();
  int oct[4], n = 0, val = -1, digits = 0;
  for (size_t i = 0; i <= s.length(); i++) {
    char c = i < s.length() ? s[i] : '.';
    if (c >= '0' && c <= '9') {
      if (digits == 3) return false;
      val = (val < 0 ? 0 : val) * 10 + (c - '0');
      digits++;
    } else if (c == '.') {
      if (digits == 0 || val > 255 || n == 4) return false;
      oct[n++] = val;
      val = -1;
      digits = 0;
    } else {
      return false;
    }
  }
  if (n != 4) return false;
  out = IPAddress(oct[0], oct[1], oct[2], oct[3]);
  return true;
}

static uint32_t u32(const IPAddress &a) {
  return ((uint32_t)a[0] << 24) | ((uint32_t)a[1] << 16) | ((uint32_t)a[2] << 8) | a[3];
}

String prValidateNet(const String &ipS, const String &maskS, const String &gwS, const String &dnsS) {
  IPAddress ip, mask, gw, dns;
  if (!prParseIPv4(ipS, ip)) return "Nieprawidłowy adres IP (np. 10.227.17.117).";
  if (!prParseIPv4(maskS, mask)) return "Nieprawidłowa maska (np. 255.255.255.0).";
  if (!prParseIPv4(gwS, gw)) return "Nieprawidłowa brama (np. 10.227.17.1).";
  if (!prParseIPv4(dnsS, dns)) return "Nieprawidłowy DNS (np. 10.227.17.1 albo 0.0.0.0).";
  uint32_t i = u32(ip), m = u32(mask), g = u32(gw);
  if (m == 0 || (((~m) + 1) & (~m)) != 0) return "Maska musi być ciągła (np. 255.255.255.0).";
  if ((~m) < 3) return "Maska za mała – sieć musi mieć co najmniej 2 adresy dla urządzeń.";
  uint8_t a = ip[0];
  if (a == 0 || a == 127 || a >= 224) return "Tego adresu IP nie można użyć (0.x, 127.x, 224+).";
  if ((i & ~m) == 0) return "Adres IP jest adresem sieci – wybierz inny.";
  if ((i & ~m) == ~m) return "Adres IP jest adresem rozgłoszeniowym – wybierz inny.";
  if (g != 0) {
    if ((g & m) != (i & m)) return "Brama musi być w tej samej podsieci co adres IP (albo 0.0.0.0).";
    if (g == i) return "Brama nie może mieć tego samego adresu co urządzenie.";
  }
  return "";
}
