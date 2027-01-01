using DeepSeekBalance.Models;
using DeepSeekBalance.Services;
using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Input;
using Microsoft.UI.Xaml.Media;
using Windows.Graphics;

namespace DeepSeekBalance;

/// <summary>
/// The floating balance pill that sits over the taskbar's right side.
/// Borderless acrylic window, always on top, never steals focus,
/// hidden from Alt-Tab. Draggable; position persists via App settings.
/// </summary>
public sealed partial class PillWindow : Window
{
    // Logical (DIP) size; scaled by DPI when sizing the AppWindow.
    private const int PillWidthDip = 148;
    private const int PillHeightDip = 40;

    private static readonly SolidColorBrush NormalBrush = new(ColorHelper.FromArgb(255, 0x4D, 0x6B, 0xFE));
    private static readonly SolidColorBrush LowBrush = new(ColorHelper.FromArgb(255, 0xF5, 0x9E, 0x0B));
    private static readonly SolidColorBrush ErrorBrush = new(ColorHelper.FromArgb(255, 0x8A, 0x8A, 0x8A));

    private bool _dragging;
    private NativeMethods.POINT _dragStartCursor;
    private PointInt32 _dragStartWindow;
    private bool _movedWhileDragging;

    public PillWindow()
    {
        InitializeComponent();

        // Transparent window; the acrylic lives on the pill Border so its
        // rounded corners anti-alias instead of showing acrylic fringe.
        SystemBackdrop = new Services.TransparentBackdrop();
        ExtendsContentIntoTitleBar = true;

        var appWindow = WindowHelper.GetAppWindow(this);
        appWindow.IsShownInSwitchers = false;
        appWindow.TitleBar.ExtendsContentIntoTitleBar = true;

        if (appWindow.Presenter is OverlappedPresenter presenter)
        {
            presenter.IsAlwaysOnTop = true;
            presenter.IsResizable = false;
            presenter.IsMaximizable = false;
            presenter.IsMinimizable = false;
            presenter.SetBorderAndTitleBar(false, false);
        }

        // Tool window + no-activate: stays out of Alt-Tab, never takes focus.
        var hwnd = WindowHelper.GetHwnd(this);
        var exStyle = NativeMethods.GetWindowLongPtr(hwnd, NativeMethods.GWL_EXSTYLE).ToInt64();
        exStyle |= NativeMethods.WS_EX_TOOLWINDOW | NativeMethods.WS_EX_NOACTIVATE;
        NativeMethods.SetWindowLongPtr(hwnd, NativeMethods.GWL_EXSTYLE, new IntPtr(exStyle));
        NativeMethods.EnablePerPixelAlpha(hwnd);

        ResizeToPill();
    }

    /// <summary>Show without activating (AppWindow.Show takes an activate flag).</summary>
    public void ShowNoActivate()
    {
        ResizeToPill();
        WindowHelper.GetAppWindow(this).Show(false);
    }

    public void HidePill() => WindowHelper.GetAppWindow(this).Hide();

    public bool IsVisible => WindowHelper.GetAppWindow(this).IsVisible;

    public PointInt32 Position => WindowHelper.GetAppWindow(this).Position;

    public void MoveTo(int x, int y) =>
        WindowHelper.GetAppWindow(this).Move(new PointInt32(x, y));

    /// <summary>
    /// Default spot: inside the taskbar strip on the primary monitor,
    /// right-aligned but clear of the clock/tray area. Falls back to
    /// just above the work area when the taskbar is not at the bottom.
    /// </summary>
    public void MoveToDefaultPosition()
    {
        var scale = WindowHelper.GetScale(this);
        var widthPx = (int)Math.Round(PillWidthDip * scale);
        var heightPx = (int)Math.Round(PillHeightDip * scale);

        var monitor = NativeMethods.MonitorFromPoint(
            new NativeMethods.POINT { X = 0, Y = 0 },
            NativeMethods.MONITOR_DEFAULTTOPRIMARY);
        var info = new NativeMethods.MONITORINFO
        {
            cbSize = System.Runtime.InteropServices.Marshal.SizeOf<NativeMethods.MONITORINFO>(),
        };
        if (!NativeMethods.GetMonitorInfo(monitor, ref info)) return;

        // Reserve room on the right for tray icons + clock.
        var rightReservePx = (int)Math.Round(280 * scale);
        var x = info.rcMonitor.Right - rightReservePx - widthPx;

        int y;
        var taskbarHeight = info.rcMonitor.Bottom - info.rcWork.Bottom;
        if (taskbarHeight >= heightPx)
        {
            // Center vertically inside the taskbar strip.
            y = info.rcWork.Bottom + (taskbarHeight - heightPx) / 2;
        }
        else
        {
            y = info.rcWork.Bottom - heightPx - (int)Math.Round(8 * scale);
        }

        MoveTo(x, y);
    }

    public void UpdateBalance(BalanceResult result, decimal threshold)
    {
        BalanceText.Text = result.PillText;

        if (!result.Success || result.Primary is null)
        {
            StatusDot.Fill = ErrorBrush;
            BalanceText.Foreground = ErrorBrush;
        }
        else if (result.Primary.Total < threshold)
        {
            StatusDot.Fill = LowBrush;
            BalanceText.Foreground = LowBrush;
        }
        else
        {
            StatusDot.Fill = NormalBrush;
            BalanceText.ClearValue(Microsoft.UI.Xaml.Controls.TextBlock.ForegroundProperty);
        }
    }

    private void ResizeToPill()
    {
        var scale = WindowHelper.GetScale(this);
        WindowHelper.GetAppWindow(this).Resize(new SizeInt32(
            (int)Math.Round(PillWidthDip * scale),
            (int)Math.Round(PillHeightDip * scale)));
    }

    // ---- drag to move (cursor-delta based, works with NOACTIVATE) ----

    private void PillBorder_PointerPressed(object sender, PointerRoutedEventArgs e)
    {
        if (!e.GetCurrentPoint(PillBorder).Properties.IsLeftButtonPressed) return;
        _dragging = true;
        _movedWhileDragging = false;
        NativeMethods.GetCursorPos(out _dragStartCursor);
        _dragStartWindow = Position;
        PillBorder.CapturePointer(e.Pointer);
    }

    private void PillBorder_PointerMoved(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging) return;
        NativeMethods.GetCursorPos(out var cursor);
        var dx = cursor.X - _dragStartCursor.X;
        var dy = cursor.Y - _dragStartCursor.Y;
        if (Math.Abs(dx) > 2 || Math.Abs(dy) > 2) _movedWhileDragging = true;
        if (_movedWhileDragging)
            MoveTo(_dragStartWindow.X + dx, _dragStartWindow.Y + dy);
    }

    private void PillBorder_PointerReleased(object sender, PointerRoutedEventArgs e)
    {
        if (!_dragging) return;
        _dragging = false;
        PillBorder.ReleasePointerCapture(e.Pointer);
        if (_movedWhileDragging)
            App.Instance?.SavePillPosition(Position.X, Position.Y);
    }

    private void PillBorder_DoubleTapped(object sender, DoubleTappedRoutedEventArgs e) =>
        App.Instance?.RequestRefresh();

    // ---- context menu ----

    private void MenuRefresh_Click(object sender, RoutedEventArgs e) =>
        App.Instance?.RequestRefresh();

    private void MenuSettings_Click(object sender, RoutedEventArgs e) =>
        App.Instance?.ShowSettings();

    private void MenuOpenPlatform_Click(object sender, RoutedEventArgs e) =>
        App.Instance?.OpenPlatform();

    private void MenuExit_Click(object sender, RoutedEventArgs e) =>
        App.Instance?.ExitApp();
}
