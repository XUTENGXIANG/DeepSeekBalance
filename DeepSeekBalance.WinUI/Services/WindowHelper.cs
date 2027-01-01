using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using WinRT.Interop;

namespace DeepSeekBalance.Services;

/// <summary>Small helpers bridging WinUI Window and Win32 AppWindow/HWND.</summary>
public static class WindowHelper
{
    public static IntPtr GetHwnd(Window window) => WindowNative.GetWindowHandle(window);

    public static AppWindow GetAppWindow(Window window)
    {
        var hwnd = GetHwnd(window);
        var windowId = Win32Interop.GetWindowIdFromWindow(hwnd);
        return AppWindow.GetFromWindowId(windowId);
    }

    /// <summary>DPI scale factor (1.0 at 96 DPI) for a window.</summary>
    public static double GetScale(Window window)
    {
        var dpi = NativeMethods.GetDpiForWindow(GetHwnd(window));
        return dpi == 0 ? 1.0 : dpi / 96.0;
    }

    /// <summary>Ask DWM for rounded window corners (Win11).</summary>
    public static void RoundCorners(Window window)
    {
        var preference = NativeMethods.DWMWCP_ROUND;
        NativeMethods.DwmSetWindowAttribute(
            GetHwnd(window),
            NativeMethods.DWMWA_WINDOW_CORNER_PREFERENCE,
            ref preference,
            sizeof(int));
    }
}
