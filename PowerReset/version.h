// =====================================================================================
// version.h - JEDYNE miejsce z numerem wersji PowerReset
// =====================================================================================
// Kolejne wersje: zmien tylko PR_FW_VERSION i PR_FW_DATE (oraz dopisz wpis do historii
// zmian w htmlpages.cpp / data/about.html). Numer trafia wszedzie: panel WWW, stopka,
// /api, log aktualizacji OTA, port szeregowy, Telnet.
//
// Historia (krok -> wersja):
//   1.99_Beta3            - wersja wyjsciowa (audyt)
//   R1..R6, H0..H4, R7     - poprawki bez osobnego numeru (foldery *_R*/H*)
//   2.00 (2026-11-11)      - R1..R7 + H1..H4 + zmiana MAC w panelu
//   2.01 (2026-11-11)      - czas: jeden zegar, NTP bez blokowania, czas z przegladarki
//   2.02 (2026-11-11)      - wejscia INPUT (bez pull-up), usuniety kod TFT i RTC
//   2.03 (2026-11-11)      - haslo jako skrot PBKDF2, limit prob logowania, bez Telnetu
//   2.04 (2026-11-11)      - reset fabryczny BOOT 10 s, kopia ustawien w SPIFFS, walidacja IP
//   2.05 (2026-11-11)      - ochrona przed XSS (etykiety, logi, NTP, nazwy plikow)
//   2.06 (2026-11-11)      - sesja bez wylogowania po 30 min, pasek "brak polaczenia",
//                            stan NTP, OK/AWARIA, numeracja 1-4, rzadsze odpytywanie
//   2.07 (2026-11-12)      - domyslne MAC 02:50:57:01:01:75, brama 10.227.17.1, maska
//                            255.255.255.0 jak w v1.118 (aktualizacja nie zmienia sieci)
//                            WYCOFANA - MAC nadal zmieniany po starcie sterownika
//   2.08 (2026-11-12)      - MAC podawany sterownikowi W5500 przed startem (beginSPI);
//                            usuniete esp_eth_stop/start ze zmiana MAC (lwIP mial stary MAC)
//   2.09 (2026-11-12)      - czytelny wpis o aktualizacji (pisze go stara wersja) + wpis
//                            "Uruchomiono vX (poprzednio: Y)" po starcie nowej wersji
//   2.10 (2026-11-12)      - bezpieczna aktualizacja zdalna: po OTA tryb proby, potwierdzenie
//                            po ruchu z sieci, inaczej powrot do poprzedniej wersji (ota_guard)
//   2.11 (2026-11-12)      - ota_guard: wersja/data PowerReset we wpisach (znacznik PRFWTAG),
//                            zrodlo potwierdzenia (zapytanie + IP / serwer NTP), test powrotu
//   2.12 (2026-11-12)      - wspolny certyfikat HTTPS: POST /tlsInstall (certyfikat z urzedu CA
//                            z narzedzia narzedzia/PowerReset-Certyfikaty.ps1), /tlsReset, info w Sieci
//   2.13 (2026-11-12)      - zakladka "Czas i NTP" (strefa, serwer glowny + 2 zapasowe, synchronizacja),
//                            Firmware: haslo sprawdzane przez urzadzenie + opis zmian w logu,
//                            usuniete martwe "odswiezanie stron" i stara lista UTC-2..UTC+3
//   2.14 (2026-11-12)      - przekazniki: liczba aktywnych naprawde ukrywa/wylacza kanaly, maks. liczba
//                            resetow w Ustawieniach, zapamietane "polaczone sterowanie", potwierdzenia,
//                            wspolne wartosci domyslne, licznik resetow zerowany po powrocie wejscia
//   2.15 (2026-11-12)      - menu w grupach + tytuly kart, pasek "AUTO-RESET WYLACZONY", nazwa trybu wg
//                            liczby kanalow; poprawki: Statystyki psuly automat resetu, opisy/nazwy
//                            ginely po restarcie; Watchdog/kopie logow; usuniete martwe trasy i ~1750 linii
//   2.16 (2026-11-12)      - tryb parami: osobne monitorowanie E1/E2 (E3/E4), drugie wejscie pary nie
//                            resetuje w trakcie resetu/rozruchu/blokady, statusy podpisane E1/E2
//   2.17 (2026-11-12)      - "Czasy i limity" (dawniej Ustawienia): oczekiwanie, reset, rozruch, maks.
//                            resetow i auto-off osobno dla kazdego kanalu (parami: dla pary), zakresy,
//                            czasy >120 s w minutach, pasek czasow i pozostaly czas na kafelku
//   2.18 (2026-11-12)      - nowy wyglad (wariant A "Sterownia"): kafelki ze znacznikiem stanu i paskiem
//                            odliczania, podsumowanie kanalow, gorny wiersz z siecia/auto-resetem/czasem
//   2.19 (2026-11-12)      - pozostale strony w stylu wariantu A: wspolna paleta, pola, przyciski, tabele,
//                            karty bez dublowanych tytulow i cieni, Statystyki bez emoji
//   2.20 (2026-11-12)      - jedna paleta strony glownej na WSZYSTKICH stronach (ui_style: wspolny CSS
//                            przyciskow/pol), nowe okno logowania, strony bledow i potwierdzen w tej
//                            samej kolorystyce, karty z tytulem tez w Monitorze, Kopiach logow, Firmware
//   2.21 (2026-11-17)      - opcjonalny MODIG MD20002 / Modbus RTU: ON/OFF w panelu, osobny test
//                            CH1..CH16; przy OFF stary PowerReset i jego 4 przekazniki bez zmian
//   2.22 (2026-11-18)      - RS485 przez HW-519 AUTO-DIRECTION: tylko UART2 RX GPIO32 / TX GPIO33;
//                            usuniete sterowanie DE/RE i GPIO4 z warstwy Modbus
//   2.23 (2026-11-18)      - Modbus: podlaczenie HW-519 przez zlacze TFT (TXD->IO33, RXD->IO32),
//                            zamiana RX/TX w panelu, napiecie i temperatura MD20002, potwierdzenia
//                            dla kazdego kanalu, wyglad strony jak reszta panelu, NVS modbus w kopii
//   2.24 (2026-11-18)      - MD20002: 16 kanalow jak 4 przekazniki - reset i wylaczenie czasowe wracaja
//                            same (takze po restarcie), wylaczenie na stale tylko swiadomie (CHn),
//                            kanal krytyczny, nazwa 40 / opis 200 znakow, stan modulu co 3 s, korekta
//   2.25 (2026-11-18)      - strona glowna: skrot 16 kanalow MD20002 (stan, odliczanie, link)
//   2.26 (2026-11-18)      - nadzor ping (16 adresow, okno godzin, powtorki, limit -> reset kanalu
//                            MD20002, rozruch, blokada) + watchdog sieci (restart ESP, limit pod rzad)
//   2.27 (2026-11-18)      - nadzor ping: czytelniejsza strona - "Dodaj adres" na gorze, tabela tylko
//                            z dodanymi adresami, "Usun", watchdog sieci w osobnym formularzu
//   2.28 (2026-11-18)      - nadzor ping: "Rozruch po resecie" -> "Po resecie nie sprawdzaj przez"
//                            (0 = do nastepnego planowego sprawdzenia, domyslnie; do 24 h)
//   2.29 (2026-11-18)      - nadzor ping: rozkladanie sprawdzen rowno w czasie (domyslnie wl.),
//                            kolejka na stronie (#miejsce, "nastepne: poz. N za ...")
//   2.30 (2026-11-18)      - Modbus MD20002: pomijanie echa konwertera HW-519, podglad ostatnich ramek (hex),
//                            ustawialne predkosc i adres, skaner predkosci/adresow (tylko odczyt FC01)
//   2.31 (2026-11-18)      - Modbus MD20002: opcjonalne sterowanie kierunkiem RS485 z ESP32 (DE+RE na GPIO4, TFT pin 8)
//                            dla przerobionego HW-519 / modulu z DE/RE; domyslnie nadal automatyka HW-519
//   2.32 (2026-11-18)      - Modbus MD20002: odpowiedz szukana w odebranych bajtach (smiecie przed ramka pomijane),
//                            do 3 prob przy bledzie (bez powtarzania TOGGLE), liczniki: zly CRC i smiecie
//   2.33 (2026-11-18)      - Modbus MD20002: opcja uzycia GPIO15 (TFT pin 4) zamiast GPIO33 (TFT pin 2)
//   2.34 (2026-11-19)      - Modbus MD20002: odczyt FC01 z zamienionymi bajtami wykrywany sam (CH n nie wlacza n+8),
//                            korekta stanu pojedynczymi zapisami FC05 zamiast zbiorczego FC0F
//   2.35 (2026-11-19)      - Wejscia i Diagnostyka: AWARIA tylko dla wejscia pilnowanego (automat + monitorowanie),
//                            bez monitorowania stan LOW to NIEOKRESLONE
//   2.36 (2026-11-19)      - Strona glowna: skrot MD20002 - jedna linia stanu, kafelki tylko dla wyjatkow
//                            (reset, wylaczony, niezgodny) i kanalow z nazwa; pelna siatka na stronie Sterowanie
//   2.37 (2026-11-19)      - Strona Modbus: kafelki kanalow na calej szerokosci; ustawienia, diagnostyka lacza
//                            i podlaczenie przeniesione na osobna strone /modbus/settings (menu: Ustawienia Modbus)
//   2.38 (2026-11-19)      - 4 przekazniki: dlugi opis szczegolowy (do 200 znakow) obok krotkiej nazwy; strona
//                            "Opisy i nazwy" z polem tekstowym, opis pod naglowkiem kafelka na stronie glownej
//   2.39 (2026-11-19)      - Modbus: strona "Czasy i limity Modbus" (/modbus/times) - czas resetu, maks. wylaczenie,
//                            uzywany, krytyczny dla 16 kanalow w jednej tabeli, kopiuj CH1 do wszystkich, domyslne
//   2.40 (2026-11-19)      - "Czasy i limity Modbus": nazwa i opis kanalu edytowane w tabeli; "Kopiuj CH1" kopiuje czasy i opis
//   2.41 (2026-11-19)      - Strona glowna: MD20002 - siatka 16 kropek (caly modul) + duze kafelki tylko dla kanalow,
//                            w ktorych cos sie dzieje (reset / wylaczone / na stale / niezgodne), z odliczaniem i paskiem
//   2.42 (2026-11-20)      - Poprawki: czas dzialania na stronach Watchdog/Diagnostyka/Statystyki, calkowity czas pracy i ostatni restart,
//                            nieaktualne odwolania do "Ustawien", usuniety komunikat debug, aktualna lista funkcji w "O programie"
//   2.43 (2026-11-20)      - "Wejscia i monitor": dawne strony Wejscia i Monitor systemu w jednej (stan, automat, proby,
//                            pozostaly czas, akcje, ostatnie zdarzenia); /diagnostics przekierowuje na /inputs
//   2.44 (2026-11-20)      - "Stan systemu": Diagnostyka + Watchdog i pliki + Statystyki w jednej stronie (zakladki)
//   2.45 (2026-11-20)      - Modbus: jedna pozycja menu z podmenu; stan MODIG na stronie glownej (wlaczony / brak odpowiedzi / wylaczony)
//   2.46 (2026-11-20)      - Statystyki Modbus: zakladka "Modbus" w "Stan systemu" (resety per kanal, czas bez zasilania, zaniki lacznosci, jakosc linii)
//   2.47 (2026-11-20)      - "Nadzor ping" przeniesiony do podmenu Modbus RS485 (MODIG)
//   2.48 (2026-11-20)      - "Konto i sesje" (Logowanie + Zalogowani uzytkownicy, zakladki); "Firmware i kopia ustawien" (kopia i reset fabryczny z "Czasy i limity")
//   2.49 (2026-11-20)      - Menu: grupy Sterowanie/Konfiguracja/Dziennik/System; menu zwijane (☰) na telefonie; jedna szerokosc kart (1100 px)
//   2.50 (2026-11-20)      - Strona glowna: pasek "Wymaga uwagi" (/api/attention) i skrot nadzoru ping (kropki stanu)
//   2.51 (2026-11-20)      - Modbus: typ modulu (MODIG MD20002 / standardowy FC01+FC05), liczba kanalow 1-16, poczatek numeracji 0/1, polaryzacja NC/NO
//   2.52 (2026-11-20)      - audyt bezpieczenstwa: biala lista plikow logow (podglad/pobieranie/usuwanie), parser parametrow, decodeUrl hex, przekierowanie HTTP
//   2.53 (2026-11-20)      - poprawka v2.52: odczyt update.log i config_backup.txt znow dziala; przycisk "Zmien" nieaktywny przy pustej nazwie
//   2.54 (2026-11-20)      - audyt A-01: krotsze limity czasu polaczen (handshake TLS 5 s, odbior zadania 5 s, przerwa 2 s) - wolny klient krócej blokuje petle
//   2.55 (2026-11-20)      - sesja: odswiezanie w tle nie przedluza sesji; 30 min bez aktywnosci uzytkownika wylogowuje takze przy otwartej karcie
//   2.56 (2026-11-20)      - audyt A-03/A-10: kontrola Origin/Referer przy POST, naglowki X-Frame-Options, Referrer-Policy, nosniff
//   2.57 (2026-11-20)      - Czas i NTP: wybor odstepu synchronizacji (1,2,3,4,6,8,12 godz. albo raz na dobe); domyslnie 1 h jak dotad
//   2.58 (2026-11-20)      - Kopie logow: przycisk "Usun" przy log.txt / login_history.txt / errors.log dziala (wskazywal nieistniejaca trase)
//   2.59 (2026-11-20)      - nadzor logowan: limit globalny (20 prob / 5 min -> blokada 5 min), alarm w pasku "Wymaga uwagi", ostrzezenie przy probach z wielu adresow, licznik w Statystykach
//   2.60 (2026-11-20)      - Czas i NTP: ostatnia proba synchronizacji (kiedy, wynik, serwer) i stan serwerow SNTP (odpowiada / brak odpowiedzi)
//   2.61 (2026-11-27)      - Certyfikat HTTPS: koniec waznosci nowych certyfikatow 2054 (bylo 2034), ostrzezenie w "Wymaga uwagi" 90 dni przed koncem, przycisk "Wygeneruj certyfikat ponownie"
//   2.62 (2026-12-02)      - Serwer logow: wysylanie wpisow dziennika na wskazany adres IP (syslog UDP RFC 5424, port, wybor poziomu), strona "Serwer logow", wpis testowy, liczniki
//   2.63 (2026-12-02)      - Serwer logow: wybor protokolu UDP albo TCP (TCP nieblokujace: laczenie w tle, ponawianie co 5-60 s, wpisy czekaja w kolejce 32), stan polaczenia na stronie
//   2.64 (2026-12-02)      - Serwery logow: do 7 serwerow, kazdy z wlasnym adresem, portem, protokolem (UDP/TCP) i poziomem wpisow; wspolny bufor 32 wpisow, kursor na serwer; stary pojedynczy serwer przenosi sie na pozycje 1
// =====================================================================================
#pragma once

// LIMIT ROZMIARU (v2.51): partycja aplikacji OTA urzadzen ma 0x140000 = 1 310 720 B (domyslna tablica partycji,
// nie "Minimal SPIFFS" 1 966 080 B). Plik .bin wiekszy niz 1 310 720 B przerywa sie przy ok. 9% ("Blad polaczenia").
// Przed wydaniem sprawdzic rozmiar PowerReset.ino.bin; v2.50 = 1 309 440 B, v2.51 = ok. 1 302 600 B.
#define PR_FW_VERSION "2.64"
#define PR_FW_DATE "2026-12-02"
