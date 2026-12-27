#pragma once

// Icons
#define IDI_APP_ACTIVE          101
#define IDI_APP_PAUSED          102

// Controls
#define IDC_LBL_COUNT           201
#define IDC_BTN_RESET_COUNT     202

// Group 1: Key Blocking
#define IDC_GRP_BLOCKING        210
#define IDC_CHK_DISABLE_4       211
#define IDC_CHK_NUMPAD4         212
#define IDC_CHK_ALLOW_INJECTED  213

// Group 2: Background & Startup
#define IDC_GRP_STARTUP         220
#define IDC_CHK_AUTOSTART       221
#define IDC_CHK_START_MIN       222

// Footer Actions
#define IDC_BTN_HIDE_TRAY       230
#define IDC_BTN_APPLY           231
#define IDC_BTN_EXIT            232

// Tray Menu Commands
#define IDM_TRAY_SHOW           301
#define IDM_TRAY_TOGGLE         302
#define IDM_TRAY_AUTOSTART      303
#define IDM_TRAY_EXIT           304

// Custom Window Messages
#define WM_APP_TRAYICON         (WM_APP + 1)
#define WM_APP_KEY_BLOCKED      (WM_APP + 2)
