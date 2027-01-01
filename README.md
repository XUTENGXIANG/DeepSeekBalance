# DeepSeek 余额小工具（Win11 任务栏常驻）

在 Win11 任务栏右侧贴一个小药丸，实时显示 DeepSeek API 余额，比如 `DS ¥12.34`；系统托盘也有常驻图标，悬停看明细。

仓库里有两版，任选其一：

| | WinUI 3 版（`DeepSeekBalance.WinUI/`） | 旧 Win32 版（`legacy-win32/`） |
|---|---|---|
| UI | **真 Windows 原生 UI**：WinUI 3 控件、Mica 设置页、亚克力药丸、跟随系统深浅色，质感对标 FluentFlyout | Win32 自绘仿 Fluent |
| 交付形态 | 完整工程源码，**需要在你电脑上构建一次**（见下） | `DeepSeekBalance.exe` 已编译好，双击即用 |
| 体积 | 依赖运行时版几 MB；自包含版几十 MB | 约 85 KB 单 exe |
| 内存 | .NET + WinUI，常驻几十 MB 量级 | 个位数 MB |
| 运行时 | 依赖运行时版需装 Windows App Runtime；自包含版免装 | 免运行时，Win11 自带组件 |
| 功能 | 与旧版完全一致，配置/Key 与旧版互通 | — |

两版共用同一份本地数据（`%APPDATA%\DeepSeekBalance\config.ini` + DPAPI 加密的 `key.dat`），换版不用重填 Key、不用重设刷新间隔。

> 设置页预览图见交付包里的 `DeepSeekBalance-设置页预览.png`（上一版效果图）；WinUI 3 版真机效果以你构建后运行为准。

---

## WinUI 3 版：构建步骤

WinUI 3 的 XAML 编译器只能在 Windows 上跑，所以这一版交付的是可构建工程，在你电脑上构建一次即可（约几分钟，含下载 NuGet 包）。

### 准备（装一次）

1. **.NET 8 SDK**：https://dotnet.microsoft.com/download/dotnet/8.0 下载 x64 安装包。
2. 二选一：
   - **Visual Studio 2022**（社区版免费），安装时勾选「Windows 应用程序开发」工作负载（包含 Windows App SDK）；或
   - 只装 SDK 用命令行构建（不需要 VS）。

### 方式 A：命令行构建（PowerShell，整段可粘贴）

先把仓库解压到固定位置，比如 `A:\vibecoding\DeepSeekBalance`，然后：

```powershell
cd "A:\vibecoding\DeepSeekBalance"
dotnet publish "DeepSeekBalance.WinUI\DeepSeekBalance.WinUI.csproj" -c Release -r win-x64 -p:SelfContained=true -p:WindowsAppSDKSelfContained=true -o "publish\DeepSeekBalance"
```

这是**自包含版**：.NET 和 Windows App Runtime 都打包进去，产物文件夹拷到哪台 Win11 都能直接跑，代价是体积几十 MB。构建完运行：

```powershell
& "A:\vibecoding\DeepSeekBalance\publish\DeepSeekBalance\DeepSeekBalance.exe"
```

想要**依赖运行时版**（产物只有几 MB，但目标电脑要先装 Windows App Runtime 1.6，下载地址 https://learn.microsoft.com/windows/apps/windows-app-sdk/downloads ）：

```powershell
cd "A:\vibecoding\DeepSeekBalance"
dotnet publish "DeepSeekBalance.WinUI\DeepSeekBalance.WinUI.csproj" -c Release -r win-x64 -o "publish\DeepSeekBalance-light"
```

### 方式 B：Visual Studio 构建

1. 双击仓库根目录的 `DeepSeekBalance.sln`。
2. 顶部配置选 `Release` / `x64`，菜单「生成 → 发布 DeepSeekBalance.WinUI」，或直接按 F5 先跑起来看看。
3. 发布时在向导里选自包含或依赖框架，与上面两种命令对应。

### 构建报错怎么办

把报错原文（错误代码 + 那一行）发回来即可，XAML/C# 可能有个别小编译问题需要按报错修——这一版没有在构建机上编译验证过（开发环境是 Linux，跑不了 WinUI 编译器），如实说明。

### 放到固定位置 + 开机自启

构建产物文件夹放到固定位置（比如 `D:\Tools\DeepSeekBalance\`），双击里面的 `DeepSeekBalance.exe`。开机自启默认开启，记的是 exe 路径；挪了位置后手动运行一次新位置的 exe，自启路径会自动修正。SmartScreen 拦截时点「更多信息 → 仍要运行」（未签名程序的常规提示）。

---

## 旧 Win32 版：直接运行

`legacy-win32\DeepSeekBalance.exe` 已编译好：放到固定位置双击运行即可，无需任何运行时。源码在 `legacy-win32\src\main.c`，装了 mingw 可双击 `legacy-win32\build.bat` 自行编译。

单独的 `DeepSeekBalance.zip` 交付包就是这一版（可直接运行）。

---

## 使用说明（两版相同）

1. **首次运行弹出设置窗口**，粘贴 DeepSeek API Key 点「保存」。
   - Key 在 [platform.deepseek.com](https://platform.deepseek.com/) → API Keys 创建。
   - Key 只存在本机，Windows DPAPI（当前用户加密）存到 `%APPDATA%\DeepSeekBalance\key.dat`，不明文落盘、不上传；程序只向官方接口 `https://api.deepseek.com/user/balance` 查询余额，不写日志。
2. **药丸浮窗**：贴任务栏右侧（避开时钟/托盘），置顶不抢焦点；可拖动并记住位置；双击立即刷新；右键菜单（刷新/设置/打开平台/退出）。全屏游戏/视频时自动隐藏，退出恢复。
3. **托盘图标**：悬停显示总/赠送/充值余额与更新时间（人民币优先，美元兜底，双币种列全）；双击刷新；右键菜单含显示药丸、开机自启开关。
4. **设置**（右键 → 设置）：
   - API Key：密码框带显示按钮，换 Key 粘贴保存即可。
   - 自动刷新：预设档位 30 秒 / 1 分钟 / 5 分钟 / 15 分钟，或自定义秒数 **30–3600**（默认 300 = 5 分钟），保存立即生效。
   - 低余额提醒阈值：默认 ¥5，跌破时药丸变橙并弹一次通知。
   - 开机自启、显示药丸：开关控制。
5. **异常显示**：断网/Key 无效等查不到时药丸变灰显示 `DS --`，托盘悬停可见失败原因大类，下个周期自动重试。
6. **单实例**：重复双击不会开第二个，会唤出已运行那个的设置窗口。

## 卸载

1. 右键托盘图标 →「退出」（退出前可先取消「开机自启」，或手动删注册表 `HKCU\Software\Microsoft\Windows\CurrentVersion\Run` 里的 `DeepSeekBalance`）。
2. 删除程序文件夹（WinUI 版）或 exe（旧版）。
3. 删除 `%APPDATA%\DeepSeekBalance` 文件夹（加密的 Key 和配置）。

删完干净，无其他残留。

## 工程结构（WinUI 3 版）

```
DeepSeekBalance.WinUI/
  DeepSeekBalance.WinUI.csproj   net8.0-windows / WinUI / 非打包
  App.xaml(.cs)                  入口、单实例、刷新调度、托盘协调
  SettingsWindow.xaml(.cs)       设置页（Mica + 真 WinUI 控件）
  PillWindow.xaml(.cs)           药丸浮窗（亚克力、置顶、可拖）
  Models/                        AppSettings、BalanceInfo
  Services/                      BalanceService（查余额）、SettingsStore（配置+DPAPI）、
                                 TrayIcon（Shell_NotifyIcon）、AutostartService、
                                 NativeMethods / WindowHelper（Win32 互操作）
  Assets/AppIcon.ico
legacy-win32/                    旧 Win32 自绘版（exe + 源码 + build.bat）
```
