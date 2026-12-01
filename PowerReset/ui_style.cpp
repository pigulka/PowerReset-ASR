// ui_style.cpp - v2.20: jedna kopia wspolnego stylu (wariant A)
#include "ui_style.h"
#include "http_conn.h"

const char PR_UI_CSS[] = PR_UI_CONTROLS_CSS;

void prUiCss(HttpConn &client) { client.print(PR_UI_CSS); }

void prBareHead(HttpConn &client) {
  client.print(PR_BARE_HEAD_START);
  client.print(PR_UI_CSS);
  client.print("</style>");
}
