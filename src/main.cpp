#ifndef UNICODE
#define UNICODE
#endif
#ifndef _UNICODE
#define _UNICODE
#endif
#define WIN32_LEAN_AND_MEAN

#include <windows.h>
#include <commctrl.h>
#include <shellapi.h>
#include <atomic>
#include <string>

#include "resource.h"

namespace {

constexpr wchar_t kAppName[]        = L"Key4Blocker";
constexpr wchar_t kWindowClass[]    = L"Key4BlockerMainWindowClass";
constexpr wchar_t kMutexName[]      = L"Local\\Key4Blocker_SingleInstance_Mutex";
constexpr wchar_t kRegSettingsKey[] = L"Software\\Key4Blocker";
constexpr wchar_t kRegRunKey[]      = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr UINT    kTrayIconId       = 1;

// Logical client dimensions at 96 DPI
constexpr int kClientWidth   = 480;
constexpr int kClientHeight  = 496;
constexpr int kHeaderHeight  = 76;
constexpr int kGrp1Top       = 124;
constexpr int kGrp1Height    = 150;
constexpr int kGrp2Top       = 286;
constexpr int kGrp2Height    = 120;
constexpr int kFooterLineY   = 440;

enum class FeedbackState {
    Default,
    Dirty,
    Applied
};

struct AppSettings {
    bool blockingEnabled = true;
    bool blockNumpad4    = false;
    bool allowInjected   = true;
    bool autoStart       = false;
    bool startMinimized  = false;

    bool operator==(const AppSettings& o) const {
        return blockingEnabled == o.blockingEnabled &&
               blockNumpad4    == o.blockNumpad4 &&
               allowInjected   == o.allowInjected &&
               autoStart       == o.autoStart &&
               startMinimized  == o.startMinimized;
    }
    bool operator!=(const AppSettings& o) const { return !(*this == o); }
};

// Application state
HINSTANCE g_hInst          = nullptr;
HWND      g_hMainWnd       = nullptr;
HHOOK     g_hKeyboardHook  = nullptr;
HANDLE    g_hMutex         = nullptr;

HICON     g_hIconActiveLg  = nullptr;
HICON     g_hIconActiveSm  = nullptr;
HICON     g_hIconPausedLg  = nullptr;
HICON     g_hIconPausedSm  = nullptr;

HFONT     g_hFontTitle     = nullptr;
HFONT     g_hFontSemibold  = nullptr;
HFONT     g_hFontNormal    = nullptr;
HFONT     g_hFontSmall     = nullptr;

HBRUSH    g_hBrushHeader   = nullptr;
HBRUSH    g_hBrushBody     = nullptr;

UINT      g_msgTaskbarCreated = 0;
UINT      g_msgActivateApp    = 0;
UINT      g_dpi               = 96;

bool          g_trayAdded     = false;
bool          g_shownTrayTip  = false;
bool          g_isExiting     = false;
FeedbackState g_feedbackState = FeedbackState::Default;

// Committed (applied) settings vs. UI draft settings
AppSettings g_saved{};
AppSettings g_draft{};

// Atomics read inside the low-level keyboard hook
std::atomic<bool>     g_hookBlockingEnabled{ true };
std::atomic<bool>     g_hookBlockNumpad4{ false };
std::atomic<bool>     g_hookAllowInjected{ true };
std::atomic<uint64_t> g_blockedCount{ 0 };

// Control handles
HWND g_lblCount      = nullptr;
HWND g_btnResetCount = nullptr;
HWND g_grpBlocking   = nullptr;
HWND g_chkDisable4   = nullptr;
HWND g_chkNumpad4    = nullptr;
HWND g_chkInjected   = nullptr;
HWND g_grpStartup    = nullptr;
HWND g_chkAutoStart  = nullptr;
HWND g_chkStartMin   = nullptr;
HWND g_btnHideTray   = nullptr;
HWND g_btnApply      = nullptr;
HWND g_btnExit       = nullptr;

int Scale(int value) {
    return MulDiv(value, static_cast<int>(g_dpi), 96);
}

UINT GetWindowDpiSafe(HWND hwnd) {
    using GetDpiForWindowFn = UINT(WINAPI*)(HWND);
    HMODULE user32 = GetModuleHandleW(L"user32.dll");
    if (user32) {
        auto fn = reinterpret_cast<GetDpiForWindowFn>(
            reinterpret_cast<void*>(GetProcAddress(user32, "GetDpiForWindow")));
        if (fn && hwnd) {
            UINT dpi = fn(hwnd);
            if (dpi > 0) return dpi;
        }
    }
    HDC hdc = GetDC(hwnd);
    UINT dpi = hdc ? static_cast<UINT>(GetDeviceCaps(hdc, LOGPIXELSX)) : 96;
    if (hdc) ReleaseDC(hwnd, hdc);
    return dpi > 0 ? dpi : 96;
}

std::wstring GetExecutablePath() {
    wchar_t buf[MAX_PATH * 2]{};
    DWORD len = GetModuleFileNameW(nullptr, buf, static_cast<DWORD>(std::size(buf)));
    return std::wstring(buf, len);
}

// Registry helpers
DWORD ReadRegDword(const wchar_t* valueName, DWORD defaultValue) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegSettingsKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return defaultValue;
    }
    DWORD data = defaultValue;
    DWORD dataSize = sizeof(data);
    DWORD type = 0;
    if (RegQueryValueExW(hKey, valueName, nullptr, &type, reinterpret_cast<LPBYTE>(&data), &dataSize) != ERROR_SUCCESS ||
        type != REG_DWORD) {
        data = defaultValue;
    }
    RegCloseKey(hKey);
    return data;
}

void WriteRegDword(const wchar_t* valueName, DWORD value) {
    HKEY hKey = nullptr;
    if (RegCreateKeyExW(HKEY_CURRENT_USER, kRegSettingsKey, 0, nullptr, 0, KEY_WRITE, nullptr, &hKey, nullptr) == ERROR_SUCCESS) {
        RegSetValueExW(hKey, valueName, 0, REG_DWORD, reinterpret_cast<const BYTE*>(&value), sizeof(value));
        RegCloseKey(hKey);
    }
}

bool IsAutoStartEnabled() {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegRunKey, 0, KEY_READ, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    wchar_t buf[MAX_PATH * 2]{};
    DWORD bufSize = sizeof(buf);
    DWORD type = 0;
    bool exists = (RegQueryValueExW(hKey, kAppName, nullptr, &type, reinterpret_cast<LPBYTE>(buf), &bufSize) == ERROR_SUCCESS &&
                   (type == REG_SZ || type == REG_EXPAND_SZ) && buf[0] != L'\0');
    RegCloseKey(hKey);
    return exists;
}

bool SetAutoStartEnabled(bool enable) {
    HKEY hKey = nullptr;
    if (RegOpenKeyExW(HKEY_CURRENT_USER, kRegRunKey, 0, KEY_WRITE, &hKey) != ERROR_SUCCESS) {
        return false;
    }
    LSTATUS st = ERROR_SUCCESS;
    if (enable) {
        std::wstring cmd = L"\"" + GetExecutablePath() + L"\" --minimized";
        st = RegSetValueExW(
            hKey, kAppName, 0, REG_SZ,
            reinterpret_cast<const BYTE*>(cmd.c_str()),
            static_cast<DWORD>((cmd.size() + 1) * sizeof(wchar_t)));
    } else {
        st = RegDeleteValueW(hKey, kAppName);
        if (st == ERROR_FILE_NOT_FOUND) st = ERROR_SUCCESS;
    }
    RegCloseKey(hKey);
    return st == ERROR_SUCCESS;
}

void SyncHookAtomics() {
    g_hookBlockingEnabled.store(g_saved.blockingEnabled, std::memory_order_relaxed);
    g_hookBlockNumpad4.store(g_saved.blockNumpad4, std::memory_order_relaxed);
    g_hookAllowInjected.store(g_saved.allowInjected, std::memory_order_relaxed);
}

void LoadSettings() {
    g_saved.blockingEnabled = (ReadRegDword(L"BlockingEnabled", 1) != 0);
    g_saved.blockNumpad4    = (ReadRegDword(L"BlockNumpad4", 0) != 0);
    g_saved.allowInjected   = (ReadRegDword(L"AllowInjected", 1) != 0);
    g_saved.startMinimized  = (ReadRegDword(L"StartMinimized", 0) != 0);
    g_saved.autoStart       = IsAutoStartEnabled();

    if (g_saved.autoStart) {
        SetAutoStartEnabled(true);
    }

    g_draft = g_saved;
    SyncHookAtomics();
}

bool SaveAndApplySettings(const AppSettings& next) {
    if (next.autoStart != g_saved.autoStart) {
        if (!SetAutoStartEnabled(next.autoStart)) {
            MessageBoxW(g_hMainWnd, L"Could not update Windows startup setting.", kAppName, MB_ICONWARNING | MB_OK);
            return false;
        }
    }

    g_saved = next;
    g_draft = next;

    WriteRegDword(L"BlockingEnabled", g_saved.blockingEnabled ? 1 : 0);
    WriteRegDword(L"BlockNumpad4",    g_saved.blockNumpad4 ? 1 : 0);
    WriteRegDword(L"AllowInjected",   g_saved.allowInjected ? 1 : 0);
    WriteRegDword(L"StartMinimized",  g_saved.startMinimized ? 1 : 0);

    SyncHookAtomics();
    return true;
}

// Low-level keyboard hook: intercepts and discards '4' key presses
LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && lParam != 0 && g_hookBlockingEnabled.load(std::memory_order_relaxed)) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        const bool isTopRow4 = (kb->vkCode == 0x34); // '4' / '$'
        const bool isNumpad4 = (kb->vkCode == VK_NUMPAD4) && g_hookBlockNumpad4.load(std::memory_order_relaxed);

        if (isTopRow4 || isNumpad4) {
            const bool isInjected = (kb->flags & LLKHF_INJECTED) != 0;
            if (!isInjected || !g_hookAllowInjected.load(std::memory_order_relaxed)) {
                if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                    g_blockedCount.fetch_add(1, std::memory_order_relaxed);
                    if (g_hMainWnd) {
                        PostMessageW(g_hMainWnd, WM_APP_KEY_BLOCKED, 0, 0);
                    }
                }
                return 1;
            }
        }
    }
    return CallNextHookEx(g_hKeyboardHook, nCode, wParam, lParam);
}

void InstallKeyboardHook() {
    if (!g_hKeyboardHook) {
        g_hKeyboardHook = SetWindowsHookExW(WH_KEYBOARD_LL, LowLevelKeyboardProc, g_hInst, 0);
    }
}

void UninstallKeyboardHook() {
    if (g_hKeyboardHook) {
        UnhookWindowsHookEx(g_hKeyboardHook);
        g_hKeyboardHook = nullptr;
    }
}

// System Tray management
void UpdateTrayIcon(bool addIfMissing = false, bool showBalloon = false) {
    if (!g_hMainWnd) return;

    NOTIFYICONDATAW nid{};
    nid.cbSize = sizeof(nid);
    nid.hWnd = g_hMainWnd;
    nid.uID = kTrayIconId;
    nid.uFlags = NIF_ICON | NIF_MESSAGE | NIF_TIP;
    nid.uCallbackMessage = WM_APP_TRAYICON;

    const bool active = g_saved.blockingEnabled;
    nid.hIcon = active ? g_hIconActiveSm : g_hIconPausedSm;

    const wchar_t* tip = active
        ? L"Key4Blocker — '4' key is blocked"
        : L"Key4Blocker — Paused ('4' key works normally)";
    lstrcpynW(nid.szTip, tip, static_cast<int>(std::size(nid.szTip)));

    if (showBalloon) {
        nid.uFlags |= NIF_INFO;
        nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
        lstrcpynW(nid.szInfoTitle, L"Key4Blocker is running in System Tray", static_cast<int>(std::size(nid.szInfoTitle)));
        lstrcpynW(nid.szInfo, L"Your '4' key stays blocked in the background. Click the tray icon anytime to open or exit.", static_cast<int>(std::size(nid.szInfo)));
    }

    if (!g_trayAdded) {
        if (addIfMissing) {
            if (Shell_NotifyIconW(NIM_ADD, &nid)) {
                g_trayAdded = true;
            }
        }
    } else {
        Shell_NotifyIconW(NIM_MODIFY, &nid);
    }
}

void RemoveTrayIcon() {
    if (g_trayAdded && g_hMainWnd) {
        NOTIFYICONDATAW nid{};
        nid.cbSize = sizeof(nid);
        nid.hWnd = g_hMainWnd;
        nid.uID = kTrayIconId;
        Shell_NotifyIconW(NIM_DELETE, &nid);
        g_trayAdded = false;
    }
}

void UpdateCountLabel() {
    if (!g_lblCount) return;
    std::wstring text = L"Blocked '4' presses this session: " + std::to_wstring(g_blockedCount.load());
    SetWindowTextW(g_lblCount, text.c_str());
}

void UpdateSubOptionStates() {
    const BOOL subEnabled = g_draft.blockingEnabled ? TRUE : FALSE;
    if (g_chkNumpad4)  EnableWindow(g_chkNumpad4,  subEnabled);
    if (g_chkInjected) EnableWindow(g_chkInjected, subEnabled);
}

void UpdateApplyButtonState() {
    const bool hasChanges = (g_draft != g_saved);
    if (g_btnApply) {
        EnableWindow(g_btnApply, hasChanges ? TRUE : FALSE);
    }
    if (hasChanges) {
        g_feedbackState = FeedbackState::Dirty;
    } else if (g_feedbackState == FeedbackState::Dirty) {
        g_feedbackState = FeedbackState::Default;
    }

    UpdateSubOptionStates();
    InvalidateRect(g_hMainWnd, nullptr, TRUE);
}

void RefreshUI() {
    const bool active = g_saved.blockingEnabled;

    SendMessageW(g_hMainWnd, WM_SETICON, ICON_BIG, reinterpret_cast<LPARAM>(active ? g_hIconActiveLg : g_hIconPausedLg));
    SendMessageW(g_hMainWnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(active ? g_hIconActiveSm : g_hIconPausedSm));

    auto setCheck = [](HWND h, bool checked) {
        if (h) SendMessageW(h, BM_SETCHECK, checked ? BST_CHECKED : BST_UNCHECKED, 0);
    };
    setCheck(g_chkDisable4,  g_draft.blockingEnabled);
    setCheck(g_chkNumpad4,   g_draft.blockNumpad4);
    setCheck(g_chkInjected,  g_draft.allowInjected);
    setCheck(g_chkAutoStart, g_draft.autoStart);
    setCheck(g_chkStartMin,  g_draft.startMinimized);

    UpdateCountLabel();
    UpdateApplyButtonState();
    UpdateTrayIcon(true, false);
}

void ShowMainWindow() {
    if (!g_hMainWnd) return;
    ShowWindow(g_hMainWnd, SW_SHOWNORMAL);
    SetForegroundWindow(g_hMainWnd);
    BringWindowToTop(g_hMainWnd);
}

void HideToTray(bool checkUnsaved = true) {
    if (!g_hMainWnd) return;

    if (checkUnsaved && g_draft != g_saved) {
        int res = MessageBoxW(
            g_hMainWnd,
            L"You have unapplied changes.\n\nDo you want to apply them before hiding to the System Tray?",
            kAppName,
            MB_ICONQUESTION | MB_YESNOCANCEL);
        if (res == IDCANCEL) {
            return;
        }
        if (res == IDYES) {
            if (!SaveAndApplySettings(g_draft)) {
                return;
            }
            g_feedbackState = FeedbackState::Applied;
            RefreshUI();
        } else {
            g_draft = g_saved;
            g_feedbackState = FeedbackState::Default;
            RefreshUI();
        }
    }

    ShowWindow(g_hMainWnd, SW_HIDE);
    if (!g_shownTrayTip) {
        g_shownTrayTip = true;
        UpdateTrayIcon(true, true);
    }
}

void ShowTrayMenu() {
    HMENU hMenu = CreatePopupMenu();
    if (!hMenu) return;

    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_SHOW, L"Open Key4Blocker");
    SetMenuDefaultItem(hMenu, IDM_TRAY_SHOW, FALSE);
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);

    UINT blockFlags = MF_STRING | (g_saved.blockingEnabled ? MF_CHECKED : MF_UNCHECKED);
    AppendMenuW(hMenu, blockFlags, IDM_TRAY_TOGGLE, L"Block '4' Key");

    UINT autoFlags = MF_STRING | (g_saved.autoStart ? MF_CHECKED : MF_UNCHECKED);
    AppendMenuW(hMenu, autoFlags, IDM_TRAY_AUTOSTART, L"Start with Windows");

    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_EXIT, L"Exit");

    POINT pt{};
    GetCursorPos(&pt);
    SetForegroundWindow(g_hMainWnd);
    TrackPopupMenu(hMenu, TPM_RIGHTBUTTON | TPM_BOTTOMALIGN | TPM_LEFTALIGN, pt.x, pt.y, 0, g_hMainWnd, nullptr);
    PostMessageW(g_hMainWnd, WM_NULL, 0, 0);
    DestroyMenu(hMenu);
}

void DestroyFonts() {
    if (g_hFontTitle)    { DeleteObject(g_hFontTitle);    g_hFontTitle    = nullptr; }
    if (g_hFontSemibold) { DeleteObject(g_hFontSemibold); g_hFontSemibold = nullptr; }
    if (g_hFontNormal)   { DeleteObject(g_hFontNormal);   g_hFontNormal   = nullptr; }
    if (g_hFontSmall)    { DeleteObject(g_hFontSmall);    g_hFontSmall    = nullptr; }
}

void CreateFontsForDpi() {
    DestroyFonts();
    g_hFontTitle = CreateFontW(
        -Scale(18), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    g_hFontSemibold = CreateFontW(
        -Scale(13), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    g_hFontNormal = CreateFontW(
        -Scale(13), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");

    g_hFontSmall = CreateFontW(
        -Scale(12), 0, 0, 0, FW_NORMAL, FALSE, FALSE, FALSE,
        DEFAULT_CHARSET, OUT_DEFAULT_PRECIS, CLIP_DEFAULT_PRECIS, CLEARTYPE_QUALITY,
        DEFAULT_PITCH | FF_SWISS, L"Segoe UI");
}

void LayoutControls() {
    const int margin   = Scale(18);
    const int contentW = Scale(kClientWidth) - margin * 2;

    // Session counter row
    MoveWindow(g_lblCount, margin, Scale(92), contentW - Scale(76), Scale(20), TRUE);
    MoveWindow(g_btnResetCount, Scale(kClientWidth) - margin - Scale(66), Scale(88), Scale(66), Scale(26), TRUE);

    // Group 1: Key Blocking
    MoveWindow(g_grpBlocking, margin, Scale(kGrp1Top), contentW, Scale(kGrp1Height), TRUE);
    const int xParent = margin + Scale(14);
    const int wParent = contentW - Scale(28);
    const int xChild  = margin + Scale(32);
    const int wChild  = contentW - Scale(46);

    MoveWindow(g_chkDisable4, xParent, Scale(kGrp1Top + 24), wParent, Scale(20), TRUE);
    MoveWindow(g_chkNumpad4,  xChild,  Scale(kGrp1Top + 71), wChild,  Scale(20), TRUE);
    MoveWindow(g_chkInjected, xChild,  Scale(kGrp1Top + 97), wChild,  Scale(20), TRUE);

    // Group 2: Background & Startup
    MoveWindow(g_grpStartup,   margin,  Scale(kGrp2Top),      contentW, Scale(kGrp2Height), TRUE);
    MoveWindow(g_chkAutoStart, xParent, Scale(kGrp2Top + 24), wParent,  Scale(20), TRUE);
    MoveWindow(g_chkStartMin,  xParent, Scale(kGrp2Top + 70), wParent,  Scale(20), TRUE);

    // Native Windows footer button bar
    const int btnY = Scale(kFooterLineY + 12);
    const int btnH = Scale(30);
    MoveWindow(g_btnHideTray, margin, btnY, Scale(124), btnH, TRUE);
    MoveWindow(g_btnApply,    Scale(kClientWidth) - margin - Scale(184), btnY, Scale(90), btnH, TRUE);
    MoveWindow(g_btnExit,     Scale(kClientWidth) - margin - Scale(84),  btnY, Scale(84), btnH, TRUE);

    auto setFont = [](HWND h, HFONT f) {
        if (h && f) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
    };
    setFont(g_lblCount,      g_hFontNormal);
    setFont(g_btnResetCount, g_hFontSmall);
    setFont(g_grpBlocking,   g_hFontSemibold);
    setFont(g_chkDisable4,   g_hFontSemibold);
    setFont(g_chkNumpad4,    g_hFontNormal);
    setFont(g_chkInjected,   g_hFontNormal);
    setFont(g_grpStartup,    g_hFontSemibold);
    setFont(g_chkAutoStart,  g_hFontNormal);
    setFont(g_chkStartMin,   g_hFontNormal);
    setFont(g_btnHideTray,   g_hFontNormal);
    setFont(g_btnApply,      g_hFontSemibold);
    setFont(g_btnExit,       g_hFontNormal);
}

void CreateChildControls(HWND hwnd) {
    g_lblCount = CreateWindowExW(
        0, L"STATIC", L"Blocked '4' presses this session: 0",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_LBL_COUNT), g_hInst, nullptr);

    g_btnResetCount = CreateWindowExW(
        0, L"BUTTON", L"Reset",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_RESET_COUNT), g_hInst, nullptr);

    // Group 1: Key Blocking
    g_grpBlocking = CreateWindowExW(
        0, L"BUTTON", L"Key Blocking",
        WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_GRP_BLOCKING), g_hInst, nullptr);

    g_chkDisable4 = CreateWindowExW(
        0, L"BUTTON", L"Block laptop '4' key",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_CHK_DISABLE_4), g_hInst, nullptr);

    g_chkNumpad4 = CreateWindowExW(
        0, L"BUTTON", L"Also block Numpad '4' key",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_CHK_NUMPAD4), g_hInst, nullptr);

    g_chkInjected = CreateWindowExW(
        0, L"BUTTON", L"Keep Windows On-Screen Keyboard working",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_CHK_ALLOW_INJECTED), g_hInst, nullptr);

    // Group 2: Background & Startup
    g_grpStartup = CreateWindowExW(
        0, L"BUTTON", L"Background && Startup",
        WS_CHILD | WS_VISIBLE | BS_GROUPBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_GRP_STARTUP), g_hInst, nullptr);

    g_chkAutoStart = CreateWindowExW(
        0, L"BUTTON", L"Start automatically when Windows starts",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_CHK_AUTOSTART), g_hInst, nullptr);

    g_chkStartMin = CreateWindowExW(
        0, L"BUTTON", L"Always open hidden in System Tray",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_CHK_START_MIN), g_hInst, nullptr);

    // Footer actions
    g_btnHideTray = CreateWindowExW(
        0, L"BUTTON", L"Hide to Tray",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_HIDE_TRAY), g_hInst, nullptr);

    g_btnApply = CreateWindowExW(
        0, L"BUTTON", L"Apply",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_DEFPUSHBUTTON,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_APPLY), g_hInst, nullptr);

    g_btnExit = CreateWindowExW(
        0, L"BUTTON", L"Exit",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_PUSHBUTTON,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_BTN_EXIT), g_hInst, nullptr);

    LayoutControls();
}

void DrawHelperText(HDC hdc, int x, int y, int right, const wchar_t* text, COLORREF color) {
    SetTextColor(hdc, color);
    RECT rc{ Scale(x), Scale(y), Scale(right), Scale(y + 18) };
    DrawTextW(hdc, text, -1, &rc, DT_LEFT | DT_VCENTER | DT_SINGLELINE);
}

void PaintWindow(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT rcClient{};
    GetClientRect(hwnd, &rcClient);

    // Body background
    FillRect(hdc, &rcClient, g_hBrushBody);

    // White native header band
    RECT rcHeader{ 0, 0, rcClient.right, Scale(kHeaderHeight) };
    FillRect(hdc, &rcHeader, g_hBrushHeader);

    // Subtle 1px dividers
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(218, 218, 218));
    HPEN hOldPen = static_cast<HPEN>(SelectObject(hdc, hPen));
    MoveToEx(hdc, 0, rcHeader.bottom - 1, nullptr);
    LineTo(hdc, rcClient.right, rcHeader.bottom - 1);

    int footerLineY = Scale(kFooterLineY);
    MoveToEx(hdc, 0, footerLineY, nullptr);
    LineTo(hdc, rcClient.right, footerLineY);
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    // Header icon
    const bool active = g_saved.blockingEnabled;
    const int iconSize = Scale(40);
    const int iconX = Scale(18);
    const int iconY = (rcHeader.bottom - iconSize) / 2;
    DrawIconEx(hdc, iconX, iconY, active ? g_hIconActiveLg : g_hIconPausedLg,
               iconSize, iconSize, 0, nullptr, DI_NORMAL);

    // Title & status text
    SetBkMode(hdc, TRANSPARENT);
    const int textX = iconX + iconSize + Scale(14);

    HFONT hOldFont = static_cast<HFONT>(SelectObject(hdc, g_hFontTitle));
    SetTextColor(hdc, RGB(24, 24, 24));
    RECT rcTitle{ textX, Scale(14), rcClient.right - Scale(18), Scale(40) };
    DrawTextW(hdc, L"Key4Blocker", -1, &rcTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, g_hFontSemibold);
    SetTextColor(hdc, active ? RGB(15, 123, 15) : RGB(110, 110, 110));
    const wchar_t* statusText = active
        ? L"\u25CF  Protection Active \u2014 '4' key is blocked"
        : L"\u25CB  Protection Paused \u2014 '4' key works normally";
    RECT rcStatus{ textX, Scale(42), rcClient.right - Scale(18), Scale(64) };
    DrawTextW(hdc, statusText, -1, &rcStatus, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    // Helper subtitles inside both groups
    SelectObject(hdc, g_hFontSmall);
    const COLORREF mutedColor    = RGB(105, 105, 105);
    const COLORREF disabledColor = RGB(155, 155, 155);

    DrawHelperText(hdc, 50, kGrp1Top + 45, kClientWidth - 28,
                   L"Stops broken or automatic '4' key presses across Windows.", mutedColor);

    DrawHelperText(hdc, 68, kGrp1Top + 118, kClientWidth - 28,
                   L"Lets you still type '4' with On-Screen Keyboard when needed.",
                   g_draft.blockingEnabled ? mutedColor : disabledColor);

    DrawHelperText(hdc, 50, kGrp2Top + 45, kClientWidth - 28,
                   L"Launches silently in the System Tray every time you turn on your PC.", mutedColor);

    DrawHelperText(hdc, 50, kGrp2Top + 91, kClientWidth - 28,
                   L"Hides this window even when you open the app manually.", mutedColor);

    // Feedback line above footer divider
    const wchar_t* feedbackText = L"Closing this window keeps Key4Blocker running in the System Tray.";
    COLORREF feedbackColor = mutedColor;

    if (g_feedbackState == FeedbackState::Dirty) {
        feedbackText = L"You have unsaved changes \u2014 click Apply to save.";
        feedbackColor = RGB(0, 103, 192);
    } else if (g_feedbackState == FeedbackState::Applied) {
        feedbackText = L"\u2713  Settings applied and saved.";
        feedbackColor = RGB(15, 123, 15);
    }

    DrawHelperText(hdc, 18, kFooterLineY - 24, kClientWidth - 18, feedbackText, feedbackColor);

    SelectObject(hdc, hOldFont);
    EndPaint(hwnd, &ps);
}

void ReadDraftFromCheckboxes() {
    g_draft.blockingEnabled = (SendMessageW(g_chkDisable4,  BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_draft.blockNumpad4    = (SendMessageW(g_chkNumpad4,   BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_draft.allowInjected   = (SendMessageW(g_chkInjected,  BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_draft.autoStart       = (SendMessageW(g_chkAutoStart, BM_GETCHECK, 0, 0) == BST_CHECKED);
    g_draft.startMinimized  = (SendMessageW(g_chkStartMin,  BM_GETCHECK, 0, 0) == BST_CHECKED);
    UpdateApplyButtonState();
}

void ApplyDraftChanges() {
    if (SaveAndApplySettings(g_draft)) {
        g_feedbackState = FeedbackState::Applied;
        RefreshUI();
    }
}

void ExitApplication() {
    g_isExiting = true;
    UninstallKeyboardHook();
    RemoveTrayIcon();
    DestroyWindow(g_hMainWnd);
}

LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam) {
    if (msg == g_msgTaskbarCreated && g_msgTaskbarCreated != 0) {
        g_trayAdded = false;
        UpdateTrayIcon(true, false);
        return 0;
    }
    if (msg == g_msgActivateApp && g_msgActivateApp != 0) {
        ShowMainWindow();
        return 0;
    }

    switch (msg) {
    case WM_CREATE:
        g_hMainWnd = hwnd;
        g_dpi = GetWindowDpiSafe(hwnd);
        CreateFontsForDpi();
        CreateChildControls(hwnd);
        RefreshUI();
        return 0;

    case WM_PAINT:
        PaintWindow(hwnd);
        return 0;

    case WM_CTLCOLORSTATIC: {
        HDC hdc = reinterpret_cast<HDC>(wParam);
        SetBkMode(hdc, TRANSPARENT);
        SetTextColor(hdc, RGB(32, 32, 32));
        return reinterpret_cast<LRESULT>(g_hBrushBody);
    }

    case WM_APP_KEY_BLOCKED:
        UpdateCountLabel();
        return 0;

    case WM_APP_TRAYICON:
        switch (LOWORD(lParam)) {
        case WM_LBUTTONUP:
        case WM_LBUTTONDBLCLK:
            ShowMainWindow();
            break;
        case WM_RBUTTONUP:
        case WM_CONTEXTMENU:
            ShowTrayMenu();
            break;
        }
        return 0;

    case WM_COMMAND: {
        const WORD id = LOWORD(wParam);
        switch (id) {
        case IDC_BTN_RESET_COUNT:
            g_blockedCount.store(0);
            UpdateCountLabel();
            return 0;

        case IDC_CHK_DISABLE_4:
        case IDC_CHK_NUMPAD4:
        case IDC_CHK_ALLOW_INJECTED:
        case IDC_CHK_AUTOSTART:
        case IDC_CHK_START_MIN:
            ReadDraftFromCheckboxes();
            return 0;

        case IDC_BTN_APPLY:
            ApplyDraftChanges();
            return 0;

        case IDC_BTN_HIDE_TRAY:
            HideToTray(true);
            return 0;

        case IDM_TRAY_SHOW:
            ShowMainWindow();
            return 0;

        case IDM_TRAY_TOGGLE: {
            AppSettings next = g_saved;
            next.blockingEnabled = !g_saved.blockingEnabled;
            if (SaveAndApplySettings(next)) {
                g_feedbackState = FeedbackState::Default;
                RefreshUI();
            }
            return 0;
        }

        case IDM_TRAY_AUTOSTART: {
            AppSettings next = g_saved;
            next.autoStart = !g_saved.autoStart;
            if (SaveAndApplySettings(next)) {
                g_feedbackState = FeedbackState::Default;
                RefreshUI();
            }
            return 0;
        }

        case IDC_BTN_EXIT:
        case IDM_TRAY_EXIT:
            ExitApplication();
            return 0;
        }
        break;
    }

    case WM_SYSCOMMAND:
        if ((wParam & 0xFFF0) == SC_MINIMIZE) {
            HideToTray(true);
            return 0;
        }
        break;

    case WM_CLOSE:
        if (!g_isExiting) {
            HideToTray(true);
            return 0;
        }
        break;

    case WM_DPICHANGED: {
        g_dpi = HIWORD(wParam);
        CreateFontsForDpi();
        const auto* suggested = reinterpret_cast<const RECT*>(lParam);
        SetWindowPos(hwnd, nullptr,
                     suggested->left, suggested->top,
                     suggested->right - suggested->left,
                     suggested->bottom - suggested->top,
                     SWP_NOZORDER | SWP_NOACTIVATE);
        LayoutControls();
        InvalidateRect(hwnd, nullptr, TRUE);
        return 0;
    }

    case WM_DESTROY:
        UninstallKeyboardHook();
        RemoveTrayIcon();
        PostQuitMessage(0);
        return 0;
    }

    return DefWindowProcW(hwnd, msg, wParam, lParam);
}

bool HasCommandLineFlag(const wchar_t* flag) {
    int argc = 0;
    LPWSTR* argv = CommandLineToArgvW(GetCommandLineW(), &argc);
    if (!argv) return false;
    bool found = false;
    for (int i = 1; i < argc; ++i) {
        if (lstrcmpiW(argv[i], flag) == 0) {
            found = true;
            break;
        }
    }
    LocalFree(argv);
    return found;
}

} // namespace

int WINAPI wWinMain(HINSTANCE hInstance, HINSTANCE, PWSTR, int nCmdShow) {
    g_hInst = hInstance;
    g_msgTaskbarCreated = RegisterWindowMessageW(L"TaskbarCreated");
    g_msgActivateApp    = RegisterWindowMessageW(L"Key4Blocker_ActivateInstance");

    g_hMutex = CreateMutexW(nullptr, TRUE, kMutexName);
    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        if (g_msgActivateApp != 0) {
            PostMessageW(HWND_BROADCAST, g_msgActivateApp, 0, 0);
        }
        if (g_hMutex) CloseHandle(g_hMutex);
        return 0;
    }

    INITCOMMONCONTROLSEX icc{};
    icc.dwSize = sizeof(icc);
    icc.dwICC = ICC_STANDARD_CLASSES | ICC_WIN95_CLASSES;
    InitCommonControlsEx(&icc);

    LoadSettings();

    g_hIconActiveLg = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ACTIVE), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
    g_hIconActiveSm = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_ACTIVE), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));
    g_hIconPausedLg = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_PAUSED), IMAGE_ICON, 48, 48, LR_DEFAULTCOLOR));
    g_hIconPausedSm = static_cast<HICON>(LoadImageW(hInstance, MAKEINTRESOURCEW(IDI_APP_PAUSED), IMAGE_ICON, 16, 16, LR_DEFAULTCOLOR));

    g_hBrushHeader = CreateSolidBrush(RGB(255, 255, 255));
    g_hBrushBody   = CreateSolidBrush(RGB(243, 243, 243));

    WNDCLASSEXW wc{};
    wc.cbSize        = sizeof(wc);
    wc.style         = CS_HREDRAW | CS_VREDRAW;
    wc.lpfnWndProc   = MainWndProc;
    wc.hInstance     = hInstance;
    wc.hIcon         = g_hIconActiveLg;
    wc.hIconSm       = g_hIconActiveSm;
    wc.hCursor       = LoadCursorW(nullptr, IDC_ARROW);
    wc.hbrBackground = g_hBrushBody;
    wc.lpszClassName = kWindowClass;

    if (!RegisterClassExW(&wc)) {
        if (g_hMutex) CloseHandle(g_hMutex);
        return 1;
    }

    g_dpi = GetWindowDpiSafe(nullptr);
    const DWORD style = WS_OVERLAPPED | WS_CAPTION | WS_SYSMENU | WS_MINIMIZEBOX;
    RECT rc{ 0, 0, Scale(kClientWidth), Scale(kClientHeight) };
    AdjustWindowRectEx(&rc, style, FALSE, 0);

    const int winW = rc.right - rc.left;
    const int winH = rc.bottom - rc.top;
    const int screenW = GetSystemMetrics(SM_CXSCREEN);
    const int screenH = GetSystemMetrics(SM_CYSCREEN);
    const int posX = (screenW - winW) / 2;
    const int posY = (screenH - winH) / 2;

    HWND hwnd = CreateWindowExW(
        0, kWindowClass, kAppName, style,
        posX, posY, winW, winH,
        nullptr, nullptr, hInstance, nullptr);

    if (!hwnd) {
        if (g_hMutex) CloseHandle(g_hMutex);
        return 1;
    }

    InstallKeyboardHook();
    if (!g_hKeyboardHook) {
        MessageBoxW(hwnd,
            L"Failed to install the Windows keyboard hook. Key4Blocker cannot block keys right now.",
            kAppName, MB_ICONERROR | MB_OK);
    }

    const bool launchedMinimized = HasCommandLineFlag(L"--minimized") || g_saved.startMinimized;
    if (!launchedMinimized) {
        ShowWindow(hwnd, nCmdShow);
        UpdateWindow(hwnd);
    } else {
        ShowWindow(hwnd, SW_HIDE);
    }

    MSG msg{};
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
        if (!IsDialogMessageW(hwnd, &msg)) {
            TranslateMessage(&msg);
            DispatchMessageW(&msg);
        }
    }

    UninstallKeyboardHook();
    RemoveTrayIcon();
    DestroyFonts();
    if (g_hBrushHeader)  DeleteObject(g_hBrushHeader);
    if (g_hBrushBody)    DeleteObject(g_hBrushBody);
    if (g_hIconActiveLg) DestroyIcon(g_hIconActiveLg);
    if (g_hIconActiveSm) DestroyIcon(g_hIconActiveSm);
    if (g_hIconPausedLg) DestroyIcon(g_hIconPausedLg);
    if (g_hIconPausedSm) DestroyIcon(g_hIconPausedSm);
    if (g_hMutex)        CloseHandle(g_hMutex);

    return static_cast<int>(msg.wParam);
}
