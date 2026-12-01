#include "htmlpages.h"
#include "globals.h"
#include "functions.h"

void sendCommonHtmlHeader(HttpConn &client, const String &title);
void sendCommonHtmlFooter(HttpConn &client);



// v2.44: tresc zakladki "Statystyki" strony "Stan systemu" (bez naglowka/stopki strony)
void prSysStatsBody(HttpConn &client) {
    client.println("<div id='statsWrap' style='color:#e5e7eb;'>");

    // --- Skrypt AJAX ---
    client.println("<script>");
    client.println("function resetStats() {");
    client.println("  if(confirm('Na pewno wyzerować wszystkie statystyki?')){");
    client.println("    var xhttp = new XMLHttpRequest();");
    client.println("    xhttp.onreadystatechange = function(){");
    client.println("      if(this.readyState==4 && this.status==200){ reloadStats(); }");
    client.println("    };");
    client.println("    xhttp.open('POST','/resetStats',true); xhttp.send();");
    client.println("  }");
    client.println("}");
    client.println("function resetRestarts() {");
    client.println("  if(confirm('Zerować licznik restartów?')){");
    client.println("    var xhttp = new XMLHttpRequest();");
    client.println("    xhttp.onreadystatechange = function(){");
    client.println("      if(this.readyState==4 && this.status==200){ reloadStats(); }");
    client.println("    };");
    client.println("    xhttp.open('POST','/resetRestarts',true); xhttp.send();");
    client.println("  }");
    client.println("}");
    // v2.15: czasy jako d/h/min/s (wczesniej pelne godziny - reset 60 s dawal zawsze "0h")
    client.println("function fmtDur(t){t=Math.floor(t||0);var d=Math.floor(t/86400),h=Math.floor(t%86400/3600),m=Math.floor(t%3600/60),s=t%60;"
                   "return (d?d+' d ':'')+(d||h?h+' h ':'')+(d||h||m?m+' min ':'')+(d?'':s+' s');}");
    client.println("function esc(x){return String(x).replace(/[&<>\"']/g,function(c){return '&#'+c.charCodeAt(0)+';';});}");
    client.println("function reloadStats() {");
    client.println("  var xhttp = new XMLHttpRequest();");
    client.println("  xhttp.onreadystatechange = function(){");
    client.println("    if(this.readyState==4 && this.status==200){");
    client.println("      try {");
    client.println("        var d=JSON.parse(this.responseText);");
    client.println("        document.getElementById('uptime').textContent=fmtDur(d.deviceUptime);");
    client.println("        document.getElementById('totalUptime').textContent=fmtDur(d.totalUptime);");
    client.println("        document.getElementById('deviceRestarts').textContent=d.deviceRestarts;");
    client.println("        document.getElementById('lastRestart').textContent=d.lastRestartEpoch?new Date(d.lastRestartEpoch*1000).toLocaleString('pl-PL'):'czas nieznany';");
    client.println("        var relTab='';for(var i=0;i<d.relays.length;i++){relTab+='<tr><td>'+(i+1)+'</td><td>'+esc(d.relays[i].name)+'</td><td>'+d.relays[i].cycles+'</td><td>'+fmtDur(d.relays[i].active)+'</td></tr>';}");
    client.println("        document.getElementById('relayRows').innerHTML=relTab;");
    client.println("        var inpTab='';for(var i=0;i<d.inputs.length;i++){inpTab+='<tr><td>'+(i+1)+'</td><td>'+esc(d.inputs[i].name)+'</td><td>'+d.inputs[i].faults+'</td><td>'+fmtDur(d.inputs[i].lowTime)+'</td><td>'+fmtDur(d.inputs[i].active)+'</td></tr>';}");
    client.println("        document.getElementById('inputRows').innerHTML=inpTab;");
    client.println("        document.getElementById('loginAttempts').textContent=d.loginAttempts;");
    client.println("        document.getElementById('failedLoginAttempts').textContent=d.failedLoginAttempts;");
    client.println("        document.getElementById('globalLocks').textContent=d.globalLocks;");
    client.println("        document.getElementById('lastLogin').textContent=d.lastLoginTime+' z IP: '+d.lastLoginIP;");
    client.println("        document.getElementById('fwVersion').textContent=d.firmwareVersion;");
    client.println("        document.getElementById('fwDesc').textContent=d.firmwareDescription;");
    client.println("        document.getElementById('macAddr').textContent=d.mac;");
    client.println("        document.getElementById('ipAddr').textContent=d.ip;");
    client.println("        document.getElementById('subnet').textContent=d.subnet;");
    client.println("        document.getElementById('gateway').textContent=d.gateway;");
    client.println("        document.getElementById('dns').textContent=d.dns;");
    client.println("      } catch(e){ document.getElementById('uptime').innerHTML='Błąd danych!'; }");
    client.println("    }");
    client.println("  };");
    client.println("  xhttp.open('GET','/api/stats',true);");
    client.println("  xhttp.send();");
    client.println("}");
    client.println("window.addEventListener('load',reloadStats);");
    client.println("</script>");

    // --- Styl FLEX + panel ---
    client.println("<style>");
    client.println(".statsFlex {display:flex; flex-wrap:wrap; gap:24px;}");
    client.println(".statsCol {flex:1 1 0; min-width:320px; max-width:49%; display:flex; flex-direction:column; gap:18px;}");
    client.println(".panelSection {background:#12161c; border:1px solid #222b36; border-radius:12px; margin-bottom:0; box-shadow:none; padding:19px 14px 13px 14px;}");
    client.println(".panelSection h3{color:#f3f4f6; font-size:1.09em; margin:0 0 13px 0; font-weight:600; letter-spacing:.5px;}");
    client.println(".statsTable{width:100%;border-collapse:collapse;background:#161b22;margin:0 0 12px 0;}");
    client.println(".statsTable th, .statsTable td{border:1px solid #222b36;padding:7px 9px;text-align:center;font-size:0.99em;}");
    client.println(".statsTable th{background:#1c2530;color:#9ca3af;font-weight:600;}");
    client.println(".statsTable tr:nth-child(even){background:#12161c;}");
    client.println(".statsTable tr:nth-child(odd){background:#161b22;}");
    client.println("@media (max-width:900px){.statsFlex{flex-direction:column;}.statsCol{max-width:100%;}}");
    client.println("</style>");

    // FLEX UKŁAD: dwie kolumny
    client.println("<div class='statsFlex'>");

    // LEWA KOLUMNA
    client.println("<div class='statsCol'>");

    client.println("<div class='panelSection'><h3><span style='color:#f3f4f6'>Statystyki logowania do systemu</span></h3>");
    client.println("<table style='width:100%'><tr><td><b>Liczba wszystkich prób logowania:</b></td><td><span id='loginAttempts'>...</span></td></tr>");
    client.println("<tr><td><b>Liczba nieudanych prób:</b></td><td><span id='failedLoginAttempts'>...</span></td></tr>");
    client.println("<tr><td><b>Blokady globalne logowania (od startu):</b></td><td><span id='globalLocks'>...</span></td></tr>");
    client.println("<tr><td><b>Ostatnie udane logowanie:</b></td><td><span id='lastLogin'>...</span></td></tr>");
    client.println("</table></div>");

    client.println("<div class='panelSection'><h3><span style='color:#f3f4f6'>Informacje o systemie i sieci</span></h3>");
    client.println("<table style='width:100%'><tr><td><b>Wersja firmware:</b></td><td><span id='fwVersion'>...</span></td></tr>");
    client.println("<tr><td><b>Opis aktualizacji:</b></td><td><span id='fwDesc'>...</span></td></tr>");
    client.println("<tr><td><b>Adres MAC:</b></td><td><span id='macAddr'>...</span></td></tr>");
    client.println("<tr><td><b>Adres IP:</b></td><td><span id='ipAddr'>...</span></td></tr>");
    client.println("<tr><td><b>Maska:</b></td><td><span id='subnet'>...</span></td></tr>");
    client.println("<tr><td><b>Brama:</b></td><td><span id='gateway'>...</span></td></tr>");
    client.println("<tr><td><b>Serwer DNS:</b></td><td><span id='dns'>...</span></td></tr>");
    client.println("</table></div>");

    // --- Przyciski ---
    client.println("<div style='margin-top:19px;text-align:center;'>");
    client.println("<button class='danger' onclick='resetStats()' style='margin-right:11px;'>Zeruj wszystkie statystyki</button>");
    client.println("<button class='danger' onclick='resetRestarts()'>Zeruj liczbę restartów</button>");
    client.println("</div>");

    client.println("</div>"); // .statsCol LEFT

    // PRAWA KOLUMNA
    client.println("<div class='statsCol'>");

    client.println("<div class='panelSection'><h3><span style='color:#f3f4f6'>Czas pracy i restarty</span></h3>");
    client.println("<table style='width:100%'><tr><td><b>Aktualny uptime:</b></td><td><span id='uptime'>...</span></td></tr>");
    client.println("<tr><td><b>Całkowity czas pracy:</b></td><td><span id='totalUptime'>...</span></td></tr>");
    client.println("<tr><td><b>Liczba restartów:</b></td><td><span id='deviceRestarts'>...</span></td></tr>");
    client.println("<tr><td><b>Ostatni restart:</b></td><td><span id='lastRestart'>...</span></td></tr>");
    client.println("</table></div>");

    client.println("<div class='panelSection'><h3><span style='color:#f3f4f6'>Przekaźniki</span></h3>");
    client.println("<table class='statsTable'><tr><th>#</th><th>Nazwa</th><th>Załączenia</th><th>Czas załączenia</th></tr>");
    client.println("<tbody id='relayRows'></tbody>");
    client.println("</table></div>");

    client.println("<div class='panelSection'><h3><span style='color:#f3f4f6'>Wejścia</span></h3>");
    client.println("<table class='statsTable'><tr><th>#</th><th>Nazwa</th><th>Awarie (spadki do LOW)</th><th>Czas w awarii</th><th>Czas OK</th></tr>");
    client.println("<tbody id='inputRows'></tbody>");
    client.println("</table>");
    client.println("<small style='color:#9ca3af;'>Liczniki od ostatniego zerowania lub restartu urządzenia; wejścia sprawdzane co 1 s (krótsze zaniki mogą nie zostać policzone).</small></div>");

    client.println("</div>"); // .statsCol RIGHT

    client.println("</div>"); // .statsFlex

    client.println("</div>"); // #statsWrap
}

// v2.44: stary adres /stats prowadzi do zakladki "Statystyki" strony "Stan systemu"
void sendStatsPage(HttpConn &client) {
    sendRedirect303(client, "/diagnostyka#stats");
}




