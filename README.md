# Key4Blocker

A minimal, 100% native Windows desktop utility (pure Win32 C++, ~232 KB, zero dependencies) that disables accidental or automatic **`4`** key presses on Windows laptops.

## Features
- **Minimal Native UI**:
  - Live status header (`● '4' key is DISABLED` / `○ '4' key is Active`)
  - Only **2 simple options**:
    - **Disable `'4'` key** (blocks physical `'4'` presses while keeping Windows On-Screen Keyboard working automatically)
    - **Start with Windows (in System Tray)** (launches silently in the System Tray on boot)
  - Clean footer: **Hide to Tray**, **Apply**, and **Exit**
- **System Tray**: Closing or minimizing hides the app quietly into the System Tray. Right-click the tray icon to open, toggle blocking, toggle startup, or exit.
- **Zero Dependencies**: Single standalone `.exe` using only built-in Windows system DLLs.

## Download & Usage
1. Download [`Key4Blocker.exe`](https://github.com/aminurdev/Key4Blocker/raw/main/dist/Key4Blocker.exe).
2. Move it to a permanent folder (e.g., `C:\Tools\Key4Blocker\Key4Blocker.exe`).
3. Double-click to run, check **Start with Windows (in System Tray)**, click **Apply**, and click **Hide to Tray**.

## Build from Source (Linux with MinGW-w64)
```bash
sudo apt-get install -y mingw-w64
make
```
