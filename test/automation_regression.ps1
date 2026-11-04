param(
    [string]$Configuration = 'Release'
)

$ErrorActionPreference = 'Stop'

$root = Split-Path -Parent $PSScriptRoot
$exePath = Join-Path $root "build\$Configuration\TrayExplorer.exe"
if (-not (Test-Path $exePath)) {
    throw "Executable not found: $exePath. Build the project first."
}

Add-Type @'
using System;
using System.Collections.Generic;
using System.Runtime.InteropServices;
using System.Text;

public static class TrayExplorerTestNative {
    public delegate bool EnumWindowsProc(IntPtr hWnd, IntPtr lParam);

    [StructLayout(LayoutKind.Sequential)]
    public struct RECT {
        public int Left;
        public int Top;
        public int Right;
        public int Bottom;
    }

    [StructLayout(LayoutKind.Sequential)]
    public struct NOTIFYICONIDENTIFIER {
        public uint cbSize;
        public IntPtr hWnd;
        public uint uID;
        public Guid guidItem;
    }

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    public struct MENUITEMINFOW {
        public uint cbSize;
        public uint fMask;
        public uint fType;
        public uint fState;
        public uint wID;
        public IntPtr hSubMenu;
        public IntPtr hbmpChecked;
        public IntPtr hbmpUnchecked;
        public IntPtr dwItemData;
        public string dwTypeData;
        public uint cch;
        public IntPtr hbmpItem;
    }

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern IntPtr FindWindow(string className, string windowTitle);

    [DllImport("user32.dll")]
    public static extern bool EnumWindows(EnumWindowsProc callback, IntPtr lParam);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern int GetClassName(IntPtr hWnd, StringBuilder className, int maxCount);

    [DllImport("user32.dll")]
    public static extern bool IsWindowVisible(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool IsWindow(IntPtr hWnd);

    [DllImport("user32.dll")]
    public static extern bool PostMessage(IntPtr hWnd, uint message, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern IntPtr SendMessage(IntPtr hWnd, uint message, IntPtr wParam, IntPtr lParam);

    [DllImport("user32.dll")]
    public static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint processId);

    [DllImport("user32.dll")]
    public static extern bool SetCursorPos(int x, int y);

    [DllImport("user32.dll")]
    public static extern int GetMenuItemCount(IntPtr hMenu);

    [DllImport("user32.dll", CharSet = CharSet.Unicode)]
    public static extern bool GetMenuItemInfoW(IntPtr hMenu, uint item, bool byPosition, ref MENUITEMINFOW itemInfo);

    [DllImport("user32.dll")]
    public static extern bool GetMenuItemRect(IntPtr hWnd, IntPtr hMenu, uint item, out RECT itemRect);

    [DllImport("user32.dll")]
    public static extern void mouse_event(uint flags, uint dx, uint dy, uint data, UIntPtr extraInfo);

    [DllImport("shell32.dll")]
    public static extern int Shell_NotifyIconGetRect(ref NOTIFYICONIDENTIFIER identifier, out RECT iconLocation);

    public static uint GetProcessId(IntPtr hWnd) {
        uint processId;
        GetWindowThreadProcessId(hWnd, out processId);
        return processId;
    }

    public static IntPtr[] FindVisibleWindowsByClass(string targetClass) {
        List<IntPtr> result = new List<IntPtr>();
        EnumWindows(delegate(IntPtr hWnd, IntPtr lParam) {
            if (!IsWindowVisible(hWnd)) {
                return true;
            }

            StringBuilder className = new StringBuilder(256);
            GetClassName(hWnd, className, className.Capacity);
            if (className.ToString() == targetClass) {
                result.Add(hWnd);
            }
            return true;
        }, IntPtr.Zero);
        return result.ToArray();
    }
}
'@

$trayCallbackMessage = 0x8001
$trayIconId = [IntPtr]1
$wmLeftButtonUp = [IntPtr]0x0202
$wmRightButtonUp = [IntPtr]0x0205
$wmClose = 0x0010
$menuExitCommand = [uint32]2000
$menuStartupCommand = [uint32]2001

$runKeyPath = 'HKCU:\Software\Microsoft\Windows\CurrentVersion\Run'
$startupValueName = 'TrayExplorer'

$script:passCount = 0
$script:failCount = 0
$script:openedWindows = New-Object System.Collections.Generic.List[IntPtr]
$script:originalStartupValue = $null
$script:originalStartupExists = $false
$script:process = $null
$script:trayWindow = [IntPtr]::Zero

function Write-TestResult {
    param(
        [bool]$Condition,
        [string]$Message
    )

    if ($Condition) {
        $script:passCount++
        Write-Host "PASS: $Message"
    } else {
        $script:failCount++
        Write-Host "FAIL: $Message"
    }
}

function Get-TrayWindow {
    param([int]$ProcessId)

    $window = [TrayExplorerTestNative]::FindWindow('TrayExplorerWindowClass', 'TrayExplorer')
    if ($window -eq [IntPtr]::Zero) {
        return [IntPtr]::Zero
    }

    if ([TrayExplorerTestNative]::GetProcessId($window) -ne $ProcessId) {
        return [IntPtr]::Zero
    }

    return $window
}

function Wait-TrayWindow {
    param(
        [int]$ProcessId,
        [int]$TimeoutMilliseconds = 10000
    )

    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $window = Get-TrayWindow -ProcessId $ProcessId
        if ($window -ne [IntPtr]::Zero) {
            return $window
        }
        Start-Sleep -Milliseconds 100
    }

    return [IntPtr]::Zero
}

function Test-TrayIconRegistered {
    param([IntPtr]$TrayWindow)

    $identifier = New-Object TrayExplorerTestNative+NOTIFYICONIDENTIFIER
    $identifier.cbSize = [System.Runtime.InteropServices.Marshal]::SizeOf($identifier)
    $identifier.hWnd = $TrayWindow
    $identifier.uID = 1
    $identifier.guidItem = [Guid]::Empty

    $iconRect = New-Object TrayExplorerTestNative+RECT
    $result = [TrayExplorerTestNative]::Shell_NotifyIconGetRect([ref]$identifier, [ref]$iconRect)
    return $result -eq 0
}

function Get-StartupValue {
    $value = (Get-ItemProperty -Path $runKeyPath -Name $startupValueName -ErrorAction SilentlyContinue).$startupValueName
    if ($null -eq $value) {
        return $null
    }

    $text = [string]$value
    if ($text.Length -eq 0) {
        return $null
    }
    return $text
}

function Set-StartupValue {
    param([object]$Value)

    $text = if ($null -eq $Value) { $null } else { [string]$Value }
    if ($null -eq $text -or $text.Length -eq 0) {
        Remove-ItemProperty -Path $runKeyPath -Name $startupValueName -ErrorAction SilentlyContinue
        return
    }

    if (-not (Test-Path $runKeyPath)) {
        New-Item -Path $runKeyPath -Force | Out-Null
    }
    Set-ItemProperty -Path $runKeyPath -Name $startupValueName -Value $text -Type String
}

function Invoke-TrayMenuItem {
    param(
        [IntPtr]$TrayWindow,
        [uint32]$CommandId,
        [int]$TimeoutMilliseconds = 5000
    )

    [TrayExplorerTestNative]::SetCursorPos(100, 100) | Out-Null
    [TrayExplorerTestNative]::PostMessage(
        $TrayWindow,
        $trayCallbackMessage,
        $trayIconId,
        $wmRightButtonUp) | Out-Null

    $trayProcessId = [TrayExplorerTestNative]::GetProcessId($TrayWindow)
    $menuWindow = [IntPtr]::Zero
    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)

    while ([DateTime]::UtcNow -lt $deadline) {
        $candidate = [TrayExplorerTestNative]::FindWindow('#32768', $null)
        if ($candidate -ne [IntPtr]::Zero -and
            [TrayExplorerTestNative]::GetProcessId($candidate) -eq $trayProcessId) {
            $menuWindow = $candidate
            break
        }
        Start-Sleep -Milliseconds 50
    }

    if ($menuWindow -eq [IntPtr]::Zero) {
        return $false
    }

    $menuHandle = [TrayExplorerTestNative]::SendMessage(
        $menuWindow,
        0x01E1,
        [IntPtr]::Zero,
        [IntPtr]::Zero)
    if ($menuHandle -eq [IntPtr]::Zero) {
        return $false
    }

    $itemCount = [TrayExplorerTestNative]::GetMenuItemCount($menuHandle)
    $itemIndex = -1
    for ($index = 0; $index -lt $itemCount; $index++) {
        $itemInfo = New-Object TrayExplorerTestNative+MENUITEMINFOW
        $itemInfo.cbSize = [System.Runtime.InteropServices.Marshal]::SizeOf($itemInfo)
        $itemInfo.fMask = 0x00000002
        if ([TrayExplorerTestNative]::GetMenuItemInfoW(
                $menuHandle,
                [uint32]$index,
                $true,
                [ref]$itemInfo) -and
            $itemInfo.wID -eq $CommandId) {
            $itemIndex = $index
            break
        }
    }

    if ($itemIndex -lt 0) {
        return $false
    }

    $itemRect = New-Object TrayExplorerTestNative+RECT
    if (-not [TrayExplorerTestNative]::GetMenuItemRect(
            $menuWindow,
            $menuHandle,
            [uint32]$itemIndex,
            [ref]$itemRect)) {
        return $false
    }

    $clickX = [int](($itemRect.Left + $itemRect.Right) / 2)
    $clickY = [int](($itemRect.Top + $itemRect.Bottom) / 2)
    [TrayExplorerTestNative]::SetCursorPos($clickX, $clickY) | Out-Null
    Start-Sleep -Milliseconds 150
    [TrayExplorerTestNative]::mouse_event(0x0002, 0, 0, 0, [UIntPtr]::Zero)
    Start-Sleep -Milliseconds 50
    [TrayExplorerTestNative]::mouse_event(0x0004, 0, 0, 0, [UIntPtr]::Zero)

    $deadline = [DateTime]::UtcNow.AddSeconds(3)
    while ([DateTime]::UtcNow -lt $deadline) {
        if (-not [TrayExplorerTestNative]::IsWindow($menuWindow)) {
            return $true
        }
        Start-Sleep -Milliseconds 50
    }

    return $false
}

function Wait-StartupState {
    param(
        [bool]$Enabled,
        [int]$TimeoutMilliseconds = 5000
    )

    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $value = Get-StartupValue
        if ($Enabled -and $null -ne $value) {
            return $value
        }
        if (-not $Enabled -and $null -eq $value) {
            return $null
        }
        Start-Sleep -Milliseconds 100
    }

    return Get-StartupValue
}

function Get-NewExplorerWindows {
    param([Int64[]]$ExistingWindowIds)

    $result = New-Object System.Collections.Generic.List[IntPtr]
    $windows = [TrayExplorerTestNative]::FindVisibleWindowsByClass('CabinetWClass')
    foreach ($window in $windows) {
        if ($ExistingWindowIds -notcontains $window.ToInt64()) {
            $result.Add($window)
        }
    }
    return $result.ToArray()
}

function Close-ExplorerWindows {
    param([IntPtr[]]$Windows)

    foreach ($window in $Windows) {
        if ([TrayExplorerTestNative]::IsWindow($window)) {
            [TrayExplorerTestNative]::PostMessage($window, $wmClose, [IntPtr]::Zero, [IntPtr]::Zero) | Out-Null
        }
    }
}

function Wait-WindowsClosed {
    param(
        [IntPtr[]]$Windows,
        [int]$TimeoutMilliseconds = 5000
    )

    $deadline = [DateTime]::UtcNow.AddMilliseconds($TimeoutMilliseconds)
    while ([DateTime]::UtcNow -lt $deadline) {
        $allClosed = $true
        foreach ($window in $Windows) {
            if ([TrayExplorerTestNative]::IsWindow($window)) {
                $allClosed = $false
                break
            }
        }

        if ($allClosed) {
            return $true
        }
        Start-Sleep -Milliseconds 100
    }

    return $false
}

try {
    $script:originalStartupValue = Get-StartupValue
    $script:originalStartupExists = $null -ne $script:originalStartupValue

    $script:process = Start-Process -FilePath $exePath -PassThru
    $script:trayWindow = Wait-TrayWindow -ProcessId $script:process.Id

    Write-TestResult ($script:trayWindow -ne [IntPtr]::Zero) 'tray window created'
    if ($script:trayWindow -eq [IntPtr]::Zero) {
        throw 'Tray window was not created.'
    }
    Write-TestResult (Test-TrayIconRegistered -TrayWindow $script:trayWindow) 'tray icon registered'

    # 单实例：再启动一个进程应立刻自行退出，进程数保持为 1，托盘图标仍只有一个。
    Start-Process -FilePath $exePath | Out-Null
    $singleInstanceKept = $false
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    while ([DateTime]::UtcNow -lt $deadline) {
        $instances = @(Get-Process -Name 'TrayExplorer' -ErrorAction SilentlyContinue)
        if ($instances.Count -eq 1) {
            $singleInstanceKept = $true
            break
        }
        Start-Sleep -Milliseconds 100
    }
    # 再多等一会儿，确认第二个进程不是慢启动而是真的退出了。
    Start-Sleep -Milliseconds 500
    $finalInstances = @(Get-Process -Name 'TrayExplorer' -ErrorAction SilentlyContinue)
    $stillAlive = $null -ne (Get-Process -Id $script:process.Id -ErrorAction SilentlyContinue)
    Write-TestResult `
        ($singleInstanceKept -and $finalInstances.Count -eq 1 -and $stillAlive) `
        'second launch exits and keeps a single tray icon'

    $existingWindows = [TrayExplorerTestNative]::FindVisibleWindowsByClass('CabinetWClass')
    $existingWindowIds = @($existingWindows | ForEach-Object { $_.ToInt64() })

    [TrayExplorerTestNative]::SendMessage(
        $script:trayWindow,
        $trayCallbackMessage,
        $trayIconId,
        $wmLeftButtonUp) | Out-Null

    $newWindows = @()
    $deadline = [DateTime]::UtcNow.AddSeconds(10)
    while ([DateTime]::UtcNow -lt $deadline) {
        $newWindows = @(Get-NewExplorerWindows -ExistingWindowIds $existingWindowIds)
        if ($newWindows.Count -gt 0) {
            break
        }
        Start-Sleep -Milliseconds 200
    }

    foreach ($window in $newWindows) {
        $script:openedWindows.Add($window)
    }
    Write-TestResult ($newWindows.Count -gt 0) 'left click opens a new Explorer window'

    Close-ExplorerWindows -Windows $newWindows
    Wait-WindowsClosed -Windows $newWindows | Out-Null
    Start-Sleep -Milliseconds 300

    $toggleOnSucceeded = Invoke-TrayMenuItem -TrayWindow $script:trayWindow -CommandId $menuStartupCommand
    $expectedEnabled = -not $script:originalStartupExists
    $startupValue = Wait-StartupState -Enabled $expectedEnabled
    $expectedCommand = '"' + $exePath + '"'
    $startupStateMatches = if ($expectedEnabled) {
        $null -ne $startupValue -and $startupValue -ieq $expectedCommand
    } else {
        $null -eq $startupValue
    }
    Write-TestResult ($toggleOnSucceeded -and $startupStateMatches) 'startup menu toggles the Run registry value'

    $toggleBackSucceeded = Invoke-TrayMenuItem -TrayWindow $script:trayWindow -CommandId $menuStartupCommand
    $restoredValue = Wait-StartupState -Enabled $script:originalStartupExists
    $restoredStateMatches = if ($script:originalStartupExists) {
        $null -ne $restoredValue
    } else {
        $null -eq $restoredValue
    }
    Write-TestResult ($toggleBackSucceeded -and $restoredStateMatches) 'startup menu toggles back to the original state'

    $exitSucceeded = Invoke-TrayMenuItem -TrayWindow $script:trayWindow -CommandId $menuExitCommand
    $processExited = $false
    $deadline = [DateTime]::UtcNow.AddSeconds(5)
    while ([DateTime]::UtcNow -lt $deadline) {
        if ($null -eq (Get-Process -Id $script:process.Id -ErrorAction SilentlyContinue)) {
            $processExited = $true
            break
        }
        Start-Sleep -Milliseconds 100
    }
    Write-TestResult ($exitSucceeded -and $processExited) 'exit menu closes the program'
} finally {
    Close-ExplorerWindows -Windows $script:openedWindows.ToArray()

    if ($null -ne $script:process -and
        $null -ne (Get-Process -Id $script:process.Id -ErrorAction SilentlyContinue)) {
        if ($script:trayWindow -ne [IntPtr]::Zero) {
            [TrayExplorerTestNative]::PostMessage(
                $script:trayWindow,
                $wmClose,
                [IntPtr]::Zero,
                [IntPtr]::Zero) | Out-Null
            Start-Sleep -Milliseconds 500
        }

        if ($null -ne (Get-Process -Id $script:process.Id -ErrorAction SilentlyContinue)) {
            Stop-Process -Id $script:process.Id -Force
        }
    }

    Set-StartupValue -Value $script:originalStartupValue
}

Write-Host ''
Write-Host "Passed: $script:passCount, Failed: $script:failCount"

if ($script:failCount -gt 0) {
    exit 1
}
exit 0
