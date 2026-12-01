// =====================================================================================
// tls_cert.h - H2: certyfikat HTTPS generowany na ESP32 (ECDSA P-256, SAN = IP urzadzenia)
// =====================================================================================
// Ten sam kod co w prototypie H0 (sprawdzony na plytce i w OpenSSL). Certyfikat i klucz
// trzymane w NVS (przestrzen "tls": crt, key, ip). Nowy certyfikat tylko gdy zmieni sie IP.
// =====================================================================================
#pragma once
#include <Arduino.h>
#include <IPAddress.h>
#include <Preferences.h>
#include "mbedtls/pk.h"
#include "mbedtls/ecp.h"
#include "mbedtls/ecdsa.h"
#include "mbedtls/x509_crt.h"
#include "mbedtls/entropy.h"
#include "mbedtls/ctr_drbg.h"
#include "mbedtls/oid.h"
#include "mbedtls/error.h"
#include "esp_random.h"

inline uint32_t g_tlsCertGenMs = 0;
inline String g_tlsCertPem;
inline String g_tlsKeyPem;

inline bool tlsGenerateCert(const IPAddress &ip, String &outCert, String &outKey) {
  uint32_t t0 = millis();
  mbedtls_pk_context key;
  mbedtls_entropy_context entropy;
  mbedtls_ctr_drbg_context drbg;
  mbedtls_x509write_cert crt;
  mbedtls_pk_init(&key);
  mbedtls_entropy_init(&entropy);
  mbedtls_ctr_drbg_init(&drbg);
  mbedtls_x509write_crt_init(&crt);
  bool ok = false;
  unsigned char *buf = (unsigned char *)malloc(2048);
  int rc;
  char subject[96];
  uint8_t ipBytes[4] = { ip[0], ip[1], ip[2], ip[3] };
  uint8_t serial[8];
  mbedtls_x509_san_list san;

  if (!buf) goto done;
  if ((rc = mbedtls_ctr_drbg_seed(&drbg, mbedtls_entropy_func, &entropy, (const unsigned char *)"powerreset-tls", 14)) != 0) goto fail;
  if ((rc = mbedtls_pk_setup(&key, mbedtls_pk_info_from_type(MBEDTLS_PK_ECKEY))) != 0) goto fail;
  if ((rc = mbedtls_ecp_gen_key(MBEDTLS_ECP_DP_SECP256R1, mbedtls_pk_ec(key), mbedtls_ctr_drbg_random, &drbg)) != 0) goto fail;

  snprintf(subject, sizeof(subject), "CN=PowerReset %s,O=PowerReset", ip.toString().c_str());
  mbedtls_x509write_crt_set_version(&crt, MBEDTLS_X509_CRT_VERSION_3);
  mbedtls_x509write_crt_set_md_alg(&crt, MBEDTLS_MD_SHA256);
  mbedtls_x509write_crt_set_subject_key(&crt, &key);
  mbedtls_x509write_crt_set_issuer_key(&crt, &key);
  if ((rc = mbedtls_x509write_crt_set_subject_name(&crt, subject)) != 0) goto fail;
  if ((rc = mbedtls_x509write_crt_set_issuer_name(&crt, subject)) != 0) goto fail;
  esp_fill_random(serial, sizeof(serial));
  serial[0] &= 0x7F;  // dodatni numer seryjny
  if ((rc = mbedtls_x509write_crt_set_serial_raw(&crt, serial, sizeof(serial))) != 0) goto fail;
  // Waznosc nie zalezy od zegara ESP (przegladarka sprawdza wlasnym zegarem).
  if ((rc = mbedtls_x509write_crt_set_validity(&crt, "20250101000000", "20541231235959")) != 0) goto fail;
  if ((rc = mbedtls_x509write_crt_set_basic_constraints(&crt, 0, -1)) != 0) goto fail;
  if ((rc = mbedtls_x509write_crt_set_key_usage(&crt, MBEDTLS_X509_KU_DIGITAL_SIGNATURE)) != 0) goto fail;
  if ((rc = mbedtls_x509write_crt_set_subject_key_identifier(&crt)) != 0) goto fail;
  {
    // Rozszerzone uzycie klucza: serverAuth (wymagane przez przegladarki)
    mbedtls_asn1_sequence eku;
    memset(&eku, 0, sizeof(eku));
    eku.buf.tag = MBEDTLS_ASN1_OID;
    eku.buf.p = (unsigned char *)MBEDTLS_OID_SERVER_AUTH;
    eku.buf.len = MBEDTLS_OID_SIZE(MBEDTLS_OID_SERVER_AUTH);
    if ((rc = mbedtls_x509write_crt_set_ext_key_usage(&crt, &eku)) != 0) goto fail;
  }
  memset(&san, 0, sizeof(san));
  san.node.type = MBEDTLS_X509_SAN_IP_ADDRESS;
  san.node.san.unstructured_name.tag = MBEDTLS_ASN1_CONTEXT_SPECIFIC | MBEDTLS_X509_SAN_IP_ADDRESS;
  san.node.san.unstructured_name.p = ipBytes;
  san.node.san.unstructured_name.len = 4;
  san.next = NULL;
  if ((rc = mbedtls_x509write_crt_set_subject_alternative_name(&crt, &san)) != 0) goto fail;

  memset(buf, 0, 2048);
  if ((rc = mbedtls_x509write_crt_pem(&crt, buf, 2048, mbedtls_ctr_drbg_random, &drbg)) != 0) goto fail;
  outCert = String((char *)buf);
  memset(buf, 0, 2048);
  if ((rc = mbedtls_pk_write_key_pem(&key, buf, 2048)) != 0) goto fail;
  outKey = String((char *)buf);
  ok = true;
  g_tlsCertGenMs = millis() - t0;
  Serial.printf("[TLS] Wygenerowano certyfikat ECDSA P-256 dla %s w %lu ms\n", ip.toString().c_str(), (unsigned long)g_tlsCertGenMs);
  goto done;

fail:
  {
    char err[100];
    mbedtls_strerror(rc, err, sizeof(err));
    Serial.printf("[TLS] Blad generowania certyfikatu: -0x%04X %s\n", -rc, err);
  }
done:
  if (buf) { memset(buf, 0, 2048); free(buf); }
  mbedtls_x509write_crt_free(&crt);
  mbedtls_pk_free(&key);
  mbedtls_ctr_drbg_free(&drbg);
  mbedtls_entropy_free(&entropy);
  return ok;
}

// v2.12: zrodlo certyfikatu: "own" = wygenerowany przez urzadzenie (samopodpisany),
// "ca" = wgrany narzedziem PowerReset-Certyfikaty.ps1 (podpisany wspolnym urzedem CA).
inline String g_tlsSource = "own";
inline String g_tlsPendingCert, g_tlsPendingKey;   // podmiana poza polaczeniem TLS
inline volatile bool g_tlsPending = false;

// Wczytuje certyfikat z NVS albo generuje nowy dla podanego IP. Zwraca true, gdy HTTPS gotowe.
inline bool tlsLoadOrCreateCert(const IPAddress &ip) {
  Preferences p;
  p.begin("tls", false);
  String savedIp = p.getString("ip", "");
  g_tlsCertPem = p.getString("crt", "");
  g_tlsKeyPem = p.getString("key", "");
  g_tlsSource = p.getString("src", "own");
  bool ok = true;
  if (g_tlsCertPem.length() < 100 || g_tlsKeyPem.length() < 100 || savedIp != ip.toString()) {
    if (g_tlsSource == "ca" && savedIp != ip.toString()) {
      Serial.println("[TLS] Certyfikat z CA byl dla " + savedIp + ", a IP to " + ip.toString() + " - wlasny certyfikat (wgraj nowy z CA)");
    }
    Serial.println(F("[TLS] Brak certyfikatu albo zmiana IP - generuje nowy..."));
    ok = tlsGenerateCert(ip, g_tlsCertPem, g_tlsKeyPem);
    if (ok) {
      p.putString("crt", g_tlsCertPem);
      p.putString("key", g_tlsKeyPem);
      p.putString("ip", ip.toString());
      p.putString("src", "own");
      g_tlsSource = "own";
    }
  } else {
    Serial.println(String(F("[TLS] Certyfikat wczytany z NVS (")) + (g_tlsSource == "ca" ? "z CA" : "wlasny") + ")");
  }
  p.end();
  return ok;
}

// v2.12: wyciaga bloki PEM z tekstu (pierwszy blok danego typu)
inline String tlsPemBlock(const String &text, const char *type) {
  String b = String("-----BEGIN ") + type + "-----";
  String e = String("-----END ") + type + "-----";
  int i = text.indexOf(b);
  if (i < 0) return "";
  int j = text.indexOf(e, i);
  if (j < 0) return "";
  String out = text.substring(i, j + e.length());
  out.replace("\r", "");
  return out + "\n";
}

static int tlsRng(void *, unsigned char *out, size_t len) { esp_fill_random(out, len); return 0; }

// v2.12: sprawdza certyfikat + klucz wgrywany z narzedzia. "" = OK, inaczej opis bledu.
// info <- "wystawca …, wazny do …"
inline String tlsCheckInstall(const String &certPem, const String &keyPem, const IPAddress &ip, String &info) {
  mbedtls_x509_crt crt;
  mbedtls_pk_context pk;
  mbedtls_x509_crt_init(&crt);
  mbedtls_pk_init(&pk);
  String err;
  int rc = mbedtls_x509_crt_parse(&crt, (const unsigned char *)certPem.c_str(), certPem.length() + 1);
  if (rc != 0) { err = "certyfikat nieczytelny (" + String(rc) + ")"; goto out; }
  rc = mbedtls_pk_parse_key(&pk, (const unsigned char *)keyPem.c_str(), keyPem.length() + 1, nullptr, 0, tlsRng, nullptr);
  if (rc != 0) { err = "klucz nieczytelny (" + String(rc) + ")"; goto out; }
  rc = mbedtls_pk_check_pair(&crt.pk, &pk, tlsRng, nullptr);
  if (rc != 0) { err = "klucz nie pasuje do certyfikatu"; goto out; }
  {
    // certyfikat musi byc dla IP tego urzadzenia (SAN typu IP)
    bool ipOk = false;
    const mbedtls_x509_sequence *cur = &crt.subject_alt_names;
    while (cur && cur->buf.p) {
      mbedtls_x509_subject_alternative_name san;
      if (mbedtls_x509_parse_subject_alt_name(&cur->buf, &san) == 0) {
        if (san.type == MBEDTLS_X509_SAN_IP_ADDRESS && san.san.unstructured_name.len == 4 &&
            san.san.unstructured_name.p[0] == ip[0] && san.san.unstructured_name.p[1] == ip[1] &&
            san.san.unstructured_name.p[2] == ip[2] && san.san.unstructured_name.p[3] == ip[3]) ipOk = true;
        mbedtls_x509_free_subject_alt_name(&san);
      }
      cur = cur->next;
    }
    if (!ipOk) { err = "certyfikat nie jest wystawiony dla adresu " + ip.toString(); goto out; }
    char dn[160];
    mbedtls_x509_dn_gets(dn, sizeof(dn), &crt.issuer);
    char to[24];
    snprintf(to, sizeof(to), "%04d-%02d-%02d", crt.valid_to.year, crt.valid_to.mon, crt.valid_to.day);
    info = "wystawca: " + String(dn) + ", ważny do " + String(to);
  }
out:
  mbedtls_pk_free(&pk);
  mbedtls_x509_crt_free(&crt);
  return err;
}

// v2.12: zapis wgranego certyfikatu w NVS i podmiana przed nastepnym polaczeniem
inline void tlsStoreInstalled(const String &certPem, const String &keyPem, const IPAddress &ip, const char *src) {
  Preferences p;
  p.begin("tls", false);
  p.putString("crt", certPem);
  p.putString("key", keyPem);
  p.putString("ip", ip.toString());
  p.putString("src", src);
  p.end();
  g_tlsPendingCert = certPem;
  g_tlsPendingKey = keyPem;
  g_tlsSource = src;
  g_tlsPending = true;
}

// v2.61: ile dni zostalo do konca waznosci biezacego certyfikatu (100000 = nieznane / brak czasu)
inline long tlsCertDaysLeft(time_t now) {
  static int s_vy = 0, s_vm = 0, s_vd = 0;
  static size_t s_len = 0;
  static uint32_t s_sig = 0;
  if (now < 1704067200L) return 100000;  // czas jeszcze niepoprawny (< 2024-01-01)
  size_t n = g_tlsCertPem.length();
  uint32_t sig = 0;
  for (size_t i = (n > 64 ? n - 64 : 0); i < n; i++) sig = sig * 131u + (uint8_t)g_tlsCertPem[i];
  if (n != s_len || sig != s_sig || s_vy == 0) {
    mbedtls_x509_crt crt;
    mbedtls_x509_crt_init(&crt);
    int y = 0, m = 0, d = 0;
    if (mbedtls_x509_crt_parse(&crt, (const unsigned char *)g_tlsCertPem.c_str(), n + 1) == 0) {
      y = crt.valid_to.year; m = crt.valid_to.mon; d = crt.valid_to.day;
    }
    mbedtls_x509_crt_free(&crt);
    if (y == 0) return 100000;
    s_vy = y; s_vm = m; s_vd = d; s_len = n; s_sig = sig;
  }
  // dni od 1970-01-01 dla daty konca (algorytm dat cywilnych)
  long yy = s_vy - (s_vm <= 2 ? 1 : 0);
  long era = (yy >= 0 ? yy : yy - 399) / 400;
  long yoe = yy - era * 400;
  long doy = (153L * (s_vm + (s_vm > 2 ? -3 : 9)) + 2) / 5 + s_vd - 1;
  long doe = yoe * 365 + yoe / 4 - yoe / 100 + doy;
  long endDay = era * 146097L + doe - 719468L;
  return endDay - (long)(now / 86400L);
}

// v2.12: opis biezacego certyfikatu do panelu
inline String tlsCertInfo() {
  mbedtls_x509_crt crt;
  mbedtls_x509_crt_init(&crt);
  String out;
  if (mbedtls_x509_crt_parse(&crt, (const unsigned char *)g_tlsCertPem.c_str(), g_tlsCertPem.length() + 1) == 0) {
    char dn[160];
    mbedtls_x509_dn_gets(dn, sizeof(dn), &crt.issuer);
    char to[24];
    snprintf(to, sizeof(to), "%04d-%02d-%02d", crt.valid_to.year, crt.valid_to.mon, crt.valid_to.day);
    out = String(g_tlsSource == "ca" ? "podpisany wspólnym urzędem certyfikacji" : "własny urządzenia (samopodpisany)") +
          " – wystawca: " + String(dn) + ", ważny do " + String(to);
  } else {
    out = "brak / nieczytelny";
  }
  mbedtls_x509_crt_free(&crt);
  return out;
}
