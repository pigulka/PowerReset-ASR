# PowerReset ASR

**PowerReset ASR** (Automatic System Restart) to sterownik oparty na **ESP32 + Ethernet W5500**, który pilnuje urządzeń w sieci i zdalnie je restartuje (odcina i przywraca zasilanie przekaźnikiem). Pracuje bez nadzoru, jest zarządzany przez przeglądarkę (panel po polsku, HTTPS) i można go aktualizować zdalnie.

**Aktualna wersja: 2.64** (2026-12-02). Pełna historia: [CHANGELOG.md](CHANGELOG.md).

## Co potrafi

- **4 wejścia i 4 przekaźniki** – automatyczny reset po awarii wejścia, osobne czasy dla każdego kanału (oczekiwanie, reset, rozruch, maks. liczba resetów, auto-off), tryb parami, ręczne sterowanie, opisy i nazwy kanałów.
- **Nadzór ping (ICMP)** – do 16 adresów, okno godzin, powtórki, limit prób; brak odpowiedzi resetuje wskazany kanał. **Watchdog sieci** restartuje samo ESP32 po kilku nieudanych kontrolach z rzędu.
- **Opcjonalny moduł Modbus RTU (RS485)** – MODIG MD20002 (16 przekaźników) albo moduł standardowy (FC01 + FC05), 1–16 kanałów; podłączenie przez konwerter HW-519. Reset i wyłączenie czasowe kanałów wracają same, jest statystyka resetów, zaników łączności i jakości linii.
- **Czas** – NTP (serwer główny + 2 zapasowe, strefa czasowa, odstęp synchronizacji od 1 do 24 h, ostatnia próba i stan serwerów), czas z przeglądarki, gdy NTP jest niedostępne.
- **Strona główna** ze stanem kanałów i paskiem „Wymaga uwagi” (awarie wejść, ping, Modbus, blokady logowania, ważność certyfikatu, restarty, pamięć, NTP).
- **Dziennik zdarzeń** w SPIFFS, kopie i podgląd logów, historia logowań, stan systemu (diagnostyka, watchdog, statystyki).
- **Aktualizacja OTA z przeglądarki** z trybem próby: po wgraniu nowa wersja potwierdza się sama po ruchu z sieci, w przeciwnym razie urządzenie wraca do poprzedniej wersji.
- **Serwery logów** – opcjonalne wysyłanie wpisów dziennika na osobne serwery pod wskazane adresy IP (do 7; syslog RFC 5424 przez UDP albo TCP, port domyślnie 514, osobny protokół i poziom wpisów dla każdego serwera). TCP działa nieblokująco, więc brak serwera nie zatrzymuje sterownika. Domyślnie wyłączone.
- **Kopia ustawień** i **reset fabryczny** (przycisk BOOT przez 10 s).

## Bezpieczeństwo

- Wymuszony **HTTPS** (mbedTLS); każde urządzenie ma własny certyfikat ECDSA P-256 generowany na miejscu (pobierany z `/device.crt`). Można wgrać wspólny certyfikat z własnego urzędu CA. Nowe certyfikaty są ważne do 2054 r., a panel ostrzega 90 dni przed końcem ważności.
- Logowanie sesyjne (cookie HttpOnly / Secure / SameSite=Strict, 30 min bez aktywności wylogowuje), hasło przechowywane jako skrót PBKDF2-SHA256.
- Blokada prób logowania per adres IP oraz limit globalny z alarmem w panelu.
- Kontrola Origin/Referer przy POST, nagłówki bezpieczeństwa, biała lista plików logów, krótkie limity czasu połączeń.
- Brak połączeń do chmury; urządzenie wysyła tylko NTP, ping do skonfigurowanych adresów, ruch ARP/DNS oraz (jeśli włączysz) logi na wskazane serwery logów (do 7). Telnet i TFT zostały usunięte w wersji 2.02–2.03.
- Zalecane: osobny VLAN i ograniczenie dostępu do portów 80/443 po stronie sieci; przy włączonych serwerach logów przepuścić UDP lub TCP na ich porty. Hasło fabryczne trzeba zmienić po pierwszym uruchomieniu.

## Wymagania sprzętowe

- ESP32-WROOM-32D
- moduł Ethernet W5500 (SPI)
- 4 przekaźniki i 4 wejścia cyfrowe (transoptory), przycisk BOOT do resetu fabrycznego
- opcjonalnie: MODIG MD20002 (lub inny moduł Modbus) + konwerter RS485 HW-519
- zasilanie: przetwornica (np. 48 V → 5 V)

## Struktura repozytorium

| Ścieżka | Zawartość |
|---|---|
| `PowerReset/` | **aktualny szkic Arduino (v2.64)** – otwórz `PowerReset.ino`; numer wersji tylko w `version.h` |
| `Firmware/` | gotowe pliki `.bin` do wgrania przez panel (Firmware → OTA); najnowszy: `PowerReset_v2_64.ino.bin` |
| `CHANGELOG.md` | historia zmian od 1.99 Beta3 do 2.64 |
| `PowerReset_v1_57.ino`, `PowerReset_v1_93.ino` i pliki `.h` / `.cpp` w katalogu głównym | archiwum starej linii 1.x (nie używać do nowych wdrożeń) |

## Budowanie

- Arduino IDE, rdzeń **esp32 3.3.x** (testowane na 3.3.10), płytka ESP32 Dev Module.
- Schemat partycji: **domyślny** (aplikacja 1 310 720 B). **Plik `.bin` nie może przekroczyć 1 310 720 B (0x140000)** – większy nie wgra się przez OTA (przerywa się przy ok. 9%). v2.64 ma 1 302 384 B.
- Szkic ma wiele plików: skopiuj cały folder `PowerReset/` i otwórz `PowerReset.ino`.

## Instalacja i aktualizacja

1. Pierwsze wgranie przez USB (Arduino IDE) albo gotowy `.bin` z `Firmware/`.
2. Kolejne wersje: panel → **Firmware** → wybierz plik `.bin` (wymaga hasła). Aktualizacja nie zmienia ustawień sieci.
3. Reset fabryczny: przytrzymaj **BOOT** 10 s → IP `10.227.1.1`, login `admin`, hasło `1234` (brama, maska i MAC bez zmian). Po przywróceniu od razu ustaw własne hasło.
