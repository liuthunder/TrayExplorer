#include <windows.h>
#include <objbase.h>
#include <shellapi.h>
#include <shlobj.h>

#include <string>
#include <vector>

namespace {

struct IconPixel {
    BYTE blue;
    BYTE green;
    BYTE red;
    BYTE alpha;
};

constexpr wchar_t kWindowClassName[] = L"TrayExplorerWindowClass";
constexpr wchar_t kWindowTitle[] = L"TrayExplorer";
constexpr wchar_t kTrayTooltip[] = L"\u6258\u76D8\u8D44\u6E90\u7BA1\u7406\u5668";
constexpr wchar_t kOpenMenuText[] = L"\u6253\u5F00\u8D44\u6E90\u7BA1\u7406\u5668(&O)";
constexpr wchar_t kStartupMenuText[] = L"\u5F00\u673A\u81EA\u542F\u52A8(&S)";
constexpr wchar_t kExitMenuText[] = L"\u9000\u51FA(&X)";
constexpr wchar_t kOpenErrorMessage[] = L"\u65E0\u6CD5\u6253\u5F00\u8D44\u6E90\u7BA1\u7406\u5668\u3002";
constexpr wchar_t kStartupUpdateErrorMessage[] = L"\u65E0\u6CD5\u66F4\u65B0\u5F00\u673A\u81EA\u542F\u52A8\u8BBE\u7F6E\u3002";
constexpr wchar_t kStartupRunKeyPath[] = L"Software\\Microsoft\\Windows\\CurrentVersion\\Run";
constexpr wchar_t kStartupRunValueName[] = L"TrayExplorer";
constexpr wchar_t kSingleInstanceMutexName[] = L"Local\\TrayExplorerSingleInstance";
constexpr UINT kTrayCallbackMessage = WM_APP + 1;
constexpr UINT kTrayIconId = 1;
constexpr UINT kMenuExitCommand = 2000;
constexpr UINT kMenuStartupCommand = 2001;
constexpr UINT kMenuOpenCommand = 2002;
constexpr int kDesignIconSize = 16;

UINT gTaskbarCreatedMessage = 0;
HICON gTrayIcon = nullptr;
bool gLaunchAtStartupEnabled = false;
DWORD gLastOpenTick = 0;
HANDLE gSingleInstanceMutex = nullptr;

// 尝试占用单实例互斥体。返回 false 表示已有实例在运行，此时托盘图标已由那个实例提供。
bool AcquireSingleInstanceMutex() {
    gSingleInstanceMutex = CreateMutexW(nullptr, TRUE, kSingleInstanceMutexName);
    if (gSingleInstanceMutex == nullptr) {
        // 互斥体创建失败时不做拦截，避免程序完全无法启动。
        return true;
    }

    if (GetLastError() == ERROR_ALREADY_EXISTS) {
        // 没有拿到所有权，后面不负责释放。
        CloseHandle(gSingleInstanceMutex);
        gSingleInstanceMutex = nullptr;
        return false;
    }

    return true;
}

void ReleaseSingleInstanceMutex() {
    if (gSingleInstanceMutex == nullptr) {
        return;
    }

    ReleaseMutex(gSingleInstanceMutex);
    CloseHandle(gSingleInstanceMutex);
    gSingleInstanceMutex = nullptr;
}

std::wstring GetStartupCommandValue() {
    wchar_t executablePath[MAX_PATH]{};
    const DWORD pathLength = GetModuleFileNameW(nullptr, executablePath, static_cast<DWORD>(std::size(executablePath)));
    if (pathLength == 0 || pathLength >= std::size(executablePath)) {
        return {};
    }

    std::wstring commandValue = L"\"";
    commandValue += executablePath;
    commandValue += L"\"";
    return commandValue;
}

bool IsLaunchAtStartupEnabled() {
    wchar_t valueData[1024]{};
    DWORD valueSize = sizeof(valueData);
    const LSTATUS status = RegGetValueW(
        HKEY_CURRENT_USER,
        kStartupRunKeyPath,
        kStartupRunValueName,
        RRF_RT_REG_SZ,
        nullptr,
        valueData,
        &valueSize);

    return status == ERROR_SUCCESS && valueData[0] != L'\0';
}

bool SetLaunchAtStartupEnabled(bool enabled) {
    if (enabled) {
        const std::wstring commandValue = GetStartupCommandValue();
        if (commandValue.empty()) {
            return false;
        }

        HKEY runKey = nullptr;
        const LSTATUS createStatus = RegCreateKeyExW(
            HKEY_CURRENT_USER,
            kStartupRunKeyPath,
            0,
            nullptr,
            REG_OPTION_NON_VOLATILE,
            KEY_SET_VALUE,
            nullptr,
            &runKey,
            nullptr);
        if (createStatus != ERROR_SUCCESS) {
            return false;
        }

        const LSTATUS setStatus = RegSetValueExW(
            runKey,
            kStartupRunValueName,
            0,
            REG_SZ,
            reinterpret_cast<const BYTE*>(commandValue.c_str()),
            static_cast<DWORD>((commandValue.size() + 1) * sizeof(wchar_t)));
        RegCloseKey(runKey);
        return setStatus == ERROR_SUCCESS;
    }

    HKEY runKey = nullptr;
    const LSTATUS openStatus = RegOpenKeyExW(HKEY_CURRENT_USER, kStartupRunKeyPath, 0, KEY_SET_VALUE, &runKey);
    if (openStatus == ERROR_FILE_NOT_FOUND) {
        return true;
    }
    if (openStatus != ERROR_SUCCESS) {
        return false;
    }

    const LSTATUS deleteStatus = RegDeleteValueW(runKey, kStartupRunValueName);
    RegCloseKey(runKey);
    return deleteStatus == ERROR_SUCCESS || deleteStatus == ERROR_FILE_NOT_FOUND;
}

void RefreshLaunchAtStartupState() {
    gLaunchAtStartupEnabled = IsLaunchAtStartupEnabled();
}

bool ShouldSuppressDuplicateOpen() {
    constexpr DWORD kDuplicateWindowMs = 300;
    const DWORD currentTick = GetTickCount();
    if (currentTick - gLastOpenTick <= kDuplicateWindowMs) {
        return true;
    }

    gLastOpenTick = currentTick;
    return false;
}

void OpenExplorer(HWND windowHandle) {
    PWSTR profilePath = nullptr;
    std::wstring folder;
    if (SUCCEEDED(SHGetKnownFolderPath(FOLDERID_Profile, 0, nullptr, &profilePath))) {
        folder = profilePath;
        CoTaskMemFree(profilePath);
    }

    if (folder.empty()) {
        folder = L"C:\\";
    }

    std::wstring parameters = L"/n,\"";
    parameters += folder;
    parameters += L"\"";

    const HINSTANCE result = ShellExecuteW(
        windowHandle,
        L"open",
        L"explorer.exe",
        parameters.c_str(),
        nullptr,
        SW_SHOWNORMAL);

    if (reinterpret_cast<INT_PTR>(result) <= 32) {
        MessageBoxW(windowHandle, kOpenErrorMessage, kWindowTitle, MB_OK | MB_ICONERROR);
    }
}

int ScaleIconCoordinate(int value, int iconSize) {
    return MulDiv(value, iconSize, kDesignIconSize);
}

void DrawFolderGlyph(HDC colorDc, HDC maskDc, int iconSize) {
    POINT folderPoints[] = {
        {ScaleIconCoordinate(1, iconSize), ScaleIconCoordinate(4, iconSize)},
        {ScaleIconCoordinate(6, iconSize), ScaleIconCoordinate(4, iconSize)},
        {ScaleIconCoordinate(7, iconSize), ScaleIconCoordinate(5, iconSize)},
        {ScaleIconCoordinate(15, iconSize), ScaleIconCoordinate(5, iconSize)},
        {ScaleIconCoordinate(15, iconSize), ScaleIconCoordinate(13, iconSize)},
        {ScaleIconCoordinate(1, iconSize), ScaleIconCoordinate(13, iconSize)},
    };
    const int pointCount = static_cast<int>(std::size(folderPoints));
    const int penWidth = iconSize >= 32 ? 2 : 1;

    HPEN folderPen = CreatePen(PS_SOLID, penWidth, RGB(196, 143, 0));
    HBRUSH folderBrush = CreateSolidBrush(RGB(255, 192, 0));
    HGDIOBJ previousPen = SelectObject(colorDc, folderPen);
    HGDIOBJ previousBrush = SelectObject(colorDc, folderBrush);
    Polygon(colorDc, folderPoints, pointCount);
    SelectObject(colorDc, previousPen);
    SelectObject(colorDc, previousBrush);
    DeleteObject(folderPen);
    DeleteObject(folderBrush);

    HPEN maskPen = CreatePen(PS_SOLID, penWidth, RGB(0, 0, 0));
    HBRUSH maskBrush = CreateSolidBrush(RGB(0, 0, 0));
    previousPen = SelectObject(maskDc, maskPen);
    previousBrush = SelectObject(maskDc, maskBrush);
    Polygon(maskDc, folderPoints, pointCount);
    SelectObject(maskDc, previousPen);
    SelectObject(maskDc, previousBrush);
    DeleteObject(maskPen);
    DeleteObject(maskBrush);
}

HICON CreateTrayIcon() {
    int iconSize = GetSystemMetrics(SM_CXSMICON);
    if (iconSize < kDesignIconSize) {
        iconSize = kDesignIconSize;
    }

    HDC screenDc = GetDC(nullptr);
    if (screenDc == nullptr) {
        return nullptr;
    }

    HDC colorDc = CreateCompatibleDC(screenDc);
    HDC maskDc = CreateCompatibleDC(screenDc);

    BITMAPV5HEADER colorHeader{};
    colorHeader.bV5Size = sizeof(colorHeader);
    colorHeader.bV5Width = iconSize;
    colorHeader.bV5Height = -iconSize;
    colorHeader.bV5Planes = 1;
    colorHeader.bV5BitCount = 32;
    colorHeader.bV5Compression = BI_BITFIELDS;
    colorHeader.bV5RedMask = 0x00FF0000;
    colorHeader.bV5GreenMask = 0x0000FF00;
    colorHeader.bV5BlueMask = 0x000000FF;
    colorHeader.bV5AlphaMask = 0xFF000000;

    void* colorBits = nullptr;
    HBITMAP colorBitmap = CreateDIBSection(
        screenDc,
        reinterpret_cast<BITMAPINFO*>(&colorHeader),
        DIB_RGB_COLORS,
        &colorBits,
        nullptr,
        0);
    HBITMAP maskBitmap = CreateBitmap(iconSize, iconSize, 1, 1, nullptr);
    if (colorDc == nullptr || maskDc == nullptr || colorBitmap == nullptr || maskBitmap == nullptr || colorBits == nullptr) {
        if (colorBitmap != nullptr) {
            DeleteObject(colorBitmap);
        }
        if (maskBitmap != nullptr) {
            DeleteObject(maskBitmap);
        }
        if (colorDc != nullptr) {
            DeleteDC(colorDc);
        }
        if (maskDc != nullptr) {
            DeleteDC(maskDc);
        }
        ReleaseDC(nullptr, screenDc);
        return nullptr;
    }

    HGDIOBJ previousColorBitmap = SelectObject(colorDc, colorBitmap);
    HGDIOBJ previousMaskBitmap = SelectObject(maskDc, maskBitmap);

    RECT iconBounds{0, 0, iconSize, iconSize};
    FillRect(colorDc, &iconBounds, static_cast<HBRUSH>(GetStockObject(BLACK_BRUSH)));
    PatBlt(maskDc, 0, 0, iconSize, iconSize, WHITENESS);

    DrawFolderGlyph(colorDc, maskDc, iconSize);
    GdiFlush();

    const int maskStride = ((iconSize + 31) / 32) * 4;
    std::vector<BYTE> maskBits(static_cast<size_t>(maskStride) * iconSize, 0);
    GetBitmapBits(maskBitmap, static_cast<LONG>(maskBits.size()), maskBits.data());

    auto* pixels = static_cast<IconPixel*>(colorBits);
    for (int y = 0; y < iconSize; ++y) {
        for (int x = 0; x < iconSize; ++x) {
            const BYTE maskByte = maskBits[static_cast<size_t>(y) * maskStride + x / 8];
            const bool transparent = (maskByte & (0x80 >> (x % 8))) != 0;
            pixels[static_cast<size_t>(y) * iconSize + x].alpha = transparent ? 0 : 255;
        }
    }

    PatBlt(maskDc, 0, 0, iconSize, iconSize, BLACKNESS);
    GdiFlush();

    ICONINFO iconInfo{};
    iconInfo.fIcon = TRUE;
    iconInfo.hbmColor = colorBitmap;
    iconInfo.hbmMask = maskBitmap;
    HICON iconHandle = CreateIconIndirect(&iconInfo);

    SelectObject(colorDc, previousColorBitmap);
    SelectObject(maskDc, previousMaskBitmap);
    DeleteObject(colorBitmap);
    DeleteObject(maskBitmap);
    DeleteDC(colorDc);
    DeleteDC(maskDc);
    ReleaseDC(nullptr, screenDc);

    return iconHandle;
}

bool UpdateTrayIcon(HWND windowHandle, DWORD message) {
    NOTIFYICONDATAW notifyIcon{};
    notifyIcon.cbSize = sizeof(notifyIcon);
    notifyIcon.hWnd = windowHandle;
    notifyIcon.uID = kTrayIconId;
    notifyIcon.uFlags = NIF_MESSAGE | NIF_ICON | NIF_TIP;
    notifyIcon.uCallbackMessage = kTrayCallbackMessage;
    notifyIcon.hIcon = gTrayIcon != nullptr
        ? gTrayIcon
        : LoadIconW(nullptr, MAKEINTRESOURCEW(32512));
    lstrcpynW(notifyIcon.szTip, kTrayTooltip, static_cast<int>(std::size(notifyIcon.szTip)));

    return Shell_NotifyIconW(message, &notifyIcon) == TRUE;
}

void AddTrayIcon(HWND windowHandle) {
    UpdateTrayIcon(windowHandle, NIM_ADD);
}

void RemoveTrayIcon(HWND windowHandle) {
    NOTIFYICONDATAW notifyIcon{};
    notifyIcon.cbSize = sizeof(notifyIcon);
    notifyIcon.hWnd = windowHandle;
    notifyIcon.uID = kTrayIconId;
    Shell_NotifyIconW(NIM_DELETE, &notifyIcon);
}

void ForceForegroundWindow(HWND windowHandle) {
    const DWORD currentThreadId = GetCurrentThreadId();
    HWND foregroundWindow = GetForegroundWindow();
    const DWORD foregroundThreadId = foregroundWindow != nullptr
        ? GetWindowThreadProcessId(foregroundWindow, nullptr)
        : 0;
    const bool attachInput = foregroundThreadId != 0 && foregroundThreadId != currentThreadId;

    if (attachInput) {
        AttachThreadInput(currentThreadId, foregroundThreadId, TRUE);
    }

    BringWindowToTop(windowHandle);
    SetForegroundWindow(windowHandle);
    SetActiveWindow(windowHandle);

    if (attachInput) {
        AttachThreadInput(currentThreadId, foregroundThreadId, FALSE);
    }
}

void ShowContextMenu(HWND windowHandle, POINT cursorPosition) {
    HMENU menu = CreatePopupMenu();
    if (menu == nullptr) {
        return;
    }

    RefreshLaunchAtStartupState();
    AppendMenuW(menu, MF_STRING, kMenuOpenCommand, kOpenMenuText);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(
        menu,
        MF_STRING | (gLaunchAtStartupEnabled ? MF_CHECKED : MF_UNCHECKED),
        kMenuStartupCommand,
        kStartupMenuText);
    AppendMenuW(menu, MF_SEPARATOR, 0, nullptr);
    AppendMenuW(menu, MF_STRING, kMenuExitCommand, kExitMenuText);
    SetMenuDefaultItem(menu, kMenuOpenCommand, FALSE);

    ForceForegroundWindow(windowHandle);
    const UINT command = TrackPopupMenu(
        menu,
        TPM_RETURNCMD | TPM_NONOTIFY | TPM_RIGHTBUTTON,
        cursorPosition.x,
        cursorPosition.y,
        0,
        windowHandle,
        nullptr);
    DestroyMenu(menu);
    PostMessageW(windowHandle, WM_NULL, 0, 0);

    switch (command) {
    case kMenuOpenCommand:
        OpenExplorer(windowHandle);
        return;

    case kMenuStartupCommand: {
        const bool targetState = !gLaunchAtStartupEnabled;
        if (SetLaunchAtStartupEnabled(targetState)) {
            gLaunchAtStartupEnabled = targetState;
        } else {
            RefreshLaunchAtStartupState();
            MessageBoxW(windowHandle, kStartupUpdateErrorMessage, kWindowTitle, MB_OK | MB_ICONERROR);
        }
        return;
    }

    case kMenuExitCommand:
        DestroyWindow(windowHandle);
        return;

    default:
        return;
    }
}

LRESULT CALLBACK WindowProcedure(HWND windowHandle, UINT message, WPARAM wParam, LPARAM lParam) {
    if (message == gTaskbarCreatedMessage) {
        AddTrayIcon(windowHandle);
        return 0;
    }

    switch (message) {
    case WM_CREATE:
        RefreshLaunchAtStartupState();
        gTrayIcon = CreateTrayIcon();
        AddTrayIcon(windowHandle);
        return 0;

    case kTrayCallbackMessage: {
        const UINT trayId = static_cast<UINT>(wParam);
        if (trayId != kTrayIconId) {
            return 0;
        }

        switch (static_cast<UINT>(lParam)) {
        case WM_LBUTTONUP:
        case NIN_SELECT:
        case NIN_KEYSELECT:
            if (ShouldSuppressDuplicateOpen()) {
                return 0;
            }
            OpenExplorer(windowHandle);
            return 0;

        case WM_RBUTTONUP:
        case WM_CONTEXTMENU: {
            POINT cursorPosition{};
            GetCursorPos(&cursorPosition);
            ShowContextMenu(windowHandle, cursorPosition);
            return 0;
        }

        default:
            return 0;
        }
    }

    case WM_DESTROY:
        RemoveTrayIcon(windowHandle);
        if (gTrayIcon != nullptr) {
            DestroyIcon(gTrayIcon);
            gTrayIcon = nullptr;
        }
        PostQuitMessage(0);
        return 0;

    default:
        return DefWindowProcW(windowHandle, message, wParam, lParam);
    }
}

}  // namespace

int WINAPI wWinMain(HINSTANCE instanceHandle, HINSTANCE, PWSTR, int) {
    // 单实例检查放在最前面：已有实例在运行时直接退出，保证托盘里只有一个图标。
    // 这不影响使用——托盘图标单击本来就是新开资源管理器窗口。
    if (!AcquireSingleInstanceMutex()) {
        return 0;
    }

    const HRESULT comResult = CoInitializeEx(nullptr, COINIT_APARTMENTTHREADED);
    gTaskbarCreatedMessage = RegisterWindowMessageW(L"TaskbarCreated");

    WNDCLASSEXW windowClass{};
    windowClass.cbSize = sizeof(windowClass);
    windowClass.lpfnWndProc = WindowProcedure;
    windowClass.hInstance = instanceHandle;
    windowClass.lpszClassName = kWindowClassName;
    windowClass.hCursor = LoadCursorW(nullptr, MAKEINTRESOURCEW(32512));

    if (RegisterClassExW(&windowClass) == 0) {
        if (SUCCEEDED(comResult)) {
            CoUninitialize();
        }
        ReleaseSingleInstanceMutex();
        return 1;
    }

    HWND windowHandle = CreateWindowExW(
        0,
        kWindowClassName,
        kWindowTitle,
        WS_OVERLAPPEDWINDOW,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        CW_USEDEFAULT,
        nullptr,
        nullptr,
        instanceHandle,
        nullptr);

    if (windowHandle == nullptr) {
        if (SUCCEEDED(comResult)) {
            CoUninitialize();
        }
        ReleaseSingleInstanceMutex();
        return 1;
    }

    MSG message{};
    while (GetMessageW(&message, nullptr, 0, 0) > 0) {
        TranslateMessage(&message);
        DispatchMessageW(&message);
    }

    if (SUCCEEDED(comResult)) {
        CoUninitialize();
    }
    ReleaseSingleInstanceMutex();

    return static_cast<int>(message.wParam);
}
