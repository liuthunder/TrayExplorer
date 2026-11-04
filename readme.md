# TrayExplorer（托盘资源管理器）

TrayExplorer 是一个 Windows 托盘小工具。程序启动后只显示一个托盘图标，不会弹出主窗口。

## 功能

- 单击托盘图标：新打开一个资源管理器窗口（默认打开当前用户目录）。
- 右键单击托盘图标：弹出菜单。
  - 打开资源管理器
  - 开机自启动（勾选/取消）
  - 退出

## 运行方式

如果你已经有编译好的 exe：

1. 运行 `dist\TrayExplorer.exe`（或 `build\Release\TrayExplorer.exe`）。
2. 程序会常驻系统托盘，不显示主窗口。
3. 左键单击托盘图标打开资源管理器；右键单击显示菜单。
4. 退出请使用右键菜单中的“退出”。

## 自行编译

需要 Visual Studio 2026（含 C++ 桌面开发工作负载）和 CMake：

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
.\build\Release\TrayExplorer.exe
```

也可以使用 VS 自带的 CMake：

```powershell
& "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -S . -B build -G "Visual Studio 18 2026" -A x64
& "C:\Program Files\Microsoft Visual Studio\18\Community\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build build --config Release
```

构建完成后，CMake 会自动把 exe 复制到 `dist\TrayExplorer.exe`。

## 回归测试

```powershell
powershell -ExecutionPolicy Bypass -File .\test\automation_regression.ps1
```

测试会自动验证托盘图标注册、左键打开资源管理器、右键菜单切换开机自启动以及退出功能。

## 开机自启动

勾选右键菜单中的“开机自启动”后，程序会写入当前用户的注册表启动项：

```text
HKEY_CURRENT_USER\Software\Microsoft\Windows\CurrentVersion\Run
值名称：TrayExplorer
```

取消勾选会删除该启动项。不需要管理员权限。

## 开发文档

实现细节和测试方式见 [docs/设计文档.md](docs/设计文档.md)。
