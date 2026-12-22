using System.ComponentModel;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using Microsoft.Web.WebView2.Wpf;

namespace GridOverlay.YtMusicPlugin.Engine;

/// <summary>
/// Dedicated non-layered WPF window hosting WebView2.
/// Why a separate window?
/// 1) GridOverlay's OverlayWindow uses AllowsTransparency="True" (WS_EX_LAYERED),
///    where HwndHost controls like WebView2 cannot render at all.
/// 2) OverlayWindow rebuilds all tile VisualTrees on every RebuildGridUi() call.
///    Keeping WebView2 in a persistent host window ensures uninterrupted audio playback
///    across board switches, tile resizes, and style changes, while also letting the user
///    open the full YouTube Music UI on demand to sign in or browse.
/// </summary>
public sealed class YtMusicHostWindow : Window
{
    private const int GWL_EXSTYLE = -20;
    private const int WS_EX_TOOLWINDOW = 0x00000080;
    private const int DWMWA_USE_IMMERSIVE_DARK_MODE = 20;

    private bool _allowRealClose;
    private bool _isInteractiveVisible;

    public WebView2 WebView { get; }

    public event Action? InteractiveVisibilityChanged;
    public bool IsInteractiveVisible => _isInteractiveVisible;

    public YtMusicHostWindow()
    {
        Title = "YouTube Music — GridOverlay";
        Width = 1120;
        Height = 740;
        MinWidth = 760;
        MinHeight = 520;
        WindowStyle = WindowStyle.SingleBorderWindow;
        AllowsTransparency = false;
        Background = new SolidColorBrush(Color.FromRgb(14, 10, 24));
        ShowInTaskbar = false;
        ShowActivated = false;
        WindowStartupLocation = WindowStartupLocation.Manual;
        Left = -32000;
        Top = -32000;

        var root = new Grid
        {
            Background = new SolidColorBrush(Color.FromRgb(14, 10, 24))
        };
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(36) });
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });

        // Top helper bar (only visible when user opens full YT Music window)
        var topBar = new Border
        {
            Background = new SolidColorBrush(Color.FromRgb(25, 18, 44)),
            BorderBrush = new SolidColorBrush(Color.FromArgb(90, 167, 139, 250)),
            BorderThickness = new Thickness(0, 0, 0, 1),
            Padding = new Thickness(12, 0, 10, 0)
        };

        var dock = new DockPanel { LastChildFill = true };

        var btnHide = new Button
        {
            Content = "Свернуть в виджет (музыка продолжит играть)",
            Padding = new Thickness(12, 4, 12, 4),
            Margin = new Thickness(8, 5, 0, 5),
            Background = new SolidColorBrush(Color.FromRgb(124, 58, 237)),
            Foreground = Brushes.White,
            BorderThickness = new Thickness(0),
            FontSize = 11.5,
            FontWeight = FontWeights.SemiBold,
            Cursor = System.Windows.Input.Cursors.Hand
        };
        btnHide.Click += (_, _) => HideToBackground();
        DockPanel.SetDock(btnHide, Dock.Right);

        var hintText = new TextBlock
        {
            Text = "🎵 YouTube Music • Войдите в Google-аккаунт для доступа к вашим плейлистам. Закрытие окна (✕) просто свернёт его в фон.",
            Foreground = new SolidColorBrush(Color.FromRgb(206, 196, 232)),
            FontSize = 11.5,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };

        dock.Children.Add(btnHide);
        dock.Children.Add(hintText);
        topBar.Child = dock;

        Grid.SetRow(topBar, 0);
        root.Children.Add(topBar);

        WebView = new WebView2
        {
            DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 14, 10, 24)
        };
        Grid.SetRow(WebView, 1);
        root.Children.Add(WebView);

        Content = root;

        SourceInitialized += OnSourceInitialized;
    }

    private void OnSourceInitialized(object? sender, EventArgs e)
    {
        var hwnd = new WindowInteropHelper(this).Handle;
        if (hwnd == IntPtr.Zero) return;

        // Enable Windows 11 dark title bar
        int useDark = 1;
        try { _ = DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, ref useDark, Marshal.SizeOf<int>()); } catch { }

        // Keep hidden from Alt+Tab while in background audio mode
        SetToolWindowStyle(hwnd, enabled: !_isInteractiveVisible);
    }

    public void EnsureBackgroundCreated()
    {
        if (!IsVisible)
        {
            Left = -32000;
            Top = -32000;
            ShowInTaskbar = false;
            ShowActivated = false;
            Show();
        }
    }

    public void ShowInteractive()
    {
        _isInteractiveVisible = true;
        var work = SystemParameters.WorkArea;
        Width = Math.Min(1140, work.Width - 60);
        Height = Math.Min(760, work.Height - 60);
        Left = work.Left + (work.Width - Width) / 2;
        Top = work.Top + (work.Height - Height) / 2;
        ShowInTaskbar = true;
        Topmost = true;

        if (!IsVisible)
            Show();

        if (WindowState == WindowState.Minimized)
            WindowState = WindowState.Normal;

        var hwnd = new WindowInteropHelper(this).Handle;
        if (hwnd != IntPtr.Zero)
            SetToolWindowStyle(hwnd, enabled: false);

        Activate();
        Focus();
        InteractiveVisibilityChanged?.Invoke();
    }

    public void HideToBackground()
    {
        _isInteractiveVisible = false;
        Topmost = false;
        ShowInTaskbar = false;
        Left = -32000;
        Top = -32000;

        var hwnd = new WindowInteropHelper(this).Handle;
        if (hwnd != IntPtr.Zero)
            SetToolWindowStyle(hwnd, enabled: true);

        InteractiveVisibilityChanged?.Invoke();
    }

    public void ForceClose()
    {
        _allowRealClose = true;
        try { WebView.Dispose(); } catch { }
        try { Close(); } catch { }
    }

    protected override void OnClosing(CancelEventArgs e)
    {
        if (!_allowRealClose)
        {
            e.Cancel = true;
            HideToBackground();
            return;
        }
        base.OnClosing(e);
    }

    private static void SetToolWindowStyle(IntPtr hwnd, bool enabled)
    {
        try
        {
            int ex = GetWindowLong(hwnd, GWL_EXSTYLE);
            if (enabled) ex |= WS_EX_TOOLWINDOW;
            else ex &= ~WS_EX_TOOLWINDOW;
            SetWindowLong(hwnd, GWL_EXSTYLE, ex);
        }
        catch { }
    }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern int GetWindowLong(IntPtr hWnd, int nIndex);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern int SetWindowLong(IntPtr hWnd, int nIndex, int dwNewLong);

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);
}
