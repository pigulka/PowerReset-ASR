#ifndef MAIN_PAGE_HTML_H
#define MAIN_PAGE_HTML_H

#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include "globals.h"
#include "time_utils.h"
#include "channel_times.h"  // v2.17
#include "md20002.h"        // v2.25: skrot MD20002 na stronie glownej
#include "ping_watch.h"     // v2.50: skrot nadzoru ping

void sendCommonHtmlHeader(HttpConn &client, const String &title);
void sendCommonHtmlFooter(HttpConn &client);
String getInputStatusString(int i);
extern const String firmwareVersion;
extern bool inputMonitoringEnabled[4];
String prNtpStatusHtml();  // v2.06 (PowerReset.ino)
extern String inputLabels[4];

// =====================================================================================
// v2.18: strona glowna w wariancie A ("Sterownia"): ciemna, stan kanalu na pierwszym
// planie (znacznik OK/AWARIA/ROZRUCH/RESET/ZABLOKOWANY/CZEKA/NIEPILNOWANY), pasek postepu
// odliczania, wiersz informacji, przyciski i pasek czasow kanalu. Odswiezanie co 5 s
// (/api/mainStatus: kind/pct + dotychczasowe pola).
// =====================================================================================

static String prAutoOffTxt(int i) {
  if (relayStates[i] != "ON") return "";
  unsigned long el = millis() - relayOnTime[i];
  if (el >= prAutoOffMs(i)) return "";
  return "· auto-off za " + String((prAutoOffMs(i) - el) / 1000) + " s";
}

// naglowek kafelka + znacznik stanu + pasek postepu
static void prCardOpen(HttpConn &client, int c, const String &cap, const String &sub) {
  int pct;
  const char *k = prCardKind(c, pct);
  client.println("<article class='pc k-" + String(k) + "' id='card" + String(c) + "' data-k='" + String(k) + "'>");
  client.println("<div class='pc-h'><span class='cap'>" + cap + "</span>"
                 "<span class='nm edit' id='relayDesc" + String(c) + "' title='Kliknij, aby zmienić opis' onclick=\"enableEdit('relayDesc" + String(c) + "','" + linkDescriptions[c] +
                 "','/api/desc?relay=" + String(c) + "','Opis')\">" + linkDescriptions[c] + "</span>"
                 "<span class='st k-" + String(k) + "' id='chip" + String(c) + "'>" + String(prKindLabel(k)) + "</span></div>");
  client.println("<div class='sub'>" + sub + "</div>");
  if (linkDetails[c].length())   // v2.38: dlugi opis szczegolowy pod naglowkiem kafelka
    client.println("<div id='relayDet" + String(c) + "' style='color:#9ca3af;font-size:0.9em;line-height:1.4;margin:6px 0 4px 0;word-break:break-word;'>" + prHtml(linkDetails[c]) + "</div>");
  client.println(String("<div class='bar k-") + k + "' id='bar" + String(c) + "' style='display:" + (pct >= 0 ? "block" : "none") +
                 "'><div style='width:" + String(pct < 0 ? 0 : pct) + "%'></div></div>");
}

static String prInB(int i) {
  bool hi = digitalRead(inputPins[i]) == HIGH;
  return "<b id='inState" + String(i) + "' class='" + (hi ? "hi" : "lo") + "'>" + (hi ? "HIGH" : "LOW") + "</b>";
}
static String prRelB(int i) {
  bool on = relayStates[i] == "ON";
  return "<b id='relayState" + String(i) + "' class='" + (on ? "on" : "") + "'>" + (on ? "zał." : "wył.") + "</b> <span class='ao' id='autoOff" + String(i) + "'>" + prAutoOffTxt(i) + "</span>";
}
static String prMonForm(int i, bool pair) {
  bool m = inputMonitoringEnabled[i];
  String lbl = pair ? "E" + String(i + 1) + ": " : String("");
  return "<form method='POST' action='/toggleInput?input=" + String(i) + "' onsubmit=\"return confirm('" + String(m ? "Wyłączyć" : "Włączyć") +
         " monitorowanie wejścia E" + String(i + 1) + (pair ? "? Reset z tego wejścia wyłącza oba przekaźniki pary." : "?") + "');\">"
         "<button type='submit' class='btn " + (m ? "ghost" : "prim") + "'" +
         (autoResetEnabled ? String("") : String(" title='Auto-reset wyłączony – monitorowanie zadziała po jego włączeniu'")) + ">" + lbl +
         (m ? "Wyłącz monitorowanie" : "Włącz monitorowanie") + "</button></form>";
}
static void prCardTimes(HttpConn &client, int c) {
  client.println("<div class='times'><span>" + prChTimesLine(c) + "</span><a href='/settings'>zmień</a></div>");
  client.println("</article>");
}

// --- Strona główna ---
void sendMainPage(HttpConn &client) {
  sendCommonHtmlHeader(client, "Strona główna");

  // --- CSS (wariant A) ---
  client.println(F("<style>"
    ".main-content>h3{display:none}.main-content a{color:#7dd3fc}"
    ".pr-top{display:flex;align-items:center;gap:12px;flex-wrap:wrap}"
    ".pr-top h1{margin:0;font-size:22px;font-weight:700;color:#f9fafb}"
    ".muted{color:#9ca3af}.small{font-size:13px}"
    ".chip{display:inline-flex;align-items:center;gap:6px;padding:4px 11px;border-radius:999px;font-size:12px;font-weight:600;border:none;margin:0;box-shadow:none;cursor:default}"
    "button.chip{cursor:pointer}"
    ".chip.g{background:#10251a;color:#86efac}.chip.r{background:#3a1515;color:#fca5a5}"
    ".chip .dot{width:7px;height:7px;border-radius:50%;background:currentColor}"
    ".pr-line{display:flex;align-items:center;gap:10px;flex-wrap:wrap;color:#9ca3af;font-size:13px;margin:12px 0 16px 0}"
    ".grid{display:grid;grid-template-columns:repeat(2,minmax(0,1fr));gap:16px}"
    ".grid.one{grid-template-columns:minmax(0,640px);justify-content:center}"
    "@media(max-width:900px){.grid{grid-template-columns:1fr}}"
    ".pc{background:#161b22;border:1px solid #222b36;border-radius:12px;padding:18px 18px 14px 18px;display:flex;flex-direction:column;gap:11px;color:#e5e7eb}"
    ".pc.k-rozruch,.pc.k-czeka{border-color:#1e3a5f}.pc.k-awaria{border-color:#6b4a12}.pc.k-reset{border-color:#7c2d12}.pc.k-blok{border-color:#991b1b}"
    ".pc.k-off{background:#13171d;border-style:dashed;border-color:#2b3440}"
    ".pc-h{display:flex;align-items:center;gap:10px}"
    ".cap{font-size:12px;color:#9ca3af;font-weight:600;letter-spacing:.5px;white-space:nowrap}"
    ".nm{font-size:16px;font-weight:600;color:#f3f4f6}"
    ".sub{color:#9ca3af;font-size:13px}"
    ".st{margin-left:auto;padding:4px 10px;border-radius:6px;font-weight:700;font-size:12px;letter-spacing:.5px;white-space:nowrap}"
    ".st.k-ok{background:#12301f;color:#86efac}.st.k-rozruch,.st.k-czeka{background:#13294a;color:#93c5fd}"
    ".st.k-awaria{background:#3b2a0b;color:#fcd34d}.st.k-reset{background:#431407;color:#fdba74}"
    ".st.k-blok{background:#450a0a;color:#fca5a5}.st.k-off{background:#1f2630;color:#cbd5e1}"
    ".bar{height:6px;background:#1f2937;border-radius:4px;overflow:hidden}.bar>div{height:6px;background:#60a5fa;transition:width .4s}"
    ".bar.k-awaria>div{background:#f59e0b}.bar.k-reset>div{background:#fb923c}"
    ".stx{color:#cbd5e1;line-height:1.45}"
    ".info{display:flex;gap:6px 18px;flex-wrap:wrap;color:#9ca3af;font-size:13px}"
    ".hi{color:#86efac}.lo{color:#fcd34d}.on{color:#fdba74}.ao{color:#fdba74}"
    ".acts{display:flex;gap:8px;flex-wrap:wrap;align-items:center}.acts form{display:inline;margin:0}"
    ".btn{padding:9px 14px;border-radius:7px;border:1px solid #334155;background:#1e2733;color:#e5e7eb;font-size:13px;font-weight:600;cursor:pointer;margin:0;box-shadow:none}"
    ".btn:hover{background:#273244;color:#f9fafb}.btn.ghost{background:transparent;color:#cbd5e1}"
    ".btn.prim{border-color:#2563eb;background:#172554;color:#dbeafe}.btn.ok{border-color:#15803d;background:#14532d;color:#dcfce7}"
    ".relay-btn{padding:8px 14px;border-radius:7px;border:1px solid #b91c1c;background:#450a0a;color:#fecaca;font-weight:600;cursor:pointer}"
    ".times{border-top:1px solid #222b36;padding-top:10px;color:#9ca3af;font-size:12px;display:flex;gap:10px;align-items:baseline}"
    ".times b{color:#cbd5e1;font-weight:600}.times a{margin-left:auto;color:#7dd3fc}"
    ".edit{cursor:pointer;border-bottom:1px dashed #334155}.edit:hover{color:#fcd34d}"
    ".tile-edit{padding:5px 8px;border-radius:5px;border:1px solid #334155;background:#0f1216;color:#fcd34d;font-size:15px;width:220px}"
    ".save-ok{color:#86efac;font-size:12px;margin-left:6px}.save-err{color:#fca5a5;font-size:12px;margin-left:6px}"
    ".pr-foot{margin-top:22px;display:flex;align-items:center;gap:12px;flex-wrap:wrap;color:#9ca3af;font-size:13px;border-top:1px solid #1f2630;padding-top:14px}"
    ".pr-foot select{padding:8px 10px;border-radius:6px;background:#161b22;color:#e5e7eb;border:1px solid #334155}"
    ".pr-foot form{display:inline-flex;align-items:center;gap:8px;margin:0}"
    "</style>"));

  // --- JS: edycja nazw (bez zmian od v2.15) + odswiezanie kafelkow ---
  client.println("<script>");
  client.println("window.isEditing = false;");
  client.println("function enableEdit(id, oldValue, api, label) {");
  client.println("  window.isEditing = true;");
  client.println("  var tile = document.getElementById(id);");
  client.println("  tile.innerHTML = '<input type=\"text\" class=\"tile-edit\" maxlength=\"40\" id=\"'+id+'_edit\" value=\"'+oldValue.replace(/\\'/g, \"&#39;\")+'\" onblur=\"saveEdit(\\''+id+'\\',this.value,\\''+api+'\\')\" onkeydown=\"if(event.key==\\'Enter\\'){this.blur();}\">';");
  client.println("  setTimeout(function(){ document.getElementById(id+'_edit').focus(); }, 80);");
  client.println("}");
  client.println("function saveEdit(id, val, api) {");
  client.println("  if(!val.trim()){ var e0=document.getElementById(id); e0.textContent=''; var w=document.createElement('span'); w.className='save-err'; w.textContent='Nazwa nie może być pusta – nic nie zmieniono'; e0.appendChild(w); setTimeout(function(){ window.isEditing=false; fetchStatusAndUpdate(); },1500); return; }");
  client.println("  fetch(api, {method:'POST', headers:{'Content-Type':'application/x-www-form-urlencoded'}, body:'value='+encodeURIComponent(val)})");
  client.println("    .then(function(r){ if(r.status===401){ prConn(false,401); return Promise.reject(); } return r.ok ? r.text() : Promise.reject(); }).then(function(txt){");
  client.println("      var el=document.getElementById(id); el.textContent = txt.trim() || val; var ok=document.createElement('span'); ok.className='save-ok'; ok.textContent='✓ zapisano'; el.appendChild(ok);");
  client.println("    })");
  client.println("    .catch(function(){ var el=document.getElementById(id); el.textContent=''; var e=document.createElement('span'); e.className='save-err'; e.textContent='Błąd zapisu – spróbuj ponownie'; el.appendChild(e); });");
  client.println("  setTimeout(function(){ window.isEditing = false; fetchStatusAndUpdate(); }, 600);");
  client.println("}");
  client.println(F("var KL={ok:'OK',awaria:'AWARIA',rozruch:'ROZRUCH',reset:'RESET',blok:'ZABLOKOWANY',czeka:'CZEKA',off:'NIEPILNOWANY'};"
    "var prLast=0;"
    "function prK(el,base,k){if(el)el.className=base+' k-'+k;}"
    "function prForm(n,a,b,c){return n==1?a:((n%10>=2&&n%10<=4&&(n%100<10||n%100>=20))?b:c);}"
    "function prSummary(){var cs=document.querySelectorAll('.pc'),n={},u=document.body.getAttribute('data-unit')||'k';"
    "for(var i=0;i<cs.length;i++){var k=cs[i].getAttribute('data-k');n[k]=(n[k]||0)+1;}"
    "var w=function(x){return u=='p'?prForm(x,'para','pary','par'):prForm(x,'kanał','kanały','kanałów');},p=[];"
    "if(n.blok)p.push(n.blok+' '+w(n.blok)+' zablokowan'+(u=='p'?(n.blok==1?'a':'e'):(n.blok==1?'y':'e')));"
    "if(n.reset)p.push(n.reset+' w trakcie resetu');"
    "if(n.awaria)p.push(n.awaria+' '+w(n.awaria)+' w awarii');"
    "if(n.rozruch)p.push(n.rozruch+' w rozruchu');"
    "if(n.off)p.push(n.off+' niepilnowan'+(u=='p'?(n.off==1?'a':'e'):(n.off==1?'y':'e')));"
    "var s=document.getElementById('sumTxt');if(s)s.textContent=p.length?p.join(' · '):'wszystkie '+(u=='p'?'pary':'kanały')+' w normie';}"
    "function fetchStatusAndUpdate(){if(window.isEditing)return;"
    "fetch('/api/mainStatus',{cache:'no-store'}).then(function(r){if(!r.ok){prConn(false,r.status);throw 'http';}return r.json();})"
    ".then(function(d){prConn(true);prLast=Date.now();"
    "for(var i=0;i<4;i++){var e=document.getElementById('inState'+i);if(e){var hi=d['in'+i]==1;e.textContent=hi?'HIGH':'LOW';e.className=hi?'hi':'lo';}"
    "e=document.getElementById('relayState'+i);if(e){var on=d['relay'+i]=='ON';e.textContent=on?'zał.':'wył.';e.className=on?'on':'';}"
    "e=document.getElementById('autoOff'+i);if(e){var rm=parseInt(d['autoOffRemaining'+i]);e.textContent=rm>0?'· auto-off za '+rm+' s':'';}"
    "e=document.getElementById('inputLabel'+i);if(e&&!e.querySelector('input'))e.textContent=d['label'+i];"
    "e=document.getElementById('relayDesc'+i);if(e&&!e.querySelector('input'))e.textContent=d['desc'+i];"
    "e=document.getElementById('status'+i);if(e)e.innerHTML=d['status'+i];"
    "var c=document.getElementById('card'+i);if(c&&d['kind'+i]){var k=d['kind'+i],p=parseInt(d['pct'+i]);c.setAttribute('data-k',k);prK(c,'pc',k);"
    "var ch=document.getElementById('chip'+i);if(ch){ch.textContent=KL[k]||k;prK(ch,'st',k);}"
    "var b=document.getElementById('bar'+i);if(b){b.style.display=p>=0?'block':'none';prK(b,'bar',k);b.firstChild.style.width=(p>=0?p:0)+'%';}}}"
    "var pl=document.getElementById('placeStrLabel');if(pl&&!pl.querySelector('input'))pl.textContent=d.placeStr;"
    "var t=document.getElementById('currentTime');if(t)t.textContent=d.currentTime;prSummary();})"
    ".catch(function(e){if(e!=='http')prConn(false,0);});}"
    "setInterval(function(){var f=document.getElementById('fresh');if(f&&prLast)f.textContent='odświeżono '+Math.round((Date.now()-prLast)/1000)+' s temu';},1000);"
    "prPoll(fetchStatusAndUpdate,5000);"
    "window.addEventListener('load',function(){prSummary();fetchStatusAndUpdate();});"
    "</script>"));
  client.println("<script>document.body.setAttribute('data-unit','" + String(relayMode == 1 ? "p" : "k") + "');</script>");

  // --- Gorny wiersz: miejsce, IP, siec, auto-reset, czas ---
  IPAddress ip = Ethernet.localIP();
  bool linkOk = (Ethernet.linkStatus() == LinkON);
  client.println("<header class='pr-top'>");
  client.println("<h1 id='placeStrLabel' class='edit' title='Kliknij, aby zmienić nazwę miejsca' onclick=\"enableEdit('placeStrLabel','" + placeStr + "','/api/place','Nazwa miejsca')\">" + placeStr + "</h1>");
  client.println("<span class='muted'>" + ip.toString() + "</span>");
  client.println(String("<span class='chip ") + (linkOk ? "g'><span class='dot'></span>Sieć aktywna" : "r'><span class='dot'></span>Sieć offline") + "</span>");
  client.println(String("<form method='POST' action='/toggleAuto' style='display:inline;margin:0;' onsubmit=\"return confirm('") +
                 (autoResetEnabled ? "Wyłączyć auto-reset? Żadne wejście nie będzie pilnowane." : "Włączyć auto-reset? Wejścia z włączonym monitorowaniem będą resetowane automatycznie.") +
                 "');\"><button type='submit' class='chip " + (autoResetEnabled ? "g' title='Kliknij, aby wyłączyć'>Auto-reset włączony" : "r' title='Kliknij, aby włączyć'>Auto-reset wyłączony") + "</button></form>");
  client.println("<span style='margin-left:auto; color:#cbd5e1; font-variant-numeric:tabular-nums;' id='currentTime'>" + getCurrentDateTime() + "</span>");
  client.println("<form method='POST' action='/syncTime' style='display:inline;margin:0;'><button type='submit' class='btn ghost' title='Synchronizuj czas z serwerem NTP'>Synchronizuj</button></form>");
  client.println("</header>");

  // v2.50: pasek "Wymaga uwagi" (dane z /api/attention, odswiezane co 5 s; ukryty, gdy nic nie wymaga uwagi)
  client.println("<div id='attBar' style='display:none;margin:14px 0 0 0;padding:12px 16px;border-radius:10px;'></div>");
  client.println(F(R"JS(<script>
(function(){
function upd(){fetch('/api/attention',{cache:'no-store'}).then(function(r){return r.json();}).then(function(d){
var b=document.getElementById('attBar');if(!b)return;while(b.firstChild)b.removeChild(b.firstChild);
if(!d.i||!d.i.length){b.style.display='none';return;}
var red=false;for(var i=0;i<d.i.length;i++)if(d.i[i].l=='r')red=true;
b.style.display='block';b.style.background=red?'#3a1515':'#3b2a0b';b.style.border='1px solid '+(red?'#b91c1c':'#6b4a12');b.style.color=red?'#fecaca':'#fcd34d';
var h=document.createElement('b');h.textContent='Wymaga uwagi ('+d.i.length+')';b.appendChild(h);
var ul=document.createElement('div');ul.style.cssText='margin-top:6px;display:flex;flex-direction:column;gap:3px;font-size:14px;';
for(var j=0;j<d.i.length;j++){var it=d.i[j];var a=document.createElement('a');a.style.cssText='color:inherit;text-decoration:none;';
a.href=(it.h&&it.h.charAt(0)=='/')?it.h:'/';a.textContent=(it.l=='r'?'● ':'○ ')+it.t+' →';ul.appendChild(a);}
b.appendChild(ul);}).catch(function(){});}
upd();if(typeof prPoll==='function')prPoll(upd,5000);
})();
</script>)JS"));

  // v2.15: auto-reset wylaczony = wyrazny pasek
  if (!autoResetEnabled) {
    client.println("<div style='margin:14px 0 0 0; padding:12px 16px; border-radius:10px; background:#3a1515; border:1px solid #b91c1c; color:#fecaca; display:flex; align-items:center; gap:14px; flex-wrap:wrap;'>"
                   "<span><b>AUTO-RESET WYŁĄCZONY</b> – żadne wejście nie jest pilnowane, przekaźniki działają tylko ręcznie.</span>"
                   "<form method='POST' action='/toggleAuto' style='display:inline; margin:0 0 0 auto;' onsubmit=\"return confirm('Włączyć auto-reset? Wejścia z włączonym monitorowaniem będą resetowane automatycznie.');\">"
                   "<button type='submit' class='btn ok'>Włącz auto-reset</button></form></div>");
  }

  // --- Wiersz trybu i podsumowania ---
  int tiles = prActiveTiles();
  String mode;
  if (relayMode == 0) {
    String map = "";
    for (int i = 0; i < ACTIVE_RELAYS && i < 4; i++) map += String(i ? ", " : "") + "E" + String(i + 1) + "→R" + String(i + 1);
    mode = "osobno, " + String(ACTIVE_RELAYS) + " × 1 <span class='muted'>(" + map + ")</span>";
  } else {
    mode = "parami, " + String(tiles) + " × 2 <span class='muted'>(" + (tiles == 1 ? String("E1/E2→R1+R2") : String("E1/E2→R1+R2, E3/E4→R3+R4")) + ")</span>";
  }
  client.println("<div class='pr-line'><span>Tryb: <b style='color:#e5e7eb;'>" + mode + "</b></span><span>·</span><span id='sumTxt'>…</span>");
  if (tiles < (relayMode == 0 ? 4 : 2))
    client.println("<span>·</span><span>aktywne kanały: " + String(relayMode == 0 ? ACTIVE_RELAYS : tiles * 2) + " z 4 (<a href='/settings'>Czasy i limity</a>)</span>");
  client.println("<span style='margin-left:auto;' id='fresh'></span></div>");

  // --- KAFELKI ---
  client.println(tiles == 1 ? "<section class='grid one'>" : "<section class='grid'>");
  if (relayMode == 0) {
    for (int i = 0; i < 4; ++i) {
      if (!prChannelActive(i)) continue;
      prCardOpen(client, i, "KANAŁ " + String(i + 1),
                 "E" + String(i + 1) + " → R" + String(i + 1) + " · <span class='edit' id='inputLabel" + String(i) + "' title='Kliknij, aby zmienić nazwę wejścia' onclick=\"enableEdit('inputLabel" +
                 String(i) + "','" + inputLabels[i] + "','/api/label?input=" + String(i) + "','Nazwa wejścia')\">" + inputLabels[i] + "</span>");
      client.println("<div class='stx' id='status" + String(i) + "'>" + getInputStatusString(i) + "</div>");
      client.println("<div class='info'><span>Wejście " + prInB(i) + "</span><span>Przekaźnik R" + String(i + 1) + " " + prRelB(i) + "</span>"
                     "<span>Monitorowanie <b style='color:#e5e7eb;'>" + (inputMonitoringEnabled[i] ? "wł." : "wył.") + "</b></span></div>");
      client.println("<div class='acts'><button type='button' class='btn' onclick=\"location.href='/toggle?relay=" + String(i) + "'\">Przełącz R" + String(i + 1) + "</button>" +
                     prMonForm(i, false) + "</div>");
      prCardTimes(client, i);
    }
  } else {
    for (int j = 0; j < 2; ++j) {
      int a = j * 2, b = a + 1;
      if (!prChannelActive(a)) continue;
      String sub = "E" + String(a + 1) + "/E" + String(b + 1) + " → R" + String(a + 1) + "+R" + String(b + 1) + " · ";
      for (int k = a; k <= b; k++)
        sub += String(k == b ? " / " : "") + "<span class='edit' id='inputLabel" + String(k) + "' title='Kliknij, aby zmienić nazwę wejścia' onclick=\"enableEdit('inputLabel" + String(k) + "','" +
               inputLabels[k] + "','/api/label?input=" + String(k) + "','Nazwa wejścia')\">" + inputLabels[k] + "</span>";
      prCardOpen(client, a, "PARA " + String(j + 1), sub);
      client.println("<div class='stx'><b>E" + String(a + 1) + ":</b> <span id='status" + String(a) + "'>" + getInputStatusString(a) + "</span></div>");
      client.println("<div class='stx'><b>E" + String(b + 1) + ":</b> <span id='status" + String(b) + "'>" + getInputStatusString(b) + "</span></div>");
      client.println("<div class='info'><span>Wejścia E" + String(a + 1) + " " + prInB(a) + " / E" + String(b + 1) + " " + prInB(b) + "</span>"
                     "<span>R" + String(a + 1) + " " + prRelB(a) + " / R" + String(b + 1) + " " + prRelB(b) + "</span></div>");
      client.println("<div class='acts'>" + prMonForm(a, true) + prMonForm(b, true) + "</div>");
      // przekazniki pary: osobno albo razem (polaczone sterowanie, v2.14/v2.16)
      client.print("<div class='acts'>");
      client.print("<form method='POST' action='/togglePairLinked?pair=" + String(j) + "'><label style='display:inline-flex;align-items:center;gap:6px;color:#cbd5e1;font-size:13px;margin-right:6px;'><input type='checkbox' " +
                   String(relayPairLinked[j] ? "checked " : "") +
                   "onchange=\"if(confirm(this.checked ? 'Włączyć połączone sterowanie? Jeden przycisk przełączy oba przekaźniki pary.' : 'Wyłączyć połączone sterowanie? Każdy przekaźnik pary będzie przełączany osobno.')) this.form.submit(); else this.checked=!this.checked;\"> Połączone sterowanie</label></form>");
      if (relayPairLinked[j]) {
        client.print("<form method='POST' action='/toggle_confirm?pair=" + String(j) + "' onsubmit=\"return confirm('Przełączyć oba przekaźniki: " + String(a + 1) + " i " + String(b + 1) +
                     "?');\"><button type='submit' class='btn'>Przełącz oba (R" + String(a + 1) + "+R" + String(b + 1) + ")</button></form>");
      } else {
        for (int k = a; k <= b; k++)
          client.print("<form method='POST' action='/toggle_confirm?relay=" + String(k) + "' onsubmit=\"return confirm('Przełączyć przekaźnik " + String(k + 1) +
                       "?');\"><button type='submit' class='btn'>Przełącz R" + String(k + 1) + "</button></form>");
      }
      client.println("</div>");
      prCardTimes(client, a);
    }
  }
  client.println("</section>");
  prMdMainSection(client);  // v2.25: skrot 16 kanalow MD20002 (gdy Modbus wlaczony)
  prPingMainSection(client);  // v2.50: skrot nadzoru ping

  // --- Stopka: tryb pracy, czas NTP, wersja ---
  client.println("<div class='pr-foot'>");
  client.println("<form method='POST' action='/setRelayMode' onsubmit=\"return confirm('Zmienić tryb pracy przekaźników? Zmienia się to, które wejście resetuje które przekaźniki.');\">"
                 "<label for='relayMode'>Tryb pracy</label><select name='relayMode' id='relayMode'>");
  client.println(String("<option value='4x1'") + (relayMode == 0 ? " selected" : "") + ">Osobno – każde wejście swój przekaźnik (E1→R1, …)</option>");
  client.println(String("<option value='2x2'") + (relayMode == 1 ? " selected" : "") + ">Parami – para wejść, para przekaźników (E1/E2→R1+R2, …)</option>");
  client.println("</select><button type='submit' class='btn'>Zmień tryb</button></form>");
  client.println("<span class='small'>" + prNtpStatusHtml() + "</span>");
  client.println("<span style='margin-left:auto;'>PowerReset v<span id='firmwareVer'>" + String(firmwareVersion) + "</span> · © 2025 TAURON Dystrybucja S.A.</span>");
  client.println("</div>");

  sendCommonHtmlFooter(client);
}
#endif


// --- Funkcja pomocnicza do statusów (musisz mieć ją w kodzie!) ---
String getInputStatusString(int i) {
  // Jeśli nie monitorujemy lub globalny AutoReset jest off – zawsze „Praca normalna”
  // v2.06: wylaczone pilnowanie nie wyglada juz jak "Praca normalna"
  if (!autoResetEnabled) {
    return "<span style='color:#9ca3af;'>Auto-reset wyłączony – wejście nie jest pilnowane</span>";
  }
  if (!inputMonitoringEnabled[i]) {
    return "<span style='color:#9ca3af;'>Monitorowanie wyłączone</span>";
  }
  InputViewState view = getInputViewState(i);
  switch (view) {
    case VIEW_IDLE: return "<span style='color:#86efac;'>Praca normalna</span>";
    // v2.17: z pozostalym czasem (czasy kanalu) i numerem resetu
    case VIEW_WAITING_1MIN: return "<span style='color:#fcd34d;'>Wejście LOW – reset za " + prFmtSec((uint32_t)max(0L, prStateRemainSec(i))) + ", jeśli sygnał nie wróci</span>";
    case VIEW_DO_RESET: return "<span style='color:#fdba74;'>Reset w toku – jeszcze " + prFmtSec((uint32_t)max(0L, prStateRemainSec(i))) +
                               " (reset " + String(resetAttempts[i] + (relayMode == 1 ? resetAttempts[i ^ 1] : 0)) + " z " + String(prMaxResets(i)) + ")</span>";
    case VIEW_WAIT_START: return "<span style='color:#93c5fd;'>Restart, trwa rozruch urządzenia – zostało " + prFmtSec((uint32_t)max(0L, prStateRemainSec(i))) +
                                 " (reset " + String(resetAttempts[i] + (relayMode == 1 ? resetAttempts[i ^ 1] : 0)) + " z " + String(prMaxResets(i)) + ")</span>";
    case VIEW_PAIR_ACTIVE:  // v2.16: wczesniej "Nieznany stan"
      return "<span style='color:#93c5fd;'>Drugie wejście pary prowadzi reset, czeka na rozruch albo jest zablokowane – to wejście czeka</span>";
    case VIEW_MAX_ATTEMPTS:
      return "<div style='margin-top:8px;'>"
             "<span style='color:#fca5a5;'>Wykonano " + String(resetAttempts[i] + (relayMode == 1 ? resetAttempts[i ^ 1] : 0)) + " z " + String(prMaxResets(i)) + " resetów, wejście nadal w awarii – automat zatrzymany</span>"
             "<form method='POST' action='/resetAttempts' style='margin-top:6px;' onsubmit=\"return confirm('Odblokować automat? Liczniki resetów zostaną wyzerowane.');\">"
             "<button class='relay-btn' type='submit'>Reset prób</button>"
             "</form></div>";

    default: return "<span>Nieznany stan</span>";
  }
}
