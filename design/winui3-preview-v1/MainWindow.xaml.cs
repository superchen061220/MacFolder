using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using System;
using System.Linq;
using System.Runtime.InteropServices;
using Windows.Graphics;

namespace WinUi3Preview;

public sealed partial class MainWindow : Window
{
    private static class Native
    {
        [DllImport("user32.dll")]
        public static extern uint GetDpiForWindow(IntPtr hwnd);

        [DllImport("gdi32.dll")]
        public static extern IntPtr CreateRoundRectRgn(int l, int t, int r, int b, int w, int h);

        [DllImport("user32.dll")]
        public static extern int SetWindowRgn(IntPtr hwnd, IntPtr rgn, bool redraw);

        [DllImport("dwmapi.dll")]
        public static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);
    }

    private const int DwmwaBorderColor = 34;
    private const int DwmwaColorNone = unchecked((int)0xFFFFFFFE);

    public MainWindow()
    {
        InitializeComponent();
        Title = "MacFolder · WinUI 3 Preview";
        Root.RequestedTheme = ElementTheme.Dark;

        var args = Environment.GetCommandLineArgs();
        var acrylic = !args.Contains("--no-acrylic", StringComparer.OrdinalIgnoreCase);
        if (acrylic)
        {
            SystemBackdrop = new TransparentAcrylicBackdrop();
        }
        else
        {
            Root.Background = new SolidColorBrush(ColorHelper.FromArgb(255, 18, 28, 44));
        }

        ExtendsContentIntoTitleBar = true;
        var presenter = AppWindow.Presenter as OverlappedPresenter;
        if (presenter is not null)
        {
            // 完全无边框会让 Acrylic 退回纯色；保留 DWM 框架、去掉标题栏，再隐藏边框。
            presenter.SetBorderAndTitleBar(true, false);
            presenter.IsResizable = false;
            presenter.IsMaximizable = false;
        }

        var hwnd = WinRT.Interop.WindowNative.GetWindowHandle(this);
        var dpi = Native.GetDpiForWindow(hwnd);
        var scale = dpi / 96.0;
        var w = (int)Math.Round(324 * scale);
        var h = (int)Math.Round(440 * scale);
        AppWindow.Resize(new SizeInt32(w, h));

        int borderNone = DwmwaColorNone;
        Native.DwmSetWindowAttribute(hwnd, DwmwaBorderColor, ref borderNone, sizeof(int));
        AppWindow.TitleBar.ButtonBackgroundColor = Colors.Transparent;
        AppWindow.TitleBar.ButtonInactiveBackgroundColor = Colors.Transparent;

        if (!args.Contains("--no-round", StringComparer.OrdinalIgnoreCase))
        {
            var radius = (int)Math.Round(60 * scale);
            var rgn = Native.CreateRoundRectRgn(0, 0, w + 1, h + 1, radius, radius);
            Native.SetWindowRgn(hwnd, rgn, true);
        }

        var area = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Primary);
        AppWindow.Move(new PointInt32(
            area.WorkArea.X + (area.WorkArea.Width - w) / 2,
            area.WorkArea.Y + (area.WorkArea.Height - h) / 2));
    }
}
