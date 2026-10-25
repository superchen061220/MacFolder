using Microsoft.UI;
using Microsoft.UI.Composition;
using Microsoft.UI.Composition.SystemBackdrops;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;

namespace WinUi3Preview;

// DesktopAcrylicBackdrop 的默认 tint 偏重（深色主题下像灰卡）。
// 用 DesktopAcrylicController 把 tint 压低，让桌面颜色透出来。
public sealed class TransparentAcrylicBackdrop : SystemBackdrop
{
    private DesktopAcrylicController? _controller;
    private SystemBackdropConfiguration? _config;

    protected override void OnTargetConnected(ICompositionSupportsSystemBackdrop target, XamlRoot xamlRoot)
    {
        base.OnTargetConnected(target, xamlRoot);

        _config = new SystemBackdropConfiguration
        {
            IsInputActive = true,
            Theme = SystemBackdropTheme.Dark,
        };
        _controller = new DesktopAcrylicController
        {
            TintColor = ColorHelper.FromArgb(255, 18, 24, 34),
            TintOpacity = 0.45f,
            LuminosityOpacity = 0.45f,
            FallbackColor = ColorHelper.FromArgb(255, 24, 30, 42),
        };
        _controller.AddSystemBackdropTarget(target);
        _controller.SetSystemBackdropConfiguration(_config);
    }

    protected override void OnTargetDisconnected(ICompositionSupportsSystemBackdrop target)
    {
        _controller?.Dispose();
        _controller = null;
        _config = null;
        base.OnTargetDisconnected(target);
    }
}
