using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using GridOverlay.YtMusicPlugin.Engine;
using GridOverlay.YtMusicPlugin.Models;

namespace GridOverlay.YtMusicPlugin.UI;

/// <summary>
/// Full-featured YouTube Music board widget supporting 4 distinct visual designs
/// with instant switching, playlist/queue/search management, live cover art,
/// smooth progress seeking, and per-tile persisted style state.
/// </summary>
public sealed class YtMusicWidgetView : Border
{
    private readonly YtMusicEngine _engine;
    private readonly IDictionary<string, string> _tileState;
    private readonly Action _saveState;

    private YtPlayerDesignStyle _style;
    private string _activeTab; // "playlists" | "queue" | "search"
    private bool _showAddPlaylistForm;
    private bool _compactDrawerExpanded;
    private bool _vinylDrawerExpanded = true;
    private bool _appleDrawerExpanded;
    private bool _isCollapsedToCompact;
    private double? _savedExpandedCardHeight;

    // Live references updated on state ticks (avoid rebuilding whole visual tree)
    private TextBlock? _titleText;
    private TextBlock? _artistText;
    private TextBlock? _statusText;
    private TextBlock? _elapsedText;
    private TextBlock? _durationText;
    private Button? _playPauseBtn;
    private bool _playPauseUsesVectorGlyph;
    private bool? _lastVectorPlayState;
    private Button? _likeBtn;
    private Button? _dislikeBtn;
    private Button? _shuffleBtn;
    private Button? _repeatBtn;
    private Button? _muteBtn;
    private Button? _signInBtn;
    private Slider? _seekSlider;
    private Slider? _volumeSlider;
    private Image? _coverImage;
    private Image? _backdropArtImage;
    private TextBlock? _coverPlaceholder;
    private UiParts.EqualizerControl? _equalizer;
    private ComboBox? _compactPlaylistCombo;

    // Vinyl-specific animation state
    private RotateTransform? _vinylSpinTransform;
    private RotateTransform? _tonearmTransform;
    private DispatcherTimer? _vinylTimer;
    private double _vinylAngle;

    // Drawer / list references + change-detection hashes to keep scroll position stable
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
    private string _lastComboSignature = string.Empty;

    private bool _isUserSeeking;
    private bool _suppressVolumeEvents;
    private bool _suppressComboEvents;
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

        _style = UiParts.ParseStyle(
            tileState.TryGetValue("style", out var s) ? s : null,
            defaultStyle);
        _activeTab = tileState.TryGetValue("tab", out var t) && !string.IsNullOrWhiteSpace(t)
            ? t
            : "playlists";
        _isCollapsedToCompact = tileState.TryGetValue("compact", out var c) &&
                                string.Equals(c, "true", StringComparison.OrdinalIgnoreCase);

        Background = Brushes.Transparent;
        ClipToBounds = true;

        Loaded += OnLoaded;
        Unloaded += OnUnloaded;

        BuildCurrentDesign();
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
        ApplyState(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
        if (_isCollapsedToCompact)
            Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => ApplyParentCardCompactHeight(compact: true));
    }

    private void OnUnloaded(object sender, RoutedEventArgs e)
    {
        if (_isSubscribed)
        {
            _engine.StateChanged -= OnEngineStateChanged;
            _engine.ArtworkChanged -= OnEngineArtworkChanged;
            _isSubscribed = false;
        }
        StopVinylTimer();
        _equalizer?.SetPlaying(false);
    }

    private void SwitchStyle(YtPlayerDesignStyle next)
    {
        if (_style == next && !_isCollapsedToCompact) return;
        _isCollapsedToCompact = false;
        _tileState["compact"] = "false";
        _style = next;
        _tileState["style"] = next.ToString();
        _saveState();
        ApplyParentCardCompactHeight(compact: false);
        BuildCurrentDesign();
        ApplyState(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
    }

    private void SetCollapsedToCompact(bool compact)
    {
        if (_isCollapsedToCompact == compact) return;
        _isCollapsedToCompact = compact;
        _tileState["compact"] = compact ? "true" : "false";
        _saveState();
        ApplyParentCardCompactHeight(compact);
        BuildCurrentDesign();
        ApplyState(_engine.State);
        ApplyArtwork(_engine.CurrentArtwork);
    }

    private void ApplyParentCardCompactHeight(bool compact)
    {
        // Walk up to GridOverlay's outer tile Border card (has explicit Height for free/custom-sized tiles)
        var card = FindTileCardBorder();
        if (card == null) return;

        if (compact)
        {
            if (!double.IsNaN(card.Height) && card.Height > 175)
            {
                _savedExpandedCardHeight = card.Height;
                _tileState["expandedH"] = Math.Round(card.Height).ToString(System.Globalization.CultureInfo.InvariantCulture);
            }
            if (!double.IsNaN(card.Height))
                card.Height = 154;
        }
        else
        {
            double? restore = _savedExpandedCardHeight;
            if (!restore.HasValue &&
                _tileState.TryGetValue("expandedH", out var rawH) &&
                double.TryParse(rawH, System.Globalization.NumberStyles.Float, System.Globalization.CultureInfo.InvariantCulture, out var parsedH) &&
                parsedH > 175)
            {
                restore = parsedH;
            }
            if (!double.IsNaN(card.Height))
                card.Height = restore ?? (_style == YtPlayerDesignStyle.AppleCard ? 295 : 360);
        }
    }

    private Border? FindTileCardBorder()
    {
        // Visual tree in OverlayWindow: Border(card) -> Grid(outerGrid) -> Grid(layout) -> YtMusicWidgetView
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
    }

    private void ResetBindings()
    {
        StopVinylTimer();
        _titleText = null;
        _artistText = null;
        _statusText = null;
        _elapsedText = null;
        _durationText = null;
        _playPauseBtn = null;
        _playPauseUsesVectorGlyph = false;
        _lastVectorPlayState = null;
        _likeBtn = null;
        _dislikeBtn = null;
        _shuffleBtn = null;
        _repeatBtn = null;
        _muteBtn = null;
        _signInBtn = null;
        _seekSlider = null;
        _volumeSlider = null;
        _coverImage = null;
        _backdropArtImage = null;
        _coverPlaceholder = null;
        _equalizer = null;
        _compactPlaylistCombo = null;
        _vinylSpinTransform = null;
        _tonearmTransform = null;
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
        _lastComboSignature = string.Empty;
    }

    private void BuildCurrentDesign()
    {
        ResetBindings();

        if (_isCollapsedToCompact && _style != YtPlayerDesignStyle.CompactCapsule)
        {
            Child = BuildCompactCapsuleDesign(canExpandBack: true);
            return;
        }

        Child = _style switch
        {
            YtPlayerDesignStyle.CompactCapsule => BuildCompactCapsuleDesign(canExpandBack: false),
            YtPlayerDesignStyle.VinylStudio => BuildVinylStudioDesign(),
            YtPlayerDesignStyle.NeonSplitDeck => BuildNeonSplitDeckDesign(),
            YtPlayerDesignStyle.AppleCard => BuildAppleCardDesign(),
            _ => BuildGlassDeckDesign()
        };
    }

    // =========================================================================
    // DESIGN 1: GLASS DECK (Frosted ambient cover art + full controls + drawer)
    // =========================================================================
    private UIElement BuildGlassDeckDesign()
    {
        var accent = UiParts.BrushFromHex("#FF2D55");
        var accentSoft = UiParts.BrushFromHex("#33FF2D55");
        var surfaceSoft = UiParts.BrushFromHex("#24FFFFFF");
        var borderSoft = UiParts.BrushFromHex("#33FFFFFF");

        var outer = new Grid();

        // Blurred ambient album-art glow background
        _backdropArtImage = new Image
        {
            Stretch = Stretch.UniformToFill,
            Opacity = 0.24,
            IsHitTestVisible = false,
            Effect = new BlurEffect { Radius = 36 }
        };
        outer.Children.Add(_backdropArtImage);

        var scrim = new Border
        {
            IsHitTestVisible = false,
            Background = new LinearGradientBrush(
                Color.FromArgb(145, 16, 10, 28),
                Color.FromArgb(232, 12, 8, 22),
                90)
        };
        outer.Children.Add(scrim);

        var root = new Grid { Margin = new Thickness(11, 8, 11, 9) };
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Top mini bar
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Cover + Meta
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Seek bar
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Transport + Volume
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // Drawer

        // Row 0: Top status + Style Switcher + WebView button
        var topDock = new DockPanel { Margin = new Thickness(0, 0, 0, 7) };
        var topRight = CreateTopActionStrip(accent, surfaceSoft, borderSoft);
        DockPanel.SetDock(topRight, Dock.Right);
        topDock.Children.Add(topRight);

        var brandStack = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        brandStack.Children.Add(new Ellipse
        {
            Width = 7,
            Height = 7,
            Fill = accent,
            Margin = new Thickness(0, 0, 6, 0),
            VerticalAlignment = VerticalAlignment.Center
        });
        _statusText = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 10.5,
            Foreground = UiParts.BrushFromHex("#CCB8B0D4"),
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        brandStack.Children.Add(_statusText);
        topDock.Children.Add(brandStack);

        Grid.SetRow(topDock, 0);
        root.Children.Add(topDock);

        // Row 1: Cover + Title/Artist + Like/Dislike
        var hero = new Grid { Margin = new Thickness(0, 0, 0, 8) };
        hero.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        hero.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        hero.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var (coverBox, coverImg, coverPh) = UiParts.CreateCoverBox(66, 66, 11, surfaceSoft, borderSoft, _engine.CurrentArtwork);
        _coverImage = coverImg;
        _coverPlaceholder = coverPh;
        Grid.SetColumn(coverBox, 0);
        hero.Children.Add(coverBox);

        var meta = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(11, 0, 8, 0)
        };
        _titleText = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 14.5,
            FontWeight = FontWeights.Bold,
            Foreground = UiParts.BrushFromHex("#F9F7FF"),
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        _artistText = new TextBlock
        {
            Text = "Выберите плейлист ниже",
            FontSize = 11.5,
            Foreground = UiParts.BrushFromHex("#C5B9E0"),
            Margin = new Thickness(0, 2, 0, 4),
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        _equalizer = new UiParts.EqualizerControl(5, 3, 12, accent, 2.5);
        meta.Children.Add(_titleText);
        meta.Children.Add(_artistText);
        meta.Children.Add(_equalizer);
        Grid.SetColumn(meta, 1);
        hero.Children.Add(meta);

        var likeStack = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        _likeBtn = UiParts.MakeRoundButton("👍", 28, 12, surfaceSoft, Brushes.White, borderSoft, "Нравится", () => _ = _engine.ToggleLikeAsync());
        _dislikeBtn = UiParts.MakeRoundButton("👎", 28, 12, surfaceSoft, Brushes.White, borderSoft, "Не нравится", () => _ = _engine.ToggleDislikeAsync());
        _dislikeBtn.Margin = new Thickness(4, 0, 0, 0);
        likeStack.Children.Add(_likeBtn);
        likeStack.Children.Add(_dislikeBtn);
        Grid.SetColumn(likeStack, 2);
        hero.Children.Add(likeStack);

        Grid.SetRow(hero, 1);
        root.Children.Add(hero);

        // Row 2: Seek bar
        var seekRow = CreateSeekRow(accent);
        seekRow.Margin = new Thickness(0, 0, 0, 6);
        Grid.SetRow(seekRow, 2);
        root.Children.Add(seekRow);

        // Row 3: Transport + Compact Volume
        var ctrlGrid = new Grid { Margin = new Thickness(0, 0, 0, 9) };
        ctrlGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        ctrlGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var transport = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        _shuffleBtn = UiParts.MakeRoundButton("🔀", 28, 11.5, surfaceSoft, Brushes.White, borderSoft, "Перемешать", () => _ = _engine.ToggleShuffleAsync());
        var prevBtn = UiParts.MakeRoundButton("⏮", 32, 13, surfaceSoft, Brushes.White, borderSoft, "Предыдущий трек", () => _ = _engine.PrevAsync());
        prevBtn.Margin = new Thickness(5, 0, 5, 0);
        _playPauseBtn = UiParts.MakeRoundButton("▶", 40, 16, accent, Brushes.White, UiParts.BrushFromHex("#66FFFFFF"), "Воспроизведение / Пауза", () => _ = _engine.PlayPauseAsync());
        var nextBtn = UiParts.MakeRoundButton("⏭", 32, 13, surfaceSoft, Brushes.White, borderSoft, "Следующий трек", () => _ = _engine.NextAsync());
        nextBtn.Margin = new Thickness(5, 0, 5, 0);
        _repeatBtn = UiParts.MakeRoundButton("🔁", 28, 11.5, surfaceSoft, Brushes.White, borderSoft, "Повтор", () => _ = _engine.CycleRepeatAsync());

        transport.Children.Add(_shuffleBtn);
        transport.Children.Add(prevBtn);
        transport.Children.Add(_playPauseBtn);
        transport.Children.Add(nextBtn);
        transport.Children.Add(_repeatBtn);
        Grid.SetColumn(transport, 0);
        ctrlGrid.Children.Add(transport);

        var volRow = CreateVolumeStrip(76, surfaceSoft, borderSoft);
        Grid.SetColumn(volRow, 1);
        ctrlGrid.Children.Add(volRow);

        Grid.SetRow(ctrlGrid, 3);
        root.Children.Add(ctrlGrid);

        // Row 4: Interactive Playlists / Queue / Search Drawer
        var drawer = CreateLibraryDrawer(accent, accentSoft, UiParts.BrushFromHex("#18FFFFFF"), borderSoft);
        Grid.SetRow(drawer, 4);
        root.Children.Add(drawer);

        outer.Children.Add(root);
        return outer;
    }

    private static readonly string SvgPlay = "M 6,4 L 20,12 L 6,20 Z";
    private static readonly string SvgPause = "M 5,4 H 10 V 20 H 5 Z M 14,4 H 19 V 20 H 14 Z";
    private static readonly string SvgRewind = "M 11,12 L 21,6 V 18 Z M 2,12 L 12,6 V 18 Z";
    private static readonly string SvgForward = "M 13,12 L 3,6 V 18 Z M 22,12 L 12,6 V 18 Z";
    private static readonly string SvgVolLow = "M 4,9 H 8 L 13,5 V 19 L 8,15 H 4 Z";
    private static readonly string SvgVolHigh = "M 3,9 H 7 L 12,5 V 19 L 7,15 H 3 Z M 15.5,8.5 C 17.2,10.2 17.2,13.8 15.5,15.5 L 14.3,14.3 C 15.4,13.1 15.4,10.9 14.3,9.7 Z M 18.2,6 C 21.1,9.2 21.1,14.8 18.2,18 L 17,16.8 C 19.2,14.2 19.2,9.8 17,7.2 Z";
    private static readonly string SvgAirPlay = "M 12,3 C 7.03,3 3,7.03 3,12 C 3,14.95 4.42,17.56 6.62,19.2 L 7.8,17.6 C 6.08,16.32 5,14.29 5,12 C 5,8.13 8.13,5 12,5 C 15.87,5 19,8.13 19,12 C 19,14.29 17.92,16.32 16.2,17.6 L 17.38,19.2 C 19.58,17.56 21,14.95 21,12 C 21,7.03 16.97,3 12,3 Z M 12,7 C 9.24,7 7,9.24 7,12 C 7,13.78 7.93,15.34 9.33,16.23 L 10.4,14.55 C 9.55,14.01 9,13.07 9,12 C 9,10.34 10.34,9 12,9 C 13.66,9 15,10.34 15,12 C 15,13.07 14.45,14.01 13.6,14.55 L 14.67,16.23 C 16.07,15.34 17,13.78 17,12 C 17,9.24 14.76,7 12,7 Z M 12,11 C 11.45,11 11,11.45 11,12 C 11,12.55 11.45,13 12,13 C 12.55,13 13,12.55 13,12 C 13,11.45 12.55,11 12,11 Z M 12,14.5 L 8.5,20.5 H 15.5 Z";

    // =========================================================================
    // DESIGN 2: COMPACT CAPSULE (Ultra-sleek HUD bar with inline playlist switch)
    // =========================================================================
    private UIElement BuildCompactCapsuleDesign(bool canExpandBack = false)
    {
        var accent = UiParts.BrushFromHex("#FF2D55");
        var surfaceSoft = UiParts.BrushFromHex("#22FFFFFF");
        var borderSoft = UiParts.BrushFromHex("#38FFFFFF");

        var outer = new Border
        {
            Background = new LinearGradientBrush(
                Color.FromArgb(228, 20, 14, 34),
                Color.FromArgb(236, 13, 10, 24),
                0),
            Padding = new Thickness(10, 8, 10, 8)
        };

        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });

        // Top compact strip
        var strip = new Grid();
        strip.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        strip.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        strip.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        // Cover art with live equalizer overlay
        var coverWrap = new Grid { VerticalAlignment = VerticalAlignment.Center };
        var (coverBox, coverImg, coverPh) = UiParts.CreateCoverBox(58, 58, 10, surfaceSoft, borderSoft, _engine.CurrentArtwork);
        _coverImage = coverImg;
        _coverPlaceholder = coverPh;
        coverWrap.Children.Add(coverBox);

        var eqBadge = new Border
        {
            Background = UiParts.BrushFromHex("#BB0D0916"),
            CornerRadius = new CornerRadius(5),
            Padding = new Thickness(4, 2, 4, 2),
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 3, 3)
        };
        _equalizer = new UiParts.EqualizerControl(3, 2.5, 9, accent, 2);
        eqBadge.Child = _equalizer;
        coverWrap.Children.Add(eqBadge);

        Grid.SetColumn(coverWrap, 0);
        strip.Children.Add(coverWrap);

        // Center: Title + Artist + Seek + Quick Playlist ComboBox
        var center = new StackPanel
        {
            Margin = new Thickness(10, 0, 10, 0),
            VerticalAlignment = VerticalAlignment.Center
        };

        var titleLine = new DockPanel();
        _likeBtn = UiParts.MakeRoundButton("👍", 22, 10.5, surfaceSoft, Brushes.White, borderSoft, "Нравится", () => _ = _engine.ToggleLikeAsync());
        DockPanel.SetDock(_likeBtn, Dock.Right);
        titleLine.Children.Add(_likeBtn);

        _titleText = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 13,
            FontWeight = FontWeights.Bold,
            Foreground = UiParts.BrushFromHex("#FAF8FF"),
            TextTrimming = TextTrimming.CharacterEllipsis,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 6, 0)
        };
        titleLine.Children.Add(_titleText);
        center.Children.Add(titleLine);

        _artistText = new TextBlock
        {
            Text = "Быстрый выбор плейлиста ↓",
            FontSize = 11,
            Foreground = UiParts.BrushFromHex("#B9AED6"),
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(0, 1, 0, 3)
        };
        center.Children.Add(_artistText);

        var seekRow = CreateSeekRow(accent, compact: true);
        center.Children.Add(seekRow);

        // Inline Quick Playlist Selector + Queue Drawer toggle
        var quickRow = new Grid { Margin = new Thickness(0, 4, 0, 0) };
        quickRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        quickRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        _compactPlaylistCombo = new ComboBox
        {
            Height = 23,
            FontSize = 11,
            ToolTip = "Быстрое переключение плейлиста YouTube Music"
        };
        _compactPlaylistCombo.SelectionChanged += (_, _) =>
        {
            if (_suppressComboEvents) return;
            if (_compactPlaylistCombo.SelectedItem is ComboBoxItem cbi && cbi.Tag is YtPlaylistItem pl)
                _ = _engine.PlayPlaylistAsync(pl);
        };
        Grid.SetColumn(_compactPlaylistCombo, 0);
        quickRow.Children.Add(_compactPlaylistCombo);

        var btnToggleQueue = UiParts.MakePillButton(
            _compactDrawerExpanded ? "▴" : "☰",
            surfaceSoft,
            Brushes.White,
            borderSoft,
            "Раскрыть / скрыть список треков и плейлистов",
            () =>
            {
                _compactDrawerExpanded = !_compactDrawerExpanded;
                BuildCurrentDesign();
                ApplyState(_engine.State);
                ApplyArtwork(_engine.CurrentArtwork);
            },
            fontSize: 10.5,
            padding: new Thickness(7, 2, 7, 2));
        btnToggleQueue.Margin = new Thickness(5, 0, 0, 0);
        Grid.SetColumn(btnToggleQueue, 1);
        quickRow.Children.Add(btnToggleQueue);

        center.Children.Add(quickRow);

        Grid.SetColumn(center, 1);
        strip.Children.Add(center);

        // Right: Transport + mini actions
        var rightStack = new StackPanel { VerticalAlignment = VerticalAlignment.Center };

        var transport = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = HorizontalAlignment.Right
        };
        var prevBtn = UiParts.MakeRoundButton("⏮", 28, 12, surfaceSoft, Brushes.White, borderSoft, "Предыдущий", () => _ = _engine.PrevAsync());
        _playPauseBtn = UiParts.MakeRoundButton("▶", 36, 15, accent, Brushes.White, UiParts.BrushFromHex("#55FFFFFF"), "Пауза / Плей", () => _ = _engine.PlayPauseAsync());
        _playPauseBtn.Margin = new Thickness(4, 0, 4, 0);
        var nextBtn = UiParts.MakeRoundButton("⏭", 28, 12, surfaceSoft, Brushes.White, borderSoft, "Следующий", () => _ = _engine.NextAsync());

        transport.Children.Add(prevBtn);
        transport.Children.Add(_playPauseBtn);
        transport.Children.Add(nextBtn);
        rightStack.Children.Add(transport);

        var miniTools = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = HorizontalAlignment.Right,
            Margin = new Thickness(0, 6, 0, 0)
        };
        _muteBtn = UiParts.MakeRoundButton("🔊", 24, 11, surfaceSoft, Brushes.White, borderSoft, "Звук", () => _ = _engine.ToggleMuteAsync());
        if (canExpandBack)
        {
            var expandBtn = UiParts.MakePillButton(
                "▾ Развернуть",
                accent,
                Brushes.White,
                null,
                "Развернуть виджет обратно в полный режим",
                () => SetCollapsedToCompact(false),
                fontSize: 10,
                padding: new Thickness(7, 2, 7, 2));
            expandBtn.Margin = new Thickness(4, 0, 4, 0);
            miniTools.Children.Add(_muteBtn);
            miniTools.Children.Add(expandBtn);
        }
        else
        {
            var styleBtn = UiParts.MakePillButton(
                $"🎨 {UiParts.StyleDisplayName(_style)}",
                surfaceSoft,
                UiParts.BrushFromHex("#E4D8FF"),
                borderSoft,
                "Сменить дизайн виджета",
                () => SwitchStyle(UiParts.NextStyle(_style)),
                fontSize: 10,
                padding: new Thickness(6, 2, 6, 2));
            styleBtn.Margin = new Thickness(4, 0, 4, 0);
            miniTools.Children.Add(_muteBtn);
            miniTools.Children.Add(styleBtn);
        }

        _signInBtn = UiParts.MakeRoundButton("🌐", 24, 11, surfaceSoft, Brushes.White, borderSoft, "Открыть окно YouTube Music (вход в аккаунт)", () => _engine.OpenInteractiveWindow());
        miniTools.Children.Add(_signInBtn);
        rightStack.Children.Add(miniTools);

        Grid.SetColumn(rightStack, 2);
        strip.Children.Add(rightStack);

        Grid.SetRow(strip, 0);
        root.Children.Add(strip);

        // Optional expandable drawer underneath when toggled
        if (_compactDrawerExpanded)
        {
            var drawer = CreateLibraryDrawer(accent, UiParts.BrushFromHex("#33FF2D55"), UiParts.BrushFromHex("#18FFFFFF"), borderSoft);
            drawer.Margin = new Thickness(0, 8, 0, 0);
            Grid.SetRow(drawer, 1);
            root.Children.Add(drawer);
        }

        outer.Child = root;
        return outer;
    }

    // =========================================================================
    // DESIGN 3: VINYL STUDIO (Spinning Turntable + Tonearm + Hi-Fi Deck)
    // =========================================================================
    private UIElement BuildVinylStudioDesign()
    {
        var accent = UiParts.BrushFromHex("#F43F5E");
        var gold = UiParts.BrushFromHex("#F59E0B");
        var surfaceSoft = UiParts.BrushFromHex("#24F59E0B");
        var borderSoft = UiParts.BrushFromHex("#44F59E0B");

        var outer = new Border
        {
            Background = new RadialGradientBrush(
                Color.FromArgb(240, 38, 20, 30),
                Color.FromArgb(245, 13, 10, 18))
            {
                GradientOrigin = new Point(0.5, 0.25),
                Center = new Point(0.5, 0.25),
                RadiusX = 0.85,
                RadiusY = 0.85
            },
            Padding = new Thickness(12, 8, 12, 10)
        };

        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Top bar
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Turntable
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Title/Seek/Controls
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // Drawer

        // Row 0: Header
        var topDock = new DockPanel { Margin = new Thickness(0, 0, 0, 4) };
        var topRight = CreateTopActionStrip(accent, UiParts.BrushFromHex("#24FFFFFF"), borderSoft);
        DockPanel.SetDock(topRight, Dock.Right);
        topDock.Children.Add(topRight);

        _statusText = new TextBlock
        {
            Text = "VINYL STUDIO • YT MUSIC",
            FontSize = 10,
            FontWeight = FontWeights.SemiBold,
            Foreground = gold,
            VerticalAlignment = VerticalAlignment.Center
        };
        topDock.Children.Add(_statusText);
        Grid.SetRow(topDock, 0);
        root.Children.Add(topDock);

        // Row 1: Spinning Vinyl Disc + Tonearm
        var turntableHost = new Grid
        {
            Width = 176,
            Height = 136,
            HorizontalAlignment = HorizontalAlignment.Center,
            Margin = new Thickness(0, 2, 0, 6)
        };

        // Spinning disc container (126x126)
        _vinylSpinTransform = new RotateTransform(_vinylAngle, 63, 63);
        var disc = new Grid
        {
            Width = 126,
            Height = 126,
            HorizontalAlignment = HorizontalAlignment.Left,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(12, 0, 0, 0),
            RenderTransform = _vinylSpinTransform
        };

        // Outer vinyl platter
        disc.Children.Add(new Ellipse
        {
            Fill = new RadialGradientBrush(Color.FromRgb(32, 30, 38), Color.FromRgb(12, 11, 16)),
            Stroke = UiParts.BrushFromHex("#44F59E0B"),
            StrokeThickness = 1.4
        });
        // Concentric vinyl grooves
        foreach (double margin in new[] { 10.0, 18.0, 26.0 })
        {
            disc.Children.Add(new Ellipse
            {
                Margin = new Thickness(margin),
                Stroke = UiParts.BrushFromHex("#1EFFFFFF"),
                StrokeThickness = 0.8
            });
        }

        // Center circular album cover label
        var (labelBorder, coverImg, coverPh) = UiParts.CreateCoverBox(54, 54, 27, UiParts.BrushFromHex("#33F43F5E"), gold, _engine.CurrentArtwork);
        _coverImage = coverImg;
        _coverPlaceholder = coverPh;
        disc.Children.Add(labelBorder);

        // Metallic spindle center
        disc.Children.Add(new Ellipse
        {
            Width = 10,
            Height = 10,
            Fill = UiParts.BrushFromHex("#14101A"),
            Stroke = gold,
            StrokeThickness = 1.6
        });

        turntableHost.Children.Add(disc);

        // Stylized Pivoting Tonearm on the right
        _tonearmTransform = new RotateTransform(4, 10, 10);
        var tonearm = new Canvas
        {
            Width = 36,
            Height = 110,
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness(0, 10, 6, 0),
            RenderTransform = _tonearmTransform
        };
        var pivot = new Ellipse
        {
            Width = 18,
            Height = 18,
            Fill = UiParts.BrushFromHex("#2E263B"),
            Stroke = gold,
            StrokeThickness = 1.8
        };
        Canvas.SetLeft(pivot, 1);
        Canvas.SetTop(pivot, 1);
        var armBar = new Border
        {
            Width = 3.5,
            Height = 76,
            CornerRadius = new CornerRadius(2),
            Background = UiParts.BrushFromHex("#E2D6F3")
        };
        Canvas.SetLeft(armBar, 8.2);
        Canvas.SetTop(armBar, 14);
        var headShell = new Border
        {
            Width = 9,
            Height = 15,
            CornerRadius = new CornerRadius(2),
            Background = accent
        };
        Canvas.SetLeft(headShell, 5.5);
        Canvas.SetTop(headShell, 84);
        tonearm.Children.Add(armBar);
        tonearm.Children.Add(headShell);
        tonearm.Children.Add(pivot);

        turntableHost.Children.Add(tonearm);
        Grid.SetRow(turntableHost, 1);
        root.Children.Add(turntableHost);

        // Row 2: Centered Metadata + Seek + Hi-Fi Transport
        var metaBlock = new StackPanel { Margin = new Thickness(0, 0, 0, 7) };
        _titleText = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 14,
            FontWeight = FontWeights.Bold,
            Foreground = UiParts.BrushFromHex("#FFF7ED"),
            HorizontalAlignment = HorizontalAlignment.Center,
            TextAlignment = TextAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        _artistText = new TextBlock
        {
            Text = "Поставьте пластинку из плейлистов ниже",
            FontSize = 11,
            Foreground = UiParts.BrushFromHex("#D6B8A8"),
            HorizontalAlignment = HorizontalAlignment.Center,
            TextAlignment = TextAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(0, 2, 0, 6)
        };
        metaBlock.Children.Add(_titleText);
        metaBlock.Children.Add(_artistText);
        metaBlock.Children.Add(CreateSeekRow(gold));

        var transport = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = HorizontalAlignment.Center,
            Margin = new Thickness(0, 6, 0, 4)
        };
        _shuffleBtn = UiParts.MakeRoundButton("🔀", 28, 11, surfaceSoft, Brushes.White, borderSoft, "Перемешать", () => _ = _engine.ToggleShuffleAsync());
        var prevBtn = UiParts.MakeRoundButton("⏮", 32, 13, surfaceSoft, Brushes.White, borderSoft, "Предыдущий", () => _ = _engine.PrevAsync());
        prevBtn.Margin = new Thickness(6, 0, 6, 0);
        _playPauseBtn = UiParts.MakeRoundButton("▶", 42, 17, accent, Brushes.White, gold, "Воспроизведение / Пауза", () => _ = _engine.PlayPauseAsync());
        var nextBtn = UiParts.MakeRoundButton("⏭", 32, 13, surfaceSoft, Brushes.White, borderSoft, "Следующий", () => _ = _engine.NextAsync());
        nextBtn.Margin = new Thickness(6, 0, 6, 0);
        _likeBtn = UiParts.MakeRoundButton("👍", 28, 11.5, surfaceSoft, Brushes.White, borderSoft, "Нравится", () => _ = _engine.ToggleLikeAsync());

        transport.Children.Add(_shuffleBtn);
        transport.Children.Add(prevBtn);
        transport.Children.Add(_playPauseBtn);
        transport.Children.Add(nextBtn);
        transport.Children.Add(_likeBtn);
        metaBlock.Children.Add(transport);

        var bottomBar = new DockPanel { Margin = new Thickness(0, 2, 0, 0) };
        var toggleDrawerBtn = UiParts.MakePillButton(
            _vinylDrawerExpanded ? "▾ Плейлисты" : "▸ Плейлисты",
            surfaceSoft,
            gold,
            borderSoft,
            "Показать / скрыть плейлисты и очередь",
            () =>
            {
                _vinylDrawerExpanded = !_vinylDrawerExpanded;
                BuildCurrentDesign();
                ApplyState(_engine.State);
                ApplyArtwork(_engine.CurrentArtwork);
            },
            fontSize: 10.5);
        DockPanel.SetDock(toggleDrawerBtn, Dock.Left);
        bottomBar.Children.Add(toggleDrawerBtn);

        var volStrip = CreateVolumeStrip(92, surfaceSoft, borderSoft);
        volStrip.HorizontalAlignment = HorizontalAlignment.Right;
        bottomBar.Children.Add(volStrip);
        metaBlock.Children.Add(bottomBar);

        Grid.SetRow(metaBlock, 2);
        root.Children.Add(metaBlock);

        // Row 3: Collapsible drawer
        if (_vinylDrawerExpanded)
        {
            var drawer = CreateLibraryDrawer(accent, UiParts.BrushFromHex("#36F43F5E"), UiParts.BrushFromHex("#1C0C0814"), borderSoft);
            Grid.SetRow(drawer, 3);
            root.Children.Add(drawer);
        }

        outer.Child = root;

        StartVinylTimerIfNeeded();
        return outer;
    }

    // =========================================================================
    // DESIGN 4: NEON SPLIT DECK (2-Column Pro Dashboard + Spectrum + Always-On Lists)
    // =========================================================================
    private UIElement BuildNeonSplitDeckDesign()
    {
        var neonPink = UiParts.BrushFromHex("#FF2A6D");
        var neonCyan = UiParts.BrushFromHex("#05D9E8");
        var panelBg = UiParts.BrushFromHex("#CC090B16");
        var cardBg = UiParts.BrushFromHex("#2205D9E8");
        var cyanBorder = UiParts.BrushFromHex("#5505D9E8");
        var pinkSoft = UiParts.BrushFromHex("#33FF2A6D");

        var outer = new Border
        {
            Background = new LinearGradientBrush(
                Color.FromArgb(242, 8, 10, 22),
                Color.FromArgb(246, 17, 9, 28),
                35),
            Padding = new Thickness(11, 8, 11, 10)
        };

        var main = new Grid();
        main.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        main.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });

        // Top cyber bar
        var topDock = new DockPanel { Margin = new Thickness(0, 0, 0, 8) };
        var topRight = CreateTopActionStrip(neonPink, UiParts.BrushFromHex("#1E05D9E8"), cyanBorder);
        DockPanel.SetDock(topRight, Dock.Right);
        topDock.Children.Add(topRight);

        var statusPill = new Border
        {
            Background = UiParts.BrushFromHex("#2205D9E8"),
            BorderBrush = cyanBorder,
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(6),
            Padding = new Thickness(7, 2, 8, 2),
            HorizontalAlignment = HorizontalAlignment.Left
        };
        _statusText = new TextBlock
        {
            Text = "⚡ NEON DECK • YT MUSIC",
            FontSize = 10,
            FontWeight = FontWeights.Bold,
            Foreground = neonCyan
        };
        statusPill.Child = _statusText;
        topDock.Children.Add(statusPill);

        Grid.SetRow(topDock, 0);
        main.Children.Add(topDock);

        // 2-Column Split Body
        var split = new Grid();
        split.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1.05, GridUnitType.Star) });
        split.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(10) });
        split.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1.2, GridUnitType.Star) });

        // LEFT COLUMN: Now Playing Card
        var leftCard = new Border
        {
            Background = panelBg,
            BorderBrush = UiParts.BrushFromHex("#55FF2A6D"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(11),
            Padding = new Thickness(11, 10, 11, 10)
        };

        var leftStack = new Grid();
        leftStack.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        leftStack.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
        leftStack.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        leftStack.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        leftStack.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        // Cover + Equalizer
        var artRow = new Grid { Margin = new Thickness(0, 0, 0, 8) };
        artRow.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        artRow.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var (coverBox, coverImg, coverPh) = UiParts.CreateCoverBox(78, 78, 10, pinkSoft, neonPink, _engine.CurrentArtwork);
        _coverImage = coverImg;
        _coverPlaceholder = coverPh;
        Grid.SetColumn(coverBox, 0);
        artRow.Children.Add(coverBox);

        var rightArtStack = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(10, 0, 0, 0)
        };
        _equalizer = new UiParts.EqualizerControl(8, 4.5, 32, neonCyan, 3);
        rightArtStack.Children.Add(_equalizer);

        var likeStrip = new StackPanel { Orientation = Orientation.Horizontal, Margin = new Thickness(0, 8, 0, 0) };
        _likeBtn = UiParts.MakeRoundButton("👍", 26, 11, cardBg, Brushes.White, cyanBorder, "Нравится", () => _ = _engine.ToggleLikeAsync());
        _dislikeBtn = UiParts.MakeRoundButton("👎", 26, 11, cardBg, Brushes.White, cyanBorder, "Не нравится", () => _ = _engine.ToggleDislikeAsync());
        _dislikeBtn.Margin = new Thickness(5, 0, 0, 0);
        likeStrip.Children.Add(_likeBtn);
        likeStrip.Children.Add(_dislikeBtn);
        rightArtStack.Children.Add(likeStrip);

        Grid.SetColumn(rightArtStack, 1);
        artRow.Children.Add(rightArtStack);

        Grid.SetRow(artRow, 0);
        leftStack.Children.Add(artRow);

        // Title & Artist
        var meta = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 0, 6) };
        _titleText = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 14.5,
            FontWeight = FontWeights.Bold,
            Foreground = Brushes.White,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        _artistText = new TextBlock
        {
            Text = "Выберите плейлист справа →",
            FontSize = 11.5,
            Foreground = neonCyan,
            Margin = new Thickness(0, 2, 0, 0),
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        meta.Children.Add(_titleText);
        meta.Children.Add(_artistText);
        Grid.SetRow(meta, 1);
        leftStack.Children.Add(meta);

        // Seek row
        var seekRow = CreateSeekRow(neonPink);
        seekRow.Margin = new Thickness(0, 0, 0, 6);
        Grid.SetRow(seekRow, 2);
        leftStack.Children.Add(seekRow);

        // Transport
        var transport = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = HorizontalAlignment.Center,
            Margin = new Thickness(0, 0, 0, 8)
        };
        _shuffleBtn = UiParts.MakeRoundButton("🔀", 28, 11, cardBg, Brushes.White, cyanBorder, "Перемешать", () => _ = _engine.ToggleShuffleAsync());
        var prevBtn = UiParts.MakeRoundButton("⏮", 32, 13, cardBg, Brushes.White, cyanBorder, "Предыдущий", () => _ = _engine.PrevAsync());
        prevBtn.Margin = new Thickness(5, 0, 5, 0);
        _playPauseBtn = UiParts.MakeRoundButton("▶", 42, 16, neonPink, Brushes.White, neonCyan, "Воспроизведение / Пауза", () => _ = _engine.PlayPauseAsync());
        var nextBtn = UiParts.MakeRoundButton("⏭", 32, 13, cardBg, Brushes.White, cyanBorder, "Следующий", () => _ = _engine.NextAsync());
        nextBtn.Margin = new Thickness(5, 0, 5, 0);
        _repeatBtn = UiParts.MakeRoundButton("🔁", 28, 11, cardBg, Brushes.White, cyanBorder, "Повтор", () => _ = _engine.CycleRepeatAsync());

        transport.Children.Add(_shuffleBtn);
        transport.Children.Add(prevBtn);
        transport.Children.Add(_playPauseBtn);
        transport.Children.Add(nextBtn);
        transport.Children.Add(_repeatBtn);
        Grid.SetRow(transport, 3);
        leftStack.Children.Add(transport);

        // Volume
        var vol = CreateVolumeStrip(110, cardBg, cyanBorder);
        vol.HorizontalAlignment = HorizontalAlignment.Stretch;
        Grid.SetRow(vol, 4);
        leftStack.Children.Add(vol);

        leftCard.Child = leftStack;
        Grid.SetColumn(leftCard, 0);
        split.Children.Add(leftCard);

        // RIGHT COLUMN: Always-visible Playlists / Queue / Search Switcher
        var rightDrawer = CreateLibraryDrawer(neonPink, pinkSoft, panelBg, cyanBorder);
        Grid.SetColumn(rightDrawer, 2);
        split.Children.Add(rightDrawer);

        Grid.SetRow(split, 1);
        main.Children.Add(split);

        outer.Child = main;
        return outer;
    }

    // =========================================================================
    // DESIGN 5: APPLE CARD (iOS Now Playing Glass Card + Time Seek + Volume + Collapse)
    // =========================================================================
    private UIElement BuildAppleCardDesign()
    {
        _playPauseUsesVectorGlyph = true;

        var outer = new Grid();

        // Ambient blurred album-art glow backdrop
        _backdropArtImage = new Image
        {
            Stretch = Stretch.UniformToFill,
            Opacity = 0.45,
            IsHitTestVisible = false,
            Effect = new BlurEffect { Radius = 44 }
        };
        outer.Children.Add(_backdropArtImage);

        // Rich burgundy-to-deep-teal/charcoal iOS frosted glass gradient overlay
        var glassOverlay = new Border
        {
            IsHitTestVisible = false,
            Background = new LinearGradientBrush
            {
                StartPoint = new Point(0.15, 0),
                EndPoint = new Point(0.85, 1),
                GradientStops = new GradientStopCollection
                {
                    new GradientStop(Color.FromArgb(204, 58, 18, 28), 0.0),
                    new GradientStop(Color.FromArgb(218, 36, 15, 24), 0.55),
                    new GradientStop(Color.FromArgb(228, 18, 22, 32), 1.0)
                }
            }
        };
        outer.Children.Add(glassOverlay);

        var root = new Grid { Margin = new Thickness(15, 13, 15, 13) };
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Row 0: Cover + Meta + AirPlay/Collapse
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Row 1: iOS Seek bar + 0:05 / -3:10
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Row 2: Large iOS Transport Controls
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Row 3: Large iOS Volume Slider
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // Row 4: Optional Drawer

        // --- Row 0: Header (Album Art with red music badge + Source/Title/Artist + Right Actions) ---
        var header = new Grid { Margin = new Thickness(0, 0, 0, 12) };
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        header.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        // Cover art (68x68) with small crimson music badge in bottom-right corner
        var coverHost = new Grid
        {
            Width = 68,
            Height = 68,
            Cursor = Cursors.Hand,
            ToolTip = "Двойной клик — свернуть в компактный режим"
        };
        coverHost.MouseLeftButtonDown += (_, e) =>
        {
            if (e.ClickCount == 2) SetCollapsedToCompact(true);
        };

        var (coverBox, coverImg, coverPh) = UiParts.CreateCoverBox(
            68, 68, 11,
            UiParts.BrushFromHex("#33FFFFFF"),
            UiParts.BrushFromHex("#28FFFFFF"),
            _engine.CurrentArtwork);
        _coverImage = coverImg;
        _coverPlaceholder = coverPh;
        coverHost.Children.Add(coverBox);

        var musicBadge = new Border
        {
            Width = 20,
            Height = 20,
            CornerRadius = new CornerRadius(5),
            Background = UiParts.BrushFromHex("#FA233B"),
            HorizontalAlignment = HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 4, 4),
            Child = new TextBlock
            {
                Text = "♫",
                FontSize = 11.5,
                FontWeight = FontWeights.Bold,
                Foreground = Brushes.White,
                HorizontalAlignment = HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center
            }
        };
        coverHost.Children.Add(musicBadge);
        Grid.SetColumn(coverHost, 0);
        header.Children.Add(coverHost);

        // Source + Title + Artist stack
        var meta = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(12, 0, 8, 0)
        };
        _statusText = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 11,
            FontWeight = FontWeights.Medium,
            Foreground = UiParts.BrushFromHex("#9EFFFFFF"),
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        _titleText = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 15,
            FontWeight = FontWeights.Bold,
            Foreground = Brushes.White,
            Margin = new Thickness(0, 1.5, 0, 1.5),
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        _artistText = new TextBlock
        {
            Text = "Выберите плейлист или трек",
            FontSize = 12.5,
            Foreground = UiParts.BrushFromHex("#CCFFFFFF"),
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        meta.Children.Add(_statusText);
        meta.Children.Add(_titleText);
        meta.Children.Add(_artistText);
        Grid.SetColumn(meta, 1);
        header.Children.Add(meta);

        // Right controls: AirPlay/YT Music button + subtle Collapse/Playlists/Style strip
        var rightCol = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Right
        };

        var airplayBtn = UiParts.MakeGhostIconButton(
            UiParts.CreateVectorGlyph(SvgAirPlay, 22, Brushes.White),
            34,
            "Открыть окно YouTube Music (вход в аккаунт / обзор)",
            () => _engine.OpenInteractiveWindow());
        airplayBtn.HorizontalAlignment = HorizontalAlignment.Right;
        rightCol.Children.Add(airplayBtn);

        var miniBtns = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            HorizontalAlignment = HorizontalAlignment.Right,
            Margin = new Thickness(0, 4, 0, 0)
        };

        var collapseBtn = UiParts.MakePillButton(
            "▴",
            UiParts.BrushFromHex("#24FFFFFF"),
            Brushes.White,
            null,
            "Свернуть виджет в компактный режим",
            () => SetCollapsedToCompact(true),
            fontSize: 10.5,
            padding: new Thickness(6, 1.5, 6, 1.5));

        var drawerToggleBtn = UiParts.MakePillButton(
            "☰",
            _appleDrawerExpanded ? UiParts.BrushFromHex("#FA233B") : UiParts.BrushFromHex("#24FFFFFF"),
            Brushes.White,
            null,
            "Показать / скрыть плейлисты и очередь",
            () =>
            {
                _appleDrawerExpanded = !_appleDrawerExpanded;
                BuildCurrentDesign();
                ApplyState(_engine.State);
                ApplyArtwork(_engine.CurrentArtwork);
            },
            fontSize: 10.5,
            padding: new Thickness(6, 1.5, 6, 1.5));
        drawerToggleBtn.Margin = new Thickness(4, 0, 4, 0);

        var styleBtn = UiParts.MakePillButton(
            "🎨",
            UiParts.BrushFromHex("#24FFFFFF"),
            Brushes.White,
            null,
            "Сменить стиль дизайна виджета",
            () => SwitchStyle(UiParts.NextStyle(_style)),
            fontSize: 10,
            padding: new Thickness(5, 1.5, 5, 1.5));

        miniBtns.Children.Add(collapseBtn);
        miniBtns.Children.Add(drawerToggleBtn);
        miniBtns.Children.Add(styleBtn);
        rightCol.Children.Add(miniBtns);

        Grid.SetColumn(rightCol, 2);
        header.Children.Add(rightCol);

        Grid.SetRow(header, 0);
        root.Children.Add(header);

        // --- Row 1: iOS Seek Slider + Timestamps Underneath (0:05 ... -3:10) ---
        var seekBlock = new StackPanel { Margin = new Thickness(0, 0, 0, 8) };

        _seekSlider = new Slider
        {
            Minimum = 0,
            Maximum = 100,
            Value = 0,
            IsMoveToPointEnabled = true,
            Cursor = Cursors.Hand,
            Template = UiParts.CreateIosSliderTemplate(trackHeight: 4, thumbSize: 11, withThumbShadow: false),
            ToolTip = "Перемотка трека по времени"
        };
        _seekSlider.AddHandler(Thumb.DragStartedEvent, new DragStartedEventHandler((_, _) => _isUserSeeking = true));
        _seekSlider.AddHandler(Thumb.DragCompletedEvent, new DragCompletedEventHandler((_, _) =>
        {
            _isUserSeeking = false;
            _ = _engine.SeekAsync(_seekSlider.Value);
        }));
        _seekSlider.PreviewMouseLeftButtonDown += (_, _) => _isUserSeeking = true;
        _seekSlider.PreviewMouseLeftButtonUp += (_, _) =>
        {
            if (_isUserSeeking)
            {
                _isUserSeeking = false;
                _ = _engine.SeekAsync(_seekSlider.Value);
            }
        };
        _seekSlider.ValueChanged += (_, e) =>
        {
            if (_isUserSeeking)
            {
                if (_elapsedText != null) _elapsedText.Text = YtPlayerState.FormatTime(e.NewValue);
                if (_durationText != null && _engine.State.DurationSeconds > 0)
                {
                    double rem = Math.Max(0, _engine.State.DurationSeconds - e.NewValue);
                    _durationText.Text = "-" + YtPlayerState.FormatTime(rem);
                }
            }
        };
        seekBlock.Children.Add(_seekSlider);

        var timeRow = new DockPanel { Margin = new Thickness(1, 2, 1, 0) };
        _elapsedText = new TextBlock
        {
            Text = "0:00",
            FontSize = 10.5,
            FontWeight = FontWeights.Medium,
            Foreground = UiParts.BrushFromHex("#99FFFFFF")
        };
        _durationText = new TextBlock
        {
            Text = "-0:00",
            FontSize = 10.5,
            FontWeight = FontWeights.Medium,
            Foreground = UiParts.BrushFromHex("#99FFFFFF"),
            HorizontalAlignment = HorizontalAlignment.Right
        };
        DockPanel.SetDock(_durationText, Dock.Right);
        timeRow.Children.Add(_durationText);
        timeRow.Children.Add(_elapsedText);
        seekBlock.Children.Add(timeRow);

        Grid.SetRow(seekBlock, 1);
        root.Children.Add(seekBlock);

        // --- Row 2: Large Clean White iOS Transport Controls (<<  ||  >>) ---
        var transportGrid = new Grid { Margin = new Thickness(10, 4, 10, 12) };
        transportGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        transportGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        transportGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });

        var prevBtn = UiParts.MakeGhostIconButton(
            UiParts.CreateVectorGlyph(SvgRewind, 28, Brushes.White),
            48,
            "Предыдущий трек",
            () => _ = _engine.PrevAsync());

        _playPauseBtn = UiParts.MakeGhostIconButton(
            UiParts.CreateVectorGlyph(_engine.State.IsPlaying ? SvgPause : SvgPlay, 32, Brushes.White),
            54,
            "Воспроизведение / Пауза",
            () => _ = _engine.PlayPauseAsync());

        var nextBtn = UiParts.MakeGhostIconButton(
            UiParts.CreateVectorGlyph(SvgForward, 28, Brushes.White),
            48,
            "Следующий трек",
            () => _ = _engine.NextAsync());

        Grid.SetColumn(prevBtn, 0);
        Grid.SetColumn(_playPauseBtn, 1);
        Grid.SetColumn(nextBtn, 2);
        transportGrid.Children.Add(prevBtn);
        transportGrid.Children.Add(_playPauseBtn);
        transportGrid.Children.Add(nextBtn);

        Grid.SetRow(transportGrid, 2);
        root.Children.Add(transportGrid);

        // --- Row 3: iOS Volume Bar (Low Speaker — White Slider with Big Knob — High Speaker) ---
        var volGrid = new Grid { Margin = new Thickness(2, 0, 2, 0) };
        volGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });
        volGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        volGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        var muteIconBtn = UiParts.MakeGhostIconButton(
            UiParts.CreateVectorGlyph(SvgVolLow, 16, UiParts.BrushFromHex("#99FFFFFF")),
            26,
            "Отключить / включить звук",
            () => _ = _engine.ToggleMuteAsync());

        _volumeSlider = new Slider
        {
            Minimum = 0,
            Maximum = 100,
            Value = _engine.State.Volume,
            IsMoveToPointEnabled = true,
            Cursor = Cursors.Hand,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(10, 0, 10, 0),
            Template = UiParts.CreateIosSliderTemplate(trackHeight: 4.5, thumbSize: 20, withThumbShadow: true),
            ToolTip = "Громкость YouTube Music"
        };
        _volumeSlider.ValueChanged += (_, e) =>
        {
            if (_suppressVolumeEvents || !IsLoaded) return;
            _ = _engine.SetVolumeAsync((int)Math.Round(e.NewValue));
        };

        var volUpBtn = UiParts.MakeGhostIconButton(
            UiParts.CreateVectorGlyph(SvgVolHigh, 18, UiParts.BrushFromHex("#99FFFFFF")),
            26,
            "Прибавить громкость",
            () => _ = _engine.SetVolumeAsync(Math.Min(100, _engine.State.Volume + 15)));

        Grid.SetColumn(muteIconBtn, 0);
        Grid.SetColumn(_volumeSlider, 1);
        Grid.SetColumn(volUpBtn, 2);
        volGrid.Children.Add(muteIconBtn);
        volGrid.Children.Add(_volumeSlider);
        volGrid.Children.Add(volUpBtn);

        Grid.SetRow(volGrid, 3);
        root.Children.Add(volGrid);

        // --- Row 4: Optional Expandable Playlists / Queue / Search Drawer ---
        if (_appleDrawerExpanded)
        {
            var drawer = CreateLibraryDrawer(
                UiParts.BrushFromHex("#FA233B"),
                UiParts.BrushFromHex("#36FA233B"),
                UiParts.BrushFromHex("#24000000"),
                UiParts.BrushFromHex("#2CFFFFFF"));
            drawer.Margin = new Thickness(0, 10, 0, 0);
            Grid.SetRow(drawer, 4);
            root.Children.Add(drawer);
        }

        outer.Children.Add(root);
        return outer;
    }

    // =========================================================================
    // SHARED SUB-COMPONENTS (Top Strip, Seek Bar, Volume Bar, Library Drawer)
    // =========================================================================

    private StackPanel CreateTopActionStrip(Brush accent, Brush bg, Brush border)
    {
        var strip = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        // 5-style picker button (cycles styles)
        var styleBtn = UiParts.MakePillButton(
            $"🎨 {UiParts.StyleDisplayName(_style)}",
            bg,
            UiParts.BrushFromHex("#F4F0FF"),
            border,
            "Переключить стиль дизайна (Glass → Mini → Vinyl → Neon → Card)",
            () => SwitchStyle(UiParts.NextStyle(_style)),
            fontSize: 10.5,
            padding: new Thickness(7, 2.5, 7, 2.5));

        var collapseBtn = UiParts.MakePillButton(
            "▴",
            bg,
            UiParts.BrushFromHex("#E2DAF5"),
            border,
            "Свернуть виджет в компактный режим",
            () => SetCollapsedToCompact(true),
            fontSize: 10.5,
            padding: new Thickness(6, 2, 6, 2));
        collapseBtn.Margin = new Thickness(4, 0, 0, 0);

        var refreshBtn = UiParts.MakePillButton(
            "↻",
            bg,
            UiParts.BrushFromHex("#E2DAF5"),
            border,
            "Подгрузить плейлисты из библиотеки YouTube Music",
            () => _ = _engine.RefreshLibraryPlaylistsAsync(),
            fontSize: 11,
            padding: new Thickness(6, 2, 6, 2));
        refreshBtn.Margin = new Thickness(4, 0, 4, 0);

        _signInBtn = UiParts.MakePillButton(
            "🌐 YT Music",
            accent,
            Brushes.White,
            null,
            "Открыть окно YouTube Music (вход в Google-аккаунт / полный интерфейс)",
            () => _engine.OpenInteractiveWindow(),
            fontSize: 10.5,
            padding: new Thickness(8, 2.5, 8, 2.5));

        strip.Children.Add(styleBtn);
        strip.Children.Add(collapseBtn);
        strip.Children.Add(refreshBtn);
        strip.Children.Add(_signInBtn);
        return strip;
    }

    private Grid CreateSeekRow(Brush accent, bool compact = false)
    {
        var grid = new Grid();
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(compact ? 30 : 34) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(compact ? 30 : 34) });

        _elapsedText = new TextBlock
        {
            Text = "0:00",
            FontSize = compact ? 9.5 : 10,
            Foreground = UiParts.BrushFromHex("#B5AACF"),
            VerticalAlignment = VerticalAlignment.Center
        };

        _seekSlider = new Slider
        {
            Minimum = 0,
            Maximum = 100,
            Value = 0,
            IsMoveToPointEnabled = true,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(4, 0, 4, 0),
            ToolTip = "Перемотка трека"
        };

        _seekSlider.AddHandler(Thumb.DragStartedEvent, new DragStartedEventHandler((_, _) => _isUserSeeking = true));
        _seekSlider.AddHandler(Thumb.DragCompletedEvent, new DragCompletedEventHandler((_, _) =>
        {
            _isUserSeeking = false;
            _ = _engine.SeekAsync(_seekSlider.Value);
        }));
        _seekSlider.PreviewMouseLeftButtonDown += (_, _) => _isUserSeeking = true;
        _seekSlider.PreviewMouseLeftButtonUp += (_, _) =>
        {
            if (_isUserSeeking)
            {
                _isUserSeeking = false;
                _ = _engine.SeekAsync(_seekSlider.Value);
            }
        };
        _seekSlider.ValueChanged += (_, e) =>
        {
            if (_isUserSeeking && _elapsedText != null)
                _elapsedText.Text = YtPlayerState.FormatTime(e.NewValue);
        };

        _durationText = new TextBlock
        {
            Text = "0:00",
            FontSize = compact ? 9.5 : 10,
            Foreground = UiParts.BrushFromHex("#B5AACF"),
            VerticalAlignment = VerticalAlignment.Center,
            HorizontalAlignment = HorizontalAlignment.Right
        };

        Grid.SetColumn(_elapsedText, 0);
        Grid.SetColumn(_seekSlider, 1);
        Grid.SetColumn(_durationText, 2);

        grid.Children.Add(_elapsedText);
        grid.Children.Add(_seekSlider);
        grid.Children.Add(_durationText);
        return grid;
    }

    private StackPanel CreateVolumeStrip(double sliderWidth, Brush bg, Brush border)
    {
        var panel = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        _muteBtn = UiParts.MakeRoundButton("🔊", 26, 11.5, bg, Brushes.White, border, "Отключить / включить звук", () => _ = _engine.ToggleMuteAsync());
        _volumeSlider = new Slider
        {
            Minimum = 0,
            Maximum = 100,
            Value = _engine.State.Volume,
            Width = sliderWidth,
            IsMoveToPointEnabled = true,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(6, 0, 0, 0),
            ToolTip = "Громкость YouTube Music"
        };
        _volumeSlider.ValueChanged += (_, e) =>
        {
            if (_suppressVolumeEvents || !IsLoaded) return;
            _ = _engine.SetVolumeAsync((int)Math.Round(e.NewValue));
        };

        panel.Children.Add(_muteBtn);
        panel.Children.Add(_volumeSlider);
        return panel;
    }

    private Border CreateLibraryDrawer(Brush accent, Brush accentSoft, Brush drawerBg, Brush border)
    {
        var box = new Border
        {
            Background = drawerBg,
            BorderBrush = border,
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(10),
            Padding = new Thickness(7, 6, 7, 6)
        };

        var layout = new Grid();
        layout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Tabs
        layout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto }); // Optional Add Playlist / Search bar
        layout.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // Scroll list

        // Tabs row
        var tabBar = new DockPanel { Margin = new Thickness(0, 0, 0, 6) };

        var btnAddPl = UiParts.MakePillButton(
            "+ URL",
            accentSoft,
            Brushes.White,
            border,
            "Добавить свой плейлист или трек по ссылке YouTube Music",
            () =>
            {
                _showAddPlaylistForm = !_showAddPlaylistForm;
                if (_activeTab != "playlists") SwitchTab("playlists");
                if (_addPlaylistHost != null)
                    _addPlaylistHost.Visibility = _showAddPlaylistForm ? Visibility.Visible : Visibility.Collapsed;
            },
            fontSize: 10,
            padding: new Thickness(7, 2.5, 7, 2.5));
        DockPanel.SetDock(btnAddPl, Dock.Right);
        tabBar.Children.Add(btnAddPl);

        var tabs = new StackPanel { Orientation = Orientation.Horizontal };
        _tabPlaylistsBtn = UiParts.MakePillButton("Плейлисты", Brushes.Transparent, Brushes.White, null, "Переключение плейлистов", () => SwitchTab("playlists"), 10.5, new Thickness(8, 3, 8, 3));
        _tabQueueBtn = UiParts.MakePillButton("Очередь", Brushes.Transparent, Brushes.White, null, "Треки в текущей очереди", () => SwitchTab("queue"), 10.5, new Thickness(8, 3, 8, 3));
        _tabQueueBtn.Margin = new Thickness(4, 0, 4, 0);
        _tabSearchBtn = UiParts.MakePillButton("Поиск", Brushes.Transparent, Brushes.White, null, "Поиск песен и плейлистов на YouTube Music", () => SwitchTab("search"), 10.5, new Thickness(8, 3, 8, 3));

        tabs.Children.Add(_tabPlaylistsBtn);
        tabs.Children.Add(_tabQueueBtn);
        tabs.Children.Add(_tabSearchBtn);
        tabBar.Children.Add(tabs);

        Grid.SetRow(tabBar, 0);
        layout.Children.Add(tabBar);

        // Row 1: Stacked contextual inputs (Add Playlist URL form OR Search input)
        var inputHost = new StackPanel();

        // Inline Add Playlist Form
        var addForm = new Border
        {
            Background = UiParts.BrushFromHex("#2A000000"),
            BorderBrush = border,
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(7),
            Padding = new Thickness(6),
            Margin = new Thickness(0, 0, 0, 6),
            Visibility = _activeTab == "playlists" && _showAddPlaylistForm ? Visibility.Visible : Visibility.Collapsed
        };
        var addStack = new StackPanel();
        _addNameBox = new TextBox { Height = 25, FontSize = 11, Margin = new Thickness(0, 0, 0, 4), ToolTip = "Название плейлиста (необязательно)" };
        _addUrlBox = new TextBox { Height = 25, FontSize = 11, Margin = new Thickness(0, 0, 0, 4), ToolTip = "Вставьте ссылку music.youtube.com/playlist?list=..." };

        var addLabelRow = new DockPanel();
        var btnSavePl = UiParts.MakePillButton("Сохранить", accent, Brushes.White, null, "Добавить плейлист в список", HandleAddCustomPlaylist, 10.5, new Thickness(10, 3, 10, 3));
        DockPanel.SetDock(btnSavePl, Dock.Right);
        addLabelRow.Children.Add(btnSavePl);

        _addFeedbackText = new TextBlock
        {
            Text = "Название (верх) + URL плейлиста (низ)",
            FontSize = 10,
            Foreground = UiParts.BrushFromHex("#B5AACF"),
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        addLabelRow.Children.Add(_addFeedbackText);

        addStack.Children.Add(_addNameBox);
        addStack.Children.Add(_addUrlBox);
        addStack.Children.Add(addLabelRow);
        addForm.Child = addStack;
        _addPlaylistHost = addForm;
        inputHost.Children.Add(addForm);

        // Inline Search Bar
        var searchGrid = new Grid
        {
            Margin = new Thickness(0, 0, 0, 6),
            Visibility = _activeTab == "search" ? Visibility.Visible : Visibility.Collapsed
        };
        searchGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
        searchGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = GridLength.Auto });

        _searchBox = new TextBox
        {
            Height = 26,
            FontSize = 11.5,
            Text = _engine.State.LastSearchQuery,
            ToolTip = "Введите название трека, исполнителя или плейлиста и нажмите Enter"
        };
        _searchBox.KeyDown += (_, e) =>
        {
            if (e.Key == Key.Enter)
                _ = _engine.SearchAsync(_searchBox.Text);
        };
        var btnDoSearch = UiParts.MakePillButton("Найти", accent, Brushes.White, null, "Искать в YouTube Music", () => _ = _engine.SearchAsync(_searchBox.Text), 10.5, new Thickness(10, 3, 10, 3));
        btnDoSearch.Margin = new Thickness(5, 0, 0, 0);

        Grid.SetColumn(_searchBox, 0);
        Grid.SetColumn(btnDoSearch, 1);
        searchGrid.Children.Add(_searchBox);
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
        _listHost = new StackPanel();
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
            _addFeedbackText.Foreground = ok ? UiParts.BrushFromHex("#34D399") : UiParts.BrushFromHex("#FB7185");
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
        Brush activeBg = _style switch
        {
            YtPlayerDesignStyle.NeonSplitDeck => UiParts.BrushFromHex("#FF2A6D"),
            YtPlayerDesignStyle.VinylStudio => UiParts.BrushFromHex("#F43F5E"),
            _ => UiParts.BrushFromHex("#FF2D55")
        };
        Brush idleBg = UiParts.BrushFromHex("#1AFFFFFF");
        Brush activeFg = Brushes.White;
        Brush idleFg = UiParts.BrushFromHex("#C7BCE0");

        void StyleBtn(Button? b, bool active)
        {
            if (b == null) return;
            b.Background = active ? activeBg : idleBg;
            b.Foreground = active ? activeFg : idleFg;
        }

        StyleBtn(_tabPlaylistsBtn, _activeTab == "playlists");
        StyleBtn(_tabQueueBtn, _activeTab == "queue");
        StyleBtn(_tabSearchBtn, _activeTab == "search");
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
        if (_coverPlaceholder != null)
        {
            _coverPlaceholder.Visibility = bmp == null ? Visibility.Visible : Visibility.Collapsed;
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
                : $"{state.Artist} • {state.Album}";
            _artistText.Text = string.IsNullOrWhiteSpace(line) ? "YouTube Music" : line;
        }

        if (_statusText != null)
        {
            _statusText.Text = _style switch
            {
                YtPlayerDesignStyle.VinylStudio => state.IsPlaying ? "VINYL STUDIO • PLAYING" : "VINYL STUDIO • PAUSED",
                YtPlayerDesignStyle.NeonSplitDeck => state.IsPlaying ? "⚡ LIVE STREAM • PLAYING" : $"⚡ {state.StatusText.ToUpperInvariant()}",
                YtPlayerDesignStyle.AppleCard => state.IsSignedIn ? "YouTube Music" : "YouTube Music • нажмите иконку справа для входа",
                _ => state.StatusText
            };
        }

        if (_playPauseBtn != null)
        {
            if (_playPauseUsesVectorGlyph)
            {
                if (_lastVectorPlayState != state.IsPlaying)
                {
                    _lastVectorPlayState = state.IsPlaying;
                    _playPauseBtn.Content = UiParts.CreateVectorGlyph(state.IsPlaying ? SvgPause : SvgPlay, 32, Brushes.White);
                }
            }
            else
            {
                _playPauseBtn.Content = state.IsPlaying ? "⏸" : "▶";
            }
        }

        if (_likeBtn != null)
            _likeBtn.Opacity = state.LikeStatus == "LIKE" ? 1.0 : 0.62;

        if (_dislikeBtn != null)
            _dislikeBtn.Opacity = state.LikeStatus == "DISLIKE" ? 1.0 : 0.62;

        if (_shuffleBtn != null)
            _shuffleBtn.Opacity = state.IsShuffle ? 1.0 : 0.65;

        if (_repeatBtn != null)
        {
            _repeatBtn.Content = state.RepeatMode == "ONE" ? "🔂" : "🔁";
            _repeatBtn.Opacity = state.RepeatMode == "NONE" ? 0.65 : 1.0;
        }

        if (_signInBtn != null && _style != YtPlayerDesignStyle.CompactCapsule && !_isCollapsedToCompact)
            _signInBtn.Content = state.IsSignedIn ? "🌐 YT Music" : "🔑 Войти";

        if (_muteBtn != null)
            _muteBtn.Content = state.IsMuted || state.Volume == 0 ? "🔇" : state.Volume < 45 ? "🔉" : "🔊";

        if (_volumeSlider != null && !_volumeSlider.IsMouseCaptureWithin)
        {
            _suppressVolumeEvents = true;
            _volumeSlider.Value = state.IsMuted ? 0 : state.Volume;
            _suppressVolumeEvents = false;
        }

        if (_seekSlider != null && !_isUserSeeking)
        {
            double max = state.DurationSeconds > 1 ? state.DurationSeconds : 100;
            _seekSlider.Maximum = max;
            _seekSlider.Value = Math.Clamp(state.CurrentTimeSeconds, 0, max);
        }

        if (_elapsedText != null && !_isUserSeeking)
            _elapsedText.Text = YtPlayerState.FormatTime(state.CurrentTimeSeconds);

        if (_durationText != null)
        {
            if (_style == YtPlayerDesignStyle.AppleCard && !_isCollapsedToCompact)
            {
                double remaining = Math.Max(0, state.DurationSeconds - state.CurrentTimeSeconds);
                _durationText.Text = "-" + YtPlayerState.FormatTime(remaining);
            }
            else
            {
                _durationText.Text = YtPlayerState.FormatTime(state.DurationSeconds);
            }
        }

        if (_tabQueueBtn != null)
            _tabQueueBtn.Content = state.Queue.Count > 0 ? $"Очередь ({state.Queue.Count})" : "Очередь";

        _equalizer?.SetPlaying(state.IsPlaying);

        if (_style == YtPlayerDesignStyle.VinylStudio)
        {
            if (_tonearmTransform != null)
                _tonearmTransform.Angle = state.IsPlaying ? 23 : 4;
            StartVinylTimerIfNeeded();
        }

        RefreshCompactPlaylistCombo(state);
        RefreshListHost(state);
    }

    private void StartVinylTimerIfNeeded()
    {
        if (_vinylSpinTransform == null) return;
        if (_vinylTimer == null)
        {
            _vinylTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(33) };
            _vinylTimer.Tick += (_, _) =>
            {
                if (_vinylSpinTransform == null) return;
                if (_engine.State.IsPlaying)
                {
                    _vinylAngle = (_vinylAngle + 1.8) % 360.0;
                    _vinylSpinTransform.Angle = _vinylAngle;
                }
            };
        }
        if (!_vinylTimer.IsEnabled)
            _vinylTimer.Start();
    }

    private void StopVinylTimer()
    {
        if (_vinylTimer != null)
        {
            _vinylTimer.Stop();
            _vinylTimer = null;
        }
    }

    private void RefreshCompactPlaylistCombo(YtPlayerState state)
    {
        if (_compactPlaylistCombo == null) return;
        var playlists = _engine.GetAllPlaylists();
        string sig = string.Join("|", playlists.Select(p => p.Id + ":" + p.Title)) + "#" + state.CurrentPlaylistId;
        if (sig == _lastComboSignature) return;
        _lastComboSignature = sig;

        _suppressComboEvents = true;
        _compactPlaylistCombo.Items.Clear();

        int selectedIdx = -1;
        for (int i = 0; i < playlists.Count; i++)
        {
            var pl = playlists[i];
            _compactPlaylistCombo.Items.Add(new ComboBoxItem
            {
                Content = $"{pl.Badge} {pl.Title}",
                Tag = pl
            });
            if (!string.IsNullOrEmpty(state.CurrentPlaylistId) &&
                string.Equals(pl.Id, state.CurrentPlaylistId, StringComparison.OrdinalIgnoreCase))
            {
                selectedIdx = i;
            }
        }
        if (selectedIdx >= 0)
            _compactPlaylistCombo.SelectedIndex = selectedIdx;
        else if (_compactPlaylistCombo.Items.Count > 0)
            _compactPlaylistCombo.SelectedIndex = 0;

        _suppressComboEvents = false;
    }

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
                _listHost.Children.Add(CreateEmptyListHint("Очередь пока пуста.\nЗапустите любой плейлист на вкладке «Плейлисты» или найдите трек в «Поиск»."));
                return;
            }

            foreach (var track in state.Queue)
                _listHost.Children.Add(CreateTrackRow(track, isSearch: false));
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
                _listHost.Children.Add(CreateEmptyListHint($"Ищем «{state.LastSearchQuery}» в YouTube Music..."));
                return;
            }
            if (state.SearchResults.Count == 0)
            {
                _listHost.Children.Add(CreateEmptyListHint("Введите запрос сверху и нажмите Enter,\nчтобы мгновенно найти треки или плейлисты."));
                return;
            }

            foreach (var res in state.SearchResults)
                _listHost.Children.Add(CreateTrackRow(res, isSearch: true));
        }
    }

    private Border CreatePlaylistRow(YtPlaylistItem pl, string activePlaylistId)
    {
        bool isActive = !string.IsNullOrWhiteSpace(activePlaylistId) &&
                        string.Equals(pl.Id, activePlaylistId, StringComparison.OrdinalIgnoreCase);

        Brush highlightBg = _style == YtPlayerDesignStyle.NeonSplitDeck
            ? UiParts.BrushFromHex("#3605D9E8")
            : UiParts.BrushFromHex("#33FF2D55");

        var row = new Border
        {
            Background = isActive ? highlightBg : UiParts.BrushFromHex("#14FFFFFF"),
            BorderBrush = isActive ? UiParts.BrushFromHex("#88FFFFFF") : Brushes.Transparent,
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(7),
            Padding = new Thickness(8, 5, 6, 5),
            Margin = new Thickness(0, 0, 0, 4),
            Cursor = Cursors.Hand
        };

        var dock = new DockPanel();

        var actions = new StackPanel { Orientation = Orientation.Horizontal, VerticalAlignment = VerticalAlignment.Center };
        DockPanel.SetDock(actions, Dock.Right);

        var btnPlay = UiParts.MakeRoundButton("▶", 23, 10, UiParts.BrushFromHex("#FF2D55"), Brushes.White, null, "Включить плейлист", () => _ = _engine.PlayPlaylistAsync(pl, shuffle: false));
        var btnShuffle = UiParts.MakeRoundButton("🔀", 23, 9.5, UiParts.BrushFromHex("#24FFFFFF"), Brushes.White, null, "Перемешать и включить", () => _ = _engine.PlayPlaylistAsync(pl, shuffle: true));
        btnShuffle.Margin = new Thickness(4, 0, 0, 0);
        actions.Children.Add(btnPlay);
        actions.Children.Add(btnShuffle);

        if (pl.IsCustom)
        {
            var btnDel = UiParts.MakeRoundButton("✕", 21, 9.5, UiParts.BrushFromHex("#33E11D48"), Brushes.White, null, "Удалить из сохранённых", () => _engine.RemoveCustomPlaylist(pl.Id));
            btnDel.Margin = new Thickness(4, 0, 0, 0);
            actions.Children.Add(btnDel);
        }
        dock.Children.Add(actions);

        var badge = new TextBlock
        {
            Text = string.IsNullOrWhiteSpace(pl.Badge) ? "🎶" : pl.Badge,
            FontSize = 14,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 7, 0)
        };
        DockPanel.SetDock(badge, Dock.Left);
        dock.Children.Add(badge);

        var texts = new StackPanel { VerticalAlignment = VerticalAlignment.Center, Margin = new Thickness(0, 0, 6, 0) };
        texts.Children.Add(new TextBlock
        {
            Text = pl.Title,
            FontSize = 11.5,
            FontWeight = isActive ? FontWeights.Bold : FontWeights.SemiBold,
            Foreground = Brushes.White,
            TextTrimming = TextTrimming.CharacterEllipsis
        });
        if (!string.IsNullOrWhiteSpace(pl.Subtitle))
        {
            texts.Children.Add(new TextBlock
            {
                Text = pl.Subtitle,
                FontSize = 10,
                Foreground = UiParts.BrushFromHex("#B7ACD0"),
                TextTrimming = TextTrimming.CharacterEllipsis
            });
        }
        dock.Children.Add(texts);

        row.Child = dock;
        row.MouseLeftButtonUp += (_, e) =>
        {
            if (e.OriginalSource is DependencyObject dep && FindParent<Button>(dep) != null)
                return;
            _ = _engine.PlayPlaylistAsync(pl, shuffle: false);
        };

        return row;
    }

    private Border CreateTrackRow(YtTrackItem track, bool isSearch)
    {
        Brush activeBg = _style == YtPlayerDesignStyle.NeonSplitDeck
            ? UiParts.BrushFromHex("#3305D9E8")
            : UiParts.BrushFromHex("#38FF2D55");

        var row = new Border
        {
            Background = track.IsSelected ? activeBg : UiParts.BrushFromHex("#12FFFFFF"),
            BorderBrush = track.IsSelected ? UiParts.BrushFromHex("#88FFFFFF") : Brushes.Transparent,
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(6),
            Padding = new Thickness(8, 5, 8, 5),
            Margin = new Thickness(0, 0, 0, 3),
            Cursor = Cursors.Hand
        };

        var dock = new DockPanel();

        if (!string.IsNullOrWhiteSpace(track.Duration))
        {
            var dur = new TextBlock
            {
                Text = track.Duration,
                FontSize = 10,
                Foreground = UiParts.BrushFromHex("#AFA4CB"),
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(6, 0, 0, 0)
            };
            DockPanel.SetDock(dur, Dock.Right);
            dock.Children.Add(dur);
        }

        var icon = new TextBlock
        {
            Text = track.IsSelected ? "▶" : (track.BrowseType == "playlist" ? "💿" : "♪"),
            FontSize = 11.5,
            FontWeight = FontWeights.Bold,
            Foreground = track.IsSelected
                ? UiParts.BrushFromHex("#FF4D79")
                : UiParts.BrushFromHex("#9F93BD"),
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 7, 0),
            Width = 14,
            TextAlignment = TextAlignment.Center
        };
        DockPanel.SetDock(icon, Dock.Left);
        dock.Children.Add(icon);

        var info = new StackPanel { VerticalAlignment = VerticalAlignment.Center };
        info.Children.Add(new TextBlock
        {
            Text = track.Title,
            FontSize = 11.5,
            FontWeight = track.IsSelected ? FontWeights.Bold : FontWeights.Medium,
            Foreground = Brushes.White,
            TextTrimming = TextTrimming.CharacterEllipsis
        });
        if (!string.IsNullOrWhiteSpace(track.Artist))
        {
            info.Children.Add(new TextBlock
            {
                Text = track.Artist,
                FontSize = 10,
                Foreground = UiParts.BrushFromHex("#B5AACF"),
                TextTrimming = TextTrimming.CharacterEllipsis
            });
        }
        dock.Children.Add(info);

        row.Child = dock;
        row.MouseLeftButtonUp += (_, _) =>
        {
            if (isSearch)
                _ = _engine.PlaySearchResultAsync(track);
            else
                _ = _engine.PlayQueueItemAsync(track);
        };

        return row;
    }

    private static TextBlock CreateEmptyListHint(string message) => new()
    {
        Text = message,
        FontSize = 11,
        Foreground = UiParts.BrushFromHex("#AFA4CB"),
        TextWrapping = TextWrapping.Wrap,
        TextAlignment = TextAlignment.Center,
        Margin = new Thickness(8, 14, 8, 10)
    };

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
