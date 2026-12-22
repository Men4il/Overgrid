using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using GridOverlay.Native;
using WinForms = System.Windows.Forms;

namespace GridOverlay.Windows;

/// <summary>
/// Dedicated click-through TopMost notification overlay modeled after Caelestia Shell toasts.
/// Renders independently from OverlayWindow so notifications can appear even when the overlay is hidden!
/// </summary>
public partial class ToastOverlayWindow : Window
{
    private const int MaxVisibleToasts = 4;
    private IntPtr _hwnd = IntPtr.Zero;

    public ToastOverlayWindow()
    {
        InitializeComponent();
        SourceInitialized += (_, _) =>
        {
            _hwnd = new WindowInteropHelper(this).Handle;
            int exStyle = Win32.GetWindowLong(_hwnd, Win32.GWL_EXSTYLE);
            exStyle |= Win32.WS_EX_TOOLWINDOW | Win32.WS_EX_TRANSPARENT | Win32.WS_EX_NOACTIVATE | Win32.WS_EX_TOPMOST;
            Win32.SetWindowLong(_hwnd, Win32.GWL_EXSTYLE, exStyle);
        };
    }

    public void PositionOnMonitor(int monitorIndex)
    {
        var screens = WinForms.Screen.AllScreens;
        if (screens.Length == 0) return;
        int idx = Math.Clamp(monitorIndex, 0, screens.Length - 1);
        var bounds = screens[idx].Bounds;

        var source = PresentationSource.FromVisual(this);
        double dpiX = source?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
        double dpiY = source?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;

        Left = (bounds.Right / dpiX) - Width;
        Top = bounds.Top / dpiY;
    }

    public void ShowToast(string title, string message, string icon = "ℹ", int durationMs = 3600)
    {
        if (!IsVisible)
            Show();

        // Keep stack compact
        while (ToastStack.Children.Count >= MaxVisibleToasts)
            ToastStack.Children.RemoveAt(0);

        var transform = new TranslateTransform(48, 0);

        var card = new Border
        {
            CornerRadius = new CornerRadius(16),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(13, 11, 14, 11),
            Margin = new Thickness(0, 0, 0, 9),
            Opacity = 0,
            RenderTransform = transform
        };
        card.SetResourceReference(BackgroundProperty, "Overlay.Surface.Base");
        card.SetResourceReference(BorderBrushProperty, "Overlay.Border.Accent");
        card.SetResourceReference(EffectProperty, "Overlay.Shadow.Soft");

        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(36, GridUnitType.Pixel) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        // Left circular icon badge (matching Caelestia notification card)
        var iconCircle = new Border
        {
            Width = 30,
            Height = 30,
            CornerRadius = new CornerRadius(15),
            HorizontalAlignment = System.Windows.HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center
        };
        iconCircle.SetResourceReference(BackgroundProperty, "Overlay.Control.Hover");
        var iconText = new TextBlock
        {
            Text = icon,
            FontSize = 13.5,
            HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };
        iconText.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        iconCircle.Child = iconText;
        Grid.SetColumn(iconCircle, 0);
        grid.Children.Add(iconCircle);

        // Right content: Title + "• сейчас" + Message
        var textStack = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(4, 0, 0, 0) };

        var headerRow = new StackPanel { Orientation = System.Windows.Controls.Orientation.Horizontal };
        var titleBlock = new TextBlock
        {
            Text = title,
            FontSize = 12.5,
            FontWeight = FontWeights.SemiBold,
            TextTrimming = TextTrimming.CharacterEllipsis,
            MaxWidth = 215
        };
        titleBlock.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");

        var timeBlock = new TextBlock
        {
            Text = " • сейчас",
            FontSize = 11,
            VerticalAlignment = VerticalAlignment.Center
        };
        timeBlock.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Muted");

        headerRow.Children.Add(titleBlock);
        headerRow.Children.Add(timeBlock);
        textStack.Children.Add(headerRow);

        if (!string.IsNullOrWhiteSpace(message))
        {
            var bodyBlock = new TextBlock
            {
                Text = message,
                FontSize = 11.5,
                TextWrapping = TextWrapping.Wrap,
                TextTrimming = TextTrimming.CharacterEllipsis,
                MaxHeight = 36,
                Margin = new Thickness(0, 2, 0, 0)
            };
            bodyBlock.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
            textStack.Children.Add(bodyBlock);
        }

        Grid.SetColumn(textStack, 1);
        grid.Children.Add(textStack);
        card.Child = grid;

        ToastStack.Children.Add(card);

        // Smooth Caelestia slide-in + fade-in animation
        var easeOut = new CubicEase { EasingMode = EasingMode.EaseOut };
        transform.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(48, 0, TimeSpan.FromMilliseconds(240)) { EasingFunction = easeOut });
        card.BeginAnimation(OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(220)) { EasingFunction = easeOut });

        // Auto-dismiss with slide-out + fade-out
        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(durationMs) };
        timer.Tick += (_, _) =>
        {
            timer.Stop();
            DismissToast(card, transform);
        };
        timer.Start();
    }

    private void DismissToast(Border card, TranslateTransform transform)
    {
        var easeIn = new CubicEase { EasingMode = EasingMode.EaseIn };
        var fadeOut = new DoubleAnimation(card.Opacity, 0, TimeSpan.FromMilliseconds(180)) { EasingFunction = easeIn };
        var slideOut = new DoubleAnimation(0, 36, TimeSpan.FromMilliseconds(180)) { EasingFunction = easeIn };
        fadeOut.Completed += (_, _) =>
        {
            ToastStack.Children.Remove(card);
            if (ToastStack.Children.Count == 0 && IsVisible)
                Hide();
        };
        transform.BeginAnimation(TranslateTransform.XProperty, slideOut);
        card.BeginAnimation(OpacityProperty, fadeOut);
    }
}
