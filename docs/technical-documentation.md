# Note 技术文档

## 项目概述

Note 是一个面向 Windows 平台的轻量级原生文本编辑器 MVP。当前版本使用 CMake 管理构建，使用 C++20 与 Win32 API 实现窗口、菜单、标签页、状态栏、文件对话框和消息循环，编辑区基于 Windows 自带的 RichEdit 控件实现。

项目当前没有引入 Qt、Electron 等重量级 UI 框架。第三方依赖目录 `third_party/` 已预留，用于后续接入 Scintilla/Lexilla 等轻量编辑器内核。

## 构建技术

- 构建系统：CMake，最低版本要求 `3.25`。
- 编程语言：C++20。
- 目标平台：Windows 桌面程序。
- 编译器：MSVC。
- 运行库策略：MSVC 静态运行库。
  - Release 使用 `/MT`。
  - Debug 使用 `/MTd`。
  - 这样生成的 `Note.exe` 不依赖 `MSVCP140.dll`、`VCRUNTIME140.dll` 等 MSVC 动态运行库。
- 输出类型：Win32 GUI 程序，通过 `add_executable(Note WIN32 ...)` 生成无控制台窗口的桌面应用。

主要链接库：

- `user32`
- `gdi32`
- `comctl32`
- `comdlg32`
- `shell32`
- `ole32`

## Windows 原生 UI 技术

当前 UI 直接使用 Win32 API 构建：

- 主窗口：`CreateWindowExW` 创建原生顶层窗口。
- 菜单栏：Win32 `HMENU`、`CreateMenu`、`CreatePopupMenu`、`AppendMenuW`。
- 标签页：Common Controls 的 `WC_TABCONTROLW`。
- 状态栏：当前使用原生 `STATIC` 控件实现底部状态显示。
- 文件选择：`GetOpenFileNameW` 与 `GetSaveFileNameW`。
- 查找替换：Windows 标准 `FindTextW` / `ReplaceTextW` 对话框。
- DPI：调用 `SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2)` 启用 Per-Monitor DPI 感知。

窗口消息通过 `WndProc` 分发到 `App::HandleMessage`。主窗口在 `WM_NCCREATE` 阶段保存 `App` 指针并初始化 `hwnd_`，避免窗口创建早期使用无效句柄。

## 编辑器控件

当前编辑区使用 Windows RichEdit：

- 运行时加载：`LoadLibraryW(L"Msftedit.dll")`。
- 控件类名：`MSFTEDIT_CLASS`。
- 编辑模式：多行文本、垂直滚动、水平滚动、保持选区显示。
- 字体：默认使用 `Cascadia Mono`，并使用 `CLEARTYPE_QUALITY` 创建字体以获得更平滑的显示效果。
- 主题：通过 `EM_SETBKGNDCOLOR` 和 `EM_SETCHARFORMAT` 设置深色背景、前景色和语法颜色。

当前版本没有实际集成 Scintilla/Lexilla。`third_party/` 目录仅作为后续集成预留位置。

## 文本与文件处理

文件读写采用标准 C++ 文件流：

- 打开文件时按二进制读取。
- 自动跳过 UTF-8 BOM。
- 优先按 UTF-8 解码，失败时回退到系统 ANSI 代码页。
- 保存文件时统一写出 UTF-8。

文件名和路径在程序内部使用 `std::wstring`，以配合 Windows Unicode API。

## 多文档与标签页

每个打开的文件对应一个 `Document` 结构：

- `HWND edit`：该文档对应的 RichEdit 控件。
- `path`：文件路径。
- `title`：标签页标题。
- `language`：由扩展名识别出的语言类型。
- `modified`：是否存在未保存修改。

程序通过 `std::vector<Document>` 管理所有文档。切换标签时隐藏非活动编辑控件，只显示当前文档对应的 RichEdit。

## 语法高亮

当前版本实现了轻量级语法高亮器，而不是完整语言解析器。

语言识别基于文件扩展名：

- C/C++：`.c`、`.h`、`.cc`、`.cpp`、`.hpp`、`.cxx`、`.hxx`
- Java：`.java`
- Kotlin：`.kt`、`.kts`
- HTML：`.html`、`.htm`
- JSON：`.json`

高亮实现方式：

- C/C++、Java、Kotlin 共用 C-like 高亮逻辑。
- HTML 有独立标签、属性、字符串和注释高亮逻辑。
- JSON 有独立键、字符串、数字、布尔值、`null` 和符号高亮逻辑。
- 高亮结果以 `TextSpan` 表示，然后通过 RichEdit 的 `EM_SETCHARFORMAT` 应用颜色、粗体和斜体。

当前高亮适合作为 MVP 视觉反馈，不是完整编译器级词法分析。

## 主题与本地化

主题颜色集中定义在 `Theme` 结构中，默认风格接近 Atom One Dark：

- 深色背景
- 浅色正文
- 紫色关键字
- 蓝色类型
- 绿色字符串
- 灰色注释
- 橙色数字

界面文案通过 `App::T()` 函数集中管理，目前支持：

- 中文
- 英文

用户可以通过菜单项切换界面语言。菜单、状态栏和未命名文档标题会随语言切换更新。

## 快捷键与命令分发

命令 ID 统一定义在 `Command` 枚举中。菜单命令和快捷键最终都分发到 `WM_COMMAND` 处理。

当前支持的主要快捷键：

- `Ctrl+N`：新建
- `Ctrl+O`：打开
- `Ctrl+S`：保存
- `Ctrl+Shift+S`：另存为
- `Ctrl+W`：关闭标签
- `Ctrl+F`：查找
- `Ctrl+H`：替换
- `Ctrl+A`：全选
- `Ctrl+Y`：重做

因为焦点通常位于 RichEdit 控件内，快捷键同时在主窗口和编辑控件子类过程中处理。

## 当前技术限制

- 编辑控件仍为 RichEdit，不是 Scintilla/Lexilla。
- 语法高亮为轻量扫描实现，不支持完整语法树或增量词法分析。
- UI 绘制仍以系统控件为主，标签页和状态栏没有完全自绘。
- 当前没有插件系统、项目目录树、命令面板、内置终端或设置页。
- 查找替换使用 Windows 标准对话框，样式不完全匹配深色主题。

