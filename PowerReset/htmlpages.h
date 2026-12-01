#ifndef PAGES_H
#define PAGES_H

#include <Arduino.h>
#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include "globals.h"

// Prototypy wszystkich stron (GET)
void sendMainPage(HttpConn &client);
void sendChangeAuthPage(HttpConn &client);
void sendLogsPage(HttpConn &client);
void sendUpdateFirmwarePage(HttpConn &client);

// Prototypy funkcji GET do poszczególnych podstron (pełne widoki formularzy)
void sendChangeAuthPage_GET(HttpConn &client);
void sendChangeNetPage_GET(HttpConn &client);
void sendUpdateFirmwarePage_GET(HttpConn &client);
void sendChangeInputPage_GET(HttpConn &client, int inputIndex);
void sendAboutPage(HttpConn &client);

void sendMainContainerBegin(HttpConn &client, const String &title);


// Jeśli masz dodatkowe strony, dodaj tutaj kolejne prototypy

void sendConfigBackupPanel(HttpConn &client);  // v2.04
void prAccountSessionsBody(HttpConn &client);   // v2.48 (active_sessions.h)
#endif



