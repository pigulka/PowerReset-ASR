// =====================================================================================
// ui_style.h - v2.20: jedna kolorystyka dla calego panelu (wariant A "Sterownia",
// dokladnie kolory strony glownej). Uzywane we wspolnym naglowku i w prostych stronach
// (logowanie, bledy, 404, potwierdzenia), ktore nie maja menu.
// =====================================================================================
// Paleta (jedyne dozwolone kolory):
//   tlo #0f1216 · menu #12161c · karta #161b22 · ramka #222b36 · pole/ramka pola #334155
//   przycisk #1e2733 (hover #273244) · wiersz/naglowek #1c2530 · linia #1f2630
//   tekst #f9fafb #f3f4f6 #e5e7eb #cbd5e1 #9ca3af · odnosnik #7dd3fc
//   OK #86efac (tlo #12301f) · awaria #fcd34d (#3b2a0b) · rozruch #93c5fd (#13294a)
//   reset #fdba74 (#431407) · blad #fca5a5 (#450a0a / #3a1515)
//   przycisk glowny: ramka #2563eb, tlo #172554, tekst #dbeafe
//   przycisk usun:   ramka #b91c1c, tlo #450a0a, tekst #fecaca
//   przycisk zielony: ramka #15803d, tlo #14532d, tekst #dcfce7
#pragma once

#define PR_UI_FONT "'Segoe UI', system-ui, -apple-system, Roboto, Arial, sans-serif"

// przyciski, pola, tabele - wspolne dla wszystkich stron
#define PR_UI_CONTROLS_CSS \
  "button,.btn{display:inline-block;padding:9px 16px;border-radius:7px;border:1px solid #334155;background:#1e2733;color:#e5e7eb;" \
  "font-weight:600;font-size:0.95em;font-family:inherit;line-height:1.25;cursor:pointer;margin:3px;text-decoration:none;box-shadow:none;transition:background .15s,color .15s}" \
  "button:hover,.btn:hover{background:#273244;color:#f9fafb}button:active,.btn:active{filter:brightness(0.92)}" \
  "button:disabled{opacity:.5;cursor:not-allowed}" \
  ".prim,.btn.prim{border-color:#2563eb;background:#172554;color:#dbeafe}.prim:hover,.btn.prim:hover{background:#172554;color:#f9fafb;filter:brightness(1.25)}" \
  ".danger,.btn.danger{border-color:#b91c1c;background:#450a0a;color:#fecaca}.danger:hover,.btn.danger:hover{background:#450a0a;color:#f9fafb;filter:brightness(1.3)}" \
  ".okb,.btn.ok{border-color:#15803d;background:#14532d;color:#dcfce7}.okb:hover,.btn.ok:hover{background:#14532d;color:#f9fafb;filter:brightness(1.25)}" \
  ".ghost,.btn.ghost{background:transparent;color:#cbd5e1}" \
  "input[type=text],input[type=number],input[type=password],input[type=email],input[type=file],input[type=time],select,textarea{background:#0f1216;color:#e5e7eb;" \
  "border:1px solid #334155;border-radius:7px;padding:8px 10px;font-size:0.95em;font-family:inherit;box-sizing:border-box}" \
  "input::placeholder,textarea::placeholder{color:#9ca3af}" \
  "input:focus,select:focus,textarea:focus{outline:2px solid #2563eb;outline-offset:0}" \
  "input[type=checkbox],input[type=radio]{accent-color:#2563eb}input[type=time]{color-scheme:dark}" \
  "input[type=file]::file-selector-button{border:1px solid #334155;background:#1e2733;color:#e5e7eb;border-radius:6px;padding:6px 12px;margin-right:10px;cursor:pointer}" \
  "a{color:#7dd3fc}a:hover{color:#bae6fd}" \
  "table{border-collapse:collapse;color:#e5e7eb}th{color:#e5e7eb;background:#1c2530}td{border-bottom:1px solid #222b36}" \
  "code,pre{background:#0f1216;border:1px solid #222b36;border-radius:6px;color:#cbd5e1}" \
  "hr{border:none;border-top:1px solid #1f2630}"

// poczatek <head> prostych stron bez menu (kontrolki dopisuje prBareHead z PR_UI_CSS)
#define PR_BARE_HEAD_START \
  "<meta charset='UTF-8'><meta name='viewport' content='width=device-width,initial-scale=1'>" \
  "<style>html,body{margin:0;background:#0f1216;color:#e5e7eb;font-family:" PR_UI_FONT ";}" \
  "body{padding:40px 20px;box-sizing:border-box}" \
  "body>*{max-width:640px;margin-left:auto;margin-right:auto}" \
  "h1,h2,h3{color:#f3f4f6;font-weight:600}p,li{color:#cbd5e1;line-height:1.5}"

// v2.20: jedna kopia stylu w pamieci programu (zamiast wklejania makra w kazdej stronie)
class HttpConn;
extern const char PR_UI_CSS[];       // = PR_UI_CONTROLS_CSS
void prUiCss(HttpConn &client);      // wypisuje PR_UI_CSS
void prBareHead(HttpConn &client);   // <meta> + <style> dla prostych stron bez menu
