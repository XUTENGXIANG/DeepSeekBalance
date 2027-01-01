using Microsoft.UI.Composition;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Windows.UI;
using Compositor = Windows.UI.Composition.Compositor;

namespace DeepSeekBalance.Services;

/// <summary>
/// Fully transparent window backdrop. The pill window is rectangular, so a
/// DesktopAcrylicBackdrop paints acrylic into the corners outside the pill's
/// rounded Border, leaving a light fringe. With a transparent backdrop (plus
/// DWM per-pixel alpha, see NativeMethods.EnablePerPixelAlpha) the rounded
/// edge anti-aliases against whatever is behind the window.
/// </summary>
public sealed class TransparentBackdrop : SystemBackdrop
{
    private Compositor? _compositor;

    protected override void OnTargetConnected(ICompositionSupportsSystemBackdrop connectedTarget, XamlRoot xamlRoot)
    {
        base.OnTargetConnected(connectedTarget, xamlRoot);

        // Windows.UI.Composition needs a system DispatcherQueue on this
        // thread; WinUI only creates its own (Microsoft.UI) queue.
        if (Windows.System.DispatcherQueue.GetForCurrentThread() is null)
            Windows.System.DispatcherQueueController.CreateOnCurrentThread();

        _compositor ??= new Compositor();
        connectedTarget.SystemBackdrop = _compositor.CreateColorBrush(Color.FromArgb(0, 0, 0, 0));
    }

    protected override void OnTargetDisconnected(ICompositionSupportsSystemBackdrop disconnectedTarget)
    {
        disconnectedTarget.SystemBackdrop = null;
        _compositor?.Dispose();
        _compositor = null;
        base.OnTargetDisconnected(disconnectedTarget);
    }

    // Always transparent; skip the base implementation, which can throw
    // E_INVALIDARG on theme changes for custom backdrops.
    protected override void OnDefaultSystemBackdropConfigurationChanged(
        ICompositionSupportsSystemBackdrop target, XamlRoot xamlRoot)
    {
    }
}
