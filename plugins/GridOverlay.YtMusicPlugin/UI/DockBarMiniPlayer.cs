using System.ComponentModel;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using GridOverlay.PluginSdk;
using GridOverlay.YtMusicPlugin.Engine;
using GridOverlay.YtMusicPlugin.Models;

namespace GridOverlay.YtMusicPlugin.UI;

/// <summary>
/// Theme-native now-playing control embedded in GridOverlay's Caelestia DockBar (UiSlot.DockBarEnd).
/// - Horizontal DockBar (Top/Bottom): 38px-tall capsule matching ActiveBoardPillBorder with cover art,
///   track/artist, and Prev / Play-Pause / Next vector buttons.
/// - Vertical Side Rail (Left/Right): Ultra-compact 34x34 square icon matching the exact size of
///   adjacent sidebar icons (LMB = Play/Pause, RMB = Open YT Music, Mouse Wheel = Prev/Next).
/// Automatically reacts live whenever the user changes DockBar edge orientation.
/// </summary>
public sealed class DockBarMiniPlayer : Border
{
    private readonly YtMusicEngine _engine;
    private readonly IWindowService? _windowService;

    private StackPanel? _observedParentPanel;
    private DependencyPropertyDescriptor? _orientationDescriptor;
    private bool _isVerticalMode;
    private bool _subscribed;

    // Live UI bindings (rebuilt cleanly when switching Horizontal <-> Vertical)
    private Image? _coverImage;
    private UIElement? _coverPlaceholder;
    private Ellipse? _liveDot;
    private TextBlock? _titleLabel;
    private TextBlock? _artistLabel;
    private Button? _playBtn;
    private ContentPresenter? _compactGlyphHost;
    private Border? _compactHoverScrim;
    private bool? _lastPlayState;

    public DockBarMiniPlayer(YtMusicEngine engine, IWindowService? windowService = null)
    {
        _engine = engine;
        _windowService = windowService;

        VerticalAlignment = VerticalAlignment.Center;
        HorizontalAlignment = HorizontalAlignment.Center;
        UseLayoutRounding = true;
        SnapsToDevicePixels = true;

        _isVerticalMode = IsWindowServiceVertical();
        BuildLayout(_isVerticalMode);

        Loaded += OnLoaded;
        Unloaded += OnUnloaded;
    }

    private void OnLoaded(object sender, RoutedEventArgs e)
    {
        AttachParentOrientationWatcher();

        bool shouldBeVertical = DetectVerticalOrientation();
        if (shouldBeVertical != _isVerticalMode)
        {
            _isVerticalMode = shouldBeVertical;
            BuildLayout(_isVerticalMode);
        }

        if (!_subscribed)
        {
            _engine.StateChanged += OnStateChanged;
            _engine.ArtworkChanged += OnArtworkChanged;
            _subscribed = true;
        }

        Apply(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
    }

    private void OnUnloaded(object sender, RoutedEventArgs e)
    {
        DetachParentOrientationWatcher();

        if (_subscribed)
        {
            _engine.StateChanged -= OnStateChanged;
            _engine.ArtworkChanged -= OnArtworkChanged;
            _subscribed = false;
        }
    }

    private void AttachParentOrientationWatcher()
    {
        DetachParentOrientationWatcher();

        if (Parent is StackPanel sp || VisualTreeHelper.GetParent(this) is StackPanel vsp && (sp = vsp) != null)
        {
            _observedParentPanel = sp;
            _orientationDescriptor = DependencyPropertyDescriptor.FromProperty(
                StackPanel.OrientationProperty,
                typeof(StackPanel));
            _orientationDescriptor?.AddValueChanged(_observedParentPanel, OnParentOrientationChanged);
        }
    }

    private void DetachParentOrientationWatcher()
    {
        if (_observedParentPanel != null && _orientationDescriptor != null)
        {
            _orientationDescriptor.RemoveValueChanged(_observedParentPanel, OnParentOrientationChanged);
        }
        _observedParentPanel = null;
        _orientationDescriptor = null;
    }

    private void OnParentOrientationChanged(object? sender, EventArgs e)
    {
        bool shouldBeVertical = DetectVerticalOrientation();
        if (shouldBeVertical == _isVerticalMode) return;

        _isVerticalMode = shouldBeVertical;
        BuildLayout(_isVerticalMode);
        Apply(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
    }

    private bool DetectVerticalOrientation()
    {
        if (_observedParentPanel != null)
            return _observedParentPanel.Orientation == Orientation.Vertical;
        if (Parent is StackPanel sp)
            return sp.Orientation == Orientation.Vertical;
        return IsWindowServiceVertical();
    }

    private bool IsWindowServiceVertical() =>
        _windowService?.DockBarEdge is DockEdge.Left or DockEdge.Right;

    /// <summary>
    /// Allows external preview/test harnesses to explicitly preview vertical or horizontal mode.
    /// </summary>
    public void SetVerticalMode(bool vertical)
    {
        if (_isVerticalMode == vertical && Child != null) return;
        _isVerticalMode = vertical;
        BuildLayout(_isVerticalMode);
        Apply(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
    }

    private void ResetBindings()
    {
        _coverImage = null;
        _coverPlaceholder = null;
        _liveDot = null;
        _titleLabel = null;
        _artistLabel = null;
        _playBtn = null;
        _compactGlyphHost = null;
        _compactHoverScrim = null;
        _lastPlayState = null;
    }

    private void BuildLayout(bool vertical)
    {
        ResetBindings();

        if (vertical)
            BuildVerticalCompactIcon();
        else
            BuildHorizontalCapsule();
    }

    // =========================================================================
    // HORIZONTAL MODE (Top / Bottom DockBar — 38px full mini-player capsule)
    // =========================================================================

    private void BuildHorizontalCapsule()
    {
        Width = double.NaN;
        Height = 38;
        CornerRadius = new CornerRadius(12);
        Padding = new Thickness(6, 0, 5, 0);
        Margin = new Thickness(10, 0, 0, 0);
        BorderThickness = new Thickness(1);
        Cursor = Cursors.Arrow;
        ToolTip = null;

        SetResourceReference(BackgroundProperty, "Overlay.Surface.Header");
        SetResourceReference(BorderBrushProperty, "Overlay.Border.Subtle");

        var stack = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        var infoZone = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center,
            Cursor = Cursors.Hand,
            Background = Brushes.Transparent,
            ToolTip = "Открыть окно YouTube Music (вход, браузер, расширения)"
        };
        infoZone.MouseLeftButtonUp += (_, _) => _engine.OpenInteractiveWindow();

        var thumbWrap = new Grid
        {
            Width = 26,
            Height = 26,
            Margin = new Thickness(0, 0, 8, 0),
            VerticalAlignment = VerticalAlignment.Center
        };

        var (coverBox, coverImg, coverPh) = UiParts.CreateCoverBox(26, 26, 7, _engine.CurrentArtwork, withShadow: false);
        _coverImage = coverImg;
        _coverPlaceholder = coverPh;
        thumbWrap.Children.Add(coverBox);

        _liveDot = CreateLiveDot(size: 7, margin: new Thickness(0, 0, -1, -1));
        thumbWrap.Children.Add(_liveDot);

        var textStack = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Center,
            MaxWidth = 144,
            Margin = new Thickness(0, 0, 2, 0)
        };

        _titleLabel = new TextBlock
        {
            Text = "YT Music",
            FontSize = 11.5,
            FontWeight = FontWeights.SemiBold,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        _titleLabel.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        _titleLabel.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        _artistLabel = new TextBlock
        {
            Text = string.Empty,
            FontSize = 9.5,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Visibility = Visibility.Collapsed
        };
        _artistLabel.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
        _artistLabel.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        textStack.Children.Add(_titleLabel);
        textStack.Children.Add(_artistLabel);

        infoZone.Children.Add(thumbWrap);
        infoZone.Children.Add(textStack);

        var divider = new Border
        {
            Width = 1,
            Height = 18,
            Margin = new Thickness(8, 0, 5, 0),
            VerticalAlignment = VerticalAlignment.Center
        };
        divider.SetResourceReference(BackgroundProperty, "Overlay.Border.Subtle");

        var prevBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Prev, 13, 1.9),
            26,
            "Предыдущий трек",
            () => _ = _engine.PrevAsync(),
            cornerRadius: 8);

        _playBtn = UiParts.MakePrimaryPlayButton(
            26,
            12,
            _engine.State.IsPlaying,
            () => _ = _engine.PlayPauseAsync());
        _playBtn.Margin = new Thickness(3, 0, 3, 0);

        var nextBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Next, 13, 1.9),
            26,
            "Следующий трек",
            () => _ = _engine.NextAsync(),
            cornerRadius: 8);

        stack.Children.Add(infoZone);
        stack.Children.Add(divider);
        stack.Children.Add(prevBtn);
        stack.Children.Add(_playBtn);
        stack.Children.Add(nextBtn);

        Child = stack;
    }

    // =========================================================================
    // VERTICAL SIDE RAIL MODE (Left / Right DockBar — exact 34x34 icon size!)
    // Matches the exact dimensions of adjacent sidebar buttons so zero extra
    // width or vertical space is consumed on the side panel.
    // =========================================================================

    private void BuildVerticalCompactIcon()
    {
        Width = 34;
        Height = 34;
        CornerRadius = new CornerRadius(10);
        Padding = new Thickness(0);
        Margin = new Thickness(0, 6, 0, 0);
        BorderThickness = new Thickness(1);
        Cursor = Cursors.Hand;

        SetResourceReference(BackgroundProperty, "Overlay.Control.Idle");
        SetResourceReference(BorderBrushProperty, "Overlay.Border.Subtle");

        var pressScale = new ScaleTransform(1.0, 1.0);
        var root = new Grid
        {
            Width = 32,
            Height = 32,
            RenderTransformOrigin = new Point(0.5, 0.5),
            RenderTransform = pressScale
        };

        // Clipped album artwork (fills the 32x32 icon cleanly when a track is playing)
        var (coverBox, coverImg, coverPh) = UiParts.CreateCoverBox(32, 32, 9, _engine.CurrentArtwork, withShadow: false);
        coverBox.BorderThickness = new Thickness(0);
        coverBox.Background = Brushes.Transparent;
        _coverImage = coverImg;
        _coverPlaceholder = coverPh;
        root.Children.Add(coverBox);

        // Hover / tactile overlay with crisp Play/Pause icon
        _compactHoverScrim = new Border
        {
            CornerRadius = new CornerRadius(9),
            Background = UiParts.BrushFromHex("#A8141414"),
            Opacity = 0,
            IsHitTestVisible = false
        };

        _compactGlyphHost = new ContentPresenter
        {
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            IsHitTestVisible = false
        };
        _compactHoverScrim.Child = _compactGlyphHost;
        root.Children.Add(_compactHoverScrim);

        // Live playing indicator dot on bottom-right corner
        _liveDot = CreateLiveDot(size: 7, margin: new Thickness(0, 0, 2, 2));
        root.Children.Add(_liveDot);

        // Smooth hover & tactile press micro-animations matching GridOverlay's WidgetActionButtonStyle
        root.MouseEnter += (_, _) =>
        {
            _compactHoverScrim?.BeginAnimation(UIElement.OpacityProperty,
                new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(150)) { EasingFunction = UiParts.EaseOutCubic });
            SetResourceReference(BorderBrushProperty, "Overlay.Border.Accent");
        };
        root.MouseLeave += (_, _) =>
        {
            _compactHoverScrim?.BeginAnimation(UIElement.OpacityProperty,
                new DoubleAnimation(0.0, TimeSpan.FromMilliseconds(200)) { EasingFunction = UiParts.EaseOutCubic });
            SetResourceReference(BorderBrushProperty, "Overlay.Border.Subtle");
        };
        root.MouseLeftButtonDown += (_, _) =>
        {
            pressScale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(0.92, TimeSpan.FromMilliseconds(80)) { EasingFunction = UiParts.EaseOutCubic });
            pressScale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(0.92, TimeSpan.FromMilliseconds(80)) { EasingFunction = UiParts.EaseOutCubic });
        };
        root.MouseLeftButtonUp += (_, e) =>
        {
            pressScale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(180)) { EasingFunction = UiParts.EaseOutQuart });
            pressScale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(180)) { EasingFunction = UiParts.EaseOutQuart });
            e.Handled = true;
            if (_engine.State.HasActiveTrack)
                _ = _engine.PlayPauseAsync();
            else
                _engine.OpenInteractiveWindow();
        };
        root.MouseRightButtonUp += (_, e) =>
        {
            e.Handled = true;
            _engine.OpenInteractiveWindow();
        };
        root.PreviewMouseWheel += (_, e) =>
        {
            e.Handled = true;
            if (e.Delta > 0) _ = _engine.PrevAsync();
            else _ = _engine.NextAsync();
        };

        Child = root;
    }

    private static Ellipse CreateLiveDot(double size, Thickness margin)
    {
        var dot = new Ellipse
        {
            Width = size,
            Height = size,
            StrokeThickness = 1.5,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = margin,
            Visibility = Visibility.Collapsed,
            IsHitTestVisible = false
        };
        dot.SetResourceReference(Shape.FillProperty, "Overlay.Success.Brush");
        dot.SetResourceReference(Shape.StrokeProperty, "Overlay.Surface.Header");
        return dot;
    }

    private void OnStateChanged(YtPlayerState state) => Apply(state);
    private void OnArtworkChanged(BitmapImage? bmp) => ApplyArtwork(bmp);

    private void ApplyArtwork(BitmapImage? bmp)
    {
        if (_coverImage != null)
        {
            _coverImage.Source = bmp;
            _coverImage.Visibility = bmp != null ? Visibility.Visible : Visibility.Collapsed;
        }
        if (_coverPlaceholder is FrameworkElement ph)
        {
            ph.Visibility = bmp == null ? Visibility.Visible : Visibility.Collapsed;
        }
    }

    private void Apply(YtPlayerState state)
    {
        if (_lastPlayState != state.IsPlaying)
        {
            _lastPlayState = state.IsPlaying;
            if (_playBtn != null)
                _playBtn.Content = UiParts.CreatePlayPauseGlyph(state.IsPlaying, 12);
            if (_compactGlyphHost != null)
                _compactGlyphHost.Content = YtIcons.FilledResource(
                    state.IsPlaying ? YtIcons.PauseFilled : YtIcons.PlayFilled,
                    14,
                    "Overlay.Accent.Glow");
        }

        if (_liveDot != null)
            _liveDot.Visibility = state.IsPlaying ? Visibility.Visible : Visibility.Collapsed;

        if (_isVerticalMode)
        {
            string header = state.HasActiveTrack
                ? (string.IsNullOrWhiteSpace(state.Artist) ? state.Title : $"{state.Title} — {state.Artist}")
                : "YouTube Music";
            string statusLine = state.HasActiveTrack
                ? (state.IsPlaying ? "Воспроизведение" : "На паузе")
                : "Нет активного трека";
            ToolTip = $"{header}\n{statusLine}\n\nЛКМ — Пауза / Плей · ПКМ — Открыть окно · Колёсико — Трек";
            return;
        }

        if (_titleLabel != null && _artistLabel != null)
        {
            if (state.HasActiveTrack)
            {
                _titleLabel.Text = state.Title;
                if (!string.IsNullOrWhiteSpace(state.Artist))
                {
                    _artistLabel.Text = state.Artist;
                    _artistLabel.Visibility = Visibility.Visible;
                }
                else
                {
                    _artistLabel.Visibility = Visibility.Collapsed;
                }
            }
            else
            {
                _titleLabel.Text = "YT Music";
                _artistLabel.Visibility = Visibility.Collapsed;
            }
        }
    }
}
