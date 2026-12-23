using System.ComponentModel;
using System.Diagnostics;
using System.Runtime.InteropServices;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Threading;
using GridOverlay.PluginSdk;
using GridOverlay.YtMusicPlugin.Models;
using GridOverlay.YtMusicPlugin.UI;
using Microsoft.Web.WebView2.Core;
using Microsoft.Web.WebView2.Wpf;
using Microsoft.Win32;

namespace GridOverlay.YtMusicPlugin.Engine;

/// <summary>
/// Frameless transient overlay tile hosting WebView2 for YouTube Music playback, Google Sign-In,
/// browser selection, and Chromium extensions management.
/// - Styled 100% like an Overgrid overlay tile (WindowStyle=None, no taskbar button, no Alt+Tab entry,
///   Windows 11 rounded corners, hairline border, draggable header).
/// - Automatically disappears back to background whenever the user clicks anywhere outside its bounds,
///   presses Escape, or hides the overlay — while music continues playing uninterrupted.
/// </summary>
public sealed class YtMusicHostWindow : Window
{
    private const int GWL_EXSTYLE = -20;
    private const int WS_EX_TOOLWINDOW = 0x00000080;
    private const int DWMWA_USE_IMMERSIVE_DARK_MODE = 20;
    private const int DWMWA_WINDOW_CORNER_PREFERENCE = 33;
    private const int DWMWCP_ROUND = 2;
    private const int VK_LBUTTON = 0x01;
    private const int VK_RBUTTON = 0x02;

    private readonly YtMusicEngine _engine;
    private readonly IWindowService? _windowService;
    private readonly DispatcherTimer _outsideClickTimer;
    private readonly List<Window> _childPopups = new();

    private bool _allowRealClose;
    private bool _isInteractiveVisible;
    private bool _suppressUiEvents;
    private bool _suppressAutoDismiss;
    private bool _extensionsPanelExpanded;
    private bool _wasMouseDown;
    private DateTime _shownUtc = DateTime.MinValue;

    // Browser & Extensions toolbar controls
    private readonly ComboBox _browserCombo;
    private readonly Button _openInBrowserBtn;
    private readonly TextBlock _openInBrowserText;
    private readonly CheckBox _enableExtensionsCheck;
    private readonly Button _toggleExtensionsBtn;
    private readonly TextBlock _toggleExtensionsText;
    private readonly TextBlock _barFeedbackText;

    // Collapsible Extensions drawer controls
    private readonly Border _extensionsPanel;
    private readonly ComboBox _extSourceCombo;
    private readonly StackPanel _extensionsListHost;
    private readonly TextBlock _extensionsStatusText;

    public WebView2 WebView { get; }

    public event Action? InteractiveVisibilityChanged;
    public event Action? SignInRequested;
    public event Action? HomeRequested;
    public bool IsInteractiveVisible => _isInteractiveVisible;

    public YtMusicHostWindow(YtMusicEngine engine, IWindowService? windowService = null)
    {
        _engine = engine;
        _windowService = windowService;

        Title = "YouTube Music — Overgrid";
        Width = 1040;
        Height = 680;
        MinWidth = 780;
        MinHeight = 480;
        WindowStyle = WindowStyle.None;
        ResizeMode = ResizeMode.NoResize;
        AllowsTransparency = false;
        ShowInTaskbar = false;
        ShowActivated = false;
        WindowStartupLocation = WindowStartupLocation.Manual;
        Left = -32000;
        Top = -32000;

        SetResourceReference(BackgroundProperty, "Overlay.Surface.Base");

        // Outer tile frame matching Overgrid overlay tiles (1px accent hairline border)
        var frameBorder = new Border
        {
            BorderThickness = new Thickness(1)
        };
        frameBorder.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Base");
        frameBorder.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Accent");

        var root = new Grid();
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(48) }); // Row 0: Draggable tile header
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });    // Row 1: Browser & Extensions bar
        root.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });    // Row 2: Collapsible Extensions drawer
        root.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) }); // Row 3: WebView2

        // =====================================================================
        // ROW 0: Draggable Tile Header (Navigation + Sign-In + Close)
        // =====================================================================
        var topBar = new Border
        {
            BorderThickness = new Thickness(0, 0, 0, 1),
            Padding = new Thickness(12, 0, 10, 0)
        };
        topBar.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Header");
        topBar.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");
        topBar.MouseLeftButtonDown += (_, e) =>
        {
            if (e.ButtonState == MouseButtonState.Pressed &&
                e.OriginalSource is DependencyObject dep &&
                FindParent<Button>(dep) == null)
            {
                try { DragMove(); } catch { }
            }
        };

        var topDock = new DockPanel { LastChildFill = true };

        // Left: Brand badge + Navigation pill (Back, Reload, Home)
        var leftNav = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        DockPanel.SetDock(leftNav, Dock.Left);

        var brandBadge = new Border
        {
            Width = 30,
            Height = 30,
            CornerRadius = new CornerRadius(9),
            BorderThickness = new Thickness(1),
            Margin = new Thickness(0, 0, 10, 0),
            Child = YtIcons.StrokeResource(YtIcons.MusicNote, 15.5, "Overlay.Accent.Glow", 1.9)
        };
        brandBadge.SetResourceReference(Border.BackgroundProperty, "Overlay.Control.Idle");
        brandBadge.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var navPill = new Border
        {
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(2.5),
            Margin = new Thickness(0, 0, 12, 0),
            VerticalAlignment = VerticalAlignment.Center
        };
        navPill.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Base");
        navPill.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var navBtns = new StackPanel { Orientation = Orientation.Horizontal };
        var backBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.ArrowLeft, 15, 2.0),
            28,
            "Назад",
            () =>
            {
                try
                {
                    var core = WebView?.CoreWebView2;
                    if (core != null && core.CanGoBack) core.GoBack();
                }
                catch { }
            },
            cornerRadius: 8);

        var reloadBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Refresh, 14.5, 1.9),
            28,
            "Обновить страницу",
            () =>
            {
                try { WebView?.CoreWebView2?.Reload(); } catch { }
            },
            cornerRadius: 8);
        reloadBtn.Margin = new Thickness(2, 0, 2, 0);

        var homeBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Home, 14.5, 1.9),
            28,
            "Перейти на главную music.youtube.com",
            () => HomeRequested?.Invoke(),
            cornerRadius: 8);

        navBtns.Children.Add(backBtn);
        navBtns.Children.Add(reloadBtn);
        navBtns.Children.Add(homeBtn);
        navPill.Child = navBtns;

        leftNav.Children.Add(brandBadge);
        leftNav.Children.Add(navPill);

        // Right: Sign-In + Close button (matching Overgrid overlay tile close chrome)
        var rightActions = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        DockPanel.SetDock(rightActions, Dock.Right);

        var signInBtn = MakeIconPillButton(
            YtIcons.User,
            "Войти в Google",
            "Открыть страницу авторизации Google для YouTube Music",
            () => SignInRequested?.Invoke(),
            primary: false);

        var closeBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Close, 15, 2.0),
            32,
            "Скрыть ячейку (Esc или клик вне окна — музыка продолжит играть)",
            HideToBackground,
            cornerRadius: 9,
            subtleSurface: true,
            dangerHover: true);
        closeBtn.Margin = new Thickness(8, 0, 0, 0);

        rightActions.Children.Add(signInBtn);
        rightActions.Children.Add(closeBtn);

        // Center: Title + concise transient hint
        var hintStack = new StackPanel
        {
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 12, 0)
        };
        var titleTb = new TextBlock
        {
            Text = "YouTube Music",
            FontSize = 12.5,
            FontWeight = FontWeights.SemiBold
        };
        titleTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        titleTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        var hintTb = new TextBlock
        {
            Text = "Кликните вне ячейки или нажмите Esc, чтобы скрыть · музыка продолжит играть",
            FontSize = 11,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        hintTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
        hintTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        hintStack.Children.Add(titleTb);
        hintStack.Children.Add(hintTb);

        topDock.Children.Add(leftNav);
        topDock.Children.Add(rightActions);
        topDock.Children.Add(hintStack);
        topBar.Child = topDock;

        Grid.SetRow(topBar, 0);
        root.Children.Add(topBar);

        // =====================================================================
        // ROW 1: Browser Selector & Extensions Control Strip
        // =====================================================================
        var browserBar = new Border
        {
            BorderThickness = new Thickness(0, 0, 0, 1),
            Padding = new Thickness(12, 8, 12, 8)
        };
        browserBar.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Base");
        browserBar.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var browserDock = new DockPanel { LastChildFill = true };

        var extControls = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        DockPanel.SetDock(extControls, Dock.Right);

        _enableExtensionsCheck = new CheckBox
        {
            Content = "Расширения браузера",
            FontSize = 11.5,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(10, 0, 10, 0),
            ToolTip = "Включить выбранные расширения Chromium прямо внутри окна YouTube Music"
        };
        _enableExtensionsCheck.Checked += async (_, _) => await OnEnableExtensionsToggledAsync(true);
        _enableExtensionsCheck.Unchecked += async (_, _) => await OnEnableExtensionsToggledAsync(false);

        (_toggleExtensionsBtn, _toggleExtensionsText) = MakeMutableIconPillButton(
            YtIcons.Plugins,
            "Расширения",
            "Открыть менеджер расширений из установленных Chromium-браузеров",
            ToggleExtensionsPanel);

        extControls.Children.Add(_enableExtensionsCheck);
        extControls.Children.Add(_toggleExtensionsBtn);
        browserDock.Children.Add(extControls);

        var browserLeft = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        DockPanel.SetDock(browserLeft, Dock.Left);

        var globeIcon = YtIcons.StrokeResource(YtIcons.Globe, 14.5, "Overlay.Text.Secondary", 1.85);
        if (globeIcon is FrameworkElement gfe) gfe.Margin = new Thickness(0, 0, 6, 0);
        browserLeft.Children.Add(globeIcon);

        var browserLbl = new TextBlock
        {
            Text = "Браузер:",
            FontSize = 11.5,
            FontWeight = FontWeights.Medium,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 8, 0)
        };
        browserLbl.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
        browserLbl.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        browserLeft.Children.Add(browserLbl);

        _browserCombo = new ComboBox
        {
            Width = 220,
            Height = 32,
            FontSize = 11.5,
            VerticalAlignment = VerticalAlignment.Center,
            ToolTip = "Выберите браузер из установленных на вашем компьютере"
        };
        _browserCombo.SelectionChanged += OnBrowserComboSelectionChanged;
        browserLeft.Children.Add(_browserCombo);

        (_openInBrowserBtn, _openInBrowserText) = MakeMutableIconPillButton(
            YtIcons.ExternalLink,
            "Открыть в браузере",
            "Открыть текущую страницу / авторизацию в выбранном браузере",
            OnOpenInSelectedBrowserClicked);
        _openInBrowserBtn.Margin = new Thickness(6, 0, 0, 0);
        browserLeft.Children.Add(_openInBrowserBtn);

        var rescanBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Refresh, 14.5, 1.85),
            32,
            "Пересканировать установленные браузеры и расширения",
            () => RefreshBrowserAndExtensionsUi(forceRescan: true),
            cornerRadius: 9,
            subtleSurface: true);
        rescanBtn.Margin = new Thickness(6, 0, 10, 0);
        browserLeft.Children.Add(rescanBtn);

        browserDock.Children.Add(browserLeft);

        _barFeedbackText = new TextBlock
        {
            Text = string.Empty,
            FontSize = 11,
            VerticalAlignment = VerticalAlignment.Center,
            TextTrimming = TextTrimming.CharacterEllipsis,
            Margin = new Thickness(4, 0, 8, 0)
        };
        _barFeedbackText.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Success.Brush");
        _barFeedbackText.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        browserDock.Children.Add(_barFeedbackText);

        browserBar.Child = browserDock;
        Grid.SetRow(browserBar, 1);
        root.Children.Add(browserBar);

        // =====================================================================
        // ROW 2: Collapsible Browser Extensions Drawer
        // =====================================================================
        _extensionsPanel = new Border
        {
            BorderThickness = new Thickness(0, 0, 0, 1),
            Padding = new Thickness(14, 10, 14, 12),
            Visibility = Visibility.Collapsed
        };
        _extensionsPanel.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Card");
        _extensionsPanel.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var extLayout = new Grid();
        extLayout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        extLayout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });
        extLayout.RowDefinitions.Add(new RowDefinition { Height = GridLength.Auto });

        var extHeader = new DockPanel { Margin = new Thickness(0, 0, 0, 8) };

        var extHeaderRight = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        DockPanel.SetDock(extHeaderRight, Dock.Right);

        var addFolderBtn = MakeIconPillButton(
            YtIcons.Folder,
            "Добавить папку",
            "Добавить распакованное расширение Chromium (папку с manifest.json)",
            () => _ = OnAddCustomExtensionFolderAsync(),
            primary: false);

        var applyExtBtn = MakeIconPillButton(
            YtIcons.Refresh,
            "Применить",
            "Перезагрузить страницу YouTube Music, чтобы включённые расширения сработали",
            () => _engine.ReloadWebView(),
            primary: true);
        applyExtBtn.Margin = new Thickness(6, 0, 6, 0);

        var closeExtBtn = UiParts.MakeGhostIconButton(
            YtIcons.Stroke(YtIcons.Close, 14, 2.0),
            30,
            "Скрыть панель расширений",
            ToggleExtensionsPanel,
            cornerRadius: 9);

        extHeaderRight.Children.Add(addFolderBtn);
        extHeaderRight.Children.Add(applyExtBtn);
        extHeaderRight.Children.Add(closeExtBtn);
        extHeader.Children.Add(extHeaderRight);

        var extHeaderLeft = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        var extTitleIcon = YtIcons.StrokeResource(YtIcons.Plugins, 15, "Overlay.Accent.Glow", 1.85);
        if (extTitleIcon is FrameworkElement efe) efe.Margin = new Thickness(0, 0, 7, 0);
        extHeaderLeft.Children.Add(extTitleIcon);

        var extTitleTb = new TextBlock
        {
            Text = "Расширения из браузера:",
            FontSize = 12,
            FontWeight = FontWeights.SemiBold,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 9, 0)
        };
        extTitleTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        extTitleTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        extHeaderLeft.Children.Add(extTitleTb);

        _extSourceCombo = new ComboBox
        {
            Width = 224,
            Height = 30,
            FontSize = 11.5,
            VerticalAlignment = VerticalAlignment.Center,
            ToolTip = "Выберите Chromium-браузер, из которого нужно подтянуть расширения"
        };
        _extSourceCombo.SelectionChanged += (_, _) =>
        {
            if (_suppressUiEvents) return;
            RebuildExtensionsList();
        };
        extHeaderLeft.Children.Add(_extSourceCombo);
        extHeader.Children.Add(extHeaderLeft);

        Grid.SetRow(extHeader, 0);
        extLayout.Children.Add(extHeader);

        _extensionsStatusText = new TextBlock
        {
            Text = "Отметьте расширения, которые нужно включить в окне YouTube Music (например, VPN или блокировщик рекламы).",
            FontSize = 11.5,
            Margin = new Thickness(0, 0, 0, 8),
            TextWrapping = TextWrapping.Wrap
        };
        _extensionsStatusText.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
        _extensionsStatusText.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        Grid.SetRow(_extensionsStatusText, 1);
        extLayout.Children.Add(_extensionsStatusText);

        var listShell = new Border
        {
            CornerRadius = new CornerRadius(12),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(6)
        };
        listShell.SetResourceReference(Border.BackgroundProperty, "Overlay.Surface.Base");
        listShell.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        var extScroller = new ScrollViewer
        {
            MaxHeight = 205,
            VerticalScrollBarVisibility = ScrollBarVisibility.Auto,
            HorizontalScrollBarVisibility = ScrollBarVisibility.Disabled
        };
        _extensionsListHost = new StackPanel { Margin = new Thickness(0, 0, 4, 0) };
        extScroller.Content = _extensionsListHost;
        listShell.Child = extScroller;

        Grid.SetRow(listShell, 2);
        extLayout.Children.Add(listShell);

        _extensionsPanel.Child = extLayout;
        Grid.SetRow(_extensionsPanel, 2);
        root.Children.Add(_extensionsPanel);

        // =====================================================================
        // ROW 3: Embedded WebView2
        // =====================================================================
        WebView = new WebView2
        {
            DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 29, 29, 29)
        };
        Grid.SetRow(WebView, 3);
        root.Children.Add(WebView);

        frameBorder.Child = root;
        Content = frameBorder;

        // Lightweight watcher active ONLY while transient overlay tile is open:
        // dismisses immediately on any click outside its bounds or when overlay hides.
        _outsideClickTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(35) };
        _outsideClickTimer.Tick += OnOutsideClickWatchTick;

        PreviewKeyDown += (_, e) =>
        {
            if (e.Key == Key.Escape && _isInteractiveVisible)
            {
                e.Handled = true;
                HideToBackground();
            }
        };

        SourceInitialized += OnSourceInitialized;
        _engine.ExtensionsChanged += OnEngineExtensionsChanged;

        RefreshBrowserAndExtensionsUi();
    }

    internal void RegisterChildPopup(Window popup)
    {
        _childPopups.Add(popup);
        popup.Closed += (_, _) => _childPopups.Remove(popup);
    }

    private void OnOutsideClickWatchTick(object? sender, EventArgs e)
    {
        if (!_isInteractiveVisible)
        {
            _outsideClickTimer.Stop();
            return;
        }

        // Auto-hide if the user closes/hides the Overgrid overlay itself
        if (_windowService != null && !_windowService.IsOverlayOpen)
        {
            HideToBackground();
            return;
        }

        if (_suppressAutoDismiss)
            return;

        bool downNow = (GetAsyncKeyState(VK_LBUTTON) & 0x8000) != 0 ||
                       (GetAsyncKeyState(VK_RBUTTON) & 0x8000) != 0;

        if (!downNow)
        {
            _wasMouseDown = false;
            return;
        }

        if (_wasMouseDown)
            return;
        _wasMouseDown = true;

        // Short grace window so the click that opened the tile never immediately dismisses it
        if ((DateTime.UtcNow - _shownUtc).TotalMilliseconds < 320)
            return;

        // Keep open while user is picking from a ComboBox dropdown
        if (_browserCombo.IsDropDownOpen || _extSourceCombo.IsDropDownOpen)
            return;

        if (!GetCursorPos(out var pt))
            return;

        var hostHwnd = new WindowInteropHelper(this).Handle;
        if (hostHwnd != IntPtr.Zero && GetWindowRect(hostHwnd, out var rect))
        {
            if (pt.X >= rect.Left && pt.X <= rect.Right && pt.Y >= rect.Top && pt.Y <= rect.Bottom)
                return;
        }

        // Keep open if user clicked inside an active extension popup (e.g., VPN toggle)
        foreach (var child in _childPopups.ToList())
        {
            if (!child.IsVisible) continue;
            var childHwnd = new WindowInteropHelper(child).Handle;
            if (childHwnd != IntPtr.Zero && GetWindowRect(childHwnd, out var cr) &&
                pt.X >= cr.Left && pt.X <= cr.Right && pt.Y >= cr.Top && pt.Y <= cr.Bottom)
            {
                return;
            }
        }

        // Keep open if user clicked inside a WebView2 OAuth popup (e.g., Google Sign-In child dialog)
        var underCursor = WindowFromPoint(pt);
        if (underCursor != IntPtr.Zero)
        {
            var rootUnder = GetAncestor(underCursor, GA_ROOT);
            if (rootUnder != IntPtr.Zero)
            {
                _ = GetWindowThreadProcessId(rootUnder, out uint pid);
                if (pid == (uint)Environment.ProcessId && !IsMainOverlayOrDockWindow(rootUnder))
                {
                    // Could be a WPF popup (ComboBox dropdown) or WebView2 dialog
                    if (rootUnder == hostHwnd || GetWindow(rootUnder, GW_OWNER) == hostHwnd)
                        return;
                }
            }
        }

        // Click landed outside the transient tile -> dismiss back to background cleanly
        HideToBackground();
    }

    private static bool IsMainOverlayOrDockWindow(IntPtr hwnd)
    {
        var app = Application.Current;
        if (app == null) return false;

        foreach (Window w in app.Windows)
        {
            var h = new WindowInteropHelper(w).Handle;
            if (h == hwnd)
            {
                string typeName = w.GetType().Name;
                if (typeName.Contains("Overlay", StringComparison.OrdinalIgnoreCase) ||
                    typeName.Contains("DockBar", StringComparison.OrdinalIgnoreCase))
                {
                    return true;
                }
            }
        }
        return false;
    }

    private static Button MakeIconPillButton(string iconPath, string label, string tooltip, Action onClick, bool primary)
    {
        var (btn, _) = MakeMutableIconPillButton(iconPath, label, tooltip, onClick, primary);
        return btn;
    }

    private static (Button Button, TextBlock Label) MakeMutableIconPillButton(
        string iconPath,
        string label,
        string tooltip,
        Action onClick,
        bool primary = false)
    {
        var stack = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        var icon = YtIcons.Stroke(iconPath, 14, 1.9);
        if (icon is FrameworkElement ife) ife.Margin = new Thickness(0, 0, 6, 0);
        var tb = new TextBlock
        {
            Text = label,
            FontSize = 11.5,
            FontWeight = FontWeights.SemiBold,
            VerticalAlignment = VerticalAlignment.Center
        };
        stack.Children.Add(icon);
        stack.Children.Add(tb);

        var btn = UiParts.MakePillButton(
            stack,
            tooltip,
            onClick,
            primary: primary,
            padding: new Thickness(11, 0, 12, 0),
            height: 32,
            cornerRadius: 10);

        return (btn, tb);
    }

    public void RefreshBrowserAndExtensionsUi(bool forceRescan = false)
    {
        _suppressUiEvents = true;
        try
        {
            var browsers = _engine.GetInstalledBrowsers(refresh: forceRescan);
            var selected = _engine.GetSelectedBrowser();

            _browserCombo.Items.Clear();
            int selIdx = 0;
            for (int i = 0; i < browsers.Count; i++)
            {
                var b = browsers[i];
                _browserCombo.Items.Add(new ComboBoxItem
                {
                    Content = b.DisplayLabel,
                    Tag = b
                });
                if (string.Equals(b.Id, selected.Id, StringComparison.OrdinalIgnoreCase))
                    selIdx = i;
            }
            if (_browserCombo.Items.Count > 0)
                _browserCombo.SelectedIndex = selIdx;

            UpdateOpenInBrowserButtonState(selected);

            var chromiumBrowsers = browsers
                .Where(b => !b.IsBuiltIn && b.IsChromium && !string.IsNullOrWhiteSpace(b.UserDataPath))
                .ToList();

            string? prevSourceId = (_extSourceCombo.SelectedItem as ComboBoxItem)?.Tag is DetectedBrowserInfo prev
                ? prev.Id
                : null;

            _extSourceCombo.Items.Clear();
            int srcIdx = 0;
            for (int i = 0; i < chromiumBrowsers.Count; i++)
            {
                var cb = chromiumBrowsers[i];
                _extSourceCombo.Items.Add(new ComboBoxItem
                {
                    Content = cb.DisplayLabel,
                    Tag = cb
                });

                if (!selected.IsBuiltIn && selected.IsChromium &&
                    string.Equals(cb.Id, selected.Id, StringComparison.OrdinalIgnoreCase))
                {
                    srcIdx = i;
                }
                else if (prevSourceId != null &&
                         string.Equals(cb.Id, prevSourceId, StringComparison.OrdinalIgnoreCase))
                {
                    srcIdx = i;
                }
            }
            if (_extSourceCombo.Items.Count > 0)
                _extSourceCombo.SelectedIndex = srcIdx;

            _enableExtensionsCheck.IsChecked = _engine.Settings.EnableBrowserExtensions;
        }
        finally
        {
            _suppressUiEvents = false;
        }

        RebuildExtensionsList();
    }

    private void OnBrowserComboSelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_suppressUiEvents) return;
        if (_browserCombo.SelectedItem is not ComboBoxItem cbi || cbi.Tag is not DetectedBrowserInfo browser)
            return;

        _engine.SelectBrowser(browser);
        UpdateOpenInBrowserButtonState(browser);

        if (!browser.IsBuiltIn && browser.IsChromium && !string.IsNullOrWhiteSpace(browser.UserDataPath))
        {
            _suppressUiEvents = true;
            try
            {
                for (int i = 0; i < _extSourceCombo.Items.Count; i++)
                {
                    if (_extSourceCombo.Items[i] is ComboBoxItem srcItem &&
                        srcItem.Tag is DetectedBrowserInfo srcBrowser &&
                        string.Equals(srcBrowser.Id, browser.Id, StringComparison.OrdinalIgnoreCase))
                    {
                        _extSourceCombo.SelectedIndex = i;
                        break;
                    }
                }
            }
            finally
            {
                _suppressUiEvents = false;
            }
            RebuildExtensionsList();
            SetBarFeedback($"Выбран {browser.Name} · можно открыть окно в нём или включить его расширения.", isError: false);
        }
        else if (!browser.IsBuiltIn)
        {
            SetBarFeedback($"Выбран {browser.Name} · нажмите «Открыть в {browser.ShortName}».", isError: false);
        }
        else
        {
            SetBarFeedback("Используется встроенное окно WebView2.", isError: false);
        }
    }

    private void UpdateOpenInBrowserButtonState(DetectedBrowserInfo browser)
    {
        if (browser.IsBuiltIn)
        {
            _openInBrowserText.Text = "Открыть в браузере";
            _openInBrowserBtn.IsEnabled = false;
            _openInBrowserBtn.ToolTip = "Выберите установленный на ПК браузер из списка слева, чтобы открыть окно в нём";
        }
        else
        {
            _openInBrowserText.Text = $"Открыть в {browser.ShortName}";
            _openInBrowserBtn.IsEnabled = true;
            _openInBrowserBtn.ToolTip = $"Открыть текущую страницу / авторизацию в {browser.Name} ({browser.ExecutablePath})";
        }
    }

    private void OnOpenInSelectedBrowserClicked()
    {
        var (ok, msg) = _engine.LaunchCurrentUrlInSelectedBrowser(preferSignIn: !_engine.State.IsSignedIn);
        SetBarFeedback(msg, isError: !ok);
    }

    private void ToggleExtensionsPanel()
    {
        _extensionsPanelExpanded = !_extensionsPanelExpanded;
        _extensionsPanel.Visibility = _extensionsPanelExpanded ? Visibility.Visible : Visibility.Collapsed;
        UpdateExtensionsToggleVisual(
            _engine.Settings.EnableBrowserExtensions ? _engine.Settings.EnabledExtensionPaths.Count : 0);
        if (_extensionsPanelExpanded)
            RebuildExtensionsList();
    }

    private void UpdateExtensionsToggleVisual(int activeCount)
    {
        bool highlight = activeCount > 0 || _extensionsPanelExpanded;
        _toggleExtensionsBtn.SetResourceReference(
            Control.BackgroundProperty,
            highlight ? "Overlay.Control.Hover" : "Overlay.Control.Idle");
        _toggleExtensionsBtn.SetResourceReference(
            Control.BorderBrushProperty,
            highlight ? "Overlay.Border.Accent" : "Overlay.Border.Subtle");
    }

    private async Task OnEnableExtensionsToggledAsync(bool enabled)
    {
        if (_suppressUiEvents) return;

        if (enabled && _engine.Settings.EnabledExtensionPaths.Count == 0 && !_extensionsPanelExpanded)
        {
            _extensionsPanelExpanded = true;
            _extensionsPanel.Visibility = Visibility.Visible;
        }

        SetExtensionsStatus("Применяем настройки расширений...", isError: false);
        var (ok, msg) = await _engine.SetBrowserExtensionsEnabledAsync(enabled);
        SetExtensionsStatus(msg, isError: !ok);
        SetBarFeedback(msg, isError: !ok);
        RebuildExtensionsList();
    }

    private async Task OnAddCustomExtensionFolderAsync()
    {
        _suppressAutoDismiss = true;
        try
        {
            var dlg = new OpenFolderDialog
            {
                Title = "Выберите папку распакованного расширения Chromium (с файлом manifest.json)"
            };

            if (dlg.ShowDialog(this) != true || string.IsNullOrWhiteSpace(dlg.FolderName))
                return;

            SetExtensionsStatus("Загрузка расширения из выбранной папки...", isError: false);
            var (ok, msg) = await _engine.AddCustomExtensionFolderAsync(dlg.FolderName);
            SetExtensionsStatus(msg, isError: !ok);
            SetBarFeedback(msg, isError: !ok);

            _suppressUiEvents = true;
            _enableExtensionsCheck.IsChecked = _engine.Settings.EnableBrowserExtensions;
            _suppressUiEvents = false;
            RebuildExtensionsList();
        }
        finally
        {
            _suppressAutoDismiss = false;
            _shownUtc = DateTime.UtcNow;
        }
    }

    private void OnEngineExtensionsChanged()
    {
        if (!Dispatcher.CheckAccess())
        {
            Dispatcher.BeginInvoke(RebuildExtensionsList);
            return;
        }
        RebuildExtensionsList();
    }

    private void RebuildExtensionsList()
    {
        var sourceBrowser = (_extSourceCombo.SelectedItem as ComboBoxItem)?.Tag as DetectedBrowserInfo
            ?? _engine.GetDefaultExtensionSourceBrowser();

        var extensions = _engine.GetExtensionsForBrowser(sourceBrowser);
        int activeCount = _engine.Settings.EnableBrowserExtensions
            ? _engine.Settings.EnabledExtensionPaths.Count
            : 0;

        _toggleExtensionsText.Text = activeCount > 0
            ? $"Расширения ({activeCount})"
            : $"Расширения ({extensions.Count})";
        UpdateExtensionsToggleVisual(activeCount);

        _extensionsListHost.Children.Clear();

        if (extensions.Count == 0)
        {
            string hint = sourceBrowser == null
                ? "На компьютере не найдено профилей Chromium-браузеров с расширениями (Chrome, Edge, Yandex, Brave, Opera, Vivaldi).\nВы можете добавить распакованное расширение вручную кнопкой «Добавить папку»."
                : $"В браузере {sourceBrowser.Name} не найдено установленных расширений.\nВыберите другой браузер выше или добавьте папку расширения вручную.";

            var emptyTb = new TextBlock
            {
                Text = hint,
                FontSize = 11.5,
                TextWrapping = TextWrapping.Wrap,
                TextAlignment = TextAlignment.Center,
                Margin = new Thickness(12, 16, 12, 16)
            };
            emptyTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Muted");
            emptyTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
            _extensionsListHost.Children.Add(emptyTb);
            return;
        }

        foreach (var ext in extensions)
            _extensionsListHost.Children.Add(CreateExtensionRow(ext));
    }

    private Border CreateExtensionRow(BrowserExtensionInfo ext)
    {
        bool effectivelyActive = _engine.Settings.EnableBrowserExtensions && ext.IsEnabled;

        var dock = new DockPanel
        {
            Margin = new Thickness(effectivelyActive ? 11 : 8, 6, 8, 6)
        };

        var rightActions = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        DockPanel.SetDock(rightActions, Dock.Right);

        if (effectivelyActive && !string.IsNullOrWhiteSpace(ext.BestUiPagePath) && !string.IsNullOrWhiteSpace(ext.LoadedWebViewId))
        {
            var openPopupBtn = MakeIconPillButton(
                YtIcons.Sliders,
                "Открыть",
                "Открыть окно настроек / popup этого расширения (например, для включения VPN)",
                () => _ = OpenPopupForExtensionAsync(ext),
                primary: false);
            openPopupBtn.Height = 28;
            rightActions.Children.Add(openPopupBtn);
        }

        if (ext.IsCustom)
        {
            var delBtn = UiParts.MakeGhostIconButton(
                YtIcons.Stroke(YtIcons.Trash, 14, 1.85),
                28,
                "Удалить это пользовательское расширение из списка",
                () => _ = RemoveCustomExtensionAsync(ext),
                cornerRadius: 8,
                dangerHover: true);
            delBtn.Margin = new Thickness(6, 0, 0, 0);
            rightActions.Children.Add(delBtn);
        }

        dock.Children.Add(rightActions);

        var cb = new CheckBox
        {
            IsChecked = ext.IsEnabled,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 6, 0),
            ToolTip = "Включить / отключить это расширение в окне YouTube Music"
        };
        cb.Checked += async (_, _) => await HandleExtensionRowToggleAsync(ext, true);
        cb.Unchecked += async (_, _) => await HandleExtensionRowToggleAsync(ext, false);
        DockPanel.SetDock(cb, Dock.Left);
        dock.Children.Add(cb);

        var infoStack = new StackPanel { VerticalAlignment = VerticalAlignment.Center };

        var titleLine = new StackPanel { Orientation = Orientation.Horizontal };
        var nameTb = new TextBlock
        {
            Text = ext.Name,
            FontSize = 12,
            FontWeight = effectivelyActive ? FontWeights.SemiBold : FontWeights.Medium,
            TextTrimming = TextTrimming.CharacterEllipsis
        };
        nameTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        nameTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        titleLine.Children.Add(nameTb);

        string metaBadge = string.IsNullOrWhiteSpace(ext.Version)
            ? $"  ·  {ext.BrowserName} ({ext.ProfileName})"
            : $"  v{ext.Version}  ·  {ext.BrowserName} ({ext.ProfileName})";

        var metaTb = new TextBlock
        {
            Text = metaBadge,
            FontSize = 10.5,
            VerticalAlignment = VerticalAlignment.Center
        };
        metaTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
        metaTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");
        titleLine.Children.Add(metaTb);
        infoStack.Children.Add(titleLine);

        if (!string.IsNullOrWhiteSpace(ext.LastError))
        {
            var errTb = new TextBlock
            {
                Text = ext.LastError,
                FontSize = 10.5,
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 2, 0, 0)
            };
            errTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Danger.Hover");
            infoStack.Children.Add(errTb);
        }

        dock.Children.Add(infoStack);

        var row = UiParts.CreateInteractiveRow(dock, effectivelyActive, _ => { }, cornerRadius: 9);
        row.Cursor = Cursors.Arrow;
        return row;
    }

    private async Task OpenPopupForExtensionAsync(BrowserExtensionInfo ext)
    {
        var (ok, msg) = await _engine.OpenExtensionPopupAsync(ext);
        SetExtensionsStatus(msg, isError: !ok);
    }

    private async Task RemoveCustomExtensionAsync(BrowserExtensionInfo ext)
    {
        await _engine.RemoveCustomExtensionFolderAsync(ext.SourceFolderPath);
        RebuildExtensionsList();
    }

    private async Task HandleExtensionRowToggleAsync(BrowserExtensionInfo ext, bool enable)
    {
        SetExtensionsStatus(enable ? $"Включаем «{ext.Name}»..." : $"Отключаем «{ext.Name}»...", isError: false);
        var (ok, msg) = await _engine.ToggleExtensionAsync(ext, enable);

        _suppressUiEvents = true;
        _enableExtensionsCheck.IsChecked = _engine.Settings.EnableBrowserExtensions;
        _suppressUiEvents = false;

        SetExtensionsStatus(msg, isError: !ok);
        SetBarFeedback(msg, isError: !ok);
        RebuildExtensionsList();
    }

    private void SetBarFeedback(string message, bool isError)
    {
        _barFeedbackText.Text = message;
        _barFeedbackText.SetResourceReference(
            TextBlock.ForegroundProperty,
            isError ? "Overlay.Danger.Hover" : "Overlay.Success.Brush");
    }

    private void SetExtensionsStatus(string message, bool isError)
    {
        _extensionsStatusText.Text = message;
        _extensionsStatusText.SetResourceReference(
            TextBlock.ForegroundProperty,
            isError ? "Overlay.Danger.Hover" : "Overlay.Text.Secondary");
    }

    private void OnSourceInitialized(object? sender, EventArgs e)
    {
        var hwnd = new WindowInteropHelper(this).Handle;
        if (hwnd == IntPtr.Zero) return;

        int useDark = 1;
        try { _ = DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, ref useDark, Marshal.SizeOf<int>()); } catch { }

        // Native Windows 11 rounded corners on frameless overlay tile
        int roundPref = DWMWCP_ROUND;
        try { _ = DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, ref roundPref, Marshal.SizeOf<int>()); } catch { }

        // Always keep as ToolWindow so it NEVER appears in Windows Taskbar or Alt+Tab
        SetToolWindowStyle(hwnd, enabled: true);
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
        _shownUtc = DateTime.UtcNow;
        _wasMouseDown = true; // Ignore mouse button still held from the trigger click

        // Position centered inside Overgrid's active OverlayWindow bounds (feels like a temporary tile inside the overlay!)
        Rect overlayBounds = GetOverlayBounds();
        Width = Math.Clamp(Math.Round(overlayBounds.Width * 0.78), 780, Math.Min(1080, overlayBounds.Width - 64));
        Height = Math.Clamp(Math.Round(overlayBounds.Height * 0.78), 480, Math.Min(700, overlayBounds.Height - 90));
        Left = Math.Round(overlayBounds.Left + (overlayBounds.Width - Width) / 2.0);
        Top = Math.Round(overlayBounds.Top + (overlayBounds.Height - Height) / 2.0 + 12);

        ShowInTaskbar = false;
        Topmost = true;

        if (!IsVisible)
            Show();

        if (WindowState == WindowState.Minimized)
            WindowState = WindowState.Normal;

        var hwnd = new WindowInteropHelper(this).Handle;
        if (hwnd != IntPtr.Zero)
            SetToolWindowStyle(hwnd, enabled: true); // Strictly stays out of taskbar & Alt+Tab

        Activate();
        Focus();

        _outsideClickTimer.Start();
        InteractiveVisibilityChanged?.Invoke();
    }

    public void HideToBackground()
    {
        if (!_isInteractiveVisible && Left < -10000) return;

        _isInteractiveVisible = false;
        _outsideClickTimer.Stop();

        // Close any transient extension popups owned by this tile
        foreach (var popup in _childPopups.ToList())
        {
            try { popup.Close(); } catch { }
        }
        _childPopups.Clear();

        Topmost = false;
        ShowInTaskbar = false;
        Left = -32000;
        Top = -32000;

        var hwnd = new WindowInteropHelper(this).Handle;
        if (hwnd != IntPtr.Zero)
            SetToolWindowStyle(hwnd, enabled: true);

        InteractiveVisibilityChanged?.Invoke();
    }

    private static Rect GetOverlayBounds()
    {
        var app = Application.Current;
        if (app != null)
        {
            foreach (Window w in app.Windows)
            {
                if (w.IsVisible && w.ActualWidth > 400 && w.ActualHeight > 300 &&
                    w.GetType().Name.Contains("Overlay", StringComparison.OrdinalIgnoreCase))
                {
                    return new Rect(w.Left, w.Top, w.ActualWidth, w.ActualHeight);
                }
            }
        }
        return SystemParameters.WorkArea;
    }

    public void ForceClose()
    {
        _allowRealClose = true;
        _outsideClickTimer.Stop();
        _engine.ExtensionsChanged -= OnEngineExtensionsChanged;
        foreach (var popup in _childPopups.ToList())
        {
            try { popup.Close(); } catch { }
        }
        _childPopups.Clear();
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

    private static T? FindParent<T>(DependencyObject? child) where T : DependencyObject
    {
        while (child != null)
        {
            if (child is T found) return found;
            child = VisualTreeHelper.GetParent(child);
        }
        return null;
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

    private const uint GA_ROOT = 2;
    private const uint GW_OWNER = 4;

    [StructLayout(LayoutKind.Sequential)]
    private struct POINT { public int X; public int Y; }

    [StructLayout(LayoutKind.Sequential)]
    private struct RECT { public int Left; public int Top; public int Right; public int Bottom; }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern int GetWindowLong(IntPtr hWnd, int nIndex);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern int SetWindowLong(IntPtr hWnd, int nIndex, int dwNewLong);

    [DllImport("user32.dll")]
    private static extern short GetAsyncKeyState(int vKey);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetCursorPos(out POINT lpPoint);

    [DllImport("user32.dll")]
    [return: MarshalAs(UnmanagedType.Bool)]
    private static extern bool GetWindowRect(IntPtr hWnd, out RECT lpRect);

    [DllImport("user32.dll")]
    private static extern IntPtr WindowFromPoint(POINT pt);

    [DllImport("user32.dll")]
    private static extern IntPtr GetAncestor(IntPtr hwnd, uint gaFlags);

    [DllImport("user32.dll")]
    private static extern IntPtr GetWindow(IntPtr hWnd, uint uCmd);

    [DllImport("user32.dll")]
    private static extern uint GetWindowThreadProcessId(IntPtr hWnd, out uint lpdwProcessId);

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);
}

/// <summary>
/// Companion popup window that renders a WebView2 browser extension's popup or options page
/// (chrome-extension://<id>/<page>) using the shared CoreWebView2Environment so VPNs/adblockers
/// can be toggled directly inside the YouTube Music session.
/// </summary>
internal sealed class YtExtensionPopupWindow : Window
{
    private const int GWL_EXSTYLE = -20;
    private const int WS_EX_TOOLWINDOW = 0x00000080;
    private const int DWMWA_USE_IMMERSIVE_DARK_MODE = 20;
    private const int DWMWA_WINDOW_CORNER_PREFERENCE = 33;
    private const int DWMWCP_ROUND = 2;

    private readonly string _url;
    private readonly CoreWebView2Environment _env;
    private readonly WebView2 _webView;

    public YtExtensionPopupWindow(string extensionName, string url, CoreWebView2Environment env, Window? owner)
    {
        _url = url;
        _env = env;

        Title = $"Расширение: {extensionName}";
        Width = 440;
        Height = 580;
        MinWidth = 340;
        MinHeight = 360;
        WindowStyle = WindowStyle.SingleBorderWindow;
        ShowInTaskbar = false;
        Topmost = true;
        WindowStartupLocation = owner != null ? WindowStartupLocation.CenterOwner : WindowStartupLocation.CenterScreen;
        if (owner != null && owner.IsVisible)
            Owner = owner;

        SetResourceReference(BackgroundProperty, "Overlay.Surface.Base");

        _webView = new WebView2
        {
            DefaultBackgroundColor = System.Drawing.Color.FromArgb(255, 29, 29, 29)
        };
        Content = _webView;

        SourceInitialized += (_, _) =>
        {
            var hwnd = new WindowInteropHelper(this).Handle;
            if (hwnd == IntPtr.Zero) return;
            int useDark = 1;
            int roundPref = DWMWCP_ROUND;
            try { _ = DwmSetWindowAttribute(hwnd, DWMWA_USE_IMMERSIVE_DARK_MODE, ref useDark, Marshal.SizeOf<int>()); } catch { }
            try { _ = DwmSetWindowAttribute(hwnd, DWMWA_WINDOW_CORNER_PREFERENCE, ref roundPref, Marshal.SizeOf<int>()); } catch { }
            try
            {
                int ex = GetWindowLong(hwnd, GWL_EXSTYLE);
                SetWindowLong(hwnd, GWL_EXSTYLE, ex | WS_EX_TOOLWINDOW);
            }
            catch { }
        };

        Closed += (_, _) =>
        {
            try { _webView.Dispose(); } catch { }
        };
    }

    public async Task InitializeAsync()
    {
        await _webView.EnsureCoreWebView2Async(_env);
        _webView.CoreWebView2.Navigate(_url);
    }

    [DllImport("user32.dll", SetLastError = true)]
    private static extern int GetWindowLong(IntPtr hWnd, int nIndex);

    [DllImport("user32.dll", SetLastError = true)]
    private static extern int SetWindowLong(IntPtr hWnd, int nIndex, int dwNewLong);

    [DllImport("dwmapi.dll")]
    private static extern int DwmSetWindowAttribute(IntPtr hwnd, int attr, ref int attrValue, int attrSize);
}
