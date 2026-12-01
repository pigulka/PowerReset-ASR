#include "htmlpages.h"
#include "ota_guard.h"  // v2.10
#include "tls_cert.h"   // v2.12
#include "globals.h"
#include "functions.h"
#include "time_keeper.h"  // v2.01
#include "auth_store.h"   // v2.03
#include "config_backup.h" // v2.04
#include <Preferences.h>
extern Preferences preferences;

void sendCommonHtmlHeader(HttpConn &client, const String &title);
void sendCommonHtmlFooter(HttpConn &client);
void addLog(const String &msg);

// v2.48: tresc zakladki "Login i hasło" strony "Konto i sesje" (bez naglowka/stopki strony)
static void prAccountPasswordBody(HttpConn &client) {
  client.println("<div class='panel' style='background:#161b22; border-radius:12px; padding:32px; max-width:420px; margin:auto;'>");
  client.println("<form method='POST' action='/changeAuth' autocomplete='off'>");

  // v2.03: zmiana wymaga obecnego hasla (ochrona przed przejeta sesja)
  if (prAuthIsDefault()) {
    client.println("<div style='margin-bottom:18px; padding:10px; border-radius:8px; background:#3a1515; color:#fca5a5;'>Ustawione jest hasło fabryczne – zmień je.</div>");
  }
  client.println("<div style='margin-bottom:20px;'>");
  client.println("<label style='display:block; margin-bottom:7px;'>Obecne hasło:</label>");
  client.println("<input type='password' id='oldPass' name='oldPass' required autocomplete='current-password' style='width:100%;'>");
  client.println("</div>");

  client.println("<div style='margin-bottom:20px;'>");
  client.println("<label style='display:block; margin-bottom:7px;'>Login (3–24 znaki: litery, cyfry, . _ -):</label>");
  client.println("<input type='text' name='newUser' value='" + prSafeUserName(prAuthUser()) + "' required minlength='3' maxlength='24' pattern='[A-Za-z0-9._-]{3,24}' style='width:100%;'>");
  client.println("</div>");

  client.println("<div style='margin-bottom:20px;'>");
  client.println("<label style='display:block; margin-bottom:7px;'>Nowe hasło (min. " + String(PR_PW_MIN_LEN) + " znaków, dowolne znaki):</label>");
  client.println("<input type='password' id='newPass' name='newPass' required minlength='" + String(PR_PW_MIN_LEN) + "' maxlength='64' autocomplete='new-password' style='width:100%;'>");
  client.println("</div>");

  client.println("<div style='margin-bottom:28px;'>");
  client.println("<label style='display:block; margin-bottom:7px;'>Powtórz nowe hasło:</label>");
  client.println("<input type='password' id='confirmPass' name='confirmPass' required style='width:100%;'>");
  client.println("</div>");

  client.println("<label style='display:flex; align-items:center; margin-bottom:25px; gap:10px;'>");
  client.println("<input type='checkbox' id='showPass' onclick=\"togglePasswordVisibility()\">");
  client.println("<span style='color:#9ca3af;'>Pokaż hasła</span>");
  client.println("</label>");

  client.println("<button class='prim' type='submit'>Zapisz zmiany</button>");

  // Skrypt do pokazywania hasła
  client.println("<script>");
  client.println("function togglePasswordVisibility() {");
  client.println("  ['oldPass','newPass','confirmPass'].forEach(function(id){var e=document.getElementById(id);e.type=(e.type==='password')?'text':'password';});");
  client.println("}");
  client.println("</script>");

  client.println("</form>");
  client.println("</div>");
}

// v2.48: "Konto i sesje" = Login i hasło + Sesje i historia logowań w zakładkach jednej strony
void sendChangeAuthPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "");
  sendMainContainerBegin(client, "Konto i sesje");
  client.println("<style>.acTabs{display:flex;gap:8px;flex-wrap:wrap;margin:0 0 14px 0}"
                 ".acTabs button{background:#1c2530;color:#9ca3af;border:1px solid #222b36;border-radius:8px;padding:8px 18px;cursor:pointer;font-size:1em}"
                 ".acTabs button.on{background:#0e7490;color:#fff;border-color:#0e7490}</style>");
  client.println("<div class='acTabs'><button type='button' data-t='haslo'>Login i hasło</button>"
                 "<button type='button' data-t='sesje'>Sesje i historia</button></div>");
  client.println("<div class='acTab' id='ac-haslo'>");
  prAccountPasswordBody(client);
  client.println("</div><div class='acTab' id='ac-sesje' style='display:none'>");
  prAccountSessionsBody(client);
  client.println("</div>");
  client.println("<script>(function(){var T=['haslo','sesje'];"
                 "function show(t){if(T.indexOf(t)<0)t='haslo';"
                 "for(var i=0;i<T.length;i++){document.getElementById('ac-'+T[i]).style.display=T[i]==t?'':'none';}"
                 "var b=document.querySelectorAll('.acTabs button');"
                 "for(var j=0;j<b.length;j++){b[j].className=b[j].getAttribute('data-t')==t?'on':'';}}"
                 "var b=document.querySelectorAll('.acTabs button');"
                 "for(var j=0;j<b.length;j++){b[j].onclick=function(){var t=this.getAttribute('data-t');"
                 "history.replaceState(null,'',t=='haslo'?'#':'#'+t);show(t);};}"
                 "show(location.hash.replace('#',''));"
                 "window.addEventListener('hashchange',function(){show(location.hash.replace('#',''));});})();</script>");
  client.println("</div>");  // zamkniecie .container z sendMainContainerBegin
  sendCommonHtmlFooter(client);
}


// Strona edycji etykiet dla wszystkich przekaźników





// v2.04: panel "Kopia ustawień i reset fabryczny" (strona Ustawienia)
void sendConfigBackupPanel(HttpConn &client) {
  String when;
  size_t bytes = 0;
  bool have = prConfigBackupInfo(when, bytes);
  client.println("<div class='panel' style='background:#161b22; border-radius:12px; padding:28px 32px; margin-top:22px;'>");
  client.println("<h3 style='margin-top:0; color:#f3f4f6;'>Kopia ustawień i reset fabryczny</h3>");
  client.println("<div style='padding:12px 14px; border-radius:8px; background:#1c2530; line-height:1.6; margin-bottom:16px;'>");
  client.println("<b>Reset fabryczny:</b> przytrzymaj przycisk <b>BOOT</b> na płytce przez <b>10 s</b> (urządzenie pracuje).<br>");
  client.println("Po resecie: adres IP <b>" PR_FACTORY_IP "</b>, login <b>" PR_FACTORY_USER "</b>, hasło <b>" PR_FACTORY_PASS "</b> – panel: <b>https://" PR_FACTORY_IP "/</b><br>");
  client.println("Brama, maska, DNS, MAC, opisy, czasy i NTP zostają bez zmian. Przed resetem ustawienia zapisują się do kopii poniżej.<br>");
  client.println("Laptop ustaw tymczasowo na adres z tej samej podsieci, np. 10.227.1.10 / 255.255.255.0.");
  client.println("</div>");
  if (have) {
    client.println("<p>Kopia <code>" PR_CONFIG_BACKUP_PATH "</code>: <b>" + when + "</b> (" + String((unsigned)bytes) + " B). Zawiera ustawienia sieci, NTP, opisy, czasy i monitoring wejść – <b>bez hasła</b>.</p>");
  } else {
    client.println("<p>Brak kopii ustawień w pamięci urządzenia.</p>");
  }
  client.println("<form method='POST' action='/configBackup' style='display:inline;'>");
  client.println("<button type='submit' class='prim'>Zapisz kopię teraz</button></form>");
  if (have) {
    client.println("<a href='/downloadLogBackup?file=config_backup.txt' class='btn'>Pobierz kopię</a>");
    client.println("<form method='POST' action='/configRestore' style='margin-top:16px;' onsubmit=\"return confirm('Przywrócić ustawienia z kopii? Urządzenie zrestartuje się i może zmienić adres IP.');\">");
    client.println("<label style='display:block; margin-bottom:6px;'>Przywróć ustawienia z kopii (podaj obecne hasło):</label>");
    client.println("<input type='password' name='pass' required autocomplete='current-password' style='width:60%;'>");
    client.println("<button type='submit' class='danger'>Przywróć i uruchom ponownie</button>");
    client.println("</form>");
  }
  client.println("</div>");
}

//resetowanie do ustawień domyślonych czasów


void sendUpdateFirmwarePage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "Firmware i kopia ustawień");
  sendMainContainerBegin(client, "Firmware i kopia ustawień");

  client.println("<div class='panel' style='max-width:560px;'>");
  client.println("<p style='color:#9ca3af; margin-bottom:8px;'>Aktualna wersja: <b>" + String(firmwareVersion) + "</b></p>");
  // v2.10: stan wersji (proba po OTA / potwierdzona / USB)
  {
    PrOtaGuardState gs = prOtaGuardState();
    const char *col = gs == PR_OTA_TRIAL ? "#fdba74" : (gs == PR_OTA_CONFIRMED ? "#86efac" : "#9ca3af");
    client.println("<p style='color:" + String(col) + "; margin-bottom:12px;'>Stan wersji: " + prHtml(prOtaGuardStatusText()) + "</p>");
  }
  client.println("<p style='color:#9ca3af; font-size:0.92em; margin-bottom:26px;'>Bezpieczna aktualizacja: nowa wersja startuje w trybie próby i potwierdza się sama, "
                 "gdy dostanie ruch z sieci (otwarcie panelu albo odpowiedź serwera czasu). Jeśli przez 15 min przy włączonym linku nic nie przyjdzie "
                 "albo urządzenie zrestartuje się w trakcie próby – samo wraca do poprzedniej wersji. Ta strona po aktualizacji połączy się ponownie sama.</p>");

  // Pole hasła
  client.println("<div style='margin-bottom:20px;'>");
  client.println("<label style='display:block; margin-bottom:8px;'>Aktualne hasło:</label>");
  client.println("<input type='password' id='updatePassword' placeholder='Hasło administratora' style='width:100%;'>");
  client.println("</div>");

  // Pole wyboru pliku
  client.println("<div style='margin-bottom:30px;'>");
  client.println("<label style='display:block; margin-bottom:8px;'>Plik firmware (.bin):</label>");
  client.println("<input type='file' id='firmwareFile' accept='.bin' style='width:100%;'>");
  client.println("</div>");

  // Pole komentarza
client.println("<div style='margin-bottom:30px;'>");
client.println("<label style='display:block; margin-bottom:8px;'>Opis zmian (trafi do logu, max 120 znaków):</label>");
client.println("<input type='text' id='updateComment' maxlength='120' placeholder='Opis zmian, numer zgłoszenia itp.' style='width:100%;'>");
client.println("</div>");

  // v2.11: test powrotu - strona nie laczy sie sama po aktualizacji
  client.println("<div style='margin-bottom:24px;'><label style='cursor:pointer;'><input type='checkbox' id='rbTest'> "
                 "Test powrotu – nie łącz się automatycznie po aktualizacji</label>"
                 "<div style='color:#9ca3af; font-size:0.88em; margin-top:6px;'>Zamknij inne karty z panelem (Logi, Strona główna – odpytują urządzenie). "
                 "Po wgraniu: EN / wyłączenie zasilania w trakcie próby → od razu powrót; bez ruchu z sieci → powrót po 15 min.</div></div>");

  // Przycisk
  client.println("<button class='prim' onclick='uploadFirmware()'>Rozpocznij aktualizację</button>");

  // Wynik operacji
  client.println("<div id='result' style='margin-top:28px; padding:12px; border-radius:4px; min-height:28px;'></div>");

  // Skrypt JS do obsługi aktualizacji
  client.println("<script>");
  client.println("function uploadFirmware() {");
  client.println("  const fileInput = document.getElementById('firmwareFile');");
  client.println("  const passwordInput = document.getElementById('updatePassword');");
  client.println("  const resultDiv = document.getElementById('result');");
  client.println("  resultDiv.innerHTML = '';");
  client.println("  if (fileInput.files.length === 0) {");
  client.println("    resultDiv.innerHTML = '<p style=\"color:#fca5a5;\">Wybierz plik firmware!</p>'; return;");
  client.println("  }");
  client.println("  if (passwordInput.value.trim() === '') {");
  client.println("    resultDiv.innerHTML = '<p style=\"color:#fca5a5;\">Wprowadź hasło!</p>'; return;");
  client.println("  }");
  client.println("  const file = fileInput.files[0];");
  client.println("  const password = passwordInput.value;");
  // v2.13: najpierw sprawdzenie hasla (bez wysylania pliku)
  client.println("  resultDiv.innerHTML = '<p style=\"color:#cbd5e1;\">Sprawdzam hasło…</p>';");
  client.println("  fetch('/api/otaCheck', {method:'POST', cache:'no-store', headers:{'X-PR-Password': encodeURIComponent(password)}})");
  client.println("    .then(function(r){ return r.json().catch(function(){ return {ok:false, msg:'HTTP ' + r.status}; }); })");
  client.println("    .then(function(j){ if (j.ok) prSendFile(file, password); else { var p = document.createElement('p'); p.style.color = '#fca5a5'; p.textContent = 'Błąd: ' + j.msg; resultDiv.innerHTML = ''; resultDiv.appendChild(p); } })");
  client.println("    .catch(function(){ resultDiv.innerHTML = '<p style=\"color:#fca5a5;\">Błąd połączenia</p>'; });");
  client.println("}");
  client.println("function prSendFile(file, password) {");
  client.println("  const resultDiv = document.getElementById('result');");
  client.println("  const xhr = new XMLHttpRequest();");
  client.println("  xhr.open('POST', '/updateFirmware', true);");
  // v2.13: haslo i opis w naglowkach (urzadzenie sprawdza haslo przed zapisem czegokolwiek)
  client.println("  xhr.setRequestHeader('X-PR-Password', encodeURIComponent(password));");
  client.println("  xhr.setRequestHeader('X-PR-Comment', encodeURIComponent(document.getElementById('updateComment').value.substring(0, 120)));");
  client.println("  xhr.setRequestHeader('Content-Type', 'application/octet-stream');");
  client.println("  xhr.upload.onprogress = function(event) {");
  client.println("    if (event.lengthComputable) {");
  client.println("      const percentComplete = Math.round((event.loaded / event.total) * 100);");
  client.println("      resultDiv.innerHTML = '<p style=\"color:#cbd5e1;\">Przesyłanie: ' + percentComplete + '%</p>'; } };");
  client.println("  xhr.onload = function() {");
  client.println("    if (xhr.status === 200) {");
  // v2.10: po wgraniu - czekanie na restart i ponowne polaczenie (to zapytanie potwierdza nowa wersje)
  client.println("      resultDiv.innerHTML = '<p style=\"color:#86efac;\">Plik wgrany. Urządzenie się restartuje – nowa wersja startuje w trybie próby.</p><p id=\"recon\" style=\"color:#cbd5e1;\">Łączę ponownie…</p>';");
  client.println("      if (document.getElementById('rbTest').checked) { document.getElementById('recon').innerHTML = 'Tryb testu powrotu: strona się NIE łączy. Nie otwieraj panelu. EN / wyłączenie zasilania teraz → powrót do poprzedniej wersji; bez ruchu z sieci → powrót po 15 min.'; document.getElementById('recon').style.color = '#fdba74'; }");
  client.println("      else prReconnect(Date.now()); }");
  client.println("    else { var m = /<p>(.*?)<\\/p>/.exec(xhr.responseText || ''); var p = document.createElement('p'); p.style.color = '#fca5a5';");
  client.println("      p.textContent = 'Błąd: ' + (m ? m[1] : (xhr.status + ' ' + xhr.statusText)); resultDiv.innerHTML = ''; resultDiv.appendChild(p); } };");
  client.println("  xhr.onerror = function() {");
  client.println("    resultDiv.innerHTML = '<p style=\"color:#fca5a5;\">Błąd połączenia</p>'; };");
  client.println("  xhr.send(file);");
  client.println("}");
  client.println("function prReconnect(t0) {");
  client.println("  setTimeout(function tryIt() {");
  client.println("    var el = document.getElementById('recon'); var sec = Math.round((Date.now() - t0) / 1000);");
  client.println("    fetch('/login', {cache:'no-store'}).then(function(r) {");
  client.println("      if (r.ok) { el.innerHTML = 'Połączono po ' + sec + ' s – nowa wersja potwierdzona ruchem z sieci. Zaloguj się ponownie.'; el.style.color = '#86efac';");
  client.println("        setTimeout(function(){ location.href = '/login'; }, 3000); }");
  client.println("      else { el.textContent = 'Czekam na urządzenie… (' + sec + ' s)'; setTimeout(tryIt, 5000); }");
  client.println("    }).catch(function() { el.textContent = 'Czekam na urządzenie… (' + sec + ' s)'; if (sec < 900) setTimeout(tryIt, 5000);");
  client.println("      else el.textContent = 'Brak połączenia po 15 min – urządzenie powinno wrócić do poprzedniej wersji. Sprawdź za kilka minut.'; });");
  client.println("  }, 15000);");
  client.println("}");
  client.println("</script>");
  client.println("</div>");

  sendConfigBackupPanel(client);  // v2.48: kopia ustawien i reset fabryczny (dawniej na stronie "Czasy i limity")
  sendCommonHtmlFooter(client);
}

// Strona edycji pojedynczego wejścia
void sendChangeInputPage_GET(HttpConn &client, int inputIndex) {
  sendCommonHtmlHeader(client, "" + String(inputIndex + 1));

  client.println("<div class='container'>");
  client.println("<h2>Edycja wejścia " + String(inputIndex + 1) + "</h2>");
  client.println("<form method='POST' action='/changeInput?input=" + String(inputIndex) + "'>");

  client.println("<label>Etykieta:</label>");
  client.println("<input type='text' maxlength='40' name='newInput' value='" + inputLabels[inputIndex] + "' required>");

  client.println("<button type='submit'>Zapisz</button>");
  client.println("</form>");
  client.println("</div>");

  sendCommonHtmlFooter(client);
}
void sendChangeNetPage_GET(HttpConn &client) {
  sendCommonHtmlHeader(client, "");
  sendMainContainerBegin(client, "Zmiana ustawień sieci");

  client.println("<form method='POST' action='/changeNet'>");

  client.println("<div style='margin-bottom:18px;'>");
  client.println("<label style='display:block; margin-bottom:6px;'>Adres IP:</label>");
  client.println("<input type='text' name='ip' value='" + ipStr + "' required style='width:100%;'>");
  client.println("</div>");

  client.println("<div style='margin-bottom:18px;'>");
  client.println("<label style='display:block; margin-bottom:6px;'>Brama domyślna:</label>");
  client.println("<input type='text' name='gateway' value='" + gatewayStr + "' required style='width:100%;'>");
  client.println("</div>");

  client.println("<div style='margin-bottom:18px;'>");
  client.println("<label style='display:block; margin-bottom:6px;'>Maska podsieci:</label>");
  client.println("<input type='text' name='subnet' value='" + subnetStr + "' required style='width:100%;'>");
  client.println("</div>");

  client.println("<div style='margin-bottom:18px;'>");
  client.println("<label style='display:block; margin-bottom:6px;'>Serwer DNS:</label>");
  client.println("<input type='text' name='dns' value='" + dnsStr + "' required style='width:100%;'>");
  client.println("</div>");

  // v2.07: adres MAC (puste = domyslny PR_LEGACY_MAC, jak w starym sofcie)
  {
    uint8_t cur[6], fab[6];
    Ethernet.MACAddress(cur);
    prFactoryMac(fab);
    client.println("<div style='margin-bottom:24px;'>");
    client.println("<label style='display:block; margin-bottom:6px;'>Adres MAC (puste = domyślny " PR_LEGACY_MAC "):</label>");
    client.println("<input type='text' name='mac' value='" + g_macStr + "' placeholder='" PR_LEGACY_MAC "' maxlength='17' "
                   "pattern='^([0-9A-Fa-f]{2}(:|-)){5}[0-9A-Fa-f]{2}$' title='Format XX:XX:XX:XX:XX:XX, np. 02:50:57:01:01:76' "
                   "style='width:100%; font-family:monospace;'>");
    client.println("<div style='color:#9ca3af; font-size:0.92em; margin-top:6px; line-height:1.5;'>");
    client.println("Używany teraz: <b style='font-family:monospace;'>" + prMacToString(cur) + "</b> (" + String(g_macCustom ? "ustawiony w panelu" : "domyślny, jak w starym sofcie") + ")<br>");
    client.println("Fabryczny tej płytki (ESP32): <span style='font-family:monospace;'>" + prMacToString(fab) + "</span> – aby go używać, wpisz go w pole.<br>");
    client.println("<b>Uwaga:</b> zmiana MAC na urządzeniu zdalnym może je odciąć, jeśli przełącznik lub router pamięta stary MAC (filtr MAC, port-security, statyczny ARP).<br>");
    client.println("Każde urządzenie w sieci musi mieć inny MAC. Własny adres najlepiej zaczynać od 02 (adres lokalny).");
    client.println("</div>");
    client.println("</div>");
  }

  client.println("<button class='prim' type='submit' style='margin-bottom:12px;'>Zapisz ustawienia</button>");
  client.println("</form>");

  client.println("<p style='color:#9ca3af; font-size:0.96em; margin-top:20px;'>Uwaga: Po zmianie ustawień sieci urządzenie uruchomi się ponownie. Poprzednie ustawienia zapisują się do kopii (Logowanie → Kopia ustawień i reset fabryczny).</p>");
  client.println("<p style='color:#9ca3af; font-size:0.96em;'>Reset fabryczny: przycisk <b>BOOT</b> 10 s → IP <b>" PR_FACTORY_IP "</b>, login <b>" PR_FACTORY_USER "</b> / hasło <b>" PR_FACTORY_PASS "</b> (brama, maska, MAC bez zmian).</p>");

  // v2.12: certyfikat HTTPS
  client.println("<h3 style='margin-top:28px; color:#f3f4f6;'>Certyfikat HTTPS</h3>");
  client.println("<p style='color:#e5e7eb;'>Obecny: " + prHtml(tlsCertInfo()) + "</p>");
  client.println("<p style='color:#9ca3af; font-size:0.94em;'>Wspólny certyfikat dla wszystkich urządzeń wgrywa narzędzie "
                 "<b>PowerReset-Certyfikaty.ps1</b> (laptop, PowerShell). Po zmianie IP urządzenie wraca do własnego certyfikatu – "
                 "uruchom narzędzie ponownie dla nowego adresu. Certyfikat samego urządzenia: <a href='/device.crt' style='color:#7dd3fc;'>device.crt</a>.</p>");
  if (g_tlsSource == "ca") {
    client.println("<form method='POST' action='/tlsReset' onsubmit=\"return confirm('Wrócić do własnego certyfikatu urządzenia? Przeglądarka znów pokaże ostrzeżenie.');\">"
                   "<button type='submit'>Przywróć własny certyfikat urządzenia</button></form>");
  } else {
    // v2.61: odnowienie wlasnego certyfikatu (nowa data konca waznosci)
    client.println("<form method='POST' action='/tlsReset' onsubmit=\"return confirm('Wygenerować nowy certyfikat urządzenia? Przeglądarka znów zapyta o zaufanie (trzeba ponownie zainstalować device.crt).');\">"
                   "<button type='submit'>Wygeneruj certyfikat ponownie</button></form>");
  }
  client.println("</div>");  // zamknięcie main container

  sendCommonHtmlFooter(client);
}

void sendAboutPage(HttpConn &client) {
  sendCommonHtmlHeader(client, "");

  client.println("<div class='container' style='max-width:1200px; margin:auto; background:#161b22; padding:36px 26px 28px 26px; border-radius:12px; box-shadow:none; color:#e5e7eb;'>");
  client.println("<h2 style='color:#f3f4f6;'>PowerReset – Informacje o systemie</h2>");
  client.println("<div style='margin:18px 0 26px 0;'>");
  client.println("<button class='tabBtn' onclick=\"showTab('funkcje')\" id='defaultTab'>Funkcjonalności</button>");
  client.println("<button class='tabBtn' onclick=\"showTab('bezpieczenstwo')\">Bezpieczeństwo</button>");
  client.println("<button class='tabBtn' onclick=\"showTab('aktualizacja')\">Aktualizacja firmware</button>");
  client.println("<button class='tabBtn' onclick=\"showTab('techniczne')\">Dane techniczne</button>");
  client.println("<button class='tabBtn' onclick=\"showTab('zastosowania')\">Zastosowania</button>");
  client.println("<button class='tabBtn' onclick=\"showTab('autorzy')\">Autor</button>");
  client.println("<button class='tabBtn' onclick=\"showTab('kontakt')\">Kontakt</button>");
  client.println("<button class='tabBtn' onclick=\"showTab('licencja')\">Licencja</button>");
  client.println("</div>");

  // Funkcjonalności
  client.println("<div id='funkcje' class='tabSection'>");
  client.println("<h3>Główne funkcjonalności systemu PowerReset</h3>");
  client.println("<ul>");
  client.println("<li><b>Automatyczne monitorowanie i reset urządzeń</b> – każdy z 4  kanałów działa niezależnie na maszynie stanów (IDLE, WAITING_1MIN, DO_RESET, WAIT_START, MAX_ATTEMPTS).</li>");
  client.println("<li><b>Dynamiczna liczba przekaźników</b> – liczba aktywnych kanałów przekaźnikowych ustawiana z poziomu interfejsu WWW (1-4).</li>");
  client.println("<li><b>Wyłączanie/zapisywanie logów txt</b> – opcja zapisu lub blokady historii logowań i plików logów (Czasy i limity → Ogólne; oszczędność pamięci SPIFFS).</li>");
  client.println("<li><b>Limit rozmiaru logów</b> – log.txt do 16 KB, potem kopia (najwyżej 2 kopie); login_history.txt, errors.log i events.log przycinane do 6 KB; przy zajętości SPIFFS powyżej 75% najstarsze kopie są kasowane automatycznie.</li>");
  client.println("<li><b>Panel ustawień czasów i auto-off</b> – czasy resetu, startu urządzenia, auto-off, indywidualna konfiguracja przez panel WWW.</li>");
  client.println("<li><b>Przywracanie ustawień domyślnych</b> – jedno kliknięcie resetuje wszystkie czasy, liczbę przekaźników i inne ustawienia do fabrycznych wartości.</li>");
  client.println("<li><b>Zaawansowane logowanie zdarzeń</b> – panel logów, historia, backupy, potwierdzanie i czyszczenie, AJAX, filtrowanie, auto-refresh.</li>");
  client.println("<li><b>Monitorowanie wejść E1–E4</b> – indywidualna konfiguracja (nazwa, opis, monitorowanie), liczniki, szybki podgląd w panelu WWW.</li>");
  client.println("<li><b>Moduł MODIG MD20002 (16 przekaźników, Modbus RTU RS485)</b> – opcjonalne sterowanie 16 kanałami: reset, wyłączenie czasowe i na stałe (z potwierdzeniem), osobne czasy i limity, nazwy i opisy, stan modułu na stronie głównej (siatka 16 kropek i kafelki kanałów z odliczaniem).</li>");
  client.println("<li><b>Nadzór ping</b> – do 16 adresów sprawdzanych w oknie godzin; po kilku brakach odpowiedzi reset kanału MD20002 albo wpis w logu; limit resetów z blokadą; watchdog sieci.</li>");
  client.println("<li><b>Zaawansowane statystyki</b> – cykle przekaźników, liczba aktywacji, historia logowań, liczniki wejść i wyjść, panel zerowania.</li>");
  client.println("<li><b>Bezpieczeństwo</b> – wymuszanie zmiany hasła, weryfikacja siły, logowanie prób, historia logowań (z datą, IP i statusem OK/FAIL).</li>");
  client.println("<li><b>Automatyczna synchronizacja czasu</b> – obsługa NTP i lokalnego serwera czasu, czas z przeglądarki gdy brak NTP, strefa czasowa z czasem letnim/zimowym.</li>");
  client.println("<li><b>Aktualizacja firmware OTA</b> – przez WWW i narzędzie curl, bezpiecznie: nowa wersja startuje w trybie próby i wraca do poprzedniej, jeśli nie dostanie ruchu z sieci; zachowanie konfiguracji po aktualizacji.</li>");
  client.println("<li><b>Watchdog sprzętowy i programowy</b> – reset w razie zawieszenia.</li>");
  client.println("<li><b>Automatyczny restart ochronny</b> – co 48 dni (ochrona millis).</li>");
  client.println("</ul>");
  client.println("</div>");

  // Bezpieczeństwo
  client.println("<div id='bezpieczenstwo' class='tabSection' style='display:none;'>");
  client.println("<h3>Bezpieczeństwo</h3>");
  client.println("<ul>");
  client.println("<li><b>Reset fabryczny</b> – przytrzymaj przycisk BOOT na płytce przez 10 s: adres IP " PR_FACTORY_IP ", login " PR_FACTORY_USER " / hasło " PR_FACTORY_PASS ". Brama, maska, DNS, MAC, opisy i czasy bez zmian. Przed resetem ustawienia zapisują się do pliku " PR_CONFIG_BACKUP_PATH " (Logowanie → Kopia ustawień: pobieranie i przywracanie).</li>");
  client.println("<li><b>Logowanie</b> – wszystkie funkcje tylko po zalogowaniu (sesja w ciasteczku HttpOnly/Secure, maks. 8 sesji, wygasa po 30 min bezczynności). Hasło przechowywane wyłącznie jako skrót PBKDF2-SHA256 z losową solą. Po 5 błędnych próbach z jednego adresu blokada (1 min, potem dłużej, maks. 15 min).</li>");
  client.println("<li><b>Zmiana hasła</b> – wymaga obecnego hasła; nowe hasło min. 8 znaków (dowolne znaki); po zmianie wszystkie sesje wygasają.</li>");
  client.println("<li><b>Przechowywanie konfiguracji</b> – wszystkie ustawienia (sieć, czasy, etykiety) są zapisywane trwale w Preferences (w formie tekstowej, możliwa rozbudowa o szyfrowanie).</li>");
  client.println("<li><b>Bezpieczeństwo połączenia</b> – HTTPS na porcie 443 (certyfikat ECDSA generowany w urządzeniu); HTTP na porcie 80 przekierowuje na HTTPS. Zalecane uruchamianie w sieci wydzielonej.</li>");
  client.println("<li><b>Logowanie wszystkich zmian</b> – każda istotna zmiana konfiguracji, logowanie, aktualizacja firmware czy restart są zapisywane w logach i wyświetlane użytkownikowi.</li>");
  client.println("<li><b>Historia prób logowania</b> – każda próba logowania (OK/FAIL, data, IP) zapisywana do pliku login_history.txt (jeśli logi są aktywne).</li>");
  client.println("</ul>");
  client.println("</div>");

  // Aktualizacja firmware
  client.println("<div id='aktualizacja' class='tabSection' style='display:none;'>");
  client.println("<h3>Obsługa aktualizacji firmware (OTA)</h3>");
  client.println("<p>System PowerReset umożliwia łatwe i szybkie aktualizacje oprogramowania układowego bez potrzeby fizycznego dostępu do urządzenia. Wszystkie dane konfiguracyjne i logi są zachowywane po aktualizacji.</p>");
  client.println("<ul>");
  client.println("<li><b>Przez przeglądarkę</b> – wybierz plik .bin i zatwierdź aktualizację na stronie 'Aktualizacja firmware'.</li>");
  client.println("<li><b>Przez narzędzie curl</b> – dla zaawansowanych użytkowników oraz do zautomatyzowanych wdrożeń:<br>");
  client.println("<code style='font-size:0.97em;'>curl -k -c s.txt -d \"user=admin&pass=HASLO\" https://adres/login</code><br>"
                 "<code style='font-size:0.97em;'>curl -k -b s.txt -H \"X-PR-Password: HASLO\" -H \"X-PR-Comment: opis\" -H \"Content-Type: application/octet-stream\" --data-binary @firmware.bin https://adres/updateFirmware</code><br>"
                 "Najpierw logowanie (ciasteczko sesji), potem plik z hasłem w nagłówku X-PR-Password (znaki specjalne zakodowane jak w adresie URL). Tylko przez HTTPS; <code>-k</code> zbędne po zainstalowaniu wspólnego urzędu certyfikacji.</li>");
  client.println("</ul>");
  client.println("<p>Po udanej aktualizacji następuje automatyczny restart urządzenia. Każda operacja jest logowana w systemie.</p>");
  client.println("</div>");

  // Dane techniczne
  client.println("<div id='techniczne' class='tabSection' style='display:none;'>");
  client.println("<h3>Wybrane dane techniczne</h3>");
  client.println("<ul>");
  client.println("<li><b>Płyta główna:</b> ESP32 (dwurdzeniowy mikrokontroler, 240 MHz, WiFi+BT+Ethernet)</li>");
  client.println("<li><b>Moduł Ethernet:</b> W5500 (stabilne, przewodowe połączenie sieciowe)</li>");
  client.println("<li><b>Wejścia:</b> 4 × transoptor PC817, odczyt bez podciągania (20 kΩ do masy na płytce): HIGH = OK, LOW = awaria</li>");
  client.println("<li><b>Pamięć plików:</b> SPIFFS (na logi i kopie zapasowe, automatyczne limitowanie rozmiaru 50kB)</li>");
  client.println("<li><b>Liczba przekaźników:</b> 1-4 (konfigurowalna przez interfejs WWW); opcjonalnie moduł MODIG MD20002 – 16 przekaźników przez RS485 (Modbus RTU)</li>");
  client.println("<li><b>Wyjścia:</b> 4x przekaźniki (sterowanie z poziomu programu i interfejsu WWW, liczniki cykli, czasu pracy, historii)</li>");
  client.println("<li><b>Aktualizacja OTA:</b> przez Ethernet (bezprzewodowo przez WWW lub curl)</li>");
  client.println("<li><b>Panel WWW:</b> menu boczne, tryb ciemny, odświeżanie danych bez przeładowania strony (AJAX), filtry, zakładki</li>");
  client.println("<li><b>Logi/pliki historii:</b> limit 50kB na plik, automatyczne czyszczenie, opcja włączenia/wyłączenia zapisu do SPIFFS</li>");
  client.println("<li><b>Restart ochronny:</b> co 48 dni</li>");
  client.println("<li><b>Diagnostyka:</b> heap, PSRAM, SPIFFS, uptime</li>");
  client.println("</ul>");
  client.println("</div>");

  // Zastosowania
  client.println("<div id='zastosowania' class='tabSection' style='display:none;'>");
  client.println("<h3>Zastosowania PowerReset</h3>");
  client.println("<ul>");
  client.println("<li><b>Zdalny nadzór nad radiolinią serwerami, urządzeniami sieciowymi, modemami i routerami oraz E1 </b> – automatyczny reset przy awarii sieci lub braku odpowiedzi.</li>");
  client.println("<li><b>Przemysłowy monitoring systemów automatyki</b> – szybkie wykrywanie i reagowanie na awarie wejść/wyjść.</li>");
  client.println("<li><b>Wspomaganie pracy administratorów IT</b> – podgląd, logowanie, restart i analiza awarii bez fizycznego dostępu do urządzenia.</li>");
  client.println("<li><b>Serwisy i działy utrzymania ruchu</b> – możliwość rekonfiguracji systemu, zdalnych testów, analizy historii i zachowania urządzeń.Logowanie zdarzeń </li>");
  client.println("</ul>");
  client.println("</div>");

  // Autor
  client.println("<div id='autorzy' class='tabSection' style='display:none;'>");
  client.println("<h3>Autor</h3>");
  client.println("<ul>");
  client.println("<li><b>Piotr Kapa</b> – starszy teletechnik, Wydział Łączności TAURON Dystrybucja S.A. Oddział Bielsko-Biała</li>");
  client.println("</ul>");
  client.println("</div>");

  // Kontakt
  client.println("<div id='kontakt' class='tabSection' style='display:none;'>");
  client.println("<h3>Kontakt</h3>");
  client.println("<ul>");
  client.println("<li><b>Email służbowy:</b> piotr.kapa@tauron-bielsko.pl</li>");
  client.println("<li><b>Email prywatny:</b> amletka1@gmail.com</li>");
  client.println("<li><b>Telefon służbowy:</b> +48 516-111-798</li>");
  client.println("<li><b>Telefon prywatny:</b> +48 664-266-092</li>");
  client.println("</ul>");
  client.println("</div>");

  // Licencja
  client.println("<div id='licencja' class='tabSection' style='display:none;'>");
  client.println("<h3>Licencja i prawa autorskie</h3>");
  client.println("<ul>");
  client.println("<li>Licencja udzielona wyłącznie dla TAURON Dystrybucja S.A.</li>");
  client.println("<li>Wszystkie prawa zastrzeżone.</li>");
  client.println("<li>Wzór użytkowy – kopiowanie, modyfikowanie i dystrybucja zabronione bez zgody autora i firmy.</li>");
  client.println("</ul>");
  client.println("</div>");

  // Styl przycisków i sekcji
  client.println("<style>");
  client.println(".tabBtn { background: #161b22; color: #9ca3af; border: none; border-bottom: 2.5px solid transparent; font-size: 1em; padding: 10px 22px; cursor: pointer; border-radius: 8px 8px 0 0; margin-right: 4px; margin-bottom: 0; transition: background 0.25s, color 0.25s; }");
  client.println(".tabBtn.active, .tabBtn:focus { background: #1c2530; color: #f3f4f6; border-bottom: 2.5px solid #2563eb; outline: none; }");
  client.println(".tabSection { margin-top:18px; }");
  client.println("</style>");

  // Skrypt obsługi zakładek
  client.println("<script>");
  client.println("function showTab(tabId) {");
  client.println("  var tabs = document.getElementsByClassName('tabSection');");
  client.println("  for (var i = 0; i < tabs.length; i++) tabs[i].style.display = 'none';");
  client.println("  document.getElementById(tabId).style.display = 'block';");
  client.println("  var btns = document.getElementsByClassName('tabBtn');");
  client.println("  for (var i = 0; i < btns.length; i++) btns[i].classList.remove('active');");
  client.println("  event.target.classList.add('active');");
  client.println("}");
  client.println("window.onload = function() { document.getElementById('defaultTab').click(); };");
  client.println("</script>");

  client.println("</div>");
  sendCommonHtmlFooter(client);
}

// void sendAboutPage(HttpConn &client) {
//   sendCommonHtmlHeader(client, "");

//   // Poczatek kontenera
//   client.println("<div class='container' style='max-width:1200px; margin:auto; background:#161b22; padding:36px 26px 28px 26px; border-radius:12px; box-shadow:none; color:#e5e7eb;'>");
//   client.println("<h2 style='color:#f3f4f6;'>PowerReset – Informacje o systemie</h2>");
//   client.println("<div style='margin:18px 0 26px 0;'>");

//   // Przyciskowe zakładki
//   client.println("<button class='tabBtn' onclick=\"showTab('funkcje')\" id='defaultTab'>Funkcjonalności</button>");
//   client.println("<button class='tabBtn' onclick=\"showTab('bezpieczenstwo')\">Bezpieczeństwo</button>");
//   client.println("<button class='tabBtn' onclick=\"showTab('aktualizacja')\">Aktualizacja firmware</button>");
//   client.println("<button class='tabBtn' onclick=\"showTab('techniczne')\">Dane techniczne</button>");
//   client.println("<button class='tabBtn' onclick=\"showTab('zastosowania')\">Zastosowania</button>");
//   client.println("<button class='tabBtn' onclick=\"showTab('historia')\">Historia wersji</button>");
//   client.println("<button class='tabBtn' onclick=\"showTab('autorzy')\">Autor</button>");
//   client.println("<button class='tabBtn' onclick=\"showTab('kontakt')\">Kontakt</button>");
//   client.println("<button class='tabBtn' onclick=\"showTab('licencja')\">Licencja</button>");
//   client.println("</div>");

//   // Załaduj plik HTML z treścią zakładek
//   File file = SPIFFS.open("/about.html", "r");
//   if (file) {
//     while (file.available()) {
//       client.write(file.read());
//     }
//     file.close();
//   } else {
//     client.println("<p style='color:#fca5a5;'>Błąd: Nie można otworzyć pliku /about.html</p>");
//   }

//   // Styl przycisków i sekcji
//   client.println("<style>");
//   client.println(".tabBtn { background: #161b22; color: #9ca3af; border: none; border-bottom: 2.5px solid transparent; font-size: 1em; padding: 10px 22px; cursor: pointer; border-radius: 8px 8px 0 0; margin-right: 4px; margin-bottom: 0; transition: background 0.25s, color 0.25s; }");
//   client.println(".tabBtn.active, .tabBtn:focus { background: #1c2530; color: #f3f4f6; border-bottom: 2.5px solid #2563eb; outline: none; }");
//   client.println(".tabSection { margin-top:18px; }");
//   client.println("</style>");

//   // Skrypt obsługi zakładek
//   client.println("<script>");
//   client.println("function showTab(tabId) {");
//   client.println("  var tabs = document.getElementsByClassName('tabSection');");
//   client.println("  for (var i = 0; i < tabs.length; i++) tabs[i].style.display = 'none';");
//   client.println("  document.getElementById(tabId).style.display = 'block';");
//   client.println("  var btns = document.getElementsByClassName('tabBtn');");
//   client.println("  for (var i = 0; i < btns.length; i++) btns[i].classList.remove('active');");
//   client.println("  event.target.classList.add('active');");
//   client.println("}");
//   client.println("window.onload = function() { document.getElementById('defaultTab').click(); };");
//   client.println("</script>");

//   // Koniec kontenera
//   client.println("</div>");

//   sendCommonHtmlFooter(client);
// }


void sendMainContainerBegin(HttpConn &client, const String &title) {
  // v2.19: wariant A - karta z naglowkiem (tytul po lewej, czas urzadzenia po prawej);
  // wersja i stopka sa juz w menu, wiec bez dublowania w kazdej karcie
  client.println("<div class='container' style='max-width:960px; margin:0 0 24px 0; background:#161b22; border:1px solid #222b36; padding:24px 26px; border-radius:12px; box-shadow:none; color:#e5e7eb;'>");
  client.println("<div style='display:flex; align-items:baseline; gap:12px; flex-wrap:wrap; margin-bottom:18px;'>");
  client.println("<h2 style='color:#f3f4f6; margin:0; font-size:1.3em;'>" + title + "</h2>");
  client.println("<span style='margin-left:auto; color:#9ca3af; font-size:0.85em;'>" + prTimeStatusLine() + "</span>");
  client.println("</div>");
}

