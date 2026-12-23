using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Documents;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using GridOverlay.YtMusicPlugin.Engine;
using GridOverlay.YtMusicPlugin.Models;

namespace GridOverlay.YtMusicPlugin.UI;

/// <summary>
/// Theme-native YouTube Music widget for Overgrid (Milanote Charcoal + Caelestia Shell).
/// Supports two cohesive layout modes — Studio (680x365) and Mini (460x132 / 460x390 with drawer) —
/// with automatic tile cell resizing on mode switch, instant semantic Like/Dislike visual feedback,
/// top-right safe-zone clearance for the host's floating capsule, and full DynamicResource theming.
/// </summary>
public sealed class YtMusicWidgetView : Border
{
    public const double StudioWidth = 680;
    public const double StudioHeight = 365;
    public const double CompactWidth = 460;
    public const double CompactHeight = 132;
    public const double CompactExpandedHeight = 390;

    private const double HostCapsuleSafeRight = 88; // Reserves space for GridOverlay's top-right ⚙/✕ capsule

    private readonly YtMusicEngine _engine;
    private readonly IDictionary<string, string> _tileState;
    private readonly Action _saveState;

    private YtPlayerDesignStyle _preferredStyle;
    private YtPlayerDesignStyle _renderedStyle;
    private string _activeTab; // "playlists" | "queue" | "search"
    private bool _drawerExpanded;
    private bool _showAddPlaylistForm;
    private bool _showRemainingTime;

    // Live UI references updated on state ticks (avoid rebuilding visual tree)
    private TextBlock? _titleText;
    private TextBlock? _artistText;
    private TextBlock? _statusText;
    private Ellipse? _statusDot;
    private Button? _signInPillBtn;
    private TextBlock? _elapsedText;
    private TextBlock? _durationText;
    private TextBlock? _volumePercentText;

    private Button? _playPauseBtn;
    private double _playPauseIconSize = 20;
    private bool? _lastPlayState;

    private Button? _likeBtn;
    private Button? _dislikeBtn;
    private double _reactionIconSize = 14.5;
    private string? _lastLikeStatus;
    private DateTime _likeLockUntilUtc = DateTime.MinValue;

    // Transient reaction toast overlay inside widget
    private Border? _reactionToast;
    private TextBlock? _reactionToastText;
    private ContentPresenter? _reactionToastIcon;
    private DispatcherTimer? _reactionToastTimer;

    private Button? _shuffleBtn;
    private Ellipse? _shuffleDot;
    private Button? _repeatBtn;
    private Ellipse? _repeatDot;
    private string? _lastRepeatMode;

    private Button? _muteBtn;
    private int _lastVolumeIconBucket = -1;
    private UiParts.SmoothSlider? _seekSlider;
    private UiParts.SmoothSlider? _volumeSlider;

    private Image? _coverImage;
    private Image? _backdropArtImage;
    private UIElement? _coverPlaceholder;
    private UiParts.EqualizerControl? _equalizer;
    private Border? _eqBadge;

    // Library drawer references
    private StackPanel? _listHost;
    private Button? _tabPlaylistsBtn;
    private Button? _tabQueueBtn;
    private Button? _tabSearchBtn;
    private FrameworkElement? _searchBarHost;
    private FrameworkElement? _addPlaylistHost;
    private TextBox? _addUrlBox;
    private TextBox? _addNameBox;
    private TextBlock? _addFeedbackText;
    private TextBox? _searchBox;
    private string _lastListSignature = string.Empty;

    private bool _isUserSeeking;
    private DateTime _seekLockUntilUtc = DateTime.MinValue;
    private DateTime _volumeLockUntilUtc = DateTime.MinValue;
    private DateTime _lastVolumePushUtc = DateTime.MinValue;
    private DateTime _suppressResponsiveUntilUtc = DateTime.MinValue;
    private int _lastSentVolume = -1;
    private bool _isSubscribed;

    public YtMusicWidgetView(
        YtMusicEngine engine,
        IDictionary<string, string> tileState,
        Action saveState,
        YtPlayerDesignStyle defaultStyle)
    {
        _engine = engine;
        _tileState = tileState;
        _saveState = saveState;

        _preferredStyle = UiParts.ParseStyle(
            tileState.TryGetValue("style", out var s) ? s : null,
            defaultStyle);
        _renderedStyle = _preferredStyle;

        _activeTab = tileState.TryGetValue("tab", out var t) && !string.IsNullOrWhiteSpace(t)
            ? t
            : "playlists";

        if (tileState.TryGetValue("drawer", out var d))
            _drawerExpanded = string.Equals(d, "true", StringComparison.OrdinalIgnoreCase);
        else
            _drawerExpanded = false;

        _showRemainingTime = tileState.TryGetValue("remainingTime", out var rem) &&
                             string.Equals(rem, "true", StringComparison.OrdinalIgnoreCase);

        Background = Brushes.Transparent;
        ClipToBounds = true;
        UseLayoutRounding = true;
        SnapsToDevicePixels = true;

        Loaded += OnLoaded;
        Unloaded += OnUnloaded;
        SizeChanged += OnViewSizeChanged;

        BuildCurrentLayout(animate: false);
    }

    private void OnLoaded(object sender, RoutedEventArgs e)
    {
        _engine.EnsureStarted();
        if (!_isSubscribed)
        {
            _engine.StateChanged += OnEngineStateChanged;
            _engine.ArtworkChanged += OnEngineArtworkChanged;
            _isSubscribed = true;
        }

        // Restore persisted auto-resized cell dimensions if user previously switched layout mode
        if (_tileState.TryGetValue("autoW", out var rawW) &&
            _tileState.TryGetValue("autoH", out var rawH) &&
            double.TryParse(rawW, NumberStyles.Float, CultureInfo.InvariantCulture, out double w) &&
            double.TryParse(rawH, NumberStyles.Float, CultureInfo.InvariantCulture, out double h) &&
            w >= 260 && h >= 110)
        {
            Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => ApplyHostTileSize(w, h, animate: false));
        }

        EvaluateResponsiveLayout();
        ApplyState(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
    }

    private void OnUnloaded(object sender, RoutedEventArgs e)
    {
        if (_isSubscribed)
        {
            _engine.StateChanged -= OnEngineStateChanged;
            _engine.ArtworkChanged -= OnEngineArtworkChanged;
            _isSubscribed = false;
        }
        _equalizer?.SetPlaying(false);
        _reactionToastTimer?.Stop();
    }

    private void OnViewSizeChanged(object sender, SizeChangedEventArgs e)
    {
        EvaluateResponsiveLayout();
    }

    /// <summary>
    /// Automatically protects layout integrity when the user manually resizes a tile very small
    /// (gracefully degrades to Compact so controls never clip or overlap).
    /// </summary>
    private void EvaluateResponsiveLayout()
    {
        if (DateTime.UtcNow < _suppressResponsiveUntilUtc) return;
        if (ActualWidth < 40 || ActualHeight < 40) return;

        YtPlayerDesignStyle effective = _preferredStyle;

        if (ActualHeight < 210 || (_preferredStyle == YtPlayerDesignStyle.Studio && ActualWidth < 500))
        {
            effective = YtPlayerDesignStyle.Compact;
        }

        if (effective != _renderedStyle)
        {
            _renderedStyle = effective;
            BuildCurrentLayout(animate: false);
            ApplyState(_engine.State);
            ApplyArtwork(_engine.CurrentArtwork);
        }
    }

    private void SwitchStyle(YtPlayerDesignStyle next)
    {
        _preferredStyle = next;
        _renderedStyle = next;
        _tileState["style"] = next.ToString();

        if (next == YtPlayerDesignStyle.Compact)
            _drawerExpanded = false;

        _tileState["drawer"] = _drawerExpanded ? "true" : "false";

        var (targetW, targetH) = GetTargetDimensions(next, _drawerExpanded);
        _tileState["autoW"] = Math.Round(targetW).ToString(CultureInfo.InvariantCulture);
        _tileState["autoH"] = Math.Round(targetH).ToString(CultureInfo.InvariantCulture);
        _saveState();

        _suppressResponsiveUntilUtc = DateTime.UtcNow.AddMilliseconds(380);
        ApplyHostTileSize(targetW, targetH, animate: true);

        BuildCurrentLayout(animate: true);
        ApplyState(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
    }

    private void ToggleDrawer()
    {
        _drawerExpanded = !_drawerExpanded;
        _tileState["drawer"] = _drawerExpanded ? "true" : "false";

        if (_preferredStyle == YtPlayerDesignStyle.Compact)
        {
            var (targetW, targetH) = GetTargetDimensions(YtPlayerDesignStyle.Compact, _drawerExpanded);
            _tileState["autoW"] = Math.Round(targetW).ToString(CultureInfo.InvariantCulture);
            _tileState["autoH"] = Math.Round(targetH).ToString(CultureInfo.InvariantCulture);
            _suppressResponsiveUntilUtc = DateTime.UtcNow.AddMilliseconds(350);
            ApplyHostTileSize(targetW, targetH, animate: true);
        }

        _saveState();

        BuildCurrentLayout(animate: false);
        ApplyState(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
    }

    private static (double Width, double Height) GetTargetDimensions(YtPlayerDesignStyle style, bool drawerExpanded) =>
        style == YtPlayerDesignStyle.Studio
            ? (StudioWidth, StudioHeight)
            : (CompactWidth, drawerExpanded ? CompactExpandedHeight : CompactHeight);

    /// <summary>
    /// Smoothly resizes the parent GridOverlay tile card to fit the chosen layout mode,
    /// clamping its position inside the parent canvas so expanding never pushes it off-screen,
    /// then clears the animation hold so manual edge-drag resizing keeps working normally.
    /// </summary>
    private void ApplyHostTileSize(double targetWidth, double targetHeight, bool animate)
    {
        var card = FindHostTileCard();
        if (card == null) return;

        // Clamp within parent canvas if free-positioned so expanding near screen edges stays fully visible
        if (card.Parent is Canvas canvas && canvas.ActualWidth > 100 && canvas.ActualHeight > 100)
        {
            double maxW = Math.Max(260, canvas.ActualWidth - 16);
            double maxH = Math.Max(110, canvas.ActualHeight - 16);
            targetWidth = Math.Min(targetWidth, maxW);
            targetHeight = Math.Min(targetHeight, maxH);

            double curLeft = Canvas.GetLeft(card);
            double curTop = Canvas.GetTop(card);
            if (!double.IsNaN(curLeft) && curLeft + targetWidth > canvas.ActualWidth - 8)
                Canvas.SetLeft(card, Math.Max(8, canvas.ActualWidth - targetWidth - 8));
            if (!double.IsNaN(curTop) && curTop + targetHeight > canvas.ActualHeight - 8)
                Canvas.SetTop(card, Math.Max(8, canvas.ActualHeight - targetHeight - 8));
        }

        card.HorizontalAlignment = HorizontalAlignment.Left;
        card.VerticalAlignment = VerticalAlignment.Top;

        double startW = !double.IsNaN(card.Width) && card.Width > 0 ? card.Width : (card.ActualWidth > 0 ? card.ActualWidth : targetWidth);
        double startH = !double.IsNaN(card.Height) && card.Height > 0 ? card.Height : (card.ActualHeight > 0 ? card.ActualHeight : targetHeight);

        if (!animate || (Math.Abs(startW - targetWidth) < 2 && Math.Abs(startH - targetHeight) < 2))
        {
            card.BeginAnimation(WidthProperty, null);
            card.BeginAnimation(HeightProperty, null);
            card.Width = targetWidth;
            card.Height = targetHeight;
            return;
        }

        var dur = TimeSpan.FromMilliseconds(210);
        var animW = new DoubleAnimation(startW, targetWidth, dur) { EasingFunction = UiParts.EaseOutQuart };
        var animH = new DoubleAnimation(startH, targetHeight, dur) { EasingFunction = UiParts.EaseOutQuart };

        animW.Completed += (_, _) =>
        {
            card.BeginAnimation(WidthProperty, null);
            card.Width = targetWidth;
        };
        animH.Completed += (_, _) =>
        {
            card.BeginAnimation(HeightProperty, null);
            card.Height = targetHeight;
        };

        card.BeginAnimation(WidthProperty, animW);
        card.BeginAnimation(HeightProperty, animH);
    }

    private Border? FindHostTileCard()
    {
        // Visual tree in OverlayWindow: Border(card) -> Grid(outerGrid) -> YtMusicWidgetView
        DependencyObject? cur = VisualTreeHelper.GetParent(this);
        while (cur != null)
        {
            if (cur is Border b && b.Parent is Panel)
                return b;
            cur = VisualTreeHelper.GetParent(cur);
        }
        return null;
    }

    private void SwitchTab(string tab)
    {
        if (string.Equals(_activeTab, tab, StringComparison.OrdinalIgnoreCase)) return;
        _activeTab = tab;
        _tileState["tab"] = tab;
        _saveState();

        _lastListSignature = string.Empty;
        UpdateTabButtonStyles();

        if (_searchBarHost != null)
            _searchBarHost.Visibility = tab == "search" ? Visibility.Visible : Visibility.Collapsed;
        if (_addPlaylistHost != null)
            _addPlaylistHost.Visibility = tab == "playlists" && _showAddPlaylistForm ? Visibility.Visible : Visibility.Collapsed;

        RefreshListHost(_engine.State);

        if (tab == "search")
            Dispatcher.BeginInvoke(() => _searchBox?.Focus());
    }

    private void HandleReactionClick(bool isLike)
    {
        string current = _lastLikeStatus ?? _engine.State.LikeStatus ?? "INDIFFERENT";
        string next = isLike
            ? (current == "LIKE" ? "INDIFFERENT" : "LIKE")
            : (current == "DISLIKE" ? "INDIFFERENT" : "DISLIKE");

        // Immediate optimistic UI update + spring animation + transient confirmation toast
        _likeLockUntilUtc = DateTime.UtcNow.AddMilliseconds(1300);
        _engine.State.LikeStatus = next;
        ApplyLikeVisuals(next, animateLike: isLike, animateDislike: !isLike);

        string toastText = next switch
        {
            "LIKE" => "Добавлено в понравившиеся",
            "DISLIKE" => "Отмечено «Не нравится»",
            _ => isLike ? "Лайк снят" : "Дизлайк снят"
        };
        ShowReactionToast(toastText, next);

        _ = isLike ? _engine.ToggleLikeAsync() : _engine.ToggleDislikeAsync();
    }

    private void ApplyLikeVisuals(string likeStatus, bool animateLike, bool animateDislike)
    {
        _lastLikeStatus = likeStatus;
        bool liked = likeStatus == "LIKE";
        bool disliked = likeStatus == "DISLIKE";

        UiParts.SetReactionButtonState(_likeBtn, YtIcons.ThumbUp, _reactionIconSize, liked, isPositive: true, playPopAnimation: animateLike);
        UiParts.SetReactionButtonState(_dislikeBtn, YtIcons.ThumbDown, _reactionIconSize, disliked, isPositive: false, playPopAnimation: animateDislike);

        if (_likeBtn != null)
            _likeBtn.ToolTip = liked ? "Убрать лайк (в понравившихся)" : "Нравится";
        if (_dislikeBtn != null)
            _dislikeBtn.ToolTip = disliked ? "Убрать дизлайк" : "Не нравится";
    }

    private void ShowReactionToast(string message, string status)
    {
        if (_reactionToast == null || _reactionToastText == null || _reactionToastIcon == null)
            return;

        _reactionToastText.Text = message;

        bool isLike = status == "LIKE";
        bool isDislike = status == "DISLIKE";
        string iconPath = isDislike ? YtIcons.ThumbDown : YtIcons.ThumbUp;
        string fgRes = isLike ? "Overlay.Success.Brush" : isDislike ? "Overlay.Danger.Hover" : "Overlay.Text.Secondary";

        _reactionToastIcon.Content = (isLike || isDislike)
            ? YtIcons.FilledResource(iconPath, 13, fgRes)
            : YtIcons.StrokeResource(iconPath, 13, fgRes, 1.85);

        _reactionToast.BorderBrush = isLike
            ? UiParts.BrushFromHex("#664ADE80")
            : isDislike
                ? UiParts.BrushFromHex("#66EF4444")
                : UiParts.BrushFromHex("#44FFFFFF");

        _reactionToast.Visibility = Visibility.Visible;
        _reactionToast.BeginAnimation(OpacityProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(160)) { EasingFunction = UiParts.EaseOutCubic });

        if (_reactionToastTimer == null)
        {
            _reactionToastTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(1850) };
            _reactionToastTimer.Tick += (_, _) =>
            {
                _reactionToastTimer.Stop();
                if (_reactionToast == null) return;
                var fade = new DoubleAnimation(0.0, TimeSpan.FromMilliseconds(220)) { EasingFunction = UiParts.EaseOutCubic };
                fade.Completed += (_, _) =>
                {
                    if (_reactionToast != null && _reactionToast.Opacity < 0.05)
                        _reactionToast.Visibility = Visibility.Collapsed;
                };
                _reactionToast.BeginAnimation(OpacityProperty, fade);
            };
        }
        _reactionToastTimer.Stop();
        _reactionToastTimer.Start();
    }

    private void ResetBindings()
    {
        _equalizer?.SetPlaying(false);
        _reactionToastTimer?.Stop();
        _titleText = null;
        _artistText = null;
        _statusText = null;
        _statusDot = null;
        _signInPillBtn = null;
        _elapsedText = null;
        _durationText = null;
        _volumePercentText = null;
        _playPauseBtn = null;
        _lastPlayState = null;
        _likeBtn = null;
        _dislikeBtn = null;
        _lastLikeStatus = null;
        _reactionToast = null;
        _reactionToastText = null;
        _reactionToastIcon = null;
        _shuffleBtn = null;
        _shuffleDot = null;
        _repeatBtn = null;
        _repeatDot = null;
        _lastRepeatMode = null;
        _muteBtn = null;
        _lastVolumeIconBucket = -1;
        _seekSlider = null;
        _volumeSlider = null;
        _coverImage = null;
        _backdropArtImage = null;
        _coverPlaceholder = null;
        _equalizer = null;
        _eqBadge = null;
        _listHost = null;
        _tabPlaylistsBtn = null;
        _tabQueueBtn = null;
        _tabSearchBtn = null;
        _searchBarHost = null;
        _addPlaylistHost = null;
        _addUrlBox = null;
        _addNameBox = null;
        _addFeedbackText = null;
        _searchBox = null;
        _lastListSignature = string.Empty;
    }

    private void BuildCurrentLayout(bool animate)
    {
        ResetBindings();

        var host = new Grid();

        UIElement view = _renderedStyle == YtPlayerDesignStyle.Compact
            ? BuildCompactLayout()
            : BuildStudioLayout();

        host.Children.Add(view);
        host.Children.Add(CreateReactionToastOverlay());

        Child = host;

        if (animate && view is FrameworkElement fe)
        {
            fe.Opacity = 0;
            fe.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(180))
            {
                EasingFunction = UiParts.EaseOutCubic
            });
        }
    }

    private Border CreateReactionToastOverlay()
    {
        var stack = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        _reactionToastIcon = new ContentPresenter
        {
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 6, 0)
        };

        _reactionToastText = new TextBlock
        {
            FontSize = 11.5,
            FontWeight = FontWeights.SemiBold,
            VerticalAlignment = VerticalAlignment.Center
        };
        _reactionToastText.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        _reactionToastText.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        stack.Children.Add(_reactionToastIcon);
        stack.Children.Add(_reactionToastText);

        _reactionToast = new Border
        {
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(10, 5, 11, 5),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 0, 10),
            Opacity = 0,
            Visibility = Visibility.Collapsed,
            IsHitTestVisible = false,
            Child = stack,
            Effect = new DropShadowEffect
            {
                Color = Colors.Black,
                BlurRadius = 16,
                ShadowDepth = 3,
                Opacity = 0.55
            }
        };
        _reactionToast.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Elevated");
        _reactionToast.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Accent");
        Panel.SetZIndex(_reactionToast, 80);

        return _reactionToast;
    }

    // =========================================================================
    // LAYOUT 1: COMPACT MINI (460x132, expands to 460x390 when library opened)
    // =========================================================================

    private UIElement BuildCompactLayout()
    {
        _playPauseIconSize = 15;
        _reactionIconSize = 14;

        var outer = new Grid();
        outer.Children.Add(CreateAmbientArtBackdrop(maxHeight: 130));

        var root = new Grid { Margin = new Thickness(12, 10, 12, 10) };
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // 0: Cover + Meta + Seek
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // 1: Full-width Controls Bar (below capsule!)
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // 2: Optional Drawer

        // Row 0: Cover Art + Title/Artist (right margin clears top-right host capsule) + Inline Seek
        var topRow = new Grid();
        topRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        topRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var coverCluster = CreateCoverWithEqBadge(54, 10);
        Grid.SetColumn(coverCluster, 0);
        topRow.Children.Add(coverCluster);

        var metaAndSeek = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(11, 0, 0, 0)
        };

        var textBlockWrap = new StackPanel { Margin = new Thickness(0, 0, HostCapsuleSafeRight, 3) };
        _titleText = CreateTitleText(13.5);
        _artistText = CreateArtistText(11.5);
        _artistText.Margin = new Thickness(0, 1, 0, 0);
        textBlockWrap.Children.Add(_titleText);
        textBlockWrap.Children.Add(_artistText);
        metaAndSeek.Children.Add(textBlockWrap);

        var seekInline = CreateInlineCompactSeekRow();
        metaAndSeek.Children.Add(seekInline);

        Grid.SetColumn(metaAndSeek, 1);
        topRow.Children.Add(metaAndSeek);

        Grid.SetRow(topRow, 0);
        root.Children.Add(topRow);

        // Row 1: Bottom Control Strip (Y >= 70px, completely below host capsule!)
        var ctrlRow = new Grid { Margin = new Thickness(0, 8, 0, 0) };
        ctrlRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto }); // Transport + Reactions
        ctrlRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) }); // Volume
        ctrlRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto }); // Utilities

        var transport = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        var prevBtn = UiParts.MakeGhostIconButton(YtIcons.Stroke(YtIcons.Prev, 15, 1.9), 30, "Предыдущий трек", () => _ = _engine.PrevAsync(), cornerRadius: 9);
        _playPauseBtn = UiParts.MakePrimaryPlayButton(34, _playPauseIconSize, _engine.State.IsPlaying, () => _ = _engine.PlayPauseAsync());
        _playPauseBtn.Margin = new Thickness(4, 0, 4, 0);
        var nextBtn = UiParts.MakeGhostIconButton(YtIcons.Stroke(YtIcons.Next, 15, 1.9), 30, "Следующий трек", () => _ = _engine.NextAsync(), cornerRadius: 9);

        var reactions = CreateLikeDislikeGroup(buttonSize: 28, iconSize: _reactionIconSize);
        reactions.Margin = new Thickness(5, 0, 0, 0);

        transport.Children.Add(prevBtn);
        transport.Children.Add(_playPauseBtn);
        transport.Children.Add(nextBtn);
        transport.Children.Add(reactions);
        Grid.SetColumn(transport, 0);
        ctrlRow.Children.Add(transport);

        var volStrip = CreateVolumeStrip(sliderWidth: 62, showPercent: false);
        volStrip.HorizontalAlignment = HorizontalAlignment.Center;
        volStrip.Margin = new Thickness(6, 0, 6, 0);
        Grid.SetColumn(volStrip, 1);
        ctrlRow.Children.Add(volStrip);

        var tools = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        var drawerIconBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Library, 14.5, 1.85),
            28,
            _drawerExpanded ? "Скрыть библиотеку" : "Плейлисты, очередь и поиск",
            ToggleDrawer,
            cornerRadius: 8,
            subtleSurface: _drawerExpanded);
        var layoutBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(UiParts.StyleIconPath(YtPlayerDesignStyle.Studio), 14.5, 1.85),
            28,
            "Переключить в режим «Студия»",
            () => SwitchStyle(YtPlayerDesignStyle.Studio),
            cornerRadius: 8);
        layoutBtn.Margin = new Thickness(3, 0, 3, 0);
        var openYtBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.ExternalLink, 14.5, 1.85),
            28,
            "Открыть YouTube Music внутри оверлея (вход, браузер, расширения)",
            () => _engine.OpenInteractiveWindow(),
            cornerRadius: 8);

        tools.Children.Add(drawerIconBtn);
        tools.Children.Add(layoutBtn);
        tools.Children.Add(openYtBtn);
        Grid.SetColumn(tools, 2);
        ctrlRow.Children.Add(tools);

        Grid.SetRow(ctrlRow, 1);
        root.Children.Add(ctrlRow);

        // Row 2: Expandable library drawer
        if (_drawerExpanded)
        {
            var drawer = CreateLibraryDrawer();
            drawer.Margin = new Thickness(0, 10, 0, 0);
            Grid.SetRow(drawer, 2);
            root.Children.Add(drawer);
        }

        outer.Children.Add(root);
        return outer;
    }

    // =========================================================================
    // LAYOUT 2: STUDIO (680x365 Wide 2-Column Desktop Deck)
    // =========================================================================

    private UIElement BuildStudioLayout()
    {
        _playPauseIconSize = 20;
        _reactionIconSize = 14.5;

        var outer = new Grid();
        outer.Children.Add(CreateAmbientArtBackdrop(maxHeight: 280));

        var main = new Grid { Margin = new Thickness(14, 11, 14, 12) };
        main.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // 0: Unified top header (clears host capsule)
        main.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // 1: 2-Column Split Body

        // Row 0: Unified header bar clearing top-right host ⚙/✕ capsule (Y=10..50)
        var topHeader = CreateTopHeaderStrip();
        topHeader.Margin = new Thickness(0, 3, HostCapsuleSafeRight, 14);
        Grid.SetRow(topHeader, 0);
        main.Children.Add(topHeader);

        // Row 1: 2-Column Split Body
        var split = new Grid();
        split.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(0.92, GridUnitType.Star) });
        split.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(14) });
        split.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1.22, GridUnitType.Star) });

        // LEFT COLUMN: Focused Now-Playing Showcase
        var leftCol = new Grid();
        leftCol.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // Art + Meta
        leftCol.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Seek bar
        leftCol.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Transport
        leftCol.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Volume

        var showcase = new StackPanel { VerticalAlignment = VerticalAlignment.Center };

        var artRow = new Grid { Margin = new Thickness(0, 0, 0, 12) };
        artRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        artRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var coverCluster = CreateCoverWithEqBadge(82, 13);
        Grid.SetColumn(coverCluster, 0);
        artRow.Children.Add(coverCluster);

        var sideInfo = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(13, 0, 0, 0)
        };
        _titleText = CreateTitleText(15.5);
        _titleText.MaxHeight = 42;
        _titleText.TextWrapping = TextWrapping.Wrap;
        _artistText = CreateArtistText(12);
        _artistText.Margin = new Thickness(0, 3, 0, 8);

        var feedback = CreateLikeDislikeGroup(buttonSize: 30, iconSize: _reactionIconSize);
        feedback.HorizontalAlignment = HorizontalAlignment.Left;

        sideInfo.Children.Add(_titleText);
        sideInfo.Children.Add(_artistText);
        sideInfo.Children.Add(feedback);
        Grid.SetColumn(sideInfo, 1);
        artRow.Children.Add(sideInfo);

        showcase.Children.Add(artRow);
        Grid.SetRow(showcase, 0);
        leftCol.Children.Add(showcase);

        var seekBlock = CreateSeekBlock();
        seekBlock.Margin = new Thickness(0, 0, 0, 8);
        Grid.SetRow(seekBlock, 1);
        leftCol.Children.Add(seekBlock);

        var transport = CreateTransportRow(playSize: 46, skipSize: 36, auxSize: 32);
        transport.Margin = new Thickness(0, 0, 0, 10);
        Grid.SetRow(transport, 2);
        leftCol.Children.Add(transport);

        var volStrip = CreateVolumeStrip(sliderWidth: double.NaN, showPercent: true);
        Grid.SetRow(volStrip, 3);
        leftCol.Children.Add(volStrip);

        Grid.SetColumn(leftCol, 0);
        split.Children.Add(leftCol);

        // RIGHT COLUMN: Full-width Always-Visible Library Panel
        var rightDrawer = CreateLibraryDrawer();
        Grid.SetColumn(rightDrawer, 2);
        split.Children.Add(rightDrawer);

        Grid.SetRow(split, 1);
        main.Children.Add(split);

        outer.Children.Add(main);
        return outer;
    }

    // =========================================================================
    // SHARED DESIGN-SYSTEM SUB-COMPONENTS
    // =========================================================================

    private UIElement CreateAmbientArtBackdrop(double maxHeight)
    {
        _backdropArtImage = new Image
        {
            Stretch = Stretch.UniformToFill,
            Opacity = 0.14,
            Height = maxHeight,
            VerticalAlignment = VerticalAlignment.Top,
            IsHitTestVisible = false,
            Effect = new BlurEffect { Radius = 44, RenderingBias = RenderingBias.Performance },
            OpacityMask = new LinearGradientBrush(
                Color.FromArgb(255, 255, 255, 255),
                Color.FromArgb(0, 255, 255, 255),
                90)
        };
        return _backdropArtImage;
    }

    private Grid CreateTopHeaderStrip()
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var statusPill = new Border
        {
            CornerRadius = new CornerRadius(9),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(8, 4, 10, 4),
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center
        };
        statusPill.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Header");
        statusPill.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var statusStack = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        _statusDot = new Ellipse
        {
            Width = 6,
            Height = 6,
            Margin = new Thickness(0, 0, 7, 0),
            VerticalAlignment = VerticalAlignment.Center
        };
        _statusDot.SetResourceReference(Shape.FillProperty, "Overlay.Text.Muted");

        _statusText = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 11,
            FontWeight = FontWeights.Medium,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        _statusText.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
        _statusText.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        statusStack.Children.Add(_statusDot);
        statusStack.Children.Add(_statusText);
        statusPill.Child = statusStack;
        Grid.SetColumn(statusPill, 0);
        grid.Children.Add(statusPill);

        var actions = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(8, 0, 0, 0)
        };

        var signInContent = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        var userIcon = YtIcons.Stroke(YtIcons.User, 13, 1.9);
        if (userIcon is FrameworkElement ufe) ufe.Margin = new Thickness(0, 0, 5, 0);
        var signInLabel = new TextBlock
        {
            Text = "Войти",
            FontSize = 11,
            FontWeight = FontWeights.SemiBold,
            VerticalAlignment = VerticalAlignment.Center
        };
        signInContent.Children.Add(userIcon);
        signInContent.Children.Add(signInLabel);

        _signInPillBtn = UiParts.MakePillButton(
            signInContent,
            "Войти в Google-аккаунт YouTube Music внутри оверлея",
            () => _engine.OpenInteractiveWindow(goToSignIn: false),
            primary: false,
            padding: new Thickness(9, 0, 10, 0),
            height: 28,
            cornerRadius: 9);
        _signInPillBtn.Margin = new Thickness(0, 0, 4, 0);

        var layoutBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(UiParts.StyleIconPath(YtPlayerDesignStyle.Compact), 15, 1.85),
            28,
            "Свернуть в режим «Мини»",
            () => SwitchStyle(YtPlayerDesignStyle.Compact),
            cornerRadius: 8);
        layoutBtn.Margin = new Thickness(0, 0, 3, 0);

        var openBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.ExternalLink, 15, 1.85),
            28,
            "Открыть YouTube Music внутри оверлея (вход, браузер, расширения)",
            () => _engine.OpenInteractiveWindow(),
            cornerRadius: 8);

        actions.Children.Add(_signInPillBtn);
        actions.Children.Add(layoutBtn);
        actions.Children.Add(openBtn);
        Grid.SetColumn(actions, 1);
        grid.Children.Add(actions);

        return grid;
    }

    private Grid CreateCoverWithEqBadge(double size, double cornerRadius)
    {
        var wrap = new Grid
        {
            Width = size,
            Height = size,
            VerticalAlignment = VerticalAlignment.Center
        };

        var (coverBox, coverImg, coverPh) = UiParts.CreateCoverBox(size, size, cornerRadius, _engine.CurrentArtwork, withShadow: true);
        _coverImage = coverImg;
        _coverPlaceholder = coverPh;
        wrap.Children.Add(coverBox);

        _eqBadge = new Border
        {
            Background = UiParts.BrushFromHex("#CC141414"),
            CornerRadius = new CornerRadius(6),
            Padding = new Thickness(4.5, 3, 4.5, 3),
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 5, 5),
            Visibility = Visibility.Collapsed,
            IsHitTestVisible = false
        };
        _equalizer = new UiParts.EqualizerControl(3, 2.5, 9, "Overlay.Accent.Glow", 2);
        _eqBadge.Child = _equalizer;
        wrap.Children.Add(_eqBadge);

        return wrap;
    }

    private static TextBlock CreateTitleText(double fontSize)
    {
        var tb = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = fontSize,
            FontWeight = FontWeights.SemiBold,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        tb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        tb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.Display");
        return tb;
    }

    private static TextBlock CreateArtistText(double fontSize)
    {
        var tb = new TextBlock
        {
            Text = "Выберите плейлист или выполните поиск",
            FontSize = fontSize,
            Margin = new Thickness(0, 2, 0, 0),
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        tb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
        tb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        return tb;
    }

    private StackPanel CreateLikeDislikeGroup(double buttonSize, double iconSize)
    {
        var stack = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        var (likeBtn, _) = UiParts.MakeToggleIconButton(
            YtIcons.Stroke(YtIcons.ThumbUp, iconSize, 1.85),
            buttonSize,
            "Нравится",
            () => HandleReactionClick(isLike: true),
            cornerRadius: 9,
            withIndicatorDot: false);
        _likeBtn = likeBtn;

        var (dislikeBtn, _) = UiParts.MakeToggleIconButton(
            YtIcons.Stroke(YtIcons.ThumbDown, iconSize, 1.85),
            buttonSize,
            "Не нравится",
            () => HandleReactionClick(isLike: false),
            cornerRadius: 9,
            withIndicatorDot: false);
        _dislikeBtn = dislikeBtn;
        _dislikeBtn.Margin = new Thickness(3, 0, 0, 0);

        stack.Children.Add(_likeBtn);
        stack.Children.Add(_dislikeBtn);
        return stack;
    }

    private StackPanel CreateSeekBlock()
    {
        var panel = new StackPanel();

        _seekSlider = CreateSeekSlider(trackHeight: 4, thumbSize: 12, hideThumbUntilHover: true);
        panel.Children.Add(_seekSlider);

        var timeRow = new DockPanel { Margin = new Thickness(1, -2, 1, 0) };

        _elapsedText = CreateTimestampText("0:00", 11);
        _durationText = CreateTimestampText(_showRemainingTime ? "-0:00" : "0:00", 11);
        _durationText.HorizontalAlignment = HorizontalAlignment.Right;
        _durationText.Cursor = Cursors.Hand;
        _durationText.ToolTip = "Нажмите, чтобы переключить общее / оставшееся время";
        _durationText.MouseLeftButtonUp += (_, _) =>
        {
            _showRemainingTime = !_showRemainingTime;
            _tileState["remainingTime"] = _showRemainingTime ? "true" : "false";
            _saveState();
            UpdateDurationDisplay(_engine.State);
        };

        DockPanel.SetDock(_durationText, Dock.Right);
        timeRow.Children.Add(_durationText);
        timeRow.Children.Add(_elapsedText);
        panel.Children.Add(timeRow);

        return panel;
    }

    private Grid CreateInlineCompactSeekRow()
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(32) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(36) });

        _elapsedText = CreateTimestampText("0:00", 10.5);
        _elapsedText.VerticalAlignment = VerticalAlignment.Center;

        _seekSlider = CreateSeekSlider(trackHeight: 3.5, thumbSize: 11, hideThumbUntilHover: true);
        _seekSlider.Margin = new Thickness(4, 0, 4, 0);

        _durationText = CreateTimestampText("0:00", 10.5);
        _durationText.VerticalAlignment = VerticalAlignment.Center;
        _durationText.HorizontalAlignment = HorizontalAlignment.Right;
        _durationText.Cursor = Cursors.Hand;
        _durationText.ToolTip = "Переключить общее / оставшееся время";
        _durationText.MouseLeftButtonUp += (_, _) =>
        {
            _showRemainingTime = !_showRemainingTime;
            _tileState["remainingTime"] = _showRemainingTime ? "true" : "false";
            _saveState();
            UpdateDurationDisplay(_engine.State);
        };

        Grid.SetColumn(_elapsedText, 0);
        Grid.SetColumn(_seekSlider, 1);
        Grid.SetColumn(_durationText, 2);

        grid.Children.Add(_elapsedText);
        grid.Children.Add(_seekSlider);
        grid.Children.Add(_durationText);
        return grid;
    }

    private UiParts.SmoothSlider CreateSeekSlider(double trackHeight, double thumbSize, bool hideThumbUntilHover)
    {
        var slider = new UiParts.SmoothSlider(trackHeight, thumbSize, hideThumbUntilHover)
        {
            Minimum = 0,
            Maximum = Math.Max(1, _engine.State.DurationSeconds),
            Value = Math.Clamp(_engine.State.CurrentTimeSeconds, 0, Math.Max(1, _engine.State.DurationSeconds)),
            ToolTip = "Перемотка трека (клик или перетаскивание)"
        };

        slider.DragStarted += () => _isUserSeeking = true;
        slider.UserValueChanged += val =>
        {
            if (_elapsedText != null)
                _elapsedText.Text = YtPlayerState.FormatTime(val);
            if (_durationText != null && _showRemainingTime && _engine.State.DurationSeconds > 0)
            {
                double rem = Math.Max(0, _engine.State.DurationSeconds - val);
                _durationText.Text = "-" + YtPlayerState.FormatTime(rem);
            }
        };
        slider.DragCompleted += finalSeconds =>
        {
            _isUserSeeking = false;
            if (_engine.State.DurationSeconds <= 0) return;

            double clamped = Math.Clamp(finalSeconds, 0, Math.Max(0, _engine.State.DurationSeconds - 0.5));
            _seekLockUntilUtc = DateTime.UtcNow.AddMilliseconds(950);

            if (_elapsedText != null)
                _elapsedText.Text = YtPlayerState.FormatTime(clamped);
            if (_durationText != null && _showRemainingTime)
            {
                double rem = Math.Max(0, _engine.State.DurationSeconds - clamped);
                _durationText.Text = "-" + YtPlayerState.FormatTime(rem);
            }

            _ = _engine.SeekAsync(clamped);
        };

        return slider;
    }

    private static TextBlock CreateTimestampText(string text, double fontSize)
    {
        var tb = new TextBlock
        {
            Text = text,
            FontSize = fontSize,
            FontWeight = FontWeights.Medium
        };
        Typography.SetNumeralAlignment(tb, FontNumeralAlignment.Tabular);
        tb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Muted");
        tb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        return tb;
    }

    private StackPanel CreateTransportRow(double playSize, double skipSize, double auxSize)
    {
        var transport = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };

        var (shuffleBtn, shuffleDot) = UiParts.MakeToggleIconButton(
            YtIcons.Stroke(YtIcons.Shuffle, 15.5, 1.85),
            auxSize,
            "Перемешать",
            () => _ = _engine.ToggleShuffleAsync(),
            cornerRadius: 9);
        _shuffleBtn = shuffleBtn;
        _shuffleDot = shuffleDot;

        var prevBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Prev, 18, 1.9),
            skipSize,
            "Предыдущий трек",
            () => _ = _engine.PrevAsync(),
            cornerRadius: 11);
        prevBtn.Margin = new Thickness(8, 0, 8, 0);

        _playPauseBtn = UiParts.MakePrimaryPlayButton(
            playSize,
            _playPauseIconSize,
            _engine.State.IsPlaying,
            () => _ = _engine.PlayPauseAsync());

        var nextBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Next, 18, 1.9),
            skipSize,
            "Следующий трек",
            () => _ = _engine.NextAsync(),
            cornerRadius: 11);
        nextBtn.Margin = new Thickness(8, 0, 8, 0);

        var (repeatBtn, repeatDot) = UiParts.MakeToggleIconButton(
            YtIcons.Stroke(YtIcons.Repeat, 15.5, 1.85),
            auxSize,
            "Повтор",
            () => _ = _engine.CycleRepeatAsync(),
            cornerRadius: 9);
        _repeatBtn = repeatBtn;
        _repeatDot = repeatDot;

        transport.Children.Add(_shuffleBtn);
        transport.Children.Add(prevBtn);
        transport.Children.Add(_playPauseBtn);
        transport.Children.Add(nextBtn);
        transport.Children.Add(_repeatBtn);
        return transport;
    }

    private Grid CreateVolumeStrip(double sliderWidth, bool showPercent)
    {
        var grid = new Grid { VerticalAlignment = VerticalAlignment.Center };
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        grid.ColumnDefinitions.Add(new ColumnDefinition
        {
            Width = double.IsNaN(sliderWidth)
                ? new GridLength(1, GridUnitType.Star)
                : new GridLength(sliderWidth)
        });
        if (showPercent)
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(34) });

        _muteBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.VolumeHigh, 15.5, 1.85),
            28,
            "Отключить / включить звук (колёсико мыши регулирует громкость)",
            () =>
            {
                _volumeLockUntilUtc = DateTime.UtcNow.AddMilliseconds(450);
                _ = _engine.ToggleMuteAsync();
            },
            cornerRadius: 8);

        _volumeSlider = new UiParts.SmoothSlider(trackHeight: 4, thumbSize: 12, hideThumbUntilHover: false)
        {
            Minimum = 0,
            Maximum = 100,
            Value = _engine.State.IsMuted ? 0 : _engine.State.Volume,
            Margin = new Thickness(5, 0, showPercent ? 6 : 0, 0),
            ToolTip = "Громкость YouTube Music (клик, перетаскивание или колёсико)"
        };
        _volumeSlider.DragStarted += () =>
        {
            _volumeLockUntilUtc = DateTime.UtcNow.AddMilliseconds(750);
            _lastSentVolume = -1;
        };
        _volumeSlider.UserValueChanged += val =>
        {
            int vol = Math.Clamp((int)Math.Round(val), 0, 100);
            ApplyUserVolume(vol, forceSend: false);
        };
        _volumeSlider.DragCompleted += finalVal =>
        {
            int vol = Math.Clamp((int)Math.Round(finalVal), 0, 100);
            ApplyUserVolume(vol, forceSend: true);
        };

        grid.PreviewMouseWheel += (_, e) =>
        {
            e.Handled = true;
            int step = e.Delta > 0 ? 5 : -5;
            int current = _volumeSlider != null ? (int)Math.Round(_volumeSlider.Value) : _engine.State.Volume;
            int next = Math.Clamp(current + step, 0, 100);
            if (_volumeSlider != null) _volumeSlider.Value = next;
            ApplyUserVolume(next, forceSend: true);
        };

        Grid.SetColumn(_muteBtn, 0);
        Grid.SetColumn(_volumeSlider, 1);
        grid.Children.Add(_muteBtn);
        grid.Children.Add(_volumeSlider);

        if (showPercent)
        {
            _volumePercentText = CreateTimestampText($"{_engine.State.Volume}%", 11);
            _volumePercentText.VerticalAlignment = VerticalAlignment.Center;
            _volumePercentText.HorizontalAlignment = HorizontalAlignment.Right;
            Grid.SetColumn(_volumePercentText, 2);
            grid.Children.Add(_volumePercentText);
        }

        return grid;
    }

    // =========================================================================
    // RECESSED LIBRARY DRAWER (Segmented Tabs + Playlists / Queue / Search)
    // =========================================================================

    private Border CreateLibraryDrawer()
    {
        var box = new Border
        {
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(14),
            Padding = new Thickness(8, 8, 8, 8)
        };
        box.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Header");
        box.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var layout = new Grid();
        layout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // 0: Segmented Tabs + Actions
        layout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // 1: Contextual Inputs (Search / Add URL)
        layout.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // 2: Scrollable List

        var tabBar = new DockPanel { Margin = new Thickness(0, 0, 0, 8) };

        var rightTools = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        var btnRefresh = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Refresh, 14, 1.85),
            28,
            "Обновить плейлисты из библиотеки YouTube Music",
            () => _ = _engine.RefreshLibraryPlaylistsAsync(),
            cornerRadius: 8);
        var btnAddUrl = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Plus, 14.5, 2.0),
            28,
            "Добавить плейлист или трек по ссылке URL",
            () =>
            {
                _showAddPlaylistForm = !_showAddPlaylistForm;
                if (_activeTab != "playlists") SwitchTab("playlists");
                if (_addPlaylistHost != null)
                    _addPlaylistHost.Visibility = _showAddPlaylistForm ? Visibility.Visible : Visibility.Collapsed;
                if (_showAddPlaylistForm)
                    Dispatcher.BeginInvoke(() => _addUrlBox?.Focus());
            },
            cornerRadius: 8,
            subtleSurface: _showAddPlaylistForm);
        btnAddUrl.Margin = new Thickness(3, 0, 0, 0);

        rightTools.Children.Add(btnRefresh);
        rightTools.Children.Add(btnAddUrl);
        DockPanel.SetDock(rightTools, Dock.Right);
        tabBar.Children.Add(rightTools);

        var segmentedPill = new Border
        {
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(2.5),
            HorizontalAlignment = HorizontalAlignment.Left
        };
        segmentedPill.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Base");
        segmentedPill.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var tabs = new StackPanel { Orientation = Orientation.Horizontal };
        _tabPlaylistsBtn = UiParts.MakeSegmentedTabButton("Плейлисты", YtIcons.Library, "Ваши и быстрые плейлисты", () => SwitchTab("playlists"));
        _tabQueueBtn = UiParts.MakeSegmentedTabButton("Очередь", YtIcons.Queue, "Текущая очередь воспроизведения", () => SwitchTab("queue"));
        _tabQueueBtn.Margin = new Thickness(2, 0, 2, 0);
        _tabSearchBtn = UiParts.MakeSegmentedTabButton("Поиск", YtIcons.Search, "Поиск треков и плейлистов YouTube Music", () => SwitchTab("search"));

        tabs.Children.Add(_tabPlaylistsBtn);
        tabs.Children.Add(_tabQueueBtn);
        tabs.Children.Add(_tabSearchBtn);
        segmentedPill.Child = tabs;
        tabBar.Children.Add(segmentedPill);

        Grid.SetRow(tabBar, 0);
        layout.Children.Add(tabBar);

        // Row 1: Contextual Inputs (Add Playlist URL Form OR Search Bar)
        var inputHost = new StackPanel();

        var addForm = new Border
        {
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(9, 8, 9, 8),
            Margin = new Thickness(0, 0, 0, 8),
            Visibility = _activeTab == "playlists" && _showAddPlaylistForm ? Visibility.Visible : Visibility.Collapsed
        };
        addForm.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Base");
        addForm.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var addStack = new StackPanel();
        var (urlWrap, urlBox) = UiParts.CreatePlaceholderTextBox("Ссылка music.youtube.com/playlist?list=...", height: 31);
        _addUrlBox = urlBox;
        urlWrap.Margin = new Thickness(0, 0, 0, 6);

        var (nameWrap, nameBox) = UiParts.CreatePlaceholderTextBox("Название плейлиста (необязательно)", height: 31);
        _addNameBox = nameBox;
        nameWrap.Margin = new Thickness(0, 0, 0, 7);

        _addUrlBox.KeyDown += (_, e) => { if (e.Key == Key.Enter) HandleAddCustomPlaylist(); };
        _addNameBox.KeyDown += (_, e) => { if (e.Key == Key.Enter) HandleAddCustomPlaylist(); };

        var addFooter = new DockPanel();
        var addBtns = new StackPanel { Orientation = Orientation.Horizontal };
        var btnCancelAdd = UiParts.MakePillButton(
            new TextBlock { Text = "Отмена", FontSize = 11.5 },
            "Скрыть форму",
            () =>
            {
                _showAddPlaylistForm = false;
                if (_addPlaylistHost != null) _addPlaylistHost.Visibility = Visibility.Collapsed;
            },
            primary: false,
            padding: new Thickness(10, 0, 10, 0),
            height: 28,
            cornerRadius: 8);
        var btnSavePl = UiParts.MakePillButton(
            new TextBlock { Text = "Добавить", FontSize = 11.5 },
            "Сохранить и запустить плейлист",
            HandleAddCustomPlaylist,
            primary: true,
            padding: new Thickness(12, 0, 12, 0),
            height: 28,
            cornerRadius: 8);
        btnSavePl.Margin = new Thickness(5, 0, 0, 0);
        addBtns.Children.Add(btnCancelAdd);
        addBtns.Children.Add(btnSavePl);
        DockPanel.SetDock(addBtns, Dock.Right);
        addFooter.Children.Add(addBtns);

        _addFeedbackText = new TextBlock
        {
            Text = "Вставьте URL плейлиста или трека",
            FontSize = 11,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(0, 0, 8, 0)
        };
        _addFeedbackText.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Muted");
        addFooter.Children.Add(_addFeedbackText);

        addStack.Children.Add(urlWrap);
        addStack.Children.Add(nameWrap);
        addStack.Children.Add(addFooter);
        addForm.Child = addStack;
        _addPlaylistHost = addForm;
        inputHost.Children.Add(addForm);

        var searchGrid = new Grid
        {
            Margin = new Thickness(0, 0, 0, 8),
            Visibility = _activeTab == "search" ? Visibility.Visible : Visibility.Collapsed
        };
        searchGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        searchGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var (searchWrap, searchBox) = UiParts.CreatePlaceholderTextBox(
            "Треки, исполнители или плейлисты...",
            leadingIconPath: YtIcons.Search,
            initialText: _engine.State.LastSearchQuery,
            height: 32,
            showClearButton: true);
        _searchBox = searchBox;
        _searchBox.KeyDown += (_, e) =>
        {
            if (e.Key == Key.Enter)
                _ = _engine.SearchAsync(_searchBox.Text);
        };

        var btnDoSearch = UiParts.MakePillButton(
            new TextBlock { Text = "Найти", FontSize = 11.5 },
            "Искать в YouTube Music",
            () => _ = _engine.SearchAsync(_searchBox.Text),
            primary: true,
            padding: new Thickness(12, 0, 12, 0),
            height: 32,
            cornerRadius: 10);
        btnDoSearch.Margin = new Thickness(6, 0, 0, 0);

        Grid.SetColumn(searchWrap, 0);
        Grid.SetColumn(btnDoSearch, 1);
        searchGrid.Children.Add(searchWrap);
        searchGrid.Children.Add(btnDoSearch);
        _searchBarHost = searchGrid;
        inputHost.Children.Add(searchGrid);

        Grid.SetRow(inputHost, 1);
        layout.Children.Add(inputHost);

        // Row 2: Scrollable list host
        var scroller = new ScrollViewer
        {
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled
        };
        _listHost = new StackPanel { Margin = new Thickness(0, 0, 4, 0) };
        scroller.Content = _listHost;
        Grid.SetRow(scroller, 2);
        layout.Children.Add(scroller);

        box.Child = layout;
        UpdateTabButtonStyles();
        return box;
    }

    private void HandleAddCustomPlaylist()
    {
        if (_addUrlBox == null) return;
        var (ok, msg, item) = _engine.AddCustomPlaylist(_addUrlBox.Text, _addNameBox?.Text);
        if (_addFeedbackText != null)
        {
            _addFeedbackText.Text = msg;
            _addFeedbackText.SetResourceReference(
                TextBlock.ForegroundProperty,
                ok ? "Overlay.Success.Brush" : "Overlay.Danger.Hover");
        }
        if (ok)
        {
            _addUrlBox.Text = string.Empty;
            if (_addNameBox != null) _addNameBox.Text = string.Empty;
            _showAddPlaylistForm = false;
            if (_addPlaylistHost != null) _addPlaylistHost.Visibility = Visibility.Collapsed;
            _lastListSignature = string.Empty;
            RefreshListHost(_engine.State);
            if (item != null)
                _ = _engine.PlayPlaylistAsync(item);
        }
    }

    private void UpdateTabButtonStyles()
    {
        UiParts.SetSegmentedTabActive(_tabPlaylistsBtn, _activeTab == "playlists");
        UiParts.SetSegmentedTabActive(_tabQueueBtn, _activeTab == "queue");
        UiParts.SetSegmentedTabActive(_tabSearchBtn, _activeTab == "search");
    }

    // =========================================================================
    // LIVE ENGINE STATE SYNCHRONIZATION
    // =========================================================================

    private void OnEngineStateChanged(YtPlayerState state) => ApplyState(state);
    private void OnEngineArtworkChanged(BitmapImage? bmp) => ApplyArtwork(bmp);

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
        if (_backdropArtImage != null)
        {
            _backdropArtImage.Source = bmp;
        }
    }

    private void ApplyState(YtPlayerState state)
    {
        if (_titleText != null)
            _titleText.Text = string.IsNullOrWhiteSpace(state.Title) ? "YouTube Music" : state.Title;

        if (_artistText != null)
        {
            string line = string.IsNullOrWhiteSpace(state.Album)
                ? state.Artist
                : $"{state.Artist} · {state.Album}";
            _artistText.Text = string.IsNullOrWhiteSpace(line) ? "Выберите плейлист или трек" : line;
        }

        if (_statusText != null)
        {
            _statusText.Text = state.HasActiveTrack
                ? (state.IsPlaying ? "Воспроизведение" : "На паузе")
                : SanitizeStatusText(state.StatusText);
        }

        if (_statusDot != null)
        {
            _statusDot.SetResourceReference(
                Shape.FillProperty,
                state.IsPlaying ? "Overlay.Success.Brush" : (state.IsPageLoaded ? "Overlay.Accent.Glow" : "Overlay.Text.Muted"));
        }

        if (_signInPillBtn != null)
            _signInPillBtn.Visibility = state.IsSignedIn ? Visibility.Collapsed : Visibility.Visible;

        if (_playPauseBtn != null && _lastPlayState != state.IsPlaying)
        {
            _lastPlayState = state.IsPlaying;
            _playPauseBtn.Content = UiParts.CreatePlayPauseGlyph(state.IsPlaying, _playPauseIconSize);
        }

        var nowUtc = DateTime.UtcNow;

        // Sync Like / Dislike visual state (respect optimistic lock right after user click)
        if (nowUtc >= _likeLockUntilUtc && _lastLikeStatus != state.LikeStatus)
        {
            ApplyLikeVisuals(state.LikeStatus, animateLike: false, animateDislike: false);
        }

        UiParts.SetToggleButtonActive(_shuffleBtn, _shuffleDot, state.IsShuffle);

        if (_lastRepeatMode != state.RepeatMode)
        {
            _lastRepeatMode = state.RepeatMode;
            bool repeatActive = state.RepeatMode != "NONE";
            string repeatPath = state.RepeatMode == "ONE" ? YtIcons.RepeatOne : YtIcons.Repeat;
            UpdateToggleIcon(_repeatBtn, _repeatDot, repeatPath, 15.5, repeatActive);
            if (_repeatBtn != null)
            {
                _repeatBtn.ToolTip = state.RepeatMode switch
                {
                    "ONE" => "Повтор одного трека",
                    "ALL" => "Повтор плейлиста",
                    _ => "Повтор выключен"
                };
            }
        }

        bool volumeLocked = (_volumeSlider != null && _volumeSlider.IsDragging) || nowUtc < _volumeLockUntilUtc;
        if (!volumeLocked)
        {
            UpdateVolumeIconBucket(state.IsMuted ? 0 : state.Volume);
            if (_volumeSlider != null)
                _volumeSlider.Value = state.IsMuted ? 0 : state.Volume;
            if (_volumePercentText != null)
                _volumePercentText.Text = state.IsMuted ? "0%" : $"{state.Volume}%";
        }

        bool seekLocked = _isUserSeeking || (_seekSlider != null && _seekSlider.IsDragging) || nowUtc < _seekLockUntilUtc;
        if (!seekLocked)
        {
            if (_seekSlider != null)
            {
                double max = state.DurationSeconds > 1 ? state.DurationSeconds : 100;
                _seekSlider.Maximum = max;
                _seekSlider.Value = Math.Clamp(state.CurrentTimeSeconds, 0, max);
            }

            if (_elapsedText != null)
                _elapsedText.Text = YtPlayerState.FormatTime(state.CurrentTimeSeconds);

            UpdateDurationDisplay(state);
        }

        if (_tabQueueBtn?.Tag is TextBlock qTb)
            qTb.Text = state.Queue.Count > 0 ? $"Очередь ({state.Queue.Count})" : "Очередь";

        if (_eqBadge != null)
            _eqBadge.Visibility = state.IsPlaying ? Visibility.Visible : Visibility.Collapsed;
        _equalizer?.SetPlaying(state.IsPlaying);

        RefreshListHost(state);
    }

    private void ApplyUserVolume(int vol, bool forceSend)
    {
        _volumeLockUntilUtc = DateTime.UtcNow.AddMilliseconds(750);
        UpdateVolumeIconBucket(vol);
        if (_volumePercentText != null)
            _volumePercentText.Text = $"{vol}%";

        var now = DateTime.UtcNow;
        if (!forceSend && vol == _lastSentVolume)
            return;
        if (!forceSend && (now - _lastVolumePushUtc).TotalMilliseconds < 55)
            return;

        _lastSentVolume = vol;
        _lastVolumePushUtc = now;
        _ = _engine.SetVolumeAsync(vol);
    }

    private void UpdateVolumeIconBucket(int effectiveVolume)
    {
        int volBucket = effectiveVolume <= 0 ? 0 : effectiveVolume < 50 ? 1 : 2;
        if (_muteBtn != null && _lastVolumeIconBucket != volBucket)
        {
            _lastVolumeIconBucket = volBucket;
            string volPath = volBucket switch
            {
                0 => YtIcons.VolumeMute,
                1 => YtIcons.VolumeLow,
                _ => YtIcons.VolumeHigh
            };
            _muteBtn.Content = YtIcons.Stroke(volPath, 15.5, 1.85);
        }
    }

    private void UpdateDurationDisplay(YtPlayerState state)
    {
        if (_durationText == null || _isUserSeeking) return;
        if (_showRemainingTime)
        {
            double remaining = Math.Max(0, state.DurationSeconds - state.CurrentTimeSeconds);
            _durationText.Text = "-" + YtPlayerState.FormatTime(remaining);
        }
        else
        {
            _durationText.Text = YtPlayerState.FormatTime(state.DurationSeconds);
        }
    }

    private static void UpdateToggleIcon(Button? btn, Ellipse? dot, string pathData, double iconSize, bool active)
    {
        if (btn == null) return;
        UiParts.SetToggleButtonActive(btn, dot, active);

        if (btn.Content is Grid g && g.Children.Count > 0 && g.Children[0] is ContentPresenter cp)
        {
            cp.Content = YtIcons.Stroke(pathData, iconSize, 1.85);
        }
    }

    private static string SanitizeStatusText(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return "YouTube Music";
        return raw.Replace("(🌐)", "").Replace("🌐", "").Replace("🔑", "").Trim();
    }

    // =========================================================================
    // LIST RENDERING (Playlists / Queue / Search)
    // =========================================================================

    private void RefreshListHost(YtPlayerState state)
    {
        if (_listHost == null) return;

        if (_activeTab == "playlists")
        {
            var playlists = _engine.GetAllPlaylists();
            string sig = "P|" + state.CurrentPlaylistId + "|" + string.Join(";", playlists.Select(p => $"{p.Id}:{p.Title}:{p.IsCustom}"));
            if (sig == _lastListSignature) return;
            _lastListSignature = sig;

            _listHost.Children.Clear();
            foreach (var pl in playlists)
                _listHost.Children.Add(CreatePlaylistRow(pl, state.CurrentPlaylistId));
        }
        else if (_activeTab == "queue")
        {
            string sig = "Q|" + string.Join(";", state.Queue.Select(t => $"{t.Index}:{t.Title}:{t.IsSelected}:{t.Source}"));
            if (sig == _lastListSignature) return;
            _lastListSignature = sig;

            _listHost.Children.Clear();
            if (state.Queue.Count == 0)
            {
                _listHost.Children.Add(CreateEmptyState(YtIcons.Queue, "Очередь пуста", "Выберите плейлист или найдите трек во вкладке «Поиск»"));
                return;
            }

            for (int i = 0; i < state.Queue.Count; i++)
                _listHost.Children.Add(CreateTrackRow(state.Queue[i], i + 1, isSearch: false));
        }
        else if (_activeTab == "search")
        {
            string sig = "S|" + state.IsSearching + "|" + state.LastSearchQuery + "|" +
                         string.Join(";", state.SearchResults.Select(t => $"{t.Index}:{t.Title}:{t.BrowseType}"));
            if (sig == _lastListSignature) return;
            _lastListSignature = sig;

            _listHost.Children.Clear();
            if (state.IsSearching)
            {
                _listHost.Children.Add(CreateEmptyState(YtIcons.Search, $"Ищем «{state.LastSearchQuery}»", "Загружаем результаты из YouTube Music..."));
                return;
            }
            if (state.SearchResults.Count == 0)
            {
                _listHost.Children.Add(CreateEmptyState(YtIcons.Search, "Поиск YouTube Music", "Введите название трека или исполнителя и нажмите Enter"));
                return;
            }

            for (int i = 0; i < state.SearchResults.Count; i++)
                _listHost.Children.Add(CreateTrackRow(state.SearchResults[i], i + 1, isSearch: true));
        }
    }

    private Border CreatePlaylistRow(YtPlaylistItem pl, string activePlaylistId)
    {
        bool isActive = !string.IsNullOrWhiteSpace(activePlaylistId) &&
                        string.Equals(pl.Id, activePlaylistId, StringComparison.OrdinalIgnoreCase);

        var dock = new DockPanel
        {
            Margin = new Thickness(isActive ? 10 : 7, 6, 6, 6)
        };

        var actions = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        DockPanel.SetDock(actions, Dock.Right);

        var btnShuffle = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Shuffle, 13.5, 1.85),
            26,
            "Перемешать и включить",
            () => _ = _engine.PlayPlaylistAsync(pl, shuffle: true),
            cornerRadius: 7);
        actions.Children.Add(btnShuffle);

        if (pl.IsCustom)
        {
            var btnDel = UiParts.MakeGhostIconButton(
                YtIcons.Stroke(YtIcons.Trash, 13.5, 1.85),
                26,
                "Удалить из сохранённых",
                () => _engine.RemoveCustomPlaylist(pl.Id),
                cornerRadius: 7,
                dangerHover: true);
            btnDel.Margin = new Thickness(2, 0, 0, 0);
            actions.Children.Add(btnDel);
        }
        dock.Children.Add(actions);

        var iconTile = new Border
        {
            Width = 32,
            Height = 32,
            CornerRadius = new CornerRadius(8),
            Margin = new Thickness(0, 0, 10, 0),
            VerticalAlignment = VerticalAlignment.Center,
            Child = YtIcons.StrokeResource(
                YtIcons.ResolvePlaylistIconPath(pl.Badge, pl.IsCustom),
                15.5,
                isActive ? "Overlay.Accent.Glow" : "Overlay.Text.Secondary",
                1.85)
        };
        iconTile.SetResourceReference(Border.BackgroundProperty, isActive ? "Overlay.Accent.Soft" : "Overlay.Surface.Base");
        DockPanel.SetDock(iconTile, Dock.Left);
        dock.Children.Add(iconTile);

        var texts = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 8, 0)
        };
        var titleTb = new TextBlock
        {
            Text = pl.Title,
            FontSize = 12.5,
            FontWeight = isActive ? FontWeights.SemiBold : FontWeights.Medium,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        titleTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        titleTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        texts.Children.Add(titleTb);

        if (!string.IsNullOrWhiteSpace(pl.Subtitle))
        {
            var subTb = new TextBlock
            {
                Text = pl.Subtitle,
                FontSize = 10.5,
                Margin = new Thickness(0, 1, 0, 0),
                TextTrimming = TextTrimming.CharacterEllipsis
            };
            subTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
            subTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
            texts.Children.Add(subTb);
        }
        dock.Children.Add(texts);

        return UiParts.CreateInteractiveRow(dock, isActive, e =>
        {
            if (e.OriginalSource is DependencyObject dep && FindParent<Button>(dep) != null)
                return;
            _ = _engine.PlayPlaylistAsync(pl, shuffle: false);
        });
    }

    private Border CreateTrackRow(YtTrackItem track, int displayNumber, bool isSearch)
    {
        var dock = new DockPanel
        {
            Margin = new Thickness(track.IsSelected ? 10 : 8, 6, 9, 6)
        };

        if (!string.IsNullOrWhiteSpace(track.Duration))
        {
            var dur = CreateTimestampText(track.Duration, 11);
            dur.VerticalAlignment = VerticalAlignment.Center;
            dur.Margin = new Thickness(8, 0, 0, 0);
            DockPanel.SetDock(dur, Dock.Right);
            dock.Children.Add(dur);
        }

        UIElement lead;
        if (track.IsSelected)
        {
            lead = YtIcons.FilledResource(YtIcons.PlayFilled, 12, "Overlay.Accent.Glow");
        }
        else if (isSearch)
        {
            lead = YtIcons.StrokeResource(
                track.BrowseType == "playlist" ? YtIcons.Disc : YtIcons.MusicNote,
                14,
                "Overlay.Text.Secondary",
                1.85);
        }
        else
        {
            var idxTb = CreateTimestampText(displayNumber.ToString(), 11);
            idxTb.HorizontalAlignment = HorizontalAlignment.Center;
            idxTb.VerticalAlignment = VerticalAlignment.Center;
            lead = idxTb;
        }

        var leadBox = new Border
        {
            Width = 22,
            Margin = new Thickness(0, 0, 8, 0),
            VerticalAlignment = VerticalAlignment.Center,
            Child = lead
        };
        DockPanel.SetDock(leadBox, Dock.Left);
        dock.Children.Add(leadBox);

        var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        var titleTb = new TextBlock
        {
            Text = track.Title,
            FontSize = 12,
            FontWeight = track.IsSelected ? FontWeights.SemiBold : FontWeights.Medium,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        titleTb.SetResourceReference(TextBlock.ForegroundProperty, track.IsSelected ? "Overlay.Accent.Glow" : "Overlay.Text.Primary");
        titleTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        info.Children.Add(titleTb);

        if (!string.IsNullOrWhiteSpace(track.Artist))
        {
            var artistTb = new TextBlock
            {
                Text = track.Artist,
                FontSize = 10.5,
                Margin = new Thickness(0, 1, 0, 0),
                TextTrimming = TextTrimming.CharacterEllipsis
            };
            artistTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
            artistTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
            info.Children.Add(artistTb);
        }
        dock.Children.Add(info);

        return UiParts.CreateInteractiveRow(dock, track.IsSelected, _e =>
        {
            if (isSearch)
                _ = _engine.PlaySearchResultAsync(track);
            else
                _ = _engine.PlayQueueItemAsync(track);
        }, cornerRadius: 9);
    }

    private static StackPanel CreateEmptyState(string iconPath, string heading, string subtitle)
    {
        var stack = new StackPanel
        {
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(16, 22, 16, 16)
        };

        var iconWrap = new Border
        {
            Width = 40,
            Height = 40,
            CornerRadius = new CornerRadius(12),
            HorizontalAlignment = HorizontalAlignment.Center,
            Margin = new Thickness(0, 0, 0, 10),
            Child = YtIcons.StrokeResource(iconPath, 19, "Overlay.Text.Muted", 1.75)
        };
        iconWrap.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Base");

        var titleTb = new TextBlock
        {
            Text = heading,
            FontSize = 12.5,
            FontWeight = FontWeights.SemiBold,
            TextAlignment = TextAlignment.Center
        };
        titleTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        titleTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        var subTb = new TextBlock
        {
            Text = subtitle,
            FontSize = 11,
            TextWrapping = TextWrapping.Wrap,
            TextAlignment = TextAlignment.Center,
            Margin = new Thickness(0, 4, 0, 0),
            MaxWidth = 240
        };
        subTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Muted");
        subTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        stack.Children.Add(iconWrap);
        stack.Children.Add(titleTb);
        stack.Children.Add(subTb);
        return stack;
    }

    private static T? FindParent<T>(DependencyObject? child) where T : DependencyObject
    {
        while (child != null)
        {
            if (child is T found) return found;
            child = VisualTreeHelper.GetParent(child);
        }
        return null;
    }
}
