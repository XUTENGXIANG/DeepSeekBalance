using Microsoft.UI.Composition;
using Compositor = Windows.UI.Composition.Compositor;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using Windows.UI;

namespace DeepSeekBalance.Services;

/// <summary>
/// Fully transparent window backdrop. The pill window is rectangular, so a
/// DesktopAcrylicBackdrop paints acrylic into the corners outside the pill's
/// rounded Border, leaving a light fringe. With a transparent backdrop and
/// the acrylic brush on the Border itself, the rounded edge is anti-aliased
/// against whatever is behind the window.
/// </summary>
public sealed class TransparentBackdrop : SystemBackdrop
{
    protected override void OnTargetConnected(ICompositionSupportsSystemBackdrop connectedTarget, XamlRoot xamlRoot)
    {
        base.OnTargetConnected(connectedTarget, xamlRoot);
        var compositor = new Compositor();
        connectedTarget.SystemBackdrop = compositor.CreateColorBrush(Color.FromArgb(0, 0, 0, 0));
    }

    protected override void OnTargetDisconnected(ICompositionSupportsSystemBackdrop disconnectedTarget)
    {
        disconnectedTarget.SystemBackdrop = null;
        base.OnTargetDisconnected(disconnectedTarget);
    }
}
