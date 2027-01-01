using System.Runtime.InteropServices;

namespace DeepSeekBalance.Services;

/// <summary>
/// System tray icon via Shell_NotifyIcon P/Invoke — WinUI 3 has no tray
/// API and we avoid a third-party NuGet dependency for one icon.
/// A hidden message-only window receives the tray callbacks; menu clicks
/// are raised as events (already on the UI thread, since the window was
/// created there and Win32 messages pump on that thread).
/// </summary>
public sealed class TrayIcon : IDisposable
{
    private const uint CallbackMessage = NativeMethods.WM_APP + 1;
    private const int IdRefresh = 1001;
    private const int IdSettings = 1002;
    private const int IdTogglePill = 1003;
    private const int IdToggleAutostart = 1004;
    private const int IdOpenPlatform = 1005;
    private const int IdExit = 1006;

    private static TrayIcon? s_instance;
    private static readonly NativeMethods.WndProc s_wndProc = StaticWndProc;
    private static bool s_classRegistered;
    private const string ClassName = "DeepSeekBalanceTrayWindow";

    private IntPtr _hwnd;
    private IntPtr _icon;
    private bool _iconOwned;
    private bool _added;
    private string _tooltip = "DeepSeek 余额";

    public event Action? RefreshRequested;
    public event Action? SettingsRequested;
    public event Action? TogglePillRequested;
    public event Action? ToggleAutostartRequested;
    public event Action? OpenPlatformRequested;
    public event Action? ExitRequested;

    /// <summary>Check-state providers for the context menu.</summary>
    public Func<bool>? IsPillShown { get; set; }
    public Func<bool>? IsAutostartOn { get; set; }

    public void Create()
    {
        s_instance = this;
        var hInstance = NativeMethods.GetModuleHandle(null);

        if (!s_classRegistered)
        {
            var wc = new NativeMethods.WNDCLASSEX
            {
                cbSize = (uint)Marshal.SizeOf<NativeMethods.WNDCLASSEX>(),
                lpfnWndProc = s_wndProc,
                hInstance = hInstance,
                lpszClassName = ClassName,
            };
            NativeMethods.RegisterClassEx(ref wc);
            s_classRegistered = true;
        }

        // HWND_MESSAGE (-3): message-only window, never visible.
        _hwnd = NativeMethods.CreateWindowEx(
            0, ClassName, null, 0, 0, 0, 0, 0,
            new IntPtr(-3), IntPtr.Zero, hInstance, IntPtr.Zero);

        _icon = LoadAppIcon(out _iconOwned);

        var data = BuildData(NifMessage | NifIcon | NifTip | NifShowTip);
        _added = Shell_NotifyIcon(NimAdd, ref data);
        if (_added)
        {
            // Ask for the modern (Vista+) callback behavior.
            data.uVersion = 4;
            Shell_NotifyIcon(NimSetVersion, ref data);
        }
    }

    public void UpdateTooltip(string tooltip)
    {
        _tooltip = tooltip.Length <= 127 ? tooltip : tooltip[..127];
        if (!_added) return;
        var data = BuildData(NifTip | NifShowTip);
        Shell_NotifyIcon(NimModify, ref data);
    }

    public void ShowBalloon(string title, string text)
    {
        if (!_added) return;
        var data = BuildData(NifInfo);
        data.szInfoTitle = title;
        data.szInfo = text;
        data.dwInfoFlags = NiifInfo;
        Shell_NotifyIcon(NimModify, ref data);
    }

    public void Dispose()
    {
        if (_added)
        {
            var data = BuildData(0);
            Shell_NotifyIcon(NimDelete, ref data);
            _added = false;
        }
        if (_iconOwned && _icon != IntPtr.Zero) NativeMethods.DestroyIcon(_icon);
        if (_hwnd != IntPtr.Zero) NativeMethods.DestroyWindow(_hwnd);
        _hwnd = IntPtr.Zero;
        if (s_instance == this) s_instance = null;
    }

    // ---- internals ----

    private IntPtr LoadAppIcon(out bool owned)
    {
        var iconPath = Path.Combine(AppContext.BaseDirectory, "Assets", "AppIcon.ico");
        if (File.Exists(iconPath))
        {
            var icon = NativeMethods.LoadImage(
                IntPtr.Zero, iconPath, NativeMethods.IMAGE_ICON, 32, 32,
                NativeMethods.LR_LOADFROMFILE);
            if (icon != IntPtr.Zero)
            {
                owned = true;
                return icon;
            }
        }
        owned = false;
        return NativeMethods.LoadIcon(IntPtr.Zero, new IntPtr(NativeMethods.IDI_APPLICATION));
    }

    private NOTIFYICONDATA BuildData(uint flags) => new()
    {
        cbSize = (uint)Marshal.SizeOf<NOTIFYICONDATA>(),
        hWnd = _hwnd,
        uID = 1,
        uFlags = flags,
        uCallbackMessage = CallbackMessage,
        hIcon = _icon,
        szTip = _tooltip,
        szInfo = string.Empty,
        szInfoTitle = string.Empty,
    };

    private static IntPtr StaticWndProc(IntPtr hWnd, uint msg, IntPtr wParam, IntPtr lParam)
    {
        if (msg == CallbackMessage && s_instance is not null)
        {
            // With NOTIFYICON_VERSION_4 the event is in the low word of lParam.
            var evt = (uint)(lParam.ToInt64() & 0xFFFF);
            switch (evt)
            {
                case NativeMethods.WM_LBUTTONDBLCLK:
                    s_instance.RefreshRequested?.Invoke();
                    return IntPtr.Zero;
                case NativeMethods.WM_RBUTTONUP:
                case NativeMethods.WM_CONTEXTMENU:
                    s_instance.ShowContextMenu();
                    return IntPtr.Zero;
                case NativeMethods.NIN_BALLOONUSERCLICK:
                    s_instance.SettingsRequested?.Invoke();
                    return IntPtr.Zero;
            }
        }
        return NativeMethods.DefWindowProc(hWnd, msg, wParam, lParam);
    }

    private void ShowContextMenu()
    {
        var menu = NativeMethods.CreatePopupMenu();
        if (menu == IntPtr.Zero) return;
        try
        {
            NativeMethods.AppendMenu(menu, NativeMethods.MF_STRING, (UIntPtr)IdRefresh, "立即刷新");
            NativeMethods.AppendMenu(menu, NativeMethods.MF_STRING, (UIntPtr)IdSettings, "设置…");
            NativeMethods.AppendMenu(menu, NativeMethods.MF_SEPARATOR, UIntPtr.Zero, null);
            NativeMethods.AppendMenu(menu,
                NativeMethods.MF_STRING | ((IsPillShown?.Invoke() ?? true) ? NativeMethods.MF_CHECKED : 0),
                (UIntPtr)IdTogglePill, "显示任务栏药丸");
            NativeMethods.AppendMenu(menu,
                NativeMethods.MF_STRING | ((IsAutostartOn?.Invoke() ?? true) ? NativeMethods.MF_CHECKED : 0),
                (UIntPtr)IdToggleAutostart, "开机自启");
            NativeMethods.AppendMenu(menu, NativeMethods.MF_SEPARATOR, UIntPtr.Zero, null);
            NativeMethods.AppendMenu(menu, NativeMethods.MF_STRING, (UIntPtr)IdOpenPlatform, "打开 DeepSeek 平台");
            NativeMethods.AppendMenu(menu, NativeMethods.MF_STRING, (UIntPtr)IdExit, "退出");

            NativeMethods.GetCursorPos(out var pt);
            // Required so the menu dismisses when clicking elsewhere.
            NativeMethods.SetForegroundWindow(_hwnd);
            var cmd = NativeMethods.TrackPopupMenu(
                menu, NativeMethods.TPM_RETURNCMD | NativeMethods.TPM_RIGHTBUTTON,
                pt.X, pt.Y, 0, _hwnd, IntPtr.Zero);

            switch (cmd)
            {
                case IdRefresh: RefreshRequested?.Invoke(); break;
                case IdSettings: SettingsRequested?.Invoke(); break;
                case IdTogglePill: TogglePillRequested?.Invoke(); break;
                case IdToggleAutostart: ToggleAutostartRequested?.Invoke(); break;
                case IdOpenPlatform: OpenPlatformRequested?.Invoke(); break;
                case IdExit: ExitRequested?.Invoke(); break;
            }
        }
        finally
        {
            NativeMethods.DestroyMenu(menu);
        }
    }

    // ---- Shell_NotifyIcon interop ----

    private const uint NimAdd = 0x00000000;
    private const uint NimModify = 0x00000001;
    private const uint NimDelete = 0x00000002;
    private const uint NimSetVersion = 0x00000004;

    private const uint NifMessage = 0x00000001;
    private const uint NifIcon = 0x00000002;
    private const uint NifTip = 0x00000004;
    private const uint NifInfo = 0x00000010;
    private const uint NifShowTip = 0x00000080;
    private const uint NiifInfo = 0x00000001;

    [StructLayout(LayoutKind.Sequential, CharSet = CharSet.Unicode)]
    private struct NOTIFYICONDATA
    {
        public uint cbSize;
        public IntPtr hWnd;
        public uint uID;
        public uint uFlags;
        public uint uCallbackMessage;
        public IntPtr hIcon;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 128)]
        public string szTip;
        public uint dwState;
        public uint dwStateMask;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 256)]
        public string szInfo;
        public uint uVersion;
        [MarshalAs(UnmanagedType.ByValTStr, SizeConst = 64)]
        public string szInfoTitle;
        public uint dwInfoFlags;
        public Guid guidItem;
        public IntPtr hBalloonIcon;
    }

    [DllImport("shell32.dll", CharSet = CharSet.Unicode)]
    private static extern bool Shell_NotifyIcon(uint dwMessage, ref NOTIFYICONDATA lpData);
}
