using System.Windows;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using GridOverlay.Models;
using GridOverlay.Native;
using GridOverlay.Plugins;
using GridOverlay.PluginSdk;
using GridOverlay.Services;
using WinForms = System.Windows.Forms;

namespace GridOverlay.Windows;

/// <summary>
/// Auto-closing floating Caelestia-style bubble holding all per-window/per-tile settings:
/// hidden-mode visibility &amp; opacity, screen anchoring, exact size, grid spans, focus/rebind, and plugin actions.
/// Automatically fades out and closes when the mouse leaves its bounds.
/// </summary>
public partial class TileBubbleSettingsWindow : Window
{
    public sealed class Callbacks
    {
        public required Action OnChanged { get; init; }
        public required Action OnAnchorChanged { get; init; }
        public required Action OnSizeApplied { get; init; }
        public required Action OnSnapToGrid { get; init; }
        public required Action OnFocusWindow { get; init; }
        public required Action OnRebindWindow { get; init; }
        public required Action OnGridSpansChanged { get; init; }
        public required Func<TileSnapshot> GetSnapshot { get; init; }
    }

    private readonly BoardConfig _board;
    private readonly TileItem _tile;
    private readonly int _globalHiddenOpacity;
    private readonly Callbacks _callbacks;
    private readonly DispatcherTimer _hoverWatchTimer;
    private readonly DateTime _openedUtc = DateTime.UtcNow;

    private bool _suppressEvents;
    private bool _mouseHasEntered;
    private DateTime? _mouseLeftSinceUtc;
    private bool _isClosing;

    public TileBubbleSettingsWindow(
        BoardConfig board,
        TileItem tile,
        double currentWidth,
        double currentHeight,
        int globalHiddenOpacity,
        IReadOnlyList<RegisteredTileActionEntry> pluginActions,
        Callbacks callbacks,
        System.Windows.Point anchorScreenDip)
    {
        InitializeComponent();

        _board = board;
        _tile = tile;
        _globalHiddenOpacity = globalHiddenOpacity;
        _callbacks = callbacks;

        TileTitleText.Text = string.IsNullOrWhiteSpace(tile.Title) ? "Настройки окна" : tile.Title;

        _suppressEvents = true;
        ChkVisibleWhenHidden.IsChecked = tile.VisibleWhenHidden;
        OpacitySlider.Value = tile.HiddenOpacityOverride ?? globalHiddenOpacity;
        ChkAnchorToScreen.IsChecked = board.IsTileAnchored(tile);
        WidthBox.Text = Math.Round(currentWidth).ToString();
        HeightBox.Text = Math.Round(currentHeight).ToString();
        _suppressEvents = false;

        UpdateOpacityUi();

        // Contextual quick buttons
        if (tile.Kind == TileKind.Window)
        {
            if (tile.WindowHandle != IntPtr.Zero)
                BtnFocusWindow.Visibility = Visibility.Visible;
            else
                BtnRebindWindow.Visibility = Visibility.Visible;
        }
        if (tile.IsFreePositioned && !board.IsBoardMode)
            BtnSnapToGrid.Visibility = Visibility.Visible;

        if (BtnFocusWindow.Visibility != Visibility.Visible &&
            BtnRebindWindow.Visibility != Visibility.Visible &&
            BtnSnapToGrid.Visibility != Visibility.Visible)
        {
            QuickActionsWrap.Visibility = Visibility.Collapsed;
        }

        // Grid span controls if docked in grid
        if (!tile.IsFreePositioned)
        {
            GridSpanRow.Visibility = Visibility.Visible;
            BtnAutoSize.Visibility = Visibility.Visible;
            RefreshSpanButtons();
        }
        else
        {
            BtnAutoSize.Visibility = Visibility.Collapsed;
        }

        // Plugin custom tile actions
        foreach (var act in pluginActions)
        {
            bool matches = tile.Kind == TileKind.Window ? act.Definition.ForWindows : act.Definition.ForWidgets;
            if (!matches) continue;

            PluginActionsWrap.Visibility = Visibility.Visible;
            var btn = new System.Windows.Controls.Button
            {
                Content = $"{act.Definition.Icon} {act.Definition.Tooltip}",
                Padding = new Thickness(8, 4, 8, 4),
                FontSize = 11,
                Margin = new Thickness(0, 0, 6, 4),
                Style = (Style)FindResource("WidgetActionButtonStyle")
            };
            var captured = act;
            btn.Click += (_, _) =>
            {
                try { captured.Definition.OnClick(_callbacks.GetSnapshot()); } catch { }
            };
            PluginActionsWrap.Children.Add(btn);
        }

        _hoverWatchTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(95) };
        _hoverWatchTimer.Tick += HoverWatchTimer_Tick;

        SourceInitialized += (_, _) =>
        {
            var hwnd = new WindowInteropHelper(this).Handle;
            Win32.SetToolWindow(hwnd);
        };

        Loaded += (_, _) =>
        {
            PositionNearAnchor(anchorScreenDip);
            PlayOpenAnimation();
            _hoverWatchTimer.Start();
        };
    }

    private void PositionNearAnchor(System.Windows.Point anchorDip)
    {
        var source = PresentationSource.FromVisual(this);
        double dpiX = source?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
        double dpiY = source?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;

        var screen = WinForms.Screen.FromPoint(new System.Drawing.Point(
            (int)Math.Round(anchorDip.X * dpiX),
            (int)Math.Round(anchorDip.Y * dpiY))).Bounds;

        double monLeft = screen.Left / dpiX;
        double monTop = screen.Top / dpiY;
        double monRight = screen.Right / dpiX;
        double monBottom = screen.Bottom / dpiY;

        double targetLeft = anchorDip.X - ActualWidth + 24;
        double targetTop = anchorDip.Y + 4;

        if (targetLeft < monLeft + 8) targetLeft = monLeft + 8;
        if (targetLeft + ActualWidth > monRight - 8) targetLeft = monRight - ActualWidth - 8;
        if (targetTop + ActualHeight > monBottom - 8) targetTop = Math.Max(monTop + 8, anchorDip.Y - ActualHeight - 28);

        Left = Math.Round(targetLeft);
        Top = Math.Round(targetTop);
    }

    private void PlayOpenAnimation()
    {
        var dur = TimeSpan.FromMilliseconds(245);
        BubbleSlide.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(-10, 0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
        BubbleScale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(0.94, 1.0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
        BubbleScale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(0.94, 1.0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
        BubbleBorder.BeginAnimation(OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(200)) { EasingFunction = UiMotion.EaseOutQuart });
    }

    private void HoverWatchTimer_Tick(object? sender, EventArgs e)
    {
        if (_isClosing) return;

        // Never auto-close while dragging the slider or typing in Width/Height inputs
        if (Mouse.LeftButton == MouseButtonState.Pressed ||
            WidthBox.IsKeyboardFocusWithin ||
            HeightBox.IsKeyboardFocusWithin)
        {
            _mouseLeftSinceUtc = null;
            return;
        }

        if (!Win32.GetCursorPos(out var pt)) return;

        var source = PresentationSource.FromVisual(this);
        double dpiX = source?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
        double dpiY = source?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;

        double mx = pt.X / dpiX;
        double my = pt.Y / dpiY;

        // Generous 18px halo around the bubble (and above it where the ⚙ button sits)
        bool inside = mx >= Left - 14 && mx <= Left + ActualWidth + 14 &&
                      my >= Top - 34 && my <= Top + ActualHeight + 14;

        if (inside)
        {
            _mouseHasEntered = true;
            _mouseLeftSinceUtc = null;
            return;
        }

        // Wait a short grace window after opening before closing if mouse hasn't entered yet
        double graceMs = _mouseHasEntered ? 200 : 650;
        if (!_mouseHasEntered && (DateTime.UtcNow - _openedUtc).TotalMilliseconds < graceMs)
            return;

        _mouseLeftSinceUtc ??= DateTime.UtcNow;
        if ((DateTime.UtcNow - _mouseLeftSinceUtc.Value).TotalMilliseconds >= 180)
        {
            CloseSmoothly();
        }
    }

    public void CloseSmoothly()
    {
        if (_isClosing) return;
        _isClosing = true;
        _hoverWatchTimer.Stop();

        var dur = TimeSpan.FromMilliseconds(185);
        var fade = new DoubleAnimation(BubbleBorder.Opacity, 0, dur) { EasingFunction = UiMotion.EaseInOutSmooth };
        fade.Completed += (_, _) =>
        {
            try { Close(); } catch { }
        };
        BubbleSlide.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(BubbleSlide.Y, -8, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        BubbleScale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(BubbleScale.ScaleX, 0.95, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        BubbleScale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(BubbleScale.ScaleY, 0.95, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        BubbleBorder.BeginAnimation(OpacityProperty, fade);
    }

    private void UpdateOpacityUi()
    {
        bool vis = _tile.VisibleWhenHidden;
        OpacityRow.IsEnabled = vis;
        if (IsLoaded)
            UiMotion.AnimateOpacity(OpacityRow, vis ? 1.0 : 0.4, 200, UiMotion.EaseOutQuart);
        else
            OpacityRow.Opacity = vis ? 1.0 : 0.4;
        BtnResetOpacity.IsEnabled = vis && _tile.HiddenOpacityOverride.HasValue;
        OpacityValueText.Text = !vis
            ? "Скрыто"
            : _tile.HiddenOpacityOverride.HasValue
                ? $"{_tile.HiddenOpacityOverride.Value}%"
                : $"Общая ({_globalHiddenOpacity}%)";
    }

    private void RefreshSpanButtons()
    {
        BtnExpLeft.IsEnabled = GridLayoutHelper.CanExpandLeft(_board, _tile);
        BtnShrinkW.IsEnabled = GridLayoutHelper.CanShrinkWidth(_tile);
        BtnExpRight.IsEnabled = GridLayoutHelper.CanExpandRight(_board, _tile);
        BtnExpUp.IsEnabled = GridLayoutHelper.CanExpandUp(_board, _tile);
        BtnShrinkH.IsEnabled = GridLayoutHelper.CanShrinkHeight(_tile);
        BtnExpDown.IsEnabled = GridLayoutHelper.CanExpandDown(_board, _tile);
    }

    private void ChkVisibleWhenHidden_Changed(object sender, RoutedEventArgs e)
    {
        if (_suppressEvents || !IsLoaded) return;
        _tile.VisibleWhenHidden = ChkVisibleWhenHidden.IsChecked == true;
        UpdateOpacityUi();
        _callbacks.OnChanged();
    }

    private void OpacitySlider_ValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (_suppressEvents || !IsLoaded) return;
        _tile.HiddenOpacityOverride = (int)Math.Round(e.NewValue);
        UpdateOpacityUi();
        _callbacks.OnChanged();
    }

    private void BtnResetOpacity_Click(object sender, RoutedEventArgs e)
    {
        _suppressEvents = true;
        _tile.HiddenOpacityOverride = null;
        OpacitySlider.Value = _globalHiddenOpacity;
        _suppressEvents = false;
        UpdateOpacityUi();
        _callbacks.OnChanged();
    }

    private void ChkAnchorToScreen_Changed(object sender, RoutedEventArgs e)
    {
        if (_suppressEvents || !IsLoaded) return;
        _tile.AnchorOverride = ChkAnchorToScreen.IsChecked == true;
        _callbacks.OnAnchorChanged();
    }

    private void BtnApplySize_Click(object sender, RoutedEventArgs e)
    {
        if (double.TryParse(WidthBox.Text.Trim(), out double w) && w >= 80 && w <= 7680)
            _tile.CustomWidth = Math.Round(w);
        if (double.TryParse(HeightBox.Text.Trim(), out double h) && h >= 70 && h <= 4320)
            _tile.CustomHeight = Math.Round(h);
        _callbacks.OnSizeApplied();
    }

    private void BtnAutoSize_Click(object sender, RoutedEventArgs e)
    {
        if (_tile.IsFreePositioned) return;
        _tile.CustomWidth = null;
        _tile.CustomHeight = null;
        _callbacks.OnSizeApplied();
    }

    private void SizeBox_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Enter)
        {
            e.Handled = true;
            BtnApplySize_Click(sender, new RoutedEventArgs());
        }
    }

    private void BtnFocusWindow_Click(object sender, RoutedEventArgs e)
    {
        _callbacks.OnFocusWindow();
        CloseSmoothly();
    }

    private void BtnRebindWindow_Click(object sender, RoutedEventArgs e)
    {
        CloseSmoothly();
        _callbacks.OnRebindWindow();
    }

    private void BtnSnapToGrid_Click(object sender, RoutedEventArgs e)
    {
        CloseSmoothly();
        _callbacks.OnSnapToGrid();
    }

    private void BtnExpLeft_Click(object sender, RoutedEventArgs e) { if (GridLayoutHelper.TryExpandLeft(_board, _tile)) { RefreshSpanButtons(); _callbacks.OnGridSpansChanged(); } }
    private void BtnShrinkW_Click(object sender, RoutedEventArgs e) { if (GridLayoutHelper.TryShrinkWidth(_tile)) { RefreshSpanButtons(); _callbacks.OnGridSpansChanged(); } }
    private void BtnExpRight_Click(object sender, RoutedEventArgs e) { if (GridLayoutHelper.TryExpandRight(_board, _tile)) { RefreshSpanButtons(); _callbacks.OnGridSpansChanged(); } }
    private void BtnExpUp_Click(object sender, RoutedEventArgs e) { if (GridLayoutHelper.TryExpandUp(_board, _tile)) { RefreshSpanButtons(); _callbacks.OnGridSpansChanged(); } }
    private void BtnShrinkH_Click(object sender, RoutedEventArgs e) { if (GridLayoutHelper.TryShrinkHeight(_tile)) { RefreshSpanButtons(); _callbacks.OnGridSpansChanged(); } }
    private void BtnExpDown_Click(object sender, RoutedEventArgs e) { if (GridLayoutHelper.TryExpandDown(_board, _tile)) { RefreshSpanButtons(); _callbacks.OnGridSpansChanged(); } }

    private void Window_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
            CloseSmoothly();
    }
}
