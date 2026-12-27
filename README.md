# Key4Blocker

A lightweight, 100% native Windows desktop utility (pure Win32 C++, ~236 KB, zero external dependencies) that disables accidental or automatic **`4`** key presses on Windows laptops.

## Features
- **Clear Native Windows UI**:
  - **Live Status Header**: Immediately shows whether protection is active or paused, alongside a session blocked-press counter with Reset.
  - **Key Blocking Section**: Toggle **`Block laptop '4' key`** with clearly indented dependent sub-options (**`Also block Numpad '4' key`** and **`Keep Windows On-Screen Keyboard working`**) that automatically disable when main blocking is off.
  - **Background & Startup Section**: Clearly separated **`Start automatically when Windows starts`** and **`Always open hidden in System Tray`** options with plain-English descriptions.
  - **Native `Apply` Workflow**: Changing any setting enables the **Apply** button and shows a clear status hint; clicking **Apply** saves and activates changes immediately.
- **System Tray Support**: Click **Hide to Tray** (or close/minimize the window) to run quietly in the Windows System Tray. Right-click the tray icon to toggle blocking, toggle Windows startup, open the window, or exit.
- **Zero Dependencies**: Statically linked Win32 C++ executable using only built-in Windows system DLLs — no .NET, Python, or installer required.

## Download & Usage
1. Download [`Key4Blocker.exe`](https://github.com/aminurdev/Key4Blocker/raw/main/dist/Key4Blocker.exe) directly (or find it in `dist/Key4Blocker.exe`).
2. Move `Key4Blocker.exe` to a permanent folder (e.g., `C:\Tools\Key4Blocker\Key4Blocker.exe`).
3. Double-click `Key4Blocker.exe` — `'4'` key blocking starts immediately.
4. Check **Start automatically when Windows starts**, click **Apply**, then click **Hide to Tray**.

## Building from Source (Linux with MinGW-w64)
```bash
sudo apt-get install -y mingw-w64
make
```
The standalone executable is generated at `dist/Key4Blocker.exe`.
