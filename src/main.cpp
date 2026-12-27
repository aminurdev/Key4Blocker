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

// Compact, minimal logical client dimensions at 96 DPI
constexpr int kClientWidth  = 368;
constexpr int kClientHeight = 236;
constexpr int kHeaderHeight = 70;
constexpr int kFooterLineY  = 180;

enum class FeedbackState {
    None,
    Dirty,
    Saved
};

struct AppSettings {
    bool blockingEnabled = true;
    bool autoStart       = false;

    bool operator==(const AppSettings& o) const {
        return blockingEnabled == o.blockingEnabled && autoStart == o.autoStart;
    }
    bool operator!=(const AppSettings& o) const { return !(*this == o); }
};

// App state
HINSTANCE g_hInst         = nullptr;
HWND      g_hMainWnd      = nullptr;
HHOOK     g_hKeyboardHook = nullptr;
HANDLE    g_hMutex        = nullptr;

HICON     g_hIconActiveLg = nullptr;
HICON     g_hIconActiveSm = nullptr;
HICON     g_hIconPausedLg = nullptr;
HICON     g_hIconPausedSm = nullptr;

HFONT     g_hFontTitle    = nullptr;
HFONT     g_hFontSemibold = nullptr;
HFONT     g_hFontNormal   = nullptr;
HFONT     g_hFontSmall    = nullptr;

HBRUSH    g_hBrushHeader  = nullptr;
HBRUSH    g_hBrushBody    = nullptr;

UINT      g_msgTaskbarCreated = 0;
UINT      g_msgActivateApp    = 0;
UINT      g_dpi               = 96;

bool          g_trayAdded     = false;
bool          g_shownTrayTip  = false;
bool          g_isExiting     = false;
FeedbackState g_feedbackState = FeedbackState::None;

AppSettings g_saved{};
AppSettings g_draft{};

std::atomic<bool>     g_hookBlockingEnabled{ true };
std::atomic<uint64_t> g_blockedCount{ 0 };

// Controls
HWND g_chkDisable4  = nullptr;
HWND g_chkAutoStart = nullptr;
HWND g_lblInfo      = nullptr;
HWND g_btnHideTray  = nullptr;
HWND g_btnApply     = nullptr;
HWND g_btnExit      = nullptr;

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

void LoadSettings() {
    g_saved.blockingEnabled = (ReadRegDword(L"BlockingEnabled", 1) != 0);
    g_saved.autoStart       = IsAutoStartEnabled();
    if (g_saved.autoStart) {
        SetAutoStartEnabled(true);
    }
    g_draft = g_saved;
    g_hookBlockingEnabled.store(g_saved.blockingEnabled, std::memory_order_relaxed);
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
    g_hookBlockingEnabled.store(g_saved.blockingEnabled, std::memory_order_relaxed);
    return true;
}

// Low-level keyboard hook: blocks physical '4' key (0x34), allows On-Screen Keyboard
LRESULT CALLBACK LowLevelKeyboardProc(int nCode, WPARAM wParam, LPARAM lParam) {
    if (nCode == HC_ACTION && lParam != 0 && g_hookBlockingEnabled.load(std::memory_order_relaxed)) {
        const auto* kb = reinterpret_cast<const KBDLLHOOKSTRUCT*>(lParam);
        const bool isPhysical = ((kb->flags & LLKHF_INJECTED) == 0);
        if (kb->vkCode == 0x34 && isPhysical) {
            if (wParam == WM_KEYDOWN || wParam == WM_SYSKEYDOWN) {
                g_blockedCount.fetch_add(1, std::memory_order_relaxed);
                if (g_hMainWnd) {
                    PostMessageW(g_hMainWnd, WM_APP_KEY_BLOCKED, 0, 0);
                }
            }
            return 1;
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
    lstrcpynW(nid.szTip,
              active ? L"Key4Blocker — '4' key disabled" : L"Key4Blocker — Paused",
              static_cast<int>(std::size(nid.szTip)));

    if (showBalloon) {
        nid.uFlags |= NIF_INFO;
        nid.dwInfoFlags = NIIF_INFO | NIIF_NOSOUND;
        lstrcpynW(nid.szInfoTitle, L"Key4Blocker", static_cast<int>(std::size(nid.szInfoTitle)));
        lstrcpynW(nid.szInfo, L"Running in System Tray. Click the icon anytime to open.", static_cast<int>(std::size(nid.szInfo)));
    }

    if (!g_trayAdded) {
        if (addIfMissing && Shell_NotifyIconW(NIM_ADD, &nid)) {
            g_trayAdded = true;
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

void UpdateInfoLine() {
    if (!g_lblInfo) return;
    std::wstring text;
    if (g_feedbackState == FeedbackState::Dirty) {
        text = L"Click Apply to save changes";
    } else if (g_feedbackState == FeedbackState::Saved) {
        text = L"\u2713 Saved  \u2022  Blocked: " + std::to_wstring(g_blockedCount.load());
    } else {
        text = L"Blocked: " + std::to_wstring(g_blockedCount.load());
    }
    SetWindowTextW(g_lblInfo, text.c_str());
    InvalidateRect(g_lblInfo, nullptr, TRUE);
}

void UpdateApplyState() {
    const bool dirty = (g_draft != g_saved);
    if (g_btnApply) {
        EnableWindow(g_btnApply, dirty ? TRUE : FALSE);
    }
    if (dirty) {
        g_feedbackState = FeedbackState::Dirty;
    } else if (g_feedbackState == FeedbackState::Dirty) {
        g_feedbackState = FeedbackState::None;
    }
    UpdateInfoLine();
}

void RefreshUI() {
    const bool active = g_saved.blockingEnabled;
    SendMessageW(g_hMainWnd, WM_SETICON, ICON_BIG,   reinterpret_cast<LPARAM>(active ? g_hIconActiveLg : g_hIconPausedLg));
    SendMessageW(g_hMainWnd, WM_SETICON, ICON_SMALL, reinterpret_cast<LPARAM>(active ? g_hIconActiveSm : g_hIconPausedSm));

    if (g_chkDisable4)  SendMessageW(g_chkDisable4,  BM_SETCHECK, g_draft.blockingEnabled ? BST_CHECKED : BST_UNCHECKED, 0);
    if (g_chkAutoStart) SendMessageW(g_chkAutoStart, BM_SETCHECK, g_draft.autoStart ? BST_CHECKED : BST_UNCHECKED, 0);

    UpdateApplyState();
    UpdateTrayIcon(true, false);
    InvalidateRect(g_hMainWnd, nullptr, TRUE);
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
            L"Apply your changes before hiding to tray?",
            kAppName,
            MB_ICONQUESTION | MB_YESNOCANCEL);
        if (res == IDCANCEL) return;
        if (res == IDYES) {
            if (!SaveAndApplySettings(g_draft)) return;
            g_feedbackState = FeedbackState::Saved;
            RefreshUI();
        } else {
            g_draft = g_saved;
            g_feedbackState = FeedbackState::None;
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

    AppendMenuW(hMenu, MF_STRING, IDM_TRAY_SHOW, L"Open");
    SetMenuDefaultItem(hMenu, IDM_TRAY_SHOW, FALSE);
    AppendMenuW(hMenu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(hMenu, MF_STRING | (g_saved.blockingEnabled ? MF_CHECKED : MF_UNCHECKED), IDM_TRAY_TOGGLE, L"Disable '4' key");
    AppendMenuW(hMenu, MF_STRING | (g_saved.autoStart ? MF_CHECKED : MF_UNCHECKED), IDM_TRAY_AUTOSTART, L"Start with Windows");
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
        -Scale(17), 0, 0, 0, FW_SEMIBOLD, FALSE, FALSE, FALSE,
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

    // Two clean checkboxes
    MoveWindow(g_chkDisable4,  margin, Scale(kHeaderHeight + 18), contentW, Scale(22), TRUE);
    MoveWindow(g_chkAutoStart, margin, Scale(kHeaderHeight + 48), contentW, Scale(22), TRUE);

    // Compact info / feedback line
    MoveWindow(g_lblInfo, margin, Scale(kHeaderHeight + 82), contentW, Scale(18), TRUE);

    // Minimal footer bar
    const int btnY = Scale(kFooterLineY + 13);
    const int btnH = Scale(30);
    MoveWindow(g_btnHideTray, margin, btnY, Scale(108), btnH, TRUE);
    MoveWindow(g_btnApply,    Scale(kClientWidth) - margin - Scale(162), btnY, Scale(80), btnH, TRUE);
    MoveWindow(g_btnExit,     Scale(kClientWidth) - margin - Scale(74),  btnY, Scale(74), btnH, TRUE);

    auto setFont = [](HWND h, HFONT f) {
        if (h && f) SendMessageW(h, WM_SETFONT, reinterpret_cast<WPARAM>(f), TRUE);
    };
    setFont(g_chkDisable4,  g_hFontNormal);
    setFont(g_chkAutoStart, g_hFontNormal);
    setFont(g_lblInfo,      g_hFontSmall);
    setFont(g_btnHideTray,  g_hFontNormal);
    setFont(g_btnApply,     g_hFontSemibold);
    setFont(g_btnExit,      g_hFontNormal);
}

void CreateChildControls(HWND hwnd) {
    g_chkDisable4 = CreateWindowExW(
        0, L"BUTTON", L"Disable '4' key",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_CHK_DISABLE_4), g_hInst, nullptr);

    g_chkAutoStart = CreateWindowExW(
        0, L"BUTTON", L"Start with Windows (in System Tray)",
        WS_CHILD | WS_VISIBLE | WS_TABSTOP | BS_AUTOCHECKBOX,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_CHK_AUTOSTART), g_hInst, nullptr);

    g_lblInfo = CreateWindowExW(
        0, L"STATIC", L"Blocked: 0",
        WS_CHILD | WS_VISIBLE | SS_LEFT,
        0, 0, 0, 0, hwnd, reinterpret_cast<HMENU>(IDC_LBL_INFO), g_hInst, nullptr);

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

void PaintWindow(HWND hwnd) {
    PAINTSTRUCT ps{};
    HDC hdc = BeginPaint(hwnd, &ps);

    RECT rcClient{};
    GetClientRect(hwnd, &rcClient);
    FillRect(hdc, &rcClient, g_hBrushBody);

    // Clean white header
    RECT rcHeader{ 0, 0, rcClient.right, Scale(kHeaderHeight) };
    FillRect(hdc, &rcHeader, g_hBrushHeader);

    // 1px dividers
    HPEN hPen = CreatePen(PS_SOLID, 1, RGB(220, 220, 220));
    HPEN hOldPen = static_cast<HPEN>(SelectObject(hdc, hPen));
    MoveToEx(hdc, 0, rcHeader.bottom - 1, nullptr);
    LineTo(hdc, rcClient.right, rcHeader.bottom - 1);
    MoveToEx(hdc, 0, Scale(kFooterLineY), nullptr);
    LineTo(hdc, rcClient.right, Scale(kFooterLineY));
    SelectObject(hdc, hOldPen);
    DeleteObject(hPen);

    // Icon
    const bool active = g_saved.blockingEnabled;
    const int iconSize = Scale(36);
    const int iconX = Scale(18);
    const int iconY = (rcHeader.bottom - iconSize) / 2;
    DrawIconEx(hdc, iconX, iconY, active ? g_hIconActiveLg : g_hIconPausedLg,
               iconSize, iconSize, 0, nullptr, DI_NORMAL);

    // Title & status
    SetBkMode(hdc, TRANSPARENT);
    const int textX = iconX + iconSize + Scale(12);

    HFONT hOldFont = static_cast<HFONT>(SelectObject(hdc, g_hFontTitle));
    SetTextColor(hdc, RGB(24, 24, 24));
    RECT rcTitle{ textX, Scale(12), rcClient.right - Scale(18), Scale(36) };
    DrawTextW(hdc, L"Key4Blocker", -1, &rcTitle, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, g_hFontSemibold);
    SetTextColor(hdc, active ? RGB(15, 123, 15) : RGB(115, 115, 115));
    const wchar_t* status = active ? L"\u25CF  '4' key is DISABLED" : L"\u25CB  '4' key is Active";
    RECT rcStatus{ textX, Scale(38), rcClient.right - Scale(18), Scale(58) };
    DrawTextW(hdc, status, -1, &rcStatus, DT_LEFT | DT_VCENTER | DT_SINGLELINE);

    SelectObject(hdc, hOldFont);
    EndPaint(hwnd, &ps);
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
        HWND ctrl = reinterpret_cast<HWND>(lParam);
        SetBkMode(hdc, TRANSPARENT);
        if (ctrl == g_lblInfo) {
            if (g_feedbackState == FeedbackState::Dirty) {
                SetTextColor(hdc, RGB(0, 103, 192));
            } else if (g_feedbackState == FeedbackState::Saved) {
                SetTextColor(hdc, RGB(15, 123, 15));
            } else {
                SetTextColor(hdc, RGB(110, 110, 110));
            }
        } else {
            SetTextColor(hdc, RGB(32, 32, 32));
        }
        return reinterpret_cast<LRESULT>(g_hBrushBody);
    }

    case WM_APP_KEY_BLOCKED:
        UpdateInfoLine();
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
        case IDC_CHK_DISABLE_4:
        case IDC_CHK_AUTOSTART:
            g_draft.blockingEnabled = (SendMessageW(g_chkDisable4,  BM_GETCHECK, 0, 0) == BST_CHECKED);
            g_draft.autoStart       = (SendMessageW(g_chkAutoStart, BM_GETCHECK, 0, 0) == BST_CHECKED);
            UpdateApplyState();
            return 0;

        case IDC_BTN_APPLY:
            if (SaveAndApplySettings(g_draft)) {
                g_feedbackState = FeedbackState::Saved;
                RefreshUI();
            }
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
                g_feedbackState = FeedbackState::None;
                RefreshUI();
            }
            return 0;
        }

        case IDM_TRAY_AUTOSTART: {
            AppSettings next = g_saved;
            next.autoStart = !g_saved.autoStart;
            if (SaveAndApplySettings(next)) {
                g_feedbackState = FeedbackState::None;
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
    const int posX = (GetSystemMetrics(SM_CXSCREEN) - winW) / 2;
    const int posY = (GetSystemMetrics(SM_CYSCREEN) - winH) / 2;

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
            L"Failed to install the Windows keyboard hook.",
            kAppName, MB_ICONERROR | MB_OK);
    }

    if (!HasCommandLineFlag(L"--minimized")) {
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
