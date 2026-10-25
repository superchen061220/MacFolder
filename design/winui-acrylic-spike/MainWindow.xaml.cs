using Microsoft.UI;
using Microsoft.UI.Windowing;
using Microsoft.UI.Xaml;
using Microsoft.UI.Xaml.Media;
using System;
using System.Linq;
using System.Runtime.InteropServices;
using Windows.Graphics;

namespace WinUiAcrylic;

public sealed partial class MainWindow : Window
{
    private static class Native
    {
        [StructLayout(LayoutKind.Sequential)]
        public struct AccentPolicy
        {
            public int AccentState;
            public int AccentFlags;
            public int GradientColor;
            public int AnimationId;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct WindowCompositionAttributeData
        {
            public int Attribute;
            public IntPtr Data;
            public int SizeOfData;
        }

        [DllImport("user32.dll")]
        public static extern int SetWindowCompositionAttribute(IntPtr hwnd,
            ref WindowCompositionAttributeData data);

        [DllImport("dwmapi.dll")]
        public static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int value, int size);
    }

    private const int WcaAccentPolicy = 19;
    private const int AccentEnableAcrylicBlurBehind = 4;

    private void ApplyAccentAcrylic()
    {
        var hwnd = WinRT.Interop.WindowNative.GetWindowHandle(this);
        var policy = new Native.AccentPolicy
        {
            AccentState = AccentEnableAcrylicBlurBehind,
            AccentFlags = 2,
            // AABBGGRR：alpha 很低 => 只借系统模糊，不加深色底
            GradientColor = unchecked((int)0x01000000),
            AnimationId = 0
        };
        var size = Marshal.SizeOf<Native.AccentPolicy>();
        var ptr = Marshal.AllocHGlobal(size);
        try
        {
            Marshal.StructureToPtr(policy, ptr, false);
            var data = new Native.WindowCompositionAttributeData
            {
                Attribute = WcaAccentPolicy,
                Data = ptr,
                SizeOfData = size
            };
            var hr = Native.SetWindowCompositionAttribute(hwnd, ref data);
            Status.Text = hr != 0
                ? "Accent Acrylic ON · 无边框实时模糊"
                : "Accent Acrylic 调用失败";
        }
        finally
        {
            Marshal.FreeHGlobal(ptr);
        }
    }

    public MainWindow()
    {
        InitializeComponent();
        Title = "WinUI 3 · Acrylic Spike";
        Root.RequestedTheme = ElementTheme.Dark;

        var args = Environment.GetCommandLineArgs();
        var accent = args.Contains("--accent", StringComparer.OrdinalIgnoreCase);
        var acrylic = !args.Contains("--no-acrylic", StringComparer.OrdinalIgnoreCase);
        if (accent)
        {
            // 无边框 + WCA Acrylic：不依赖 DWM 标题栏
            Root.Loaded += (_, _) => ApplyAccentAcrylic();
        }
        else if (acrylic)
        {
            try
            {
                SystemBackdrop = new DesktopAcrylicBackdrop();
                Status.Text = "Acrylic ON · 玻璃后面 = 桌面实时内容";
            }
            catch (Exception ex)
            {
                Root.Background = new SolidColorBrush(ColorHelper.FromArgb(255, 18, 28, 44));
                Status.Text = "Acrylic 不可用: " + ex.Message;
            }
        }
        else
        {
            Root.Background = new SolidColorBrush(ColorHelper.FromArgb(255, 18, 28, 44));
            Status.Text = "Acrylic OFF · 不透明对照";
        }

        ExtendsContentIntoTitleBar = true;
        var presenter = AppWindow.Presenter as OverlappedPresenter;
        if (presenter is not null)
        {
            presenter.SetBorderAndTitleBar(accent ? false : true, false);
            presenter.IsResizable = false;
            presenter.IsMaximizable = false;
        }
        AppWindow.Resize(new SizeInt32(560, 440));
        // 近无边框：保留 DWM 框架让 Acrylic 生效，但把边框/标题栏按钮染成透明。
        var hwndForBorder = WinRT.Interop.WindowNative.GetWindowHandle(this);
        int borderNone = unchecked((int)0xFFFFFFFE);   // DWMWA_COLOR_NONE
        Native.DwmSetWindowAttribute(hwndForBorder, 34 /* DWMWA_BORDER_COLOR */, ref borderNone, sizeof(int));
        AppWindow.TitleBar.ButtonBackgroundColor = Colors.Transparent;
        AppWindow.TitleBar.ButtonInactiveBackgroundColor = Colors.Transparent;

        var area = DisplayArea.GetFromWindowId(AppWindow.Id, DisplayAreaFallback.Primary);
        AppWindow.Move(new PointInt32(
            area.WorkArea.X + (area.WorkArea.Width - 560) / 2,
            area.WorkArea.Y + (area.WorkArea.Height - 440) / 2));
    }
}
