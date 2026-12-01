#include "globals.h"
#include "md20002.h"
#include "functions.h"
#include "htmlpages.h"
#include <Preferences.h>
#include "text_safe.h"
#include "time_keeper.h"
#include "channel_times.h"

// Wspolne generatory strony sa z PowerReset.ino.
void sendCommonHtmlHeader(HttpConn &client, const String &title);
void sendCommonHtmlFooter(HttpConn &client);

static bool g_mdEnabled = false;
static bool g_mdSwap = false;      // v2.23: zamiana RX/TX bez przelutowywania
static bool g_mdAlt = false;       // v2.33: IO15 zamiast IO33 (TFT pin 4)
static bool g_mdDe = false;        // v2.31: DE/RE sterowane z GPIO (false = automatyczny kierunek HW-519)
static bool g_mdStarted = false;
static uint32_t g_mdOk = 0;
static uint32_t g_mdErr = 0;
static uint32_t g_mdTimeout = 0;
static uint32_t g_mdCrcBad = 0;   // v2.32: ramki z poprawnym naglowkiem (adres+funkcja), ale zlym CRC
static uint32_t g_mdJunk = 0;     // v2.32: odebrane bajty bez zadnej ramki odpowiedzi (smieci na linii)
static unsigned long g_mdLastFrameMs = 0;
static unsigned long g_mdLastOkMs = 0;
static uint16_t g_mdLastRtt = 0;
// v2.30: predkosc i adres ustawialne (NVS), wykrywanie echa HW-519, podglad ostatnich ramek, skaner
static uint32_t g_mdBaud = PR_MODBUS_BAUD;
static uint8_t g_mdSlave = PR_MODBUS_SLAVE;
// v2.51: profil modulu (domyslnie MD20002: 16 kanalow, numeracja od 1, styki NC)
static uint8_t g_mdProfile = MD_PROF_MD20002;
static uint8_t g_mdCount = PR_MD_CH;
static uint8_t g_mdBase = 1;
static bool g_mdInvert = false;
static inline int mdN() { return g_mdCount; }
static uint16_t mdCountMask() { return g_mdCount >= 16 ? (uint16_t)0xFFFF : (uint16_t)((1u << g_mdCount) - 1u); }
static uint16_t mdInvMask() { return g_mdInvert ? mdCountMask() : (uint16_t)0; }
static void mdNormModule(uint8_t &prof, int &count, uint8_t &base, bool &inv) {
  if (prof != MD_PROF_STANDARD) { prof = MD_PROF_MD20002; count = PR_MD_CH; base = 1; inv = false; return; }
  count = constrain(count, 1, PR_MD_CH);
  base = base ? 1 : 0;
}
static int8_t g_mdEcho = -1;               // -1 = jeszcze nie sprawdzono, 0 = brak echa, 1 = konwerter odsyla wlasne ramki
static uint8_t g_dbgTx[24];
static uint8_t g_dbgRx[64];
static uint8_t g_dbgTxN = 0, g_dbgRxN = 0;
static String g_scanResult;
static String g_scanWhen;

static void mdLoadChannels();           // v2.24 - ponizej
static void mdStatsLoad();              // v2.46 - ponizej
static void mdReleaseAllBeforeDisable(const String &who);
static void mdMarkDirty();

static uint16_t mdCrc16(const uint8_t *data, size_t len) {
  uint16_t crc = 0xFFFF;
  for (size_t i = 0; i < len; ++i) {
    crc ^= data[i];
    for (uint8_t b = 0; b < 8; ++b) crc = (crc & 1) ? (crc >> 1) ^ 0xA001 : (crc >> 1);
  }
  return crc;
}

// v2.33: gdy g_mdAlt, to co byloby na IO33 idzie na IO15 (IO32 bez zmian); swap dziala jak dotad.
static int mdPin33() { return g_mdAlt ? PR_MODBUS_ALT_PIN : PR_MODBUS_TX_PIN; }
static int mdRxPin() { return g_mdSwap ? mdPin33() : PR_MODBUS_RX_PIN; }
static int mdTxPin() { return g_mdSwap ? PR_MODBUS_RX_PIN : mdPin33(); }

// v2.31: wysylka ramki. Przy sterowaniu DE/RE: nadajnik wlaczony tylko na czas ramki (odbiornik RE tez jest wtedy
// wylaczony, wiec echo nie powstaje), potem natychmiast powrot do odbioru.
static void mdSend(const uint8_t *tx, size_t len) {
  if (g_mdDe) {
    digitalWrite(PR_MODBUS_DE_PIN, HIGH);
    delayMicroseconds(100);
    Serial2.write(tx, len);
    Serial2.flush();                 // czeka az ostatni bit opusci UART
    delayMicroseconds(150);
    digitalWrite(PR_MODBUS_DE_PIN, LOW);
  } else {
    Serial2.write(tx, len);
    Serial2.flush();
  }
}

static void mdStart() {
  if (g_mdStarted) return;
  if (g_mdDe) { pinMode(PR_MODBUS_DE_PIN, OUTPUT); digitalWrite(PR_MODBUS_DE_PIN, LOW); }   // start w odbiorze
  Serial2.begin(g_mdBaud, SERIAL_8N1, mdRxPin(), mdTxPin());
  while (Serial2.available()) Serial2.read();
  g_mdStarted = true;
  g_mdEcho = -1;   // po kazdym starcie sprawdz od nowa, czy konwerter odsyla echo
  Serial.printf("[MODBUS] MD20002 ON (%s): slave=%u, %lu 8N1, RX=GPIO%d TX=GPIO%d DE/RE=GPIO%d\n",
                g_mdDe ? "DE/RE z ESP32" : "HW-519 AUTO", g_mdSlave, (unsigned long)g_mdBaud, mdRxPin(), mdTxPin(),
                g_mdDe ? PR_MODBUS_DE_PIN : -1);
}

static void mdStop() {
  if (!g_mdStarted) return;
  Serial2.end();
  pinMode(PR_MODBUS_RX_PIN, INPUT);
  pinMode(PR_MODBUS_TX_PIN, INPUT);
  pinMode(PR_MODBUS_ALT_PIN, INPUT);
  if (g_mdDe) digitalWrite(PR_MODBUS_DE_PIN, LOW);   // magistrala zwolniona (nadajnik wylaczony)
  g_mdStarted = false;
  Serial.println(F("[MODBUS] MD20002 OFF"));
}

static const uint32_t MD_BAUDS[] = {19200, 9600, 38400, 57600, 115200, 4800, 2400, 1200};
static bool mdValidBaud(uint32_t b) {
  for (size_t i = 0; i < sizeof(MD_BAUDS) / sizeof(MD_BAUDS[0]); i++) if (MD_BAUDS[i] == b) return true;
  return false;
}

uint32_t prModbusBaud() { return g_mdBaud; }
uint8_t prModbusSlave() { return g_mdSlave; }
uint8_t prModbusProfile() { return g_mdProfile; }
int prModbusChannelCount() { return g_mdCount; }
uint8_t prModbusBase() { return g_mdBase; }
bool prModbusInverted() { return g_mdInvert; }
const char *prModbusProfileName() { return g_mdProfile == MD_PROF_STANDARD ? "Standardowy moduł Modbus" : "MODIG MD20002"; }

bool prModbusEnabled() { return g_mdEnabled; }
bool prModbusSwapped() { return g_mdSwap; }
bool prModbusAltPin() { return g_mdAlt; }
bool prModbusDeMode() { return g_mdDe; }
uint32_t prModbusOkCount() { return g_mdOk; }
uint32_t prModbusErrorCount() { return g_mdErr; }
uint32_t prModbusTimeoutCount() { return g_mdTimeout; }
uint32_t prModbusCrcBadCount() { return g_mdCrcBad; }

static bool g_mdMaskSwap = false;     // v2.34: MD20002 zwraca w FC01 bajt wyjsc 9..16 przed bajtem 1..8 (wykrywane samo)

void prModbusBeginFromPrefs() {
  g_mdMaskSwap = false;   // kolejnosc bajtow odczytu wykrywana od nowa po starcie/zmianie ustawien
  Preferences p;
  p.begin("modbus", true);
  g_mdEnabled = p.getBool("enabled", false); // bezpieczny domyslny OFF
  g_mdSwap = p.getBool("swap", false);
  g_mdAlt = p.getBool("alt", false);
  g_mdDe = p.getBool("de", false);
  uint32_t bd = p.getULong("baud", PR_MODBUS_BAUD);
  uint8_t sl = p.getUChar("slave", PR_MODBUS_SLAVE);
  uint8_t prof = p.getUChar("prof", MD_PROF_MD20002);   // v2.51
  int nch = p.getUChar("nch", PR_MD_CH);
  uint8_t base = p.getUChar("base", 1);
  bool inv = p.getBool("inv", false);
  p.end();
  mdNormModule(prof, nch, base, inv);
  g_mdProfile = prof; g_mdCount = (uint8_t)nch; g_mdBase = base; g_mdInvert = inv;
  if (mdValidBaud(bd)) g_mdBaud = bd;
  if (sl >= 1 && sl <= 247) g_mdSlave = sl;
  mdLoadChannels();   // v2.24: opisy, czasy, kanaly krytyczne, "wylaczone na stale"
  mdStatsLoad();      // v2.46
  if (g_mdEnabled) { mdStart(); mdMarkDirty(); }   // pierwszy obieg loop(): odczyt i wymuszenie zadanego stanu
  else Serial.println(F("[MODBUS] MD20002: OFF (stary PowerReset bez zmian)"));
}

void prModbusSetSwapped(bool swapped) {
  Preferences p;
  p.begin("modbus", false);
  p.putBool("swap", swapped);
  p.end();
  if (swapped == g_mdSwap) return;
  bool wasStarted = g_mdStarted;
  mdStop();                 // stary uklad pinow zwalniamy
  g_mdSwap = swapped;
  if (wasStarted && g_mdEnabled) mdStart();
}

void prModbusSetAltPin(bool on) {
  Preferences p;
  p.begin("modbus", false);
  p.putBool("alt", on);
  p.end();
  if (on == g_mdAlt) return;
  bool wasStarted = g_mdStarted;
  mdStop();                 // stary pin zwalniamy (wejscie)
  g_mdAlt = on;
  if (wasStarted && g_mdEnabled) mdStart();
}

void prModbusSetDeMode(bool on) {
  Preferences p;
  p.begin("modbus", false);
  p.putBool("de", on);
  p.end();
  if (on == g_mdDe) return;
  bool wasStarted = g_mdStarted;
  mdStop();
  if (g_mdDe) pinMode(PR_MODBUS_DE_PIN, INPUT);   // wychodzimy z trybu DE/RE: pin zwolniony
  g_mdDe = on;
  if (wasStarted && g_mdEnabled) mdStart();
}

bool prModbusSetLine(uint32_t baud, uint8_t slave) {
  if (!mdValidBaud(baud) || slave < 1 || slave > 247) return false;
  Preferences p;
  p.begin("modbus", false);
  p.putULong("baud", baud);
  p.putUChar("slave", slave);
  p.end();
  if (baud == g_mdBaud && slave == g_mdSlave) return true;
  bool wasStarted = g_mdStarted;
  mdStop();
  g_mdBaud = baud;
  g_mdSlave = slave;
  if (wasStarted && g_mdEnabled) mdStart();
  return true;
}

// v2.51: typ modulu. Wywolujacy odpowiada za zasilenie kanalow PRZED zmiana (patrz handleModbusSettings_POST).
bool prModbusSetModule(uint8_t profile, int count, uint8_t base, bool invert) {
  if (profile > MD_PROF_STANDARD) return false;
  mdNormModule(profile, count, base, invert);
  Preferences p;
  p.begin("modbus", false);
  p.putUChar("prof", profile);
  p.putUChar("nch", (uint8_t)count);
  p.putUChar("base", base);
  p.putBool("inv", invert);
  p.end();
  g_mdProfile = profile; g_mdCount = (uint8_t)count; g_mdBase = base; g_mdInvert = invert;
  g_mdMaskSwap = false;
  return true;
}

void prModbusSetEnabled(bool enabled) {
  Preferences p;
  p.begin("modbus", false);
  p.putBool("enabled", enabled);
  p.end();
  g_mdEnabled = enabled;
  if (enabled) { mdStart(); mdMarkDirty(); } else mdStop();
}

static void mdWaitFrameGap() {
  // Przy 19200 dokumentacja wymaga min. 3.5 czasu znaku ~2.0 ms.
  unsigned long now = millis();
  if (g_mdLastFrameMs && now - g_mdLastFrameMs < 3) delay(3 - (now - g_mdLastFrameMs));
}

static String mdHex(const uint8_t *d, size_t n, size_t maxN = 24) {
  String o;
  for (size_t i = 0; i < n && i < maxN; i++) {
    char b[4];
    snprintf(b, sizeof(b), "%02X", d[i]);
    if (i) o += ' ';
    o += b;
  }
  if (n > maxN) o += " …";
  return o;
}

static void mdDbgStore(const uint8_t *tx, size_t txLen, const uint8_t *raw, size_t n) {
  g_dbgTxN = (uint8_t)(txLen < sizeof(g_dbgTx) ? txLen : sizeof(g_dbgTx));
  memcpy(g_dbgTx, tx, g_dbgTxN);
  g_dbgRxN = (uint8_t)(n < sizeof(g_dbgRx) ? n : sizeof(g_dbgRx));
  memcpy(g_dbgRx, raw, g_dbgRxN);
}

// Zbiera bajty z UART2. want > 0: koniec gdy jest tyle bajtow. gapBreak: po echu/czesci odpowiedzi cisza > 8 ms konczy ramke.
static size_t mdCollect(uint8_t *raw, size_t cap, size_t echoLen, size_t want, uint32_t timeoutMs, bool gapBreak, uint32_t gapMs = 8) {
  size_t n = 0;
  unsigned long t0 = millis(), last = t0;
  while (millis() - t0 < timeoutMs) {
    while (Serial2.available()) {
      uint8_t b = (uint8_t)Serial2.read();
      if (n < cap) raw[n++] = b;
      last = millis();
    }
    if (want && n >= want) break;
    if (gapBreak && n > echoLen && millis() - last > gapMs) break;
    delay(1);
    wdtFeed();
  }
  return n;
}

static void mdFillCrc(uint8_t *f, size_t len) {   // f[len-2], f[len-1] = CRC
  uint16_t c = mdCrc16(f, len - 2);
  f[len - 2] = (uint8_t)c;
  f[len - 1] = (uint8_t)(c >> 8);
}

// v2.30: HW-519 (MAX485 z odbiornikiem zawsze wlaczonym) odsyla do ESP32 kazda wyslana ramke (echo).
// Sprawdzamy to raz po starcie: zapytanie FC01 jest inne niz odpowiedz modulu (3. bajt 0x00 vs 0x02),
// wiec poczatek odebranych danych rowny zapytaniu = echo.
static void mdProbeEcho() {
  uint8_t tx[8] = { g_mdSlave, 0x01, 0x00, g_mdBase, 0x00, g_mdCount, 0, 0 };   // v2.51: poczatek i liczba wg profilu
  mdFillCrc(tx, sizeof(tx));
  mdWaitFrameGap();
  while (Serial2.available()) Serial2.read();
  mdSend(tx, sizeof(tx));
  uint8_t raw[64];
  size_t n = mdCollect(raw, sizeof(raw), 0, 15, 90, false);
  g_mdLastFrameMs = millis();
  mdDbgStore(tx, sizeof(tx), raw, n);
  size_t cmp = n < sizeof(tx) ? n : sizeof(tx);
  g_mdEcho = (n >= 3 && memcmp(raw, tx, cmp) == 0) ? 1 : 0;
  Serial.printf("[MODBUS] echo wlasnych ramek: %s (odebrano %u B)\n", g_mdEcho ? "TAK - pomijane" : "nie", (unsigned)n);
  if (g_mdEcho == 1) addLog("[INFO] MD20002: konwerter odsyla echo wlasnych ramek - echo jest pomijane");
}

static bool mdTransaction(const uint8_t *tx, size_t txLen, uint8_t *rx, size_t need, uint32_t timeoutMs = 350) {
  if (!g_mdEnabled) return false;
  mdStart();
  if (g_mdEcho < 0) mdProbeEcho();
  // v2.32: odpowiedz jest szukana w odebranych bajtach (smiecie przed ramka, np. 00 FF FF, sa pomijane),
  // a przy bledzie zapytanie jest powtarzane. Polecenie TOGGLE (FC05 = 0x5500) nie jest powtarzane,
  // bo drugi raz przelaczyloby przekaznik z powrotem.
  const bool toggle = (txLen >= 6 && tx[1] == 0x05 && tx[4] == 0x55);
  const int tries = toggle ? 1 : 3;
  unsigned long t0 = millis();
  bool sawHeader = false, sawAny = false;
  for (int attempt = 0; attempt < tries; attempt++) {
    mdWaitFrameGap();
    while (Serial2.available()) Serial2.read();

    // HW-519 w trybie automatycznym przelacza kierunek sam; w trybie DE/RE robi to mdSend() (GPIO4).
    mdSend(tx, txLen);

    size_t echoLen = (g_mdEcho == 1) ? txLen : 0;
    uint8_t raw[64];
    size_t n = mdCollect(raw, sizeof(raw), echoLen, echoLen + need + 8, timeoutMs, true, 20);
    g_mdLastFrameMs = millis();
    mdDbgStore(tx, txLen, raw, n);
    if (n > echoLen) sawAny = true;
    for (size_t k = echoLen; k + need <= n; k++) {
      if (raw[k] != g_mdSlave || raw[k + 1] != tx[1]) continue;
      sawHeader = true;
      uint16_t gotCrc = (uint16_t)raw[k + need - 2] | ((uint16_t)raw[k + need - 1] << 8);
      if (gotCrc != mdCrc16(raw + k, need - 2)) { g_mdCrcBad++; continue; }
      memcpy(rx, raw + k, need);
      g_mdOk++;
      g_mdLastOkMs = millis();
      g_mdLastRtt = (uint16_t)(g_mdLastOkMs - t0);
      return true;
    }
    if (!sawHeader && n > echoLen) g_mdJunk++;
  }
  if (!sawAny) g_mdTimeout++;
  g_mdErr++;
  return false;
}

static bool mdWrite05(uint16_t outputNumber, uint16_t value) {
  uint8_t tx[8] = {
    g_mdSlave, 0x05,
    (uint8_t)(outputNumber >> 8), (uint8_t)outputNumber,
    (uint8_t)(value >> 8), (uint8_t)value,
    0, 0
  };
  uint16_t crc = mdCrc16(tx, 6);
  tx[6] = (uint8_t)crc;
  tx[7] = (uint8_t)(crc >> 8);
  uint8_t rx[8] = {0};
  if (!mdTransaction(tx, sizeof(tx), rx, sizeof(rx))) return false;
  if (memcmp(tx, rx, sizeof(tx)) != 0) { g_mdErr++; return false; }
  return true;
}

bool prMd20002WriteRelay(uint8_t channel, uint16_t commandValue) {
  if (channel < 1 || channel > g_mdCount) return false;
  if (commandValue != 0x0000 && commandValue != 0xFF00 && commandValue != 0x5500) return false;
  // Wartosc logiczna: 0xFF00 = ODETNIJ zasilanie, 0x0000 = ZASIL. Przy styku NO (g_mdInvert) cewka ma stan przeciwny.
  // MD20002 fabrycznie IO Offset=1, wiec kanaly sa adresowane 1..16 (g_mdBase = 1); inne moduly: 0 lub 1.
  if (g_mdInvert && commandValue != 0x5500) commandValue = (commandValue == 0xFF00) ? 0x0000 : 0xFF00;
  return mdWrite05((uint16_t)(g_mdBase + channel - 1), commandValue);
}

bool prMd20002WriteAll(uint16_t commandValue) {
  if (g_mdProfile != MD_PROF_MD20002) return false;   // adres 0x00FF = wszystkie wyjscia: tylko MD20002
  if (commandValue != 0x0000 && commandValue != 0xFF00 && commandValue != 0x5500) return false;
  return mdWrite05(0x00FF, commandValue); // specjalny adres wszystkich wyjsc wg instrukcji MODIG
}

bool prMd20002ReadAll(uint16_t &mask) {
  mask = 0;
  if (!g_mdEnabled) return false;
  // FC01, start = g_mdBase, count = g_mdCount (MD20002: 1 i 16). Odpowiedz: slave,01,N,dane...,crcLo,crcHi
  const uint8_t nb = (uint8_t)((g_mdCount + 7) / 8);
  uint8_t tx[8] = { g_mdSlave, 0x01, 0x00, g_mdBase, 0x00, g_mdCount, 0, 0 };
  uint16_t crc = mdCrc16(tx, 6);
  tx[6] = (uint8_t)crc;
  tx[7] = (uint8_t)(crc >> 8);
  uint8_t rx[7] = {0};
  const size_t need = (size_t)5 + nb;
  if (!mdTransaction(tx, sizeof(tx), rx, need)) return false;
  if (rx[0] != g_mdSlave || rx[1] != 0x01 || rx[2] != nb) { g_mdErr++; return false; }
  // Modbus pakuje bity LSB-first: pierwszy bajt = wyjscia 1..8, drugi = 9..16.
  mask = (uint16_t)rx[3] | (nb > 1 ? ((uint16_t)rx[4] << 8) : (uint16_t)0);
  mask = (uint16_t)((mask ^ mdInvMask()) & mdCountMask());   // wartosc logiczna: 1 = zasilanie ODCIETE
  return true;
}

bool prMd20002ReadSupply(uint16_t &centiVolt, int16_t &tempC) {
  centiVolt = 0; tempC = 0;
  if (!g_mdEnabled || g_mdProfile != MD_PROF_MD20002) return false;   // rejestry 0x3000 - tylko MD20002
  // FC04, Input Registers od x3000, 2 rejestry: napiecie [0,01 V], temperatura [C, ze znakiem]
  uint8_t tx[8] = { g_mdSlave, 0x04, 0x30, 0x00, 0x00, 0x02, 0, 0 };
  uint16_t crc = mdCrc16(tx, 6);
  tx[6] = (uint8_t)crc;
  tx[7] = (uint8_t)(crc >> 8);
  uint8_t rx[9] = {0};
  if (!mdTransaction(tx, sizeof(tx), rx, sizeof(rx))) return false;
  if (rx[0] != g_mdSlave || rx[1] != 0x04 || rx[2] != 0x04) { g_mdErr++; return false; }
  centiVolt = ((uint16_t)rx[3] << 8) | rx[4];
  tempC = (int16_t)(((uint16_t)rx[5] << 8) | rx[6]);
  return true;
}

bool prMd20002WriteMask(uint16_t coilMask) {
  if (!g_mdEnabled) return false;
  if (g_mdProfile != MD_PROF_MD20002) {
    // v2.51: standardowy modul - pojedyncze FC05 (kazdy kanal osobno; wiele tanich modulow nie ma FC0F)
    bool ok = true;
    for (int i = 0; i < g_mdCount; i++)
      if (!prMd20002WriteRelay((uint8_t)(i + 1), ((coilMask >> i) & 1u) ? 0xFF00 : 0x0000)) ok = false;
    return ok;
  }
  // FC0F, od wyjscia 1, 16 wyjsc, 2 bajty danych (LSB = wyjscie 1). Odpowiedz: slave,0F,00,01,00,10,crc
  uint8_t tx[11] = { g_mdSlave, 0x0F, 0x00, 0x01, 0x00, 0x10, 0x02,
                     (uint8_t)(coilMask & 0xFF), (uint8_t)(coilMask >> 8), 0, 0 };
  uint16_t crc = mdCrc16(tx, 9);
  tx[9] = (uint8_t)crc;
  tx[10] = (uint8_t)(crc >> 8);
  uint8_t rx[8] = {0};
  if (!mdTransaction(tx, sizeof(tx), rx, sizeof(rx))) return false;
  if (memcmp(tx, rx, 6) != 0) { g_mdErr++; return false; }
  return true;
}

bool prMd20002ReadVersion(uint16_t &ver) {
  ver = 0;
  if (!g_mdEnabled || g_mdProfile != MD_PROF_MD20002) return false;   // rejestr 0x4014 - tylko MD20002
  // FC03, Holding Register x4014 (wersja firmware modulu, 10 = 1.0)
  uint8_t tx[8] = { g_mdSlave, 0x03, 0x40, 0x14, 0x00, 0x01, 0, 0 };
  uint16_t crc = mdCrc16(tx, 6);
  tx[6] = (uint8_t)crc;
  tx[7] = (uint8_t)(crc >> 8);
  uint8_t rx[7] = {0};
  if (!mdTransaction(tx, sizeof(tx), rx, sizeof(rx))) return false;
  if (rx[0] != g_mdSlave || rx[1] != 0x03 || rx[2] != 0x02) { g_mdErr++; return false; }
  ver = ((uint16_t)rx[3] << 8) | rx[4];
  return true;
}

// =====================================================================================
// v2.24: kanaly MD20002 - tryby, powroty czasowe, stan modulu
// =====================================================================================

struct MdCh {
  String name;
  String desc;
  uint16_t resetSec = PR_MD_RESET_DEF;
  uint16_t maxOffMin = PR_MD_OFF_DEF;
  bool critical = false;
  bool used = true;
  uint8_t mode = MD_POWERED;
  unsigned long until = 0;     // millis() konca resetu / wylaczenia czasowego
  uint32_t resets = 0;         // od startu ESP32
  String last;                 // ostatnia akcja: co, kto, kiedy
};
static MdCh g_md[PR_MD_CH];

// stan modulu
static uint8_t g_link = 0;            // 0 = nieznany, 1 = ONLINE, 2 = OFFLINE
static String g_linkSince;            // od kiedy (czas lokalny)
static uint8_t g_failStreak = 0;
static bool g_maskValid = false;
static uint16_t g_actualMask = 0;     // cewki odczytane z modulu (1 = cewka ON = BEZ zasilania)
static uint16_t g_cV = 0;
static int16_t g_tC = 0;
static bool g_supplyValid = false;
static uint16_t g_fw = 0;
static unsigned long g_lastPollMs = 0, g_lastSupplyMs = 0;
static bool g_dirty = false;
static uint32_t g_fixCount = 0;       // ile razy poprawiono niezgodny stan

// =====================================================================================
// v2.46: statystyki Modbus (zakladka "Modbus" w "Stan systemu"); NVS "mdstat", poza kopia ustawien
// =====================================================================================
struct MdSt {
  uint32_t man = 0;        // resety reczne (panel)
  uint32_t aut = 0;        // resety automatyczne (nadzor ping, automat)
  uint32_t offs = 0;       // wylaczenia czasowe
  uint32_t offSec = 0;     // laczny czas bez zasilania (reset + wylaczenia)
  uint32_t lastEpoch = 0;  // ostatni reset (0 = brak / czas nieznany)
  uint8_t kind = 0;        // 0 brak, 1 reczny, 2 automatyczny
};
static MdSt g_st[PR_MD_CH];
static uint32_t g_stUp = 0, g_stDown = 0, g_stDrops = 0;   // czas online / bez odpowiedzi [s], liczba zanikow lacznosci
static bool g_stDirty = false, g_stUrgent = false;
static unsigned long g_stSavedMs = 0, g_stTickMs = 0;

static void mdStatsSave() {
  Preferences p;
  p.begin("mdstat", false);
  for (int i = 0; i < PR_MD_CH; i++) {
    const MdSt &s = g_st[i];
    char buf[80];
    snprintf(buf, sizeof(buf), "%lu,%lu,%lu,%lu,%lu,%u", (unsigned long)s.man, (unsigned long)s.aut, (unsigned long)s.offs,
             (unsigned long)s.offSec, (unsigned long)s.lastEpoch, (unsigned)s.kind);
    p.putString((String("c") + String(i)).c_str(), String(buf));
  }
  char mb[64];
  snprintf(mb, sizeof(mb), "%lu,%lu,%lu", (unsigned long)g_stUp, (unsigned long)g_stDown, (unsigned long)g_stDrops);
  p.putString("mod", String(mb));
  p.end();
  g_stDirty = g_stUrgent = false;
  g_stSavedMs = millis();
}

static void mdStatsLoad() {
  Preferences p;
  p.begin("mdstat", true);
  for (int i = 0; i < PR_MD_CH; i++) {
    String v = p.getString((String("c") + String(i)).c_str(), "");
    long long q[6] = {0, 0, 0, 0, 0, 0};
    g_st[i] = MdSt();
    if (v.length() && prScanSeq(v.c_str(), ",,,,,", q, 6) == 6 && q[0] >= 0 && q[1] >= 0 && q[2] >= 0 && q[3] >= 0 && q[4] >= 0 && q[5] >= 0) {   // v2.51: bez sscanf
      g_st[i].man = (uint32_t)q[0]; g_st[i].aut = (uint32_t)q[1]; g_st[i].offs = (uint32_t)q[2]; g_st[i].offSec = (uint32_t)q[3]; g_st[i].lastEpoch = (uint32_t)q[4];
      g_st[i].kind = (q[5] <= 2) ? (uint8_t)q[5] : 0;
    }
  }
  long long mq[3] = {0, 0, 0};
  String mv = p.getString("mod", "");
  g_stUp = g_stDown = g_stDrops = 0;
  if (mv.length() && prScanSeq(mv.c_str(), ",,", mq, 3) == 3 && mq[0] >= 0 && mq[1] >= 0 && mq[2] >= 0) { g_stUp = (uint32_t)mq[0]; g_stDown = (uint32_t)mq[1]; g_stDrops = (uint32_t)mq[2]; }
  p.end();
}

void prMdStatsReset() {
  for (int i = 0; i < PR_MD_CH; i++) g_st[i] = MdSt();
  g_stUp = g_stDown = g_stDrops = 0;
  g_fixCount = 0;
  mdStatsSave();
}

// kind: 1 = reset reczny, 2 = reset automatyczny, 3 = wylaczenie czasowe
static void mdStatNote(int i, int kind) {
  MdSt &s = g_st[i];
  if (kind == 3) { s.offs++; }
  else {
    if (kind == 1) s.man++; else s.aut++;
    s.kind = (uint8_t)kind;
    s.lastEpoch = prTimeIsValid() ? (uint32_t)time(nullptr) : 0;
  }
  g_stDirty = g_stUrgent = true;
}

// 1 Hz: czas bez zasilania kanalow i czas online/offline modulu; zapis NVS: zdarzenia po >= 30 s, liczniki co 15 min
static void mdStatsTick(unsigned long now) {
  if (!g_stTickMs) g_stTickMs = now;
  unsigned long dt = (now - g_stTickMs) / 1000UL;
  if (dt) {
    g_stTickMs += dt * 1000UL;
    for (int i = 0; i < PR_MD_CH; i++) if (g_md[i].mode != MD_POWERED) { g_st[i].offSec += (uint32_t)dt; g_stDirty = true; }
    if (g_link == 1) { g_stUp += (uint32_t)dt; g_stDirty = true; }
    else if (g_link == 2) { g_stDown += (uint32_t)dt; g_stDirty = true; }
  }
  if ((g_stUrgent && now - g_stSavedMs > 30000UL) || (g_stDirty && now - g_stSavedMs > 900000UL)) mdStatsSave();
}
static uint16_t mdSwap16(uint16_t v) { return (uint16_t)((v << 8) | (v >> 8)); }

// v2.34: korekta pojedynczymi zapisami FC05 (kazdy kanal osobno, wartosc bezwzgledna) - nie zalezy od
// kolejnosci bitow w FC01/FC0F; zapis tego samego stanu niczego nie przelacza.
static bool mdFixChannels(uint16_t have, uint16_t want) {
  bool ok = true;
  for (int i = 0; i < mdN(); i++) {
    if (((have ^ want) >> i) & 1u) {
      if (!prMd20002WriteRelay((uint8_t)(i + 1), ((want >> i) & 1u) ? 0xFF00 : 0x0000)) ok = false;
    }
  }
  return ok;
}

static void mdMarkDirty() { g_dirty = true; }

static String mdDur(uint32_t s) {     // "30 s", "15 min", "2 h", "1 h 30 min"
  if (s >= 3600) {
    uint32_t h = s / 3600, m = (s % 3600) / 60;
    return String(h) + " h" + (m ? " " + String(m) + " min" : String(""));
  }
  return prFmtSec(s);
}

static String chKey(char p, int i) { return String(p) + String(i); }

static String mdChLabel(int i) {      // "CH3 (Serwer)" do logow i potwierdzen
  String s = "CH" + String(i + 1);
  if (g_md[i].name.length()) s += " (" + g_md[i].name + ")";
  return s;
}

static uint16_t mdWantMask() {        // zadany stan cewek
  uint16_t m = 0;
  for (int i = 0; i < mdN(); i++) if (g_md[i].mode != MD_POWERED) m |= (1u << i);
  return m;
}

static void mdSavePerm() {
  uint16_t perm = 0;
  for (int i = 0; i < mdN(); i++) if (g_md[i].mode == MD_PERM_OFF) perm |= (1u << i);
  Preferences p;
  p.begin("mdch", false);
  p.putUShort("perm", perm);
  p.end();
}

static void mdLoadChannels() {
  Preferences p;
  p.begin("mdch", true);
  uint16_t crit = p.getUShort("crit", 0);
  uint16_t used = p.getUShort("used", 0xFFFF);
  uint16_t perm = p.getUShort("perm", 0);
  for (int i = 0; i < PR_MD_CH; i++) {
    MdCh &c = g_md[i];
    c.name = prCleanText(p.getString(chKey('n', i).c_str(), ""), PR_MD_NAME_BYTES);
    c.desc = prCleanText(p.getString(chKey('d', i).c_str(), ""), PR_MD_DESC_BYTES);
    c.resetSec = constrain(p.getUShort(chKey('r', i).c_str(), PR_MD_RESET_DEF), PR_MD_RESET_MIN, PR_MD_RESET_MAX);
    c.maxOffMin = constrain(p.getUShort(chKey('m', i).c_str(), PR_MD_OFF_DEF), PR_MD_OFF_MIN, PR_MD_OFF_MAX);
    c.critical = crit & (1u << i);
    c.used = used & (1u << i);
    // po starcie ESP32: wszystko ZASILONE, poza swiadomie wylaczonymi na stale (nie dotyczy krytycznych)
    c.mode = ((perm & (1u << i)) && !c.critical) ? MD_PERM_OFF : MD_POWERED;
    c.until = 0;
  }
  p.end();
}

static void mdSaveChannel(int i) {
  Preferences p;
  p.begin("mdch", false);
  p.putString(chKey('n', i).c_str(), g_md[i].name);
  p.putString(chKey('d', i).c_str(), g_md[i].desc);
  p.putUShort(chKey('r', i).c_str(), g_md[i].resetSec);
  p.putUShort(chKey('m', i).c_str(), g_md[i].maxOffMin);
  uint16_t crit = 0, used = 0;
  for (int k = 0; k < PR_MD_CH; k++) {
    if (g_md[k].critical) crit |= (1u << k);
    if (g_md[k].used) used |= (1u << k);
  }
  p.putUShort("crit", crit);
  p.putUShort("used", used);
  p.end();
}

// Przed wylaczeniem Modbus: zasil wszystkie kanaly (bez sterowania nic by ich nie przywrocilo).
static void mdReleaseAllBeforeDisable(const String &who) {
  bool any = false;
  for (int i = 0; i < mdN(); i++) {
    if (g_md[i].mode != MD_POWERED) any = true;
    g_md[i].mode = MD_POWERED;
    g_md[i].until = 0;
  }
  mdSavePerm();
  bool ok = g_mdEnabled ? prMd20002WriteMask(0x0000) : true;   // v2.51: przy wylaczonym Modbus nic nie bylo odciete
  if (any || !ok)
    addLog(String(ok ? "[INFO]" : "[WARN]") + " MD20002: przed wylaczeniem Modbus wszystkie kanaly ZASILONE" +
           (ok ? "" : " (modul nie potwierdzil)") + " - " + who);
}

static long mdRemainSec(int i) {
  const MdCh &c = g_md[i];
  if (c.mode != MD_RESET && c.mode != MD_TIMED_OFF) return 0;
  long ms = (long)(c.until - millis());
  return ms > 0 ? (ms + 999) / 1000 : 0;
}

void prModbusLoop() {
  if (!g_mdEnabled) return;
  unsigned long now = millis();
  mdStatsTick(now);   // v2.46

  // 1) powroty: koniec resetu / wylaczenia czasowego -> ZASILONE
  for (int i = 0; i < mdN(); i++) {
    MdCh &c = g_md[i];
    if ((c.mode == MD_RESET || c.mode == MD_TIMED_OFF) && (long)(now - c.until) >= 0) {
      addLog("[INFO] MD20002 " + mdChLabel(i) + ": " + (c.mode == MD_RESET ? "koniec resetu" : "koniec wylaczenia czasowego") +
             " - zasilanie przywrocone");
      c.last = String(c.mode == MD_RESET ? "Reset zakończony" : "Powrót po wyłączeniu czasowym") + " · " + prNowStr();
      c.mode = MD_POWERED;
      c.until = 0;
      // od razu zwolnij cewke tego kanalu (bez czekania na korekte - i bez falszywego ostrzezenia)
      if (prMd20002WriteRelay((uint8_t)(i + 1), 0x0000)) g_actualMask &= ~(1u << i);
      g_dirty = true;
    }
  }

  // 2) odczyt stanu: co 3 s gdy ONLINE, co 10 s gdy brak odpowiedzi; od razu po zmianie
  unsigned long interval = (g_link == 1) ? 3000UL : 10000UL;
  if (!g_dirty && now - g_lastPollMs < interval) return;
  g_lastPollMs = now;
  g_dirty = false;

  uint16_t mask = 0;
  if (prMd20002ReadAll(mask)) {
    g_failStreak = 0;
    if (g_link != 1) {
      g_link = 1;
      g_linkSince = prNowStr();
      addLog("[INFO] " + String(prModbusProfileName()) + " ONLINE (adres " + String(g_mdSlave) + ", " + String(g_mdBaud) + " 8N1)");
    }
    uint16_t want = mdWantMask();
    const bool canSwap = (g_mdCount == 16);   // v2.51: zamiana bajtow ma sens tylko przy 2 bajtach danych
    uint16_t have = (g_mdMaskSwap && canSwap) ? mdSwap16(mask) : mask;
    if (canSwap && !g_mdMaskSwap && have != want && mdSwap16(mask) == want) {
      // modul podaje stan wyjsc 9..16 w pierwszym bajcie - odczyt przestawiamy, zadnej "korekty" nie ma
      g_mdMaskSwap = true;
      have = want;
      addLog("[INFO] MD20002: odczyt FC01 ma odwrocona kolejnosc bajtow - uwzgledniono (wykryto samo)");
    }
    g_actualMask = have;
    g_maskValid = true;
    if (have != want) {
      // np. po restarcie ESP32 w trakcie resetu albo po zaniku zasilania MD20002
      if (mdFixChannels(have, want)) {
        g_fixCount++;
        addLog("[WARN] MD20002: stan przekaznikow niezgodny z zadanym (modul 0x" + String(have, HEX) +
               ", zadany 0x" + String(want, HEX) + ") - poprawiono");
        g_actualMask = want;
      } else {
        g_dirty = true;   // sprobuj w nastepnym obiegu
      }
    }
    if (g_mdProfile == MD_PROF_MD20002 && g_fw == 0) prMd20002ReadVersion(g_fw);
    if (g_mdProfile == MD_PROF_MD20002 && (!g_supplyValid || now - g_lastSupplyMs > 30000UL)) {
      g_supplyValid = prMd20002ReadSupply(g_cV, g_tC);
      g_lastSupplyMs = now;
    }
  } else {
    if (g_failStreak < 255) g_failStreak++;
    if (g_failStreak >= 3 && g_link != 2) {
      if (g_link == 1) { g_stDrops++; g_stDirty = g_stUrgent = true; }   // v2.46: zanik lacznosci
      g_link = 2;
      g_linkSince = prNowStr();
      g_maskValid = false;
      g_supplyValid = false;
      addLog("[ERROR] " + String(prModbusProfileName()) + " BRAK ODPOWIEDZI (3 proby) - sprawdz zasilanie modulu i przewody RS485");
    }
  }
}

// --- v2.26: interfejs dla nadzoru ping ---
uint8_t prMdChannelMode(int ch) { return (ch >= 1 && ch <= mdN()) ? g_md[ch - 1].mode : 255; }
String prMdChannelName(int ch) { return (ch >= 1 && ch <= mdN()) ? mdChLabel(ch - 1) : String("-"); }
bool prMdOnline() { return g_mdEnabled && g_link == 1; }
uint8_t prMdLinkState() { return g_link; }   // v2.50: 0 nieznany, 1 online, 2 brak odpowiedzi

bool prMdChannelAutoReset(int ch, const String &why) {
  if (!g_mdEnabled || ch < 1 || ch > mdN()) return false;
  MdCh &c = g_md[ch - 1];
  if (c.mode != MD_POWERED) return false;            // swiadomie wylaczony / juz w resecie - nie ruszamy
  c.mode = MD_RESET;
  c.until = millis() + (unsigned long)c.resetSec * 1000UL;
  if (!prMd20002WriteRelay((uint8_t)ch, 0xFF00)) {   // odciecie tylko po potwierdzeniu modulu
    c.mode = MD_POWERED;
    c.until = 0;
    addLog("[ERROR] MD20002 " + mdChLabel(ch - 1) + ": reset automatyczny (" + why + ") - modul nie potwierdzil");
    return false;
  }
  g_actualMask |= (1u << (ch - 1));
  c.resets++;
  mdStatNote(ch - 1, 2);   // v2.46
  c.last = "Reset automatyczny (" + why + ") · " + prNowStr();
  addLog("[WARN] MD20002 " + mdChLabel(ch - 1) + ": RESET automatyczny " + mdDur(c.resetSec) + " - " + why);
  return true;
}

// --- parametry formularza: dokladne dopasowanie nazwy (bez trafien w srodku innych nazw) ---
static String mdParam(const String &body, const String &name) {
  String key = name + "=";
  int p = 0;
  while (true) {
    p = body.indexOf(key, p);
    if (p < 0) return "";
    if (p == 0 || body[p - 1] == '&') break;
    p += key.length();
  }
  p += key.length();
  int e = body.indexOf('&', p);
  if (e < 0) e = body.length();
  return urlDecode(body.substring(p, e));
}

static void mdRedirect(HttpConn &client, const char *where = "/modbus") {
  client.println("HTTP/1.1 303 See Other");
  client.print("Location: ");
  client.println(where);
  client.println("Connection: close");
  client.println();
}


// =====================================================================================
// v2.30: skaner predkosci i adresow - wylacznie odczyt FC01 (nic nie przelacza)
// =====================================================================================
static bool mdFindReply(const uint8_t *raw, size_t n, uint8_t addr) {
  for (size_t k = 0; k + 5 <= n; k++) {
    if (raw[k] != addr) continue;
    if (raw[k + 1] == 0x01 && k + 7 <= n && raw[k + 2] == 0x02) {
      uint16_t c = mdCrc16(raw + k, 5);
      if (raw[k + 5] == (uint8_t)c && raw[k + 6] == (uint8_t)(c >> 8)) return true;
    }
    if (raw[k + 1] == 0x81) {   // odpowiedz wyjatkowa tez dowodzi, ze to ta predkosc i ten adres
      uint16_t c = mdCrc16(raw + k, 3);
      if (raw[k + 3] == (uint8_t)c && raw[k + 4] == (uint8_t)(c >> 8)) return true;
    }
  }
  return false;
}

struct MdScanFmt { uint32_t cfg; const char *name; };

// zwraca true gdy modul odpowiedzial; heard = odebrane bajty, ktore nie sa echem
static bool mdScanTry(uint8_t addr, uint32_t baud, String &heard, bool &echoSeen) {
  uint8_t tx[8] = { addr, 0x01, 0x00, 0x01, 0x00, 0x10, 0, 0 };
  mdFillCrc(tx, sizeof(tx));
  delay(4);
  while (Serial2.available()) Serial2.read();
  mdSend(tx, sizeof(tx));
  uint8_t raw[64];
  uint32_t to = (uint32_t)((15UL * 11UL * 1000UL) / baud) + 70;
  size_t n = mdCollect(raw, sizeof(raw), 0, 15, to, false);
  mdDbgStore(tx, sizeof(tx), raw, n);
  size_t cmp = n < sizeof(tx) ? n : sizeof(tx);
  bool echo = n >= 3 && memcmp(raw, tx, cmp) == 0;
  if (echo) echoSeen = true;
  if (mdFindReply(raw, n, addr)) return true;
  size_t skip = echo ? cmp : 0;
  if (n > skip) heard = mdHex(raw + skip, n - skip, 12);
  return false;
}

static void mdScan() {
  const MdScanFmt fmts[] = { {SERIAL_8N1, "8N1"}, {SERIAL_8E1, "8E1"}, {SERIAL_8O1, "8O1"}, {SERIAL_8N2, "8N2"} };
  const size_t nBaud = sizeof(MD_BAUDS) / sizeof(MD_BAUDS[0]);
  String out;
  int heardLines = 0;
  bool echoSeen = false;
  bool found = false;
  uint32_t fBaud = 0; uint8_t fAddr = 0; const char *fFmt = "";
  unsigned long t0 = millis();
  uint32_t oldBaud = g_mdBaud;

  for (size_t f = 0; f < 4 && !found; f++) {
    for (size_t b = 0; b < nBaud && !found; b++) {
      uint32_t baud = MD_BAUDS[b];
      Serial2.end();
      Serial2.begin(baud, fmts[f].cfg, mdRxPin(), mdTxPin());
      uint8_t aMax = (f == 0) ? 16 : 1;   // 8N1: adresy 1..16; inne formaty: tylko adres 1
      for (uint8_t a = 1; a <= aMax && !found; a++) {
        String heard;
        if (mdScanTry(a, baud, heard, echoSeen)) {
          found = true; fBaud = baud; fAddr = a; fFmt = fmts[f].name;
        } else if (heard.length() && heardLines < 10) {
          out += String("słyszę dane: ") + baud + " " + fmts[f].name + ", adres " + a + ": " + heard + "\n";
          heardLines++;
        }
        wdtFeed();
      }
    }
  }
  Serial2.end();
  Serial2.begin(g_mdBaud, SERIAL_8N1, mdRxPin(), mdTxPin());
  while (Serial2.available()) Serial2.read();
  g_mdEcho = -1;
  String head;
  if (found) {
    head = String("ZNALEZIONO moduł: adres ") + fAddr + ", " + fBaud + " " + fFmt + ".";
    if (String(fFmt) == "8N1") {
      prModbusSetLine(fBaud, fAddr);
      head += " Ustawienia zapisane i włączone.";
    } else {
      head += " Ta ramka nie jest obsługiwana przez PowerReset (tylko 8N1) – ustaw moduł na 8N1.";
    }
  } else {
    head = String("Nie znaleziono odpowiedzi modułu (adresy 1–16, prędkości 1200–115200, ramki 8N1/8E1/8O1/8N2). Echo własnych ramek: ") +
           (echoSeen ? "TAK (konwerter i przewody ESP działają)" : "NIE (sprawdź połączenia ESP – konwerter, TXD/RXD, zasilanie 5 V)") + ".";
  }
  head += " Czas skanowania: " + String((millis() - t0) / 1000UL) + " s.";
  (void)oldBaud;
  g_scanResult = head + "\n" + out;
  g_scanWhen = prNowStr();
  g_failStreak = 0;
  g_link = 0;
  mdMarkDirty();
  addLog(String(found ? "[INFO]" : "[WARN]") + " MD20002 skaner: " + head);
}

void handleModbusScan_POST(HttpConn &client, const String &body) {
  (void)body;
  if (!prModbusEnabled()) { sendHttpError(client, "409 Conflict", "Najpierw włącz Modbus MD20002 i zapisz ustawienia."); return; }
  mdScan();
  mdRedirect(client, "/modbus/settings#diag");
}

void handleModbusSettings_POST(HttpConn &client, const String &body) {
  bool en = mdParam(body, "enabled") == "1";
  bool sw = mdParam(body, "swap") == "1";
  bool old = prModbusEnabled();
  bool oldSw = prModbusSwapped();
  bool de = mdParam(body, "de") == "1";
  bool oldDe = prModbusDeMode();
  bool alt = mdParam(body, "alt") == "1";
  bool oldAlt = prModbusAltPin();
  String who = client.remoteIP().toString();
  uint32_t nb = (uint32_t)mdParam(body, "baud").toInt();
  int ns = mdParam(body, "slave").toInt();
  if (nb == 0) nb = g_mdBaud;
  if (ns == 0) ns = g_mdSlave;
  if (!mdValidBaud(nb) || ns < 1 || ns > 247) { sendHttpError(client, "400 Bad Request", "Zła prędkość lub adres modułu (adres 1–247)."); return; }
  if (nb != g_mdBaud || ns != g_mdSlave) {
    prModbusSetLine(nb, (uint8_t)ns);
    addLog(String("[SYSTEM] Modbus MD20002: prędkość ") + nb + ", adres " + ns + " - " + who);
  }
  // v2.51: typ modulu (brak pola "prof" = bez zmian, np. stare formularze)
  const String pProf = mdParam(body, "prof");
  if (pProf.length()) {
    uint8_t np = (pProf == "1") ? MD_PROF_STANDARD : MD_PROF_MD20002;
    int nn = mdParam(body, "nch").toInt();
    uint8_t nbs = (mdParam(body, "base") == "0") ? 0 : 1;
    bool ninv = mdParam(body, "inv") == "1";
    if (np == MD_PROF_STANDARD && (nn < 1 || nn > PR_MD_CH)) { sendHttpError(client, "400 Bad Request", "Liczba kanałów: 1–16."); return; }
    mdNormModule(np, nn, nbs, ninv);
    if (np != g_mdProfile || nn != g_mdCount || nbs != g_mdBase || ninv != g_mdInvert) {
      // zasil wszystko wg STARYCH ustawien, dopiero potem zmien mapowanie (inaczej cewki zostalyby w zlych kanalach)
      mdReleaseAllBeforeDisable(who + " (zmiana typu modułu)");
      prModbusSetModule(np, nn, nbs, ninv);
      g_maskValid = false; g_supplyValid = false; g_fw = 0; g_failStreak = 0; g_dirty = true;
      addLog(String("[SYSTEM] Modbus: typ modułu ") + prModbusProfileName() + ", " + nn + " kan., numeracja od " + nbs +
             (ninv ? ", styk NO (cewka ON = zasilone)" : ", styk NC (cewka ON = odcięte)") + " - " + who);
      if (ninv) addLog("[WARN] Modbus: styki NO - awaria modułu/RS485 odetnie zasilanie urządzeniom (brak zasady fail-safe)");
    }
  }
  if (old && !en) mdReleaseAllBeforeDisable(who);
  prModbusSetSwapped(sw);
  prModbusSetAltPin(alt);
  prModbusSetDeMode(de);
  prModbusSetEnabled(en);
  if (!en) { g_link = 0; g_maskValid = false; g_supplyValid = false; g_failStreak = 0; }
  if (old != en) addLog(String("[SYSTEM] Modbus MD20002 ") + (en ? "WLACZONY" : "WYLACZONY") + " - " + who);
  if (oldSw != sw) addLog(String("[SYSTEM] Modbus MD20002: ") + (sw ? "zamienione RX/TX (RX=GPIO33/15, TX=GPIO32)" : "standardowe RX/TX (RX=GPIO32, TX=GPIO33/15)") + " - " + who);
  if (oldAlt != alt) addLog(String("[SYSTEM] Modbus MD20002: ") + (alt ? "zamiast GPIO33 uzywany GPIO15 (TFT pin 4)" : "standardowy GPIO33 (TFT pin 2)") + " - " + who);
  if (oldDe != de) addLog(String("[SYSTEM] Modbus MD20002: kierunek RS485 ") + (de ? "sterowany z ESP32 (DE/RE na GPIO4)" : "automatyczny (HW-519)") + " - " + who);
  mdRedirect(client, "/modbus/settings");
}

// Akcje: reset | off (czasowo, min=) | perm (na stale, potw=CHn) | on
void handleModbusChannel_POST(HttpConn &client, const String &body) {
  if (!prModbusEnabled()) { sendHttpError(client, "409 Conflict", "Modbus MD20002 jest wyłączony."); return; }
  int ch = mdParam(body, "ch").toInt();
  String a = mdParam(body, "a");
  if (ch < 1 || ch > mdN()) { sendHttpError(client, "400 Bad Request", "Zły numer kanału."); return; }
  int i = ch - 1;
  MdCh &c = g_md[i];
  String who = client.remoteIP().toString();
  uint8_t prevMode = c.mode;
  unsigned long prevUntil = c.until;
  String what;

  if (a == "reset") {
    c.mode = MD_RESET;
    c.until = millis() + (unsigned long)c.resetSec * 1000UL;
    what = "Reset " + mdDur(c.resetSec);
  } else if (a == "off") {
    if (c.critical) { sendHttpError(client, "409 Conflict", "Kanał krytyczny – dozwolony tylko reset."); return; }
    int mins = mdParam(body, "min").toInt();
    if (mins < PR_MD_OFF_MIN || mins > c.maxOffMin) { sendHttpError(client, "400 Bad Request", "Czas wyłączenia poza zakresem kanału."); return; }
    c.mode = MD_TIMED_OFF;
    c.until = millis() + (unsigned long)mins * 60000UL;
    what = "Wyłączony na " + mdDur((uint32_t)mins * 60UL);
  } else if (a == "perm") {
    if (c.critical) { sendHttpError(client, "409 Conflict", "Kanał krytyczny nie może być wyłączony na stałe."); return; }
    if (mdParam(body, "potw") != "CH" + String(ch)) {
      sendHttpError(client, "400 Bad Request", "Brak potwierdzenia – wpisz CH" + String(ch) + ".");
      return;
    }
    c.mode = MD_PERM_OFF;
    c.until = 0;
    what = "Wyłączony NA STAŁE";
  } else if (a == "on") {
    c.mode = MD_POWERED;
    c.until = 0;
    what = "Włączony ręcznie";
  } else {
    sendHttpError(client, "400 Bad Request", "Nieznana akcja.");
    return;
  }

  bool ok = prMd20002WriteRelay((uint8_t)ch, c.mode == MD_POWERED ? 0x0000 : 0xFF00);
  if (!ok && c.mode != MD_POWERED) {
    // odciecie zasilania tylko gdy modul potwierdzi - nic nie "czeka w kolejce" na pozniej
    c.mode = prevMode;
    c.until = prevUntil;
    addLog("[ERROR] MD20002 " + mdChLabel(i) + ": " + what + " - modul nie potwierdzil, nic nie zmieniono - " + who);
    sendHttpError(client, "504 Gateway Timeout", "MD20002 nie potwierdził polecenia – stan kanału bez zmian. Sprawdź połączenie RS485.");
    return;
  }
  if (ok) {
    if (c.mode == MD_POWERED) g_actualMask &= ~(1u << i); else g_actualMask |= (1u << i);
  } else {
    g_dirty = true;   // wlaczenie (zasilenie) bedzie ponawiane automatycznie
  }
  if (c.mode == MD_RESET) { c.resets++; mdStatNote(i, 1); }   // v2.46
  else if (c.mode == MD_TIMED_OFF) mdStatNote(i, 3);
  if (prevMode == MD_PERM_OFF || c.mode == MD_PERM_OFF) mdSavePerm();
  c.last = what + " · " + who + " · " + prNowStr();
  addLog(String(ok ? "[INFO]" : "[WARN]") + " MD20002 " + mdChLabel(i) + ": " + what +
         (ok ? "" : " (modul nie potwierdzil - ponawiam)") + " - " + who);
  mdRedirect(client);
}

void handleModbusEdit_POST(HttpConn &client, const String &body) {
  int ch = mdParam(body, "ch").toInt();
  if (ch < 1 || ch > mdN()) { sendHttpError(client, "400 Bad Request", "Zły numer kanału."); return; }
  int i = ch - 1;
  MdCh &c = g_md[i];
  c.name = prCleanText(mdParam(body, "name"), PR_MD_NAME_BYTES);
  c.desc = prCleanText(mdParam(body, "desc"), PR_MD_DESC_BYTES);
  c.resetSec = constrain(mdParam(body, "rs").toInt(), (int)PR_MD_RESET_MIN, (int)PR_MD_RESET_MAX);
  c.maxOffMin = constrain(mdParam(body, "mo").toInt(), (int)PR_MD_OFF_MIN, (int)PR_MD_OFF_MAX);
  c.used = mdParam(body, "used") == "1";
  bool crit = mdParam(body, "crit") == "1";
  c.critical = crit;
  if (crit && c.mode == MD_TIMED_OFF) c.until = millis() + (unsigned long)c.resetSec * 1000UL;  // krytyczny: skroc do czasu resetu
  if (crit && c.mode == MD_PERM_OFF) { c.mode = MD_POWERED; c.until = 0; mdSavePerm(); g_dirty = true; }
  mdSaveChannel(i);
  addLog("[INFO] MD20002 CH" + String(ch) + ": zapisano ustawienia (nazwa: " + (c.name.length() ? c.name : String("-")) +
         ", reset " + String(c.resetSec) + " s, maks. wylaczenie " + String(c.maxOffMin) + " min" +
         (c.critical ? ", KRYTYCZNY" : "") + (c.used ? "" : ", nieuzywany") + ") - " + client.remoteIP().toString());
  mdRedirect(client);
}

// --- JSON dla strony (odswiezanie co 3 s) ---
void sendApiModbus(HttpConn &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: application/json");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println();
  String j = "{\"en\":" + String(g_mdEnabled ? 1 : 0) + ",\"link\":" + String(g_link) +
             ",\"since\":\"" + g_linkSince + "\",\"age\":" + String(g_mdLastOkMs ? (long)((millis() - g_mdLastOkMs) / 1000UL) : -1) +
             ",\"rtt\":" + String(g_mdLastRtt) + ",\"v\":" + String(g_supplyValid ? (int)g_cV : -1) +
             ",\"t\":" + String(g_supplyValid ? (int)g_tC : -999) + ",\"fw\":" + String(g_fw) +
             ",\"ok\":" + String(g_mdOk) + ",\"crc\":" + String(g_mdCrcBad) + ",\"junk\":" + String(g_mdJunk) + ",\"err\":" + String(g_mdErr) + ",\"to\":" + String(g_mdTimeout) +
             ",\"fix\":" + String(g_fixCount) + ",\"bsw\":" + String(g_mdMaskSwap ? 1 : 0) + ",\"alt\":" + String(g_mdAlt ? 1 : 0) + ",\"de\":" + String(g_mdDe ? 1 : 0) + ",\"baud\":" + String(g_mdBaud) + ",\"slave\":" + String(g_mdSlave) + ",\"prof\":" + String(g_mdProfile) + ",\"n\":" + String(g_mdCount) + ",\"base\":" + String(g_mdBase) + ",\"inv\":" + String(g_mdInvert ? 1 : 0) +
             ",\"echo\":" + String((int)g_mdEcho) + ",\"tx\":\"" + mdHex(g_dbgTx, g_dbgTxN) + "\",\"rx\":\"" + mdHex(g_dbgRx, g_dbgRxN, 40) +
             "\",\"ch\":[";
  client.print(j);
  for (int i = 0; i < mdN(); i++) {
    const MdCh &c = g_md[i];
    int pw = g_maskValid && g_link == 1 ? ((g_actualMask & (1u << i)) ? 0 : 1) : -1;   // 1 = zasilone wg modulu
    String e = String(i ? "," : "") + "{\"m\":" + String(c.mode) + ",\"rem\":" + String(mdRemainSec(i)) +
               ",\"pw\":" + String(pw) + ",\"r\":" + String(c.resets) + ",\"l\":\"" + c.last + "\"}";
    client.print(e);
  }
  client.println("]}");
}

// --- strona ---
static const char *BOX = "background:#13171d;border:1px solid #222b36;border-radius:12px;padding:18px 20px;margin-bottom:16px;";

static void mdChip(HttpConn &client, const char *id, const char *bg, const char *fg, const String &txt) {
  client.print("<span id='"); client.print(id);
  client.print("' style='padding:3px 10px;border-radius:999px;font-size:12px;font-weight:600;white-space:nowrap;background:");
  client.print(bg); client.print(";color:"); client.print(fg); client.print(";'>");
  client.print(txt); client.print("</span>");
}

static String mdModTitle() {          // v2.51: tytul modulu z liczba przekaznikow (wg profilu)
  String n = (g_mdProfile == MD_PROF_STANDARD) ? String("Moduł Modbus") : String("MD20002");
  return n + " · " + String(g_mdCount) + (g_mdCount == 1 ? " przekaźnik" : (g_mdCount >= 2 && g_mdCount <= 4) ? " przekaźniki" : " przekaźników");
}

// v2.25: strona glowna - skrot 16 kanalow MD20002 (tylko gdy Modbus wlaczony)
// v2.36: jedna linia stanu; kafelki tylko dla wyjatkow (reset, wylaczony, niezgodny) i kanalow z nazwa
// v2.41: siatka 16 kropek (caly modul jednym rzutem oka) + duze kafelki tylko dla kanalow, w ktorych cos sie dzieje
//        (reset / wylaczone / na stale / niezgodne) z odliczaniem, godzina powrotu i paskiem postepu
void prMdMainSection(HttpConn &client) {
  if (!g_mdEnabled) {   // v2.45: stan modulu widoczny zawsze - tu "wylaczony" (cienki pasek, bez 16 kanalow)
    client.println("<section style='margin-top:16px;background:#161b22;border:1px solid #222b36;border-radius:12px;padding:12px 18px;display:flex;align-items:center;gap:10px;flex-wrap:wrap;'>");
    client.print("<b style='color:#f3f4f6;font-size:15px;'>" + mdModTitle() + "</b>");
    mdChip(client, "mmLink", "#1c2530", "#9ca3af", "WYŁĄCZONY");
    client.println("<span style='color:#6b7280;font-size:13px;'>Moduł nie jest używany.</span>"
                   "<a href='/modbus/settings' style='margin-left:auto;font-size:13px;'>Włącz w ustawieniach →</a></section>");
    return;
  }
  client.println("<section style='margin-top:16px;background:#161b22;border:1px solid #222b36;border-radius:12px;padding:16px 18px;'>");
  client.print("<div style='display:flex;align-items:center;gap:10px;flex-wrap:wrap;'><b style='color:#f3f4f6;font-size:15px;'>" + mdModTitle() + "</b>");
  if (g_link == 1) mdChip(client, "mmLink", "#12301f", "#86efac", "WŁĄCZONY · ONLINE");   // v2.45
  else if (g_link == 2) mdChip(client, "mmLink", "#450a0a", "#fca5a5", "WŁĄCZONY · BRAK ODPOWIEDZI");
  else mdChip(client, "mmLink", "#1c2530", "#9ca3af", "WŁĄCZONY · SPRAWDZAM…");
  client.println("<span id='mmSum' style='color:#9ca3af;font-size:13px;'></span><a href='/modbus' style='margin-left:auto;font-size:13px;'>Sterowanie →</a></div>");
  client.println("<div id='mmInfo' style='color:#6b7280;font-size:12px;margin-top:4px;'></div>");
  // podglad calego modulu: 16 kropek (budowane przez JS)
  client.println("<div id='mmDots' style='display:flex;flex-wrap:wrap;gap:6px;margin-top:12px;'></div>");
  client.println("<div style='color:#6b7280;font-size:11px;margin-top:6px;display:flex;flex-wrap:wrap;gap:4px 14px;'>"
                 "<span><b style='color:#4ade80'>■</b> zasilone</span><span><b style='color:#fb923c'>■</b> reset</span>"
                 "<span><b style='color:#fbbf24'>■</b> wyłączone czasowo</span><span><b style='color:#f87171'>■</b> na stałe</span>"
                 "<span><b style='color:#a78bfa'>■</b> niezgodne z modułem</span><span><b style='color:#4b5563'>□</b> nieużywane</span></div>");
  // duze kafelki tylko dla kanalow z aktywnoscia
  client.println("<div id='mmList' style='display:none;grid-template-columns:repeat(auto-fill,minmax(280px,1fr));gap:10px;margin-top:12px;'></div>");
  // nazwy, opisy i czasy resetu kanalow (bezpiecznie: tekst w znacznikach, JS czyta textContent / data-*)
  client.println("<div id='mmNames' hidden>");
  for (int i = 0; i < mdN(); i++) {
    const MdCh &c = g_md[i];
    client.print("<i data-n='" + String(i + 1) + "' data-u='" + String(c.used ? 1 : 0) + "' data-rs='" + String(c.resetSec) +
                 "' data-t='" + prHtml(c.desc) + "'>" + prHtml(c.name) + "</i>");
  }
  client.println("</div></section>");
  client.println(F(R"JS(<script>
var mmNm={},mmTot=0,mmMx={};
(function(){var l=document.querySelectorAll('#mmNames i');for(var i=0;i<l.length;i++){var n=+l[i].getAttribute('data-n'),u=l[i].getAttribute('data-u')=='1';
mmNm[n]={n:l[i].textContent.trim(),t:l[i].getAttribute('data-t')||'',u:u,rs:+l[i].getAttribute('data-rs')||0};if(u)mmTot++;}})();
function mmAge(s){return s<0?'brak':s<120?s+' s':Math.round(s/60)+' min';}
function mmDur(s){s=Math.max(0,s|0);if(s<120)return s+' s';var h=Math.floor(s/3600),m=Math.floor(s%3600/60);if(h)return h+' h '+(m<10?'0':'')+m+' min';return Math.round(s/60)+' min';}
function mmEl(t,css,txt){var e=document.createElement(t);if(css)e.style.cssText=css;if(txt)e.textContent=txt;return e;}
var mmK=[['ZASILONE','#86efac','#166534','#14532d','#bbf7d0'],['RESET','#fdba74','#c2410c','#7c2d12','#ffedd5'],['WYŁĄCZONE','#fcd34d','#a16207','#78350f','#fef3c7'],['NA STAŁE','#fca5a5','#b91c1c','#7f1d1d','#fee2e2']];
var mmM=['NIEZGODNY','#c4b5fd','#6d28d9','#4c1d95','#ede9fe'];
function mmCard(it){var nm=mmNm[it.n],k=it.mis?mmM:(mmK[it.m]||mmK[0]);
var a=mmEl('a','display:block;text-decoration:none;border:1px solid '+k[2]+';border-radius:10px;padding:12px 14px;background:#13171d;color:#e5e7eb;');a.href='/modbus';
var h=mmEl('div','display:flex;justify-content:space-between;align-items:center;gap:8px;');
var l=mmEl('span','font-size:14px;overflow:hidden;text-overflow:ellipsis;white-space:nowrap;');l.appendChild(mmEl('b','color:#f3f4f6;','CH'+it.n));if(nm.n)l.appendChild(document.createTextNode(' '+nm.n));
h.appendChild(l);h.appendChild(mmEl('span','font-size:11px;font-weight:700;letter-spacing:.04em;padding:2px 9px;border-radius:999px;white-space:nowrap;background:'+k[3]+';color:'+k[1],k[0]));a.appendChild(h);
if(nm.t)a.appendChild(mmEl('div','color:#9ca3af;font-size:12px;line-height:1.35;margin-top:5px;word-break:break-word;',nm.t));
var rem=it.c.rem||0;
if(it.m==1||it.m==2){
mmMx[it.n]=Math.max(mmMx[it.n]||0,rem);var tot=it.m==1?Math.max(nm.rs,mmMx[it.n]):mmMx[it.n];var pct=tot>0?Math.min(100,Math.round(rem*100/tot)):0;
var hh=new Date(Date.now()+rem*1000).toLocaleTimeString([],{hour:'2-digit',minute:'2-digit'});
a.appendChild(mmEl('div','color:'+k[1]+';font-size:13px;margin-top:8px;',(it.m==1?'Zasilanie wróci za ':'Wyłączone, wróci za ')+mmDur(rem)+' (ok. '+hh+')'));
var bar=mmEl('div','height:6px;border-radius:3px;background:#222b36;margin-top:6px;overflow:hidden;');bar.appendChild(mmEl('div','height:100%;border-radius:3px;background:'+k[1]+';width:'+pct+'%;'));a.appendChild(bar);}
else if(it.m==3){a.appendChild(mmEl('div','color:'+k[1]+';font-size:13px;margin-top:8px;','Nie wróci samo – włącz ręcznie w Sterowaniu'));}
if(it.mis)a.appendChild(mmEl('div','color:#c4b5fd;font-size:12px;margin-top:6px;','Stan modułu różni się od zadanego – trwa korekta'));
return a;}
function mmUpd(){fetch('/api/modbus',{cache:'no-store'}).then(function(r){return r.json();}).then(function(d){
var L=d.link==1?['WŁĄCZONY · ONLINE','#12301f','#86efac']:d.link==2?['WŁĄCZONY · BRAK ODPOWIEDZI','#450a0a','#fca5a5']:['WŁĄCZONY · SPRAWDZAM…','#1c2530','#9ca3af'];
var e=document.getElementById('mmLink');if(e){e.textContent=L[0];e.style.background=L[1];e.style.color=L[2];}
var cnt=[0,0,0,0],bad=0,items=[],dots=document.getElementById('mmDots');
if(dots){while(dots.firstChild)dots.removeChild(dots.firstChild);dots.style.opacity=d.link==2?'.45':'1';}
(d.ch||[]).forEach(function(c,i){var n=i+1,nm=mmNm[n]||{n:'',t:'',u:false,rs:0},m=c.m||0;
var mis=nm.u&&(c.pw==0||c.pw==1)&&((c.pw==1)!=(m==0));
if(nm.u){cnt[m]++;if(mis)bad++;if(m||mis)items.push({n:n,c:c,m:m,mis:mis});}else{delete mmMx[n];}
if(!(m==1||m==2))delete mmMx[n];
if(dots){var k=!nm.u?null:mis?mmM:mmK[m]||mmK[0];
var a=mmEl('a','display:flex;align-items:center;justify-content:center;width:32px;height:32px;border-radius:8px;font-size:12px;font-weight:700;text-decoration:none;box-sizing:border-box;'+
(k?'background:'+k[3]+';color:'+k[4]+';border:1px solid '+k[2]+';':'background:transparent;color:#4b5563;border:1px dashed #2d3744;'),String(n));a.href='/modbus';
a.title='CH'+n+(nm.n?' – '+nm.n:'')+' – '+(!nm.u?'nieużywany':mis?'niezgodny z modułem':mmK[m][0]+((m==1||m==2)&&c.rem?' ('+mmDur(c.rem)+')':''));dots.appendChild(a);}
});
var off=cnt[1]+cnt[2]+cnt[3],sm=document.getElementById('mmSum'),t;
if(d.link==2){t='brak łączności z modułem – stan kanałów nieaktualny';}
else if(!off&&!bad){t=mmTot+'/'+mmTot+' zasilone';}
else{var p=[];if(cnt[1])p.push('w resecie: '+cnt[1]);if(cnt[2])p.push('wyłączone czasowo: '+cnt[2]);if(cnt[3])p.push('wyłączone na stałe: '+cnt[3]);if(bad)p.push('niezgodne z modułem: '+bad);t=(mmTot-off)+'/'+mmTot+' zasilone · '+p.join(' · ');}
if(sm){sm.textContent=t;sm.style.color=(d.link==2||bad)?'#fca5a5':off?'#fdba74':'#9ca3af';}
var inf=document.getElementById('mmInfo');
if(inf)inf.textContent='ostatnia odpowiedź: '+mmAge(d.age)+' temu · ramki OK '+d.ok+' / błędy '+(d.err+d.crc)+' / brak odp. '+d.to+(d.fix?' · poprawione niezgodności: '+d.fix:'');
var box=document.getElementById('mmList');if(!box)return;
while(box.firstChild)box.removeChild(box.firstChild);
items.forEach(function(it){box.appendChild(mmCard(it));});
box.style.display=items.length?'grid':'none';
}).catch(function(){});}
mmUpd();setInterval(mmUpd,3000);</script>)JS"));
}

// v2.37: wspolny skrypt stron Modbus (sterowanie i ustawienia) - odswiezanie /api/modbus co 3 s
static void mdPageScript(HttpConn &client) {
  client.println("<form id='mdf' method='POST' action='/modbus/ch' style='display:none'>"
                 "<input name='ch'><input name='a'><input name='min'><input name='potw'></form>");
  client.println(F("<script>"
    "function mdFmt(s){s=Math.max(0,s|0);if(s<120)return s+' s';var h=Math.floor(s/3600),m=Math.floor(s%3600/60),r=s%60;"
    "if(h)return h+' h '+(m<10?'0':'')+m+' min';return m+' min'+(r?' '+r+' s':'');}"
    "function mdNm(c){return 'CH'+c+(typeof MDN!=='undefined'&&MDN[c-1]?' ('+MDN[c-1]+')':'');}"
    "function mdAct(c,a){var f=document.getElementById('mdf');var n=mdNm(c);f.ch.value=c;f.a.value=a;f.min.value='';f.potw.value='';"
    "if(a=='reset'){if(!confirm('RESET '+n+'\\n\\nZasilanie zostanie odcięte na '+mdFmt(MDRS[c-1])+', potem wróci samo.\\nWykonać?'))return;}"
    "else if(a=='off'){var m=document.getElementById('mdm'+c).value;var t=new Date(Date.now()+m*60000);"
    "if(!confirm('WYŁĄCZYĆ '+n+' na '+mdFmt(m*60)+'?\\n\\nZasilanie wróci samo ok. '+t.toLocaleTimeString().slice(0,5)+'.'))return;f.min.value=m;}"
    "else if(a=='perm'){if(!confirm('WYŁĄCZYĆ NA STAŁE '+n+'?\\n\\nZasilanie NIE wróci samo – także po restarcie PowerReset.\\nWłączysz je tylko ręcznie przyciskiem Włącz.'))return;"
    "var p=prompt('Aby potwierdzić, wpisz: CH'+c);if(p===null)return;if(p.trim().toUpperCase()!=='CH'+c){alert('Niepoprawne potwierdzenie – nic nie zmieniono.');return;}f.potw.value='CH'+c;}"
    "else if(a=='on'){if(!confirm('WŁĄCZYĆ zasilanie '+n+'?'))return;}"
    "f.submit();}"
    "function mdSave(f){var on=f.enabled.checked;var ch=(f.prof.value!=f.getAttribute('data-prof'))||(f.nch.value!=f.getAttribute('data-nch'))||(f.base.value!=f.getAttribute('data-base'))||((f.inv.checked?'1':'0')!=f.getAttribute('data-inv'));"
    "if(ch&&!confirm('ZMIANA TYPU MODUŁU PRZEKAŹNIKÓW\\n\\nWszystkie kanały zostaną najpierw zasilone (także wyłączone na stałe), a ustawienia „na stałe” wyczyszczone. Nazwy i czasy kanałów zostają.\\n\\nSprawdź, że liczba kanałów, numeracja i styki NC/NO zgadzają się z modułem - błędne ustawienie odetnie zasilanie innemu urządzeniu. Kontynuować?'))return false;"
    "return confirm(on?'Zapisać ustawienia Modbus RS485?':'WYŁĄCZYĆ Modbus RS485?\\n\\nWszystkie kanały modułu zostaną najpierw zasilone (także wyłączone na stałe).');}"
    "function mdProfUpd(){var p=document.getElementById('mdProf').value=='0',n=document.getElementById('mdNch'),b=document.getElementById('mdBase'),i=document.getElementById('mdInv');"
    "if(p){n.value=16;b.value='1';i.checked=false;}n.disabled=p;b.disabled=p;i.disabled=p;"
    "document.getElementById('mdInvWarn').style.display=(!p&&i.checked)?'block':'none';}"
    "var MDK=[['ZASILONE','#12301f','#86efac',''],['RESET','#431407','#fdba74','k-reset'],['WYŁĄCZONE','#3b2a0b','#fcd34d','k-off'],['WYŁĄCZONE NA STAŁE','#450a0a','#fca5a5','k-perm']];"
    "function mdSet(id,t,bg,fg){var e=document.getElementById(id);if(!e)return;e.textContent=t;if(bg){e.style.background=bg;e.style.color=fg;}}"
    "function mdUpd(){fetch('/api/modbus',{cache:'no-store'}).then(function(r){return r.json();}).then(function(d){"
    "var L=d.en?(d.link==1?['ONLINE','#12301f','#86efac']:d.link==2?['BRAK ODPOWIEDZI','#450a0a','#fca5a5']:['SPRAWDZAM…','#1c2530','#9ca3af']):['WYŁĄCZONY','#1c2530','#9ca3af'];"
    "mdSet('mdLink',L[0],L[1],L[2]);mdSet('mdSince',d.since||'–');mdSet('mdAge',d.age<0?'brak':mdFmt(d.age)+' temu');"
    "mdSet('mdRtt',d.link==1?d.rtt+' ms':'–');mdSet('mdV',d.v<0?'–':(d.v/100).toFixed(2).replace('.',',')+' V');"
    "mdSet('mdT',d.t<-100?'–':d.t+' °C');mdSet('mdFw',d.fw?(d.fw/10).toFixed(1).replace('.',','):'–');"
    "mdSet('mdCnt',d.ok+' / '+d.err+' / '+d.to);mdSet('mdFix',d.fix);"
    "mdSet('mdEcho',d.echo==1?'TAK (pomijane)':d.echo==0?'nie':'sprawdzam…');mdSet('mdLine',d.baud+' / adres '+d.slave);mdSet('mdTx',d.tx||'–');mdSet('mdRx',d.rx||'(nic nie odebrano)');mdSet('mdCrc',d.crc);mdSet('mdJunk',d.junk);"
    "(d.ch||[]).forEach(function(c,i){var n=i+1,k=MDK[c.m]||MDK[0],t=k[0];"
    "if(c.m==1||c.m==2)t+=' · '+mdFmt(c.rem);"
    "if(d.link==1&&c.pw>=0&&((c.m==0)!=(c.pw==1)))t+=' · korekta…';"
    "if(d.en&&d.link!=1)t+=' · ?';"
    "mdSet('mds'+n,t,k[1],k[2]);var b=document.getElementById('mdc'+n);if(b){b.classList.remove('k-reset','k-off','k-perm');if(k[3])b.classList.add(k[3]);}"
    "mdSet('mdr'+n,c.r);mdSet('mdla'+n,c.l?('Ostatnio: '+c.l):'');"
    "var o=document.getElementById('mdon'+n);if(o)o.style.display=c.m==0?'none':'';});"
    "}).catch(function(){mdSet('mdLink','BRAK POŁĄCZENIA Z PANELEM','#450a0a','#fca5a5');});}"
    "mdUpd();setInterval(mdUpd,3000);"
    "</script>"));
}

void sendModbusPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Modbus RS485");
  sendMainContainerBegin(client, "Modbus RS485 – MODIG MD20002");
  bool en = prModbusEnabled();

  // --- pasek stanu modulu (skrot; pelne dane na stronie Ustawienia Modbus) ---
  client.println("<style>.container{max-width:none!important}.mdi{display:grid;grid-template-columns:repeat(auto-fill,minmax(200px,1fr));gap:6px 18px;font-size:13px}.mdi div span{color:#9ca3af}.mdi b{color:#e5e7eb;font-weight:600}"
                 ".mdbar{display:flex;align-items:center;gap:8px 20px;flex-wrap:wrap;font-size:13px;margin-bottom:16px;padding:10px 14px;border:1px solid #222b36;border-radius:10px;background:#13171d}"
                 ".mdbar span{color:#9ca3af}.mdbar b{color:#e5e7eb;font-weight:600}</style>");
  client.print("<div class='mdbar'>");
  if (!en) mdChip(client, "mdLink", "#1c2530", "#9ca3af", "WYŁĄCZONY");
  else if (g_link == 1) mdChip(client, "mdLink", "#12301f", "#86efac", "ONLINE");
  else if (g_link == 2) mdChip(client, "mdLink", "#450a0a", "#fca5a5", "BRAK ODPOWIEDZI");
  else mdChip(client, "mdLink", "#1c2530", "#9ca3af", "SPRAWDZAM…");
  client.print("<span>Ostatnia odpowiedź: <b id='mdAge'>–</b></span><span>Zasilanie modułu: <b id='mdV'>–</b></span>"
               "<span>Temperatura: <b id='mdT'>–</b></span><span>Firmware modułu: <b id='mdFw'>–</b></span>"
               "<span>Ramki OK / błędy / brak odp.: <b id='mdCnt'>–</b></span>"
               "<a class='btn' href='/modbus/times' style='margin-left:auto;'>Czasy i limity →</a>"
               "<a class='btn' href='/modbus/settings'>Ustawienia Modbus →</a>");
  client.println("</div>");

  // --- Kanaly ---
  client.print("<div style='"); client.print(BOX); client.println("'>");
  client.println("<h3 style='margin:0 0 4px 0;color:#f3f4f6;'>Kanały CH1–CH" + String(g_mdCount) + "</h3>");
  client.println("<p style='color:#9ca3af;margin:0 0 12px 0;font-size:13px;'>Urządzenia na stykach NC: przekaźnik w spoczynku = <b style='color:#86efac'>ZASILONE</b>. "
                 "Reset i wyłączenie czasowe wracają same (także po restarcie PowerReset). Wyłączenie na stałe – tylko świadomie, z potwierdzeniem.</p>");
  if (!en) {
    client.println("<p style='color:#9ca3af;margin:0;'>Modbus wyłączony – włącz go w <a href='/modbus/settings'>ustawieniach Modbus</a>.</p>");
  } else {
    client.println("<style>.mdg{display:grid;grid-template-columns:repeat(auto-fill,minmax(330px,1fr));gap:10px}"
                   ".mdc{border:1px solid #222b36;border-radius:10px;padding:12px 14px;background:#161b22;display:flex;flex-direction:column;gap:6px}"
                   ".mdc.k-reset{border-color:#7c2d12}.mdc.k-off{border-color:#6b4a12}.mdc.k-perm{border-color:#991b1b}.mdc.k-unused{opacity:.55}"
                   ".mdc .mdh{display:flex;justify-content:space-between;align-items:center;gap:8px}"
                   ".mdc .mdd{color:#9ca3af;font-size:12px;line-height:1.35;word-break:break-word}"
                   ".mdc .mdl{color:#9ca3af;font-size:11px}"
                   ".mdc .mdb{display:flex;gap:4px;flex-wrap:wrap;align-items:center}.mdc .mdb button,.mdc .mdb select{padding:5px 9px;font-size:12px}</style>");
    client.println("<div class='mdg'>");
    for (int i = 0; i < mdN(); i++) {
      const MdCh &c = g_md[i];
      String n = String(i + 1);
      client.print("<div class='mdc" + String(c.used ? "" : " k-unused") + "' id='mdc" + n + "'>");
      client.print("<div class='mdh'><span><b style='color:#f3f4f6;'>CH" + n + "</b>");
      if (c.name.length()) client.print(" <span style='color:#e5e7eb;'>" + prHtml(c.name) + "</span>");
      if (c.critical) client.print(" <span style='font-size:10px;color:#93c5fd;border:1px solid #1e3a5f;border-radius:6px;padding:0 5px;'>KRYTYCZNY</span>");
      client.print("</span>");
      mdChip(client, ("mds" + n).c_str(), "#1c2530", "#9ca3af", "…");
      client.println("</div>");
      if (c.desc.length()) client.println("<div class='mdd'>" + prHtml(c.desc) + "</div>");
      client.print("<div class='mdl'>Reset " + mdDur(c.resetSec));
      if (!c.critical) client.print(" · maks. wyłączenie " + mdDur((uint32_t)c.maxOffMin * 60UL));
      client.println(" · resetów: <span id='mdr" + n + "'>0</span></div>");
      client.println("<div class='mdl' id='mdla" + n + "'></div>");
      // przyciski
      String nm = c.name.length() ? (" (" + c.name + ")") : String("");
      client.print("<div class='mdb'>");
      client.print("<button class='prim' onclick=\"mdAct(" + n + ",'reset')\">Reset</button>");
      if (!c.critical) {
        client.print("<select id='mdm" + n + "'>");
        const uint16_t opts[] = {5, 15, 30, 60, 120, 240, 480};
        bool any = false;
        for (uint16_t o : opts) {
          if (o > c.maxOffMin) continue;
          any = true;
          client.print("<option value='" + String(o) + "'>" + mdDur((uint32_t)o * 60UL) + "</option>");
        }
        if (!any) client.print("<option value='" + String(c.maxOffMin) + "'>" + mdDur((uint32_t)c.maxOffMin * 60UL) + "</option>");
        client.print("</select><button onclick=\"mdAct(" + n + ",'off')\">Wyłącz</button>");
        client.print("<button class='danger' onclick=\"mdAct(" + n + ",'perm')\">Na stałe</button>");
      }
      client.print("<button class='okb' id='mdon" + n + "' onclick=\"mdAct(" + n + ",'on')\">Włącz</button>");
      client.print("<a class='btn' href='/modbus/edit?ch=" + n + "' style='margin-left:auto;padding:5px 9px;font-size:12px;'>Edytuj</a>");
      client.println("</div></div>");
    }
    client.println("</div>");
    // nazwy kanalow dla potwierdzen (oczyszczone przez prCleanText - bez cudzyslowow)
    client.print("<script>const MDN=[");
    for (int i = 0; i < mdN(); i++) {
      if (i) client.print(",");
      client.print("'" + g_md[i].name + "'");
    }
    client.print("];const MDRS=[");
    for (int i = 0; i < mdN(); i++) { if (i) client.print(","); client.print(g_md[i].resetSec); }
    client.println("];</script>");
  }
  client.println("</div>");


  mdPageScript(client);

  client.println("</div>");  // container z sendMainContainerBegin
  sendCommonHtmlFooter(client);
}

// v2.37: ustawienia, diagnostyka i podlaczenie przeniesione ze strony sterowania na osobna strone
void sendModbusSettingsPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Ustawienia Modbus RS485");
  sendMainContainerBegin(client, "Ustawienia Modbus RS485 – MODIG MD20002");
  bool en = prModbusEnabled();
  client.println("<style>.container{max-width:none!important}.mdw{display:grid;grid-template-columns:repeat(auto-fit,minmax(520px,1fr));gap:16px;align-items:start}.mdw>div{margin-bottom:0!important}</style>");
  client.println("<p style='margin:0 0 16px 0;'><a class='btn' href='/modbus'>← Sterowanie kanałami</a></p>");
  client.println("<div class='mdw'>");

  // --- Modul i polaczenie ---
  client.print("<div style='"); client.print(BOX); client.println("'>");
  client.print("<div style='display:flex;justify-content:space-between;align-items:center;gap:12px;flex-wrap:wrap;margin-bottom:10px;'><h3 style='margin:0;color:#f3f4f6;'>Moduł i połączenie</h3>");
  if (!en) mdChip(client, "mdLink", "#1c2530", "#9ca3af", "WYŁĄCZONY");
  else if (g_link == 1) mdChip(client, "mdLink", "#12301f", "#86efac", "ONLINE");
  else if (g_link == 2) mdChip(client, "mdLink", "#450a0a", "#fca5a5", "BRAK ODPOWIEDZI");
  else mdChip(client, "mdLink", "#1c2530", "#9ca3af", "SPRAWDZAM…");
  client.println("</div>");
  client.println("<style>.mdi{display:grid;grid-template-columns:repeat(auto-fill,minmax(200px,1fr));gap:6px 18px;font-size:13px}.mdi div span{color:#9ca3af}.mdi b{color:#e5e7eb;font-weight:600}</style>");
  client.println("<div class='mdi'>"
                 "<div><span>Stan od: </span><b id='mdSince'>–</b></div>"
                 "<div><span>Ostatnia odpowiedź: </span><b id='mdAge'>–</b></div>"
                 "<div><span>Czas odpowiedzi: </span><b id='mdRtt'>–</b></div>"
                 "<div><span>Zasilanie modułu: </span><b id='mdV'>–</b></div>"
                 "<div><span>Temperatura: </span><b id='mdT'>–</b></div>"
                 "<div><span>Firmware modułu: </span><b id='mdFw'>–</b></div>"
                 "<div><span>Ramki OK / błędy / brak odp.: </span><b id='mdCnt'>–</b></div>"
                 "<div><span>Poprawione niezgodności: </span><b id='mdFix'>–</b></div>"
                 "</div>");
  client.print("<p style='color:#9ca3af;margin:10px 0 0 0;font-size:12px;'>Moduł: " + prHtml(String(prModbusProfileName())) + ", " + String(g_mdCount) + " kan., numeracja od " + String(g_mdBase) + (g_mdInvert ? ", styk NO (cewka ON = zasilone)" : ", styk NC (cewka ON = odcięte)") + " · Adres "); client.print(g_mdSlave); client.print(" · "); client.print(g_mdBaud); client.print(g_mdDe ? " 8N1 · kierunek RS485: DE/RE z ESP32 (GPIO4) · UART2 RX=GPIO" : " 8N1 · HW-519 (automatyczny kierunek) · UART2 RX=GPIO");
  client.print(mdRxPin());
  client.print(", TX=GPIO");
  client.print(mdTxPin());
  client.println(" · stan sprawdzany co 3 s</p></div>");

  // --- Ustawienia ---
  client.print("<div style='"); client.print(BOX); client.println("'>");
  client.println("<h3 style='margin:0 0 8px 0;color:#f3f4f6;'>Ustawienia</h3>");
  client.println("<form method='POST' action='/modbus/settings' onsubmit=\"return mdSave(this);\" data-prof='" + String(g_mdProfile) + "' data-nch='" + String(g_mdCount) +
                 "' data-base='" + String(g_mdBase) + "' data-inv='" + String(g_mdInvert ? 1 : 0) + "'>");
  client.print("<div style='display:flex;gap:18px;flex-wrap:wrap;margin-bottom:12px;'><div><label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Prędkość [bit/s]</label><select name='baud'>");
  for (size_t bi = 0; bi < sizeof(MD_BAUDS) / sizeof(MD_BAUDS[0]); bi++) {
    client.print("<option value='"); client.print(MD_BAUDS[bi]); client.print("'");
    if (MD_BAUDS[bi] == g_mdBaud) client.print(" selected");
    client.print(">"); client.print(MD_BAUDS[bi]); client.print(MD_BAUDS[bi] == 19200 ? " (fabrycznie)" : ""); client.print("</option>");
  }
  client.print("</select></div><div><label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Adres modułu (1–247)</label><input type='number' name='slave' min='1' max='247' value='");
  client.print(g_mdSlave);
  client.println("' style='width:110px;'></div></div>");
  client.println("<div style='border:1px solid #222b36;border-radius:10px;padding:12px 14px;margin-bottom:14px;background:#10151b;'>"
                 "<b style='color:#f3f4f6;'>Typ modułu przekaźników</b>"
                 "<div style='display:flex;gap:18px;flex-wrap:wrap;margin:10px 0;'>");
  client.print("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Typ</label><select name='prof' id='mdProf' onchange='mdProfUpd()'>"
               "<option value='0'" + String(g_mdProfile == MD_PROF_MD20002 ? " selected" : "") + ">MODIG MD20002 (16 kanałów, styki NC)</option>"
               "<option value='1'" + String(g_mdProfile == MD_PROF_STANDARD ? " selected" : "") + ">Standardowy moduł Modbus (FC01 / FC05)</option></select></div>");
  client.print("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Liczba kanałów (1–16)</label><input type='number' name='nch' id='mdNch' min='1' max='16' value='" + String(g_mdCount) + "' style='width:90px;'></div>");
  client.print("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Adres pierwszego wyjścia</label><select name='base' id='mdBase'>"
               "<option value='0'" + String(g_mdBase == 0 ? " selected" : "") + ">0</option>"
               "<option value='1'" + String(g_mdBase == 1 ? " selected" : "") + ">1</option></select></div></div>");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:6px;'><input type='checkbox' name='inv' id='mdInv' value='1' onchange='mdProfUpd()'" + String(g_mdInvert ? " checked" : "") +
               "> Styk NO – cewka ON = urządzenie zasilone</label>");
  client.println("<p id='mdInvWarn' style='display:none;color:#fca5a5;font-size:12px;margin:6px 0;'>Uwaga: przy stykach NO awaria modułu, przewodów RS485 lub PowerReset <b>odetnie zasilanie</b> urządzeniom "
                 "(zasada „awaria = wszystko zasilone” nie obowiązuje). Używaj tylko świadomie.</p>"
                 "<p style='color:#9ca3af;font-size:12px;margin:6px 0 0 0;'>MD20002 ma stałe parametry (16 kanałów, numeracja od 1, styki NC). Typ „Standardowy” używa tylko odczytu cewek FC01 i zapisu pojedynczych cewek FC05 "
                 "(bez rejestrów zasilania i wersji). Zmiana typu najpierw zasila wszystkie kanały i czyści „wyłączone na stałe”; nazwy i czasy kanałów zostają.</p></div>");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:8px;'><input type='checkbox' name='enabled' value='1'");
  if (en) client.print(" checked");
  client.println("> <b>Modbus MD20002 włączony</b></label>");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:12px;'><input type='checkbox' name='swap' value='1'");
  if (prModbusSwapped()) client.print(" checked");
  client.println("> Zamień RX/TX <span style='color:#9ca3af;'>(gdy moduł nie odpowiada – zamiast przekładania przewodów)</span></label>");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:12px;'><input type='checkbox' name='alt' value='1'");
  if (prModbusAltPin()) client.print(" checked");
  client.println("> Użyj GPIO15 (złącze TFT pin 4) zamiast GPIO33 (pin 2) <span style='color:#9ca3af;'>(gdy pin IO33 jest uszkodzony; przewód przełóż na pin 4)</span></label>");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:12px;'><input type='checkbox' name='de' value='1'");
  if (prModbusDeMode()) client.print(" checked");
  client.println("> Kierunek RS485 z ESP32: DE+RE na GPIO4 (złącze TFT pin 8) <span style='color:#9ca3af;'>(po przeróbce konwertera; odznacz = automatyka HW-519)</span></label>");
  client.println("<button class='prim' type='submit'>Zapisz</button></form>");
  client.println("<script>(function(){var n=document.getElementById('mdNch'),b=document.getElementById('mdBase'),i=document.getElementById('mdInv'),p=document.getElementById('mdProf').value=='0';"
                 "n.disabled=p;b.disabled=p;i.disabled=p;document.getElementById('mdInvWarn').style.display=(!p&&i.checked)?'block':'none';})();</script>");
  client.println("<p style='color:#9ca3af;margin:10px 0 0 0;font-size:12px;'>Wyłączenie Modbus najpierw zasila wszystkie kanały (także wyłączone na stałe).</p>");
  client.println("</div>");

  // --- v2.30: diagnostyka lacza ---
  client.print("<div id='diag' style='"); client.print(BOX); client.println("'>");
  client.println("<h3 style='margin:0 0 8px 0;color:#f3f4f6;'>Diagnostyka łącza</h3>");
  client.println("<div class='mdi'>"
                 "<div><span>Echo własnych ramek: </span><b id='mdEcho'>–</b></div>"
                 "<div><span>Prędkość / adres: </span><b id='mdLine'>–</b></div>"
                 "<div style='grid-column:1/-1'><span>Ostatnie zapytanie (TX): </span><b id='mdTx' style='font-family:monospace;'>–</b></div>"
                 "<div style='grid-column:1/-1'><span>Ostatni odbiór (RX, razem z echem): </span><b id='mdRx' style='font-family:monospace;'>–</b></div>"
                 "<div style='grid-column:1/-1'><span>Odrzucone ramki ze złym CRC: </span><b id='mdCrc'>–</b> <span style='color:#9ca3af;'>· odbiory bez ramki (śmieci): </span><b id='mdJunk'>–</b></div>"
                 "</div>");
  client.println("<form method='POST' action='/modbus/scan' style='margin-top:12px;' onsubmit=\"return confirm('Skanowanie sprawdza prędkości 1200–115200 i adresy 1–16 (tylko odczyt, nic nie przełącza) i trwa do ok. 20 s - panel nie odpowie przez ten czas. Uruchomić?');\">"
                 "<button class='prim' type='submit'>Skanuj prędkość i adres</button></form>");
  if (g_scanResult.length()) {
    client.print("<p style='color:#9ca3af;margin:12px 0 4px 0;font-size:12px;'>Wynik skanowania · ");
    client.print(prHtml(g_scanWhen));
    client.print("</p><pre style='white-space:pre-wrap;font-size:12px;color:#cbd5e1;margin:0;'>");
    client.print(prHtml(g_scanResult));
    client.println("</pre>");
  }
  client.println("<p style='color:#9ca3af;margin:10px 0 0 0;font-size:12px;'>Zapytanie FC01 (odczyt " + String(g_mdCount) + " wyjść). Jeśli RX to tylko kopia TX, konwerter działa, ale moduł nie odpowiada.</p>");
  client.println("</div>");

  // --- Podlaczenie ---
  client.print("<div style='"); client.print(BOX); client.println("'>");
  client.println("<h3 style='margin:0 0 8px 0;color:#f3f4f6;'>Podłączenie (złącze DISPLAY TFT)</h3>");
  client.println("<table><tr><th>Złącze TFT</th><th>ESP32</th><th>HW-519</th></tr>"
                 "<tr><td>pin 2</td><td>IO33 (TX)</td><td>TXD</td></tr>"
                 "<tr><td>pin 3</td><td>IO32 (RX)</td><td>RXD</td></tr>"
                 "<tr><td>pin 9</td><td>+3V3</td><td>VCC</td></tr>"
                 "<tr><td>pin 10</td><td>GND</td><td>GND</td></tr></table>");
  client.println("<p style='color:#9ca3af;margin:10px 0 0 0;font-size:12px;'>HW-519 A+ → MD20002 A+, B- → B-. MD20002 zasilany z własnego zasilacza 5 V / 2 A. "
                 "Nie zasilaj HW-519 z 5 V bez dzielnika na linii RXD – wejście ESP32 znosi maks. 3,6 V.</p>");
  client.println("</div>");

  client.println("</div>");  // .mdw
  mdPageScript(client);

  client.println("</div>");  // container z sendMainContainerBegin
  sendCommonHtmlFooter(client);
}

// =====================================================================================
// v2.39: "Czasy i limity Modbus" - czasy wszystkich 16 kanalow MD20002 w jednej tabeli (jak "Czasy i limity"
// dla 4 przekaznikow): czas resetu, maks. wylaczenie czasowe, kanal uzywany, kanal krytyczny. Zapis hurtowy.
// Nazwa i opis kanalu zostaja na stronie "Edytuj" (link w tabeli).
// =====================================================================================
static bool mdParseNum(const String &s, long lo, long hi, int &out) {
  if (!s.length() || s.length() > 5) return false;
  for (size_t i = 0; i < s.length(); i++) if (s[i] < '0' || s[i] > '9') return false;
  long v = s.toInt();
  if (v < lo || v > hi) return false;
  out = (int)v;
  return true;
}

void sendModbusTimesPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Czasy i limity Modbus");
  client.println("<div style='max-width:1100px; margin:0; display:flex; flex-direction:column; gap:22px;'>");
  client.println("<form method='POST' action='/modbus/times' onsubmit=\"return confirm('Zapisać czasy i limity kanałów Modbus?');\" style='display:flex; flex-direction:column; gap:22px;'>");
  client.println("<section style='background:#161b22; border-radius:12px; padding:24px 26px; display:flex; flex-direction:column; gap:14px;'>");
  client.println("<div style='display:flex; justify-content:space-between; align-items:baseline; flex-wrap:wrap; gap:8px;'>"
                 "<h2 style='margin:0; font-size:18px; color:#f3f4f6;'>Czasy i limity – osobno dla każdego kanału MD20002</h2>"
                 "<a href='/modbus' style='font-size:13px;'>← Sterowanie kanałami</a></div>");
  client.println("<p style='margin:0; color:#9ca3af; font-size:13px; line-height:1.5;'>Każdy kanał działa jak osobne urządzenie. <b>Czas resetu</b> – na ile sekund przekaźnik odcina zasilanie przy resecie "
                 "(z panelu i z nadzoru ping). <b>Maks. wyłączenie</b> – najdłuższe wyłączenie czasowe; potem kanał wraca sam. "
                 "<b>Krytyczny</b> – zasila sprzęt, przez który łączysz się z PowerReset (switch, router, modem): dozwolony tylko reset. Nazwa (do 40 znaków) i opis (do 200 znaków – np. miejsce, szafa, urządzenie) są w pierwszej kolumnie.</p>");
  if (!prModbusEnabled())
    client.println("<p style='margin:0; color:#fdba74; font-size:13px;'>Modbus jest wyłączony – ustawienia zapiszą się, ale kanały zadziałają dopiero po jego włączeniu w <a href='/modbus/settings'>Ustawieniach Modbus</a>.</p>");

  client.println("<div style='overflow-x:auto; border:1px solid #222b36; border-radius:9px;'>");
  client.println("<table style='width:100%; min-width:900px; border-collapse:collapse; font-size:14px; margin:0;'>");
  client.println("<thead><tr style='background:#1c2530;'>"
                 "<th scope='col' style='text-align:left; padding:10px 12px; color:#f3f4f6;'>Kanał – nazwa i opis</th>"
                 "<th scope='col' style='text-align:left; padding:10px 12px; color:#f3f4f6;'>Czas resetu<div style='font-weight:400; color:#9ca3af; font-size:12px;'>" + String(PR_MD_RESET_MIN) + " s – " + String(PR_MD_RESET_MAX / 60) + " min</div></th>"
                 "<th scope='col' style='text-align:left; padding:10px 12px; color:#f3f4f6;'>Maks. wyłączenie czasowe<div style='font-weight:400; color:#9ca3af; font-size:12px;'>" + String(PR_MD_OFF_MIN) + " min – " + String(PR_MD_OFF_MAX / 60) + " h</div></th>"
                 "<th scope='col' style='text-align:center; padding:10px 12px; color:#f3f4f6;'>Używany</th>"
                 "<th scope='col' style='text-align:center; padding:10px 12px; color:#f3f4f6;'>Krytyczny</th></tr></thead><tbody>");
  for (int i = 0; i < mdN(); i++) {
    const MdCh &c = g_md[i];
    String n = String(i + 1);
    client.print(String("<tr style='border-top:1px solid #222b36;") + (i % 2 ? " background:#12161c;" : "") + "'>");
    client.print("<th scope='row' style='text-align:left; padding:9px 12px; font-weight:400; min-width:330px; vertical-align:top;'>"
                 "<div style='display:flex; gap:8px; align-items:center;'><b style='color:#f3f4f6;'>CH" + n + "</b>"
                 "<input type='text' name='nm" + n + "' maxlength='40' value='" + prHtml(c.name) + "' placeholder='nazwa (do 40 znaków)' aria-label='CH" + n + " – nazwa' style='flex:1; min-width:0;'></div>"
                 "<textarea name='ds" + n + "' maxlength='200' rows='2' placeholder='opis (do 200 znaków)' aria-label='CH" + n + " – opis' style='width:100%; margin-top:6px;'>" + prHtml(c.desc) + "</textarea></th>");
    client.print("<td style='padding:7px 12px;'><input type='number' name='rs" + n + "' value='" + String(c.resetSec) + "' min='" + String(PR_MD_RESET_MIN) + "' max='" + String(PR_MD_RESET_MAX) +
                 "' required data-def='" + String(PR_MD_RESET_DEF) + "' data-k='s' aria-label='CH" + n + " – czas resetu' style='width:86px;'> <span style='color:#9ca3af; font-size:12px;'>s</span>"
                 "<div id='h_rs" + n + "' style='color:#fcd34d; font-size:12px; min-height:15px; margin-top:2px;'></div></td>");
    client.print("<td style='padding:7px 12px;'><input type='number' name='mo" + n + "' value='" + String(c.maxOffMin) + "' min='" + String(PR_MD_OFF_MIN) + "' max='" + String(PR_MD_OFF_MAX) +
                 "' required data-def='" + String(PR_MD_OFF_DEF) + "' data-k='m' aria-label='CH" + n + " – maks. wyłączenie' style='width:86px;'" + (c.critical ? " disabled" : "") +
                 "> <span style='color:#9ca3af; font-size:12px;'>min</span><div id='h_mo" + n + "' style='color:#fcd34d; font-size:12px; min-height:15px; margin-top:2px;'></div></td>");
    client.print("<td style='padding:7px 12px; text-align:center;'><input type='checkbox' name='used" + n + "' value='1' aria-label='CH" + n + " – używany'" + (c.used ? " checked" : "") + "></td>");
    client.println("<td style='padding:7px 12px; text-align:center;'><input type='checkbox' name='crit" + n + "' value='1' aria-label='CH" + n + " – krytyczny'" + (c.critical ? " checked" : "") + "></td></tr>");
  }
  client.println("</tbody></table></div>");
  client.println("<p style='margin:0; color:#9ca3af; font-size:13px;'>Pola z żółtą ramką różnią się od wartości domyślnych (reset " + mdDur(PR_MD_RESET_DEF) + ", maks. wyłączenie " + mdDur((uint32_t)PR_MD_OFF_DEF * 60UL) +
                 "). Przy kanale krytycznym maks. wyłączenie nie obowiązuje. „Kopiuj CH1” przenosi czasy i opis (np. wspólne miejsce), ale nie nazwy i nie „używany”/„krytyczny”. Zaznaczenie „Krytyczny” skraca trwające wyłączenie czasowe do czasu resetu, a wyłączenie na stałe cofa.</p>");
  client.println("<div style='display:flex; flex-wrap:wrap; gap:10px; align-items:center;'>");
  client.println("<button class='prim' type='submit'>Zapisz ustawienia</button>"
                 "<button type='button' onclick='mdCopy1()'>Kopiuj CH1 do wszystkich (czasy i opis)</button>"
                 "<span id='copyMsg' style='color:#fcd34d; font-size:13px;'></span></div>");
  client.println("</section>");
  client.println("</form>");
  client.println("<form method='POST' action='/modbus/times/reset' onsubmit=\"return confirm('Przywrócić domyślne czasy we WSZYSTKICH " + String(g_mdCount) + " kanałach?\\n\\nReset: " + mdDur(PR_MD_RESET_DEF) +
                 "\\nMaks. wyłączenie: " + mdDur((uint32_t)PR_MD_OFF_DEF * 60UL) + "\\n\\nNazwy, opisy, „używany” i „krytyczny” zostają bez zmian.');\">"
                 "<button class='danger' type='submit'>Przywróć domyślne wartości</button></form>");
  client.println(F(R"JS(<script>
function mdFs(s){s=parseInt(s)||0;if(s<=120)return s+' s';var m=Math.floor(s/60),r=s%60;return m+' min'+(r?' '+r+' s':'');}
function mdFm(m){m=parseInt(m)||0;if(m<60)return m+' min';var h=Math.floor(m/60),r=m%60;return h+' h'+(r?' '+r+' min':'');}
function mdUpd(){var a=document.querySelectorAll('input[data-def]');for(var i=0;i<a.length;i++){var e=a[i],v=parseInt(e.value)||0,d=v!=parseInt(e.getAttribute('data-def'));
var bad=!e.disabled&&((e.value==='')||v<parseInt(e.min)||v>parseInt(e.max));
e.style.borderColor=bad?'#b91c1c':(d?'#f59e0b':'#334155');e.style.color=d?'#fcd34d':'#e5e7eb';e.style.opacity=e.disabled?'0.45':'1';
var h=document.getElementById('h_'+e.name);if(h)h.textContent=e.disabled?'nie dotyczy':(e.getAttribute('data-k')=='s'?(v>120?'= '+mdFs(v):''):(v>=60?'= '+mdFm(v):''));}}
function mdCrit(e){var n=e.name.substring(4),m=document.getElementsByName('mo'+n)[0];if(m)m.disabled=e.checked;mdUpd();}
function mdCopy1(){if(!confirm('Skopiować czas resetu, maks. wyłączenie i OPIS z CH1 do wszystkich kanałów? Nazwy kanałów zostają. (zapis dopiero po kliknięciu Zapisz)'))return;
var f=['rs','mo','ds'];for(var i=0;i<f.length;i++){var v=document.getElementsByName(f[i]+'1')[0].value;for(var k=2;k<=16;k++){var e=document.getElementsByName(f[i]+k)[0];if(e)e.value=v;}}
mdUpd();document.getElementById('copyMsg').textContent='Skopiowano – kliknij „Zapisz ustawienia”.';}
document.addEventListener('input',mdUpd);
(function(){var c=document.querySelectorAll('input[type=checkbox][name^=crit]');for(var i=0;i<c.length;i++)c[i].addEventListener('change',function(){mdCrit(this);});})();
mdUpd();</script>)JS"));
  client.println("</div>");
  sendCommonHtmlFooter(client);
}

static bool mdHasParam(const String &body, const String &name) {   // v2.40: czy pole w ogole przyszlo (puste != brak)
  String key = name + "=";
  int p = 0;
  while (true) {
    p = body.indexOf(key, p);
    if (p < 0) return false;
    if (p == 0 || body[p - 1] == '&') return true;
    p += key.length();
  }
}

void handleModbusTimes_POST(HttpConn &client, const String &body) {
  int rs[PR_MD_CH], mo[PR_MD_CH];
  bool cr[PR_MD_CH], us[PR_MD_CH];
  String err;
  for (int i = 0; i < mdN(); i++) {
    String n = String(i + 1);
    const MdCh &c = g_md[i];
    cr[i] = mdParam(body, "crit" + n) == "1";
    us[i] = mdParam(body, "used" + n) == "1";
    if (!mdParseNum(mdParam(body, "rs" + n), PR_MD_RESET_MIN, PR_MD_RESET_MAX, rs[i]))
      err += "CH" + n + ": czas resetu musi być liczbą " + String(PR_MD_RESET_MIN) + "–" + String(PR_MD_RESET_MAX) + " s. ";
    String m = mdParam(body, "mo" + n);
    if (!m.length() && cr[i]) mo[i] = c.maxOffMin;                       // pole wylaczone przy kanale krytycznym - bez zmian
    else if (!mdParseNum(m, PR_MD_OFF_MIN, PR_MD_OFF_MAX, mo[i]))
      err += "CH" + n + ": maks. wyłączenie musi być liczbą " + String(PR_MD_OFF_MIN) + "–" + String(PR_MD_OFF_MAX) + " min. ";
  }
  if (err.length()) { sendHttpError(client, "400 Bad Request", "Nic nie zapisano – popraw wartości. " + err); return; }
  int changed = 0;
  for (int i = 0; i < mdN(); i++) {
    MdCh &c = g_md[i];
    String n = String(i + 1);
    String nm = mdHasParam(body, "nm" + n) ? prCleanText(mdParam(body, "nm" + n), PR_MD_NAME_BYTES) : c.name;   // brak pola = bez zmian
    String ds = mdHasParam(body, "ds" + n) ? prCleanText(mdParam(body, "ds" + n), PR_MD_DESC_BYTES) : c.desc;
    bool diff = c.resetSec != rs[i] || c.maxOffMin != mo[i] || c.critical != cr[i] || c.used != us[i] || c.name != nm || c.desc != ds;
    c.name = nm;
    c.desc = ds;
    c.resetSec = (uint16_t)rs[i];
    c.maxOffMin = (uint16_t)mo[i];
    c.used = us[i];
    c.critical = cr[i];
    if (c.critical && c.mode == MD_TIMED_OFF) c.until = millis() + (unsigned long)c.resetSec * 1000UL;   // jak w "Edytuj"
    if (c.critical && c.mode == MD_PERM_OFF) { c.mode = MD_POWERED; c.until = 0; mdSavePerm(); g_dirty = true; }
    mdSaveChannel(i);
    if (diff) {
      changed++;
      addLog("[INFO] MD20002 CH" + String(i + 1) + ": zapisano ustawienia (nazwa: " + (c.name.length() ? c.name : String("-")) + ", opis " + String(c.desc.length()) + " B) - reset " + String(c.resetSec) + " s, maks. wylaczenie " + String(c.maxOffMin) + " min" +
             (c.critical ? ", KRYTYCZNY" : "") + (c.used ? "" : ", nieuzywany") + " - " + client.remoteIP().toString());
    }
  }
  if (!changed) addLog("[INFO] MD20002: czasy i limity zapisane bez zmian - " + client.remoteIP().toString());
  mdRedirect(client, "/modbus/times");
}

void handleModbusTimesReset_POST(HttpConn &client) {
  for (int i = 0; i < mdN(); i++) {
    g_md[i].resetSec = PR_MD_RESET_DEF;
    g_md[i].maxOffMin = PR_MD_OFF_DEF;
    mdSaveChannel(i);
  }
  addLog("[INFO] MD20002: przywrocono domyslne czasy (reset " + String(PR_MD_RESET_DEF) + " s, maks. wylaczenie " + String(PR_MD_OFF_DEF) + " min) we wszystkich kanalach - " + client.remoteIP().toString());
  mdRedirect(client, "/modbus/times");
}

void sendModbusEditPage_GET(HttpConn &client, const String &requestLine) {
  int ch = getParamValue(requestLine, "ch").toInt();
  if (ch < 1 || ch > mdN()) { sendHttpError(client, "400 Bad Request", "Zły numer kanału."); return; }
  const MdCh &c = g_md[ch - 1];
  String n = String(ch);
  sendCommonHtmlHeader(client, "Modbus RS485 – CH" + n);
  sendMainContainerBegin(client, "Modbus – kanał CH" + n);
  client.println("<form method='POST' action='/modbus/edit' onsubmit=\"return confirm('Zapisać ustawienia kanału CH" + n + "?');\" style='max-width:620px;'>");
  client.println("<input type='hidden' name='ch' value='" + n + "'>");
  client.println("<label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Nazwa (na kafelku, do 40 znaków)</label>");
  client.println("<input type='text' name='name' maxlength='40' value='" + prHtml(c.name) + "' style='width:100%;margin-bottom:14px;'>");
  client.println("<label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Opis (do 200 znaków – np. miejsce, urządzenie, szafa)</label>");
  client.println("<textarea name='desc' maxlength='200' rows='3' style='width:100%;margin-bottom:14px;'>" + prHtml(c.desc) + "</textarea>");
  client.println("<div style='display:flex;gap:18px;flex-wrap:wrap;margin-bottom:14px;'>");
  client.println("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Czas resetu [s]</label><input type='number' name='rs' min='" + String(PR_MD_RESET_MIN) +
                 "' max='" + String(PR_MD_RESET_MAX) + "' value='" + String(c.resetSec) + "' style='width:110px;'><div style='color:#9ca3af;font-size:12px;'>" +
                 String(PR_MD_RESET_MIN) + "–" + String(PR_MD_RESET_MAX) + " s</div></div>");
  client.println("<div><label style='display:block;margin-bottom:4px;color:#cbd5e1;'>Maks. wyłączenie czasowe [min]</label><input type='number' name='mo' min='" + String(PR_MD_OFF_MIN) +
                 "' max='" + String(PR_MD_OFF_MAX) + "' value='" + String(c.maxOffMin) + "' style='width:110px;'><div style='color:#9ca3af;font-size:12px;'>" +
                 String(PR_MD_OFF_MIN) + "–" + String(PR_MD_OFF_MAX) + " min (8 h)</div></div>");
  client.println("</div>");
  client.print("<label style='display:flex;gap:10px;align-items:center;margin-bottom:8px;'><input type='checkbox' name='used' value='1'");
  if (c.used) client.print(" checked");
  client.println("> Kanał używany <span style='color:#9ca3af;'>(nieużywane są przygaszone)</span></label>");
  client.print("<label style='display:flex;gap:10px;align-items:flex-start;margin-bottom:16px;'><input type='checkbox' name='crit' value='1'");
  if (c.critical) client.print(" checked");
  client.println("> <span><b>Kanał krytyczny</b> <span style='color:#9ca3af;'>– zasila sprzęt, przez który łączysz się z PowerReset (switch, router, modem). "
                 "Dozwolony tylko reset; bez wyłączania czasowego i na stałe.</span></span></label>");
  client.println("<button class='prim' type='submit'>Zapisz</button> <a class='btn' href='/modbus'>Anuluj</a></form>");
  client.println("</div>");
  sendCommonHtmlFooter(client);
}

// =====================================================================================
// v2.46: API i tresc zakladki "Modbus" strony "Stan systemu"
// =====================================================================================
void sendApiMdStats(HttpConn &client) {
  client.println("HTTP/1.1 200 OK");
  client.println("Content-Type: application/json");
  client.println("Cache-Control: no-store");
  client.println("Connection: close");
  client.println();
  String j = "{\"en\":" + String(g_mdEnabled ? 1 : 0) + ",\"link\":" + String(g_link) +
             ",\"up\":" + String(g_stUp) + ",\"down\":" + String(g_stDown) + ",\"drops\":" + String(g_stDrops) +
             ",\"ok\":" + String(g_mdOk) + ",\"err\":" + String(g_mdErr) + ",\"to\":" + String(g_mdTimeout) +
             ",\"crc\":" + String(g_mdCrcBad) + ",\"fix\":" + String(g_fixCount) + ",\"ch\":[";
  client.print(j);
  for (int i = 0; i < mdN(); i++) {
    const MdSt &s = g_st[i];
    String e = String(i ? "," : "") + "{\"m\":" + String(g_md[i].mode) + ",\"a\":" + String(s.man) + ",\"b\":" + String(s.aut) +
               ",\"o\":" + String(s.offs) + ",\"s\":" + String(s.offSec) + ",\"e\":" + String(s.lastEpoch) + ",\"k\":" + String(s.kind) + "}";
    client.print(e);
  }
  client.println("]}");
}

void handleMdStatsReset_POST(HttpConn &client) {
  prMdStatsReset();
  addLog("[INFO] Wyzerowano statystyki Modbus - " + client.remoteIP().toString());
  client.println("HTTP/1.1 200 OK\r\nConnection: close\r\n\r\nOK");
}

void prSysModbusBody(HttpConn &client) {
  client.println("<div id='mdsWrap' style='color:#e5e7eb;'>");
  client.println("<style>.mdsT{width:100%;border-collapse:collapse;margin:0 0 12px 0}.mdsT td,.mdsT th{border:1px solid #222b36;padding:7px 9px;font-size:.99em}"
                 ".mdsT th{background:#1c2530;color:#9ca3af;font-weight:600;text-align:center}.mdsT td.n{text-align:center}"
                 ".mdsK td:first-child{color:#9ca3af;white-space:nowrap;width:260px}.mdsK td{border-bottom:1px solid #1f2630;border-left:0;border-right:0;border-top:0}</style>");
  client.println("<div style='background:#12161c;border:1px solid #222b36;border-radius:12px;padding:16px 14px 6px 14px;margin-bottom:14px;'>"
                 "<h3 style='color:#f3f4f6;font-size:1.09em;margin:0 0 12px 0;font-weight:600;'>Moduł MD20002 i linia RS485</h3>"
                 "<table class='mdsT mdsK'>"
                 "<tr><td>Stan</td><td id='mdsState'>…</td></tr>"
                 "<tr><td>Czas łączności (online)</td><td id='mdsOnline'>…</td></tr>"
                 "<tr><td>Zaniki łączności</td><td id='mdsDrops'>…</td></tr>"
                 "<tr><td>Ramki od restartu: OK / błędne / brak odp. / zły CRC</td><td id='mdsFrames'>…</td></tr>"
                 "<tr><td>Jakość linii (błędne ramki)</td><td id='mdsQual'>…</td></tr>"
                 "<tr><td>Korekty niezgodnego stanu od restartu</td><td id='mdsFix'>…</td></tr>"
                 "</table></div>");
  client.println("<div style='background:#12161c;border:1px solid #222b36;border-radius:12px;padding:16px 14px 10px 14px;margin-bottom:14px;'>"
                 "<h3 style='color:#f3f4f6;font-size:1.09em;margin:0 0 12px 0;font-weight:600;'>Kanały CH1–CH" + String(g_mdCount) + "</h3>"
                 "<table class='mdsT'><thead><tr><th>#</th><th>Nazwa</th><th>Resety ręczne</th><th>Resety automatyczne</th>"
                 "<th>Wyłączenia czasowe</th><th>Czas bez zasilania</th><th>Ostatni reset</th></tr></thead><tbody id='mdsRows'>");
  int hidden = 0;
  for (int i = 0; i < mdN(); i++) {
    const MdCh &c = g_md[i];
    String n = String(i + 1);
    if (!c.used) { hidden++; continue; }   // nieuzywane kanaly (Czasy i limity Modbus) nie zasmiecaja tabeli
    client.print("<tr data-i='" + String(i) + "'><td class='n'>CH" + n + "</td><td>" + (c.name.length() ? prHtml(c.name) : String("–")) + "</td>"
                 "<td class='n' data-f='a'>…</td><td class='n' data-f='b'>…</td><td class='n' data-f='o'>…</td>"
                 "<td class='n' data-f='s'>…</td><td class='n' data-f='e'>…</td></tr>");
  }
  client.println("</tbody></table>");
  if (hidden) client.println("<small style='color:#9ca3af;'>Ukryte kanały nieużywane: " + String(hidden) + " (zmiana w „Czasy i limity”).</small>");
  client.println("<div><small style='color:#9ca3af;'>Liczniki zapisywane w pamięci (przetrwają restart). „Czas bez zasilania” obejmuje reset, wyłączenie czasowe i na stałe. "
                 "Zerowanie: przycisk poniżej albo „Zeruj wszystkie statystyki” w zakładce Statystyki.</small></div></div>");
  client.println("<div style='text-align:center;margin-top:6px;'><button class='danger' type='button' id='mdsReset'>Zeruj statystyki Modbus</button></div>");
  client.println(F(R"JS(<script>
(function(){
function dur(t){t=Math.floor(t||0);var d=Math.floor(t/86400),h=Math.floor(t%86400/3600),m=Math.floor(t%3600/60),s=t%60;
return (d?d+' d ':'')+(d||h?h+' h ':'')+(d||h||m?m+' min ':'')+(d?'':s+' s');}
function T(id,v){var e=document.getElementById(id);if(e)e.textContent=v;}
function upd(){fetch('/api/mdstats',{cache:'no-store'}).then(function(r){return r.json();}).then(function(d){
var st=!d.en?'WYŁĄCZONY (liczniki zatrzymane)':d.link==1?'WŁĄCZONY · ONLINE':d.link==2?'WŁĄCZONY · BRAK ODPOWIEDZI':'WŁĄCZONY · SPRAWDZAM…';
T('mdsState',st);
var tot=d.up+d.down;T('mdsOnline',dur(d.up)+(tot>0?' ('+(d.up*100/tot).toFixed(1)+' % czasu pracy modułu w nadzorze)':''));
T('mdsDrops',d.drops+(d.down>0?', łącznie bez odpowiedzi: '+dur(d.down):''));
T('mdsFrames',d.ok+' / '+d.err+' / '+d.to+' / '+d.crc);
var q=d.ok+d.err;T('mdsQual',q>0?(d.err*1000/q).toFixed(1)+' ‰ błędnych z '+q+' zapytań':'brak danych');
T('mdsFix',d.fix);
var rows=document.querySelectorAll('#mdsRows tr');
for(var i=0;i<rows.length;i++){var c=d.ch[+rows[i].getAttribute('data-i')];if(!c)continue;
var f=rows[i].querySelectorAll('td[data-f]');
f[0].textContent=c.a;f[1].textContent=c.b;f[2].textContent=c.o;f[3].textContent=c.s?dur(c.s):'0 s';
f[4].textContent=c.e?new Date(c.e*1000).toLocaleString('pl-PL')+' ('+(c.k==2?'automat':'ręczny')+')':(c.a+c.b>0?'czas nieznany':'brak');}
}).catch(function(){});}
var b=document.getElementById('mdsReset');
if(b)b.onclick=function(){if(!confirm('Wyzerować statystyki Modbus (resety, czasy, zaniki łączności)?'))return;
var x=new XMLHttpRequest();x.onreadystatechange=function(){if(x.readyState==4&&x.status==200)upd();};x.open('POST','/resetMdStats',true);x.send();};
window.mdsUpd=upd;upd();if(typeof prPoll==='function')prPoll(function(){var w=document.getElementById('tab-modbus');if(w&&w.style.display!=='none')upd();},5000);
})();
</script>)JS"));
  client.println("</div>");
}
