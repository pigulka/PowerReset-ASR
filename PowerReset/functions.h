#ifndef FUNCTIONS_H
#define FUNCTIONS_H

#include "net_compat.h"  // H1: ETH.h zamiast Ethernet.h
#include <Arduino.h>
#include <vector>

struct FileInfo {
    String name;
    size_t size;
    time_t mtime;
};

std::vector<String> getSortedLogBackups();

String createLogsBackup();
String formatMac(const byte* mac, size_t len = 6);
String ipToString(IPAddress ip);
InputViewState getInputViewState(int i);

// POST handlers
void setRelayState(int relayIndex, bool state);
void handleChangeAuthPage_POST(HttpConn &client, const String &body);
void handleChangeNetPage_POST(HttpConn &client, const String &body);
void handleChangePlacePage_POST(HttpConn &client, const String &body);
void handleChangeLinkPage_POST(HttpConn &client, int relayIndex, const String &body);
void handleChangeAllLinksPage_POST(HttpConn &client, const String &body);
void handleChangeInputPage_POST(HttpConn &client, int inputIndex, const String &body);
void handleUpdateFirmware_POST(HttpConn &client, const String &headers, int contentLength);
void handleClearLogs_POST(HttpConn &client);

// GET handlers
void sendChangeAuthPage_GET(HttpConn &client);
void sendChangeNetPage_GET(HttpConn &client);
void sendChangeLinkPage_GET(HttpConn &client, int relayIndex);
void sendMainPage(HttpConn &client);
void sendUpdateFirmwarePage_GET(HttpConn &client);
void sendLogPage_GET(HttpConn &client);
void sendChangeInputPage_GET(HttpConn &client, int inputIndex);
void sendInputsPage_GET(HttpConn &client);
void sendResetESPConfirmPage_GET(HttpConn &client);
void sendToggleRelayConfirmPage(HttpConn &client, int relayIndex);

// Dynamic GET/POST routing helpers
void handleToggleAutoReset_POST(HttpConn &client);
void handleResetESPConfirm_POST(HttpConn &client);
void handleResetAttempts_POST(HttpConn &client);
void handleToggleInput_POST(HttpConn &client, const String &requestLine);
void handleChangeInputPage_GET(HttpConn &client, const String &requestLine);
void handleChangeInputPage_POST(HttpConn &client, const String &requestLine, const String &body);
void handleChangeLink_POST(HttpConn &client, const String &requestLine, const String &body);
void handleChangeLinkPage_GET(HttpConn &client, const String &requestLine);
void handleToggleRelayConfirmPage_GET(HttpConn &client, const String &requestLine);
void handleToggleRelayConfirm_POST(HttpConn &client, const String &requestLine);
void sendLogBackupsPage_GET(HttpConn &client);
void handleDownloadLogBackup_GET(HttpConn & client, const String &fileParamRaw);


// HTML helpers
void sendHttpError(HttpConn &client, const String &status, const String &message);

// Utility functions
String getCurrentDateTime();
String getParamValue(const String &body, const String &param);
bool isPasswordStrong(const String &password);
String urlDecode(const String &src);
int extractRelayIndex(const String &requestLine);
int extractInputIndex(const String &requestLine);
int extractParamValue(const String &requestLine, const String &param);
void reconnectEthernet();
void readStoredErrors();

void toggleRelay(int index, const String &who = "");  // v2.06
String prRelayName(int index);  // v2.06: "Przekaźnik 2 (opis)"
void handleAutoResetLogic();
void handleHttpRequest(HttpConn &client);
void handleGetRequest(HttpConn &client, const String &requestLine, const String &headers);
void handlePostRequest(HttpConn &client, const String &requestLine, const String &body, const String &headers);
String readHttpHeaders(HttpConn &client);
String readHttpHeaders(HttpConn &client, uint32_t deadlineMs, size_t hardLimit);
String readHttpBody(HttpConn &client, int contentLen);
void handleLogout(HttpConn &client);
void sendNotFound(HttpConn &client);
void sendLogBackupViewPage(HttpConn & client, const String &fileName);
void handleDownloadLogFile(HttpConn & client, const String &filePath);
// Przełącza przekaźnik o zadanym numerze (relayNum) na zadany stan (true-włączony, false-wyłączony)
void sendPanelDiagnostyczny(HttpConn & client);
void sendUpdateFirmwarePage(HttpConn &client);
void handleRenameLogBackup_POST(HttpConn &client, const String &body);
void handleDeleteLogBackup_POST(HttpConn &client, const String &body);
void listFilesInSPIFFS();
void sendStatsPage(HttpConn &client);
void prSysStatsBody(HttpConn &client);   // v2.44
void sendRedirect303(HttpConn &client, const String &loc);
void prSysWatchdogBody(HttpConn &client);
void prSysOverviewBody(HttpConn &client);
void sendDiagnosticPage(HttpConn &client);
int getNextBackupNumber();
void sendWatchdogPage_GET(HttpConn &client);
void saveRelayMode(int mode);
int getContentLength(const String &headers);
void setRelayState(int relayIndex, bool state);
void handleSetRelayMode_POST(HttpConn &client, const String &body);
void triggerRelay(int inputIndex);
int getIntParam(const String &requestLine, const String &key);
String getBodyParam(const String &body, const String &key);
void handleApiTime_POST(HttpConn &client);  // v2.01
void handleConfigRestore_POST(HttpConn &client);  // v2.04
void saveSystemSettings();
String decodeUrl(const String &str);
void sendLoginPage(HttpConn & client, String msg);
void sendApiMainStatus(HttpConn &client);
void sendApiAttention(HttpConn &client);   // v2.50
String getResetReason();                    // sendWatchDog.cpp

//telnet
//void setRelay(int idx, bool state) { digitalWrite(relayPins[idx-1], state ? HIGH : LOW); }
// void setMonitoring(int idx, bool state) { inputMonitoringEnabled[idx-1] = state; }
// bool getRelayState(int idx) { return digitalRead(relayPins[idx-1]); }
// bool getMonitoringState(int idx) { return inputMonitoringEnabled[idx-1]; }
// void sendDeviceStatus(HttpConn & c) { c.println("TODO: status"); }
// void sendLastLogs(HttpConn & c, int count) { c.println("TODO: logi"); }
// void sendSerialEvents(HttpConn & c, int count) { c.println("TODO: serial"); }
//telnet





#endif // FUNCTIONS_H

