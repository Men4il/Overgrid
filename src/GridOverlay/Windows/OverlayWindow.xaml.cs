using System.Windows;
using System.Windows.Controls;
using System.Windows.Controls.Primitives;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Threading;
using GridOverlay.Controls;
using GridOverlay.Models;
using GridOverlay.Native;
using GridOverlay.Plugins;
using GridOverlay.PluginSdk;
using GridOverlay.Services;
using WinForms = System.Windows.Forms;
using MediaColor = System.Windows.Media.Color;

namespace GridOverlay.Windows;

public partial class OverlayWindow : Window, IBoardService, IWindowService, IHotkeyService
{
    private const int MainHotkeyId = 0x9001;
    private const int CaptureWindowHotkeyId = 0x9002;

    private enum HotkeyRecordingTarget
    {
        None,
        ToggleOverlay,
        CaptureFocusedWindow
    }

    private readonly OverlayConfig _config;
    private readonly WindowDockManager _dockManager = new();
    private readonly ToastOverlayWindow _toastWindow = new();
    private readonly DockBarWindow _dockBarWindow;
    private readonly GlobalInputHook _globalInputHook;
    private readonly Dictionary<string, Border> _windowHostBorders = new();
    private readonly Dictionary<string, Border> _tileCards = new();
    private readonly Dictionary<string, TileFloatingControlsWindow> _floatingControls = new();
    private readonly List<(FrameworkElement Element, double RestingOpacity)> _openModeOnlyChrome = new();
    private readonly Dictionary<int, Action> _pluginHotkeys = new();
    private readonly DispatcherTimer _watchdogTimer;
    private readonly DispatcherTimer _edgeSensorTimer;

    private TileBubbleSettingsWindow? _activeBubble;
    private DateTime? _dockOutsideSinceUtc;
    private int _nextPluginHotkeyId = 0x9100;
    private int _activeModalDialogCount;
    private IntPtr _hwnd = IntPtr.Zero;
    private HwndSource? _hwndSource;
    private bool _isOpen = true;
    private HotkeyRecordingTarget _recordingHotkeyTarget = HotkeyRecordingTarget.None;
    private bool _suppressUiEvents;
    private bool _isShuttingDown;
    private bool _isDockBarAutoRevealed;
    private string? _activeHubTab;
    private int _zCounter = 60;
    private int _stickerCascadeIndex;
    private int _overlayTransitionGen;
    private int _drawerAnimGen;
    private int _dockAnimGen;

    // Active Space + Left-Click-Drag state
    private TileItem? _spaceDragTile;
    private Border? _spaceDragCard;
    private int _spaceDragStartMouseX;
    private int _spaceDragStartMouseY;
    private double _spaceDragStartLeft;
    private double _spaceDragStartTop;
    private bool _spaceDragHasMoved;
    private bool _spaceDragDetachedFromGrid;
    private System.Windows.Media.Brush? _spaceDragOrigBorderBrush;
    private Thickness _spaceDragOrigBorderThickness;

    // Accessors for controls hosted in the dedicated always-on-top DockBarWindow
    private Border EdgeHotzone => _dockBarWindow.EdgeHotzone;
    private Border EdgeIndicatorLine => _dockBarWindow.EdgeIndicatorLine;
    private Grid DockBarContainer => _dockBarWindow.DockBarContainer;
    private TranslateTransform DockBarSlideTransform => _dockBarWindow.DockBarSlideTransform;
    private System.Windows.Shapes.Path LeftConcaveEar => _dockBarWindow.LeftConcaveEar;
    private System.Windows.Shapes.Path RightConcaveEar => _dockBarWindow.RightConcaveEar;
    private Border UnifiedHubShell => _dockBarWindow.UnifiedHubShell;
    private StackPanel HubOuterStack => _dockBarWindow.HubOuterStack;
    private StackPanel HubPillStack => _dockBarWindow.HubPillStack;
    private Border ActiveBoardPillBorder => _dockBarWindow.ActiveBoardPillBorder;
    private TextBlock ActiveBoardPillText => _dockBarWindow.ActiveBoardPillText;
    private Border HubNavBorder => _dockBarWindow.HubNavBorder;
    private StackPanel HubNavStack => _dockBarWindow.HubNavStack;
    private StackPanel HubActionsStack => _dockBarWindow.HubActionsStack;
    private StackPanel PluginDockStartSlot => _dockBarWindow.PluginDockStartSlot;
    private StackPanel PluginDockEndSlot => _dockBarWindow.PluginDockEndSlot;
    private System.Windows.Controls.Button TabBtnBoard => _dockBarWindow.TabBtnBoard;
    private System.Windows.Controls.Button TabBtnSettings => _dockBarWindow.TabBtnSettings;
    private System.Windows.Controls.Button TabBtnPlugins => _dockBarWindow.TabBtnPlugins;
    private Border PillDivider => _dockBarWindow.PillDivider;
    private System.Windows.Controls.Button BtnAddQuick => _dockBarWindow.BtnAddQuick;
    private System.Windows.Controls.Button BtnPinQuick => _dockBarWindow.BtnPinQuick;
    private System.Windows.Controls.Button BtnHideQuick => _dockBarWindow.BtnHideQuick;
    private System.Windows.Controls.Button BtnExitQuick => _dockBarWindow.BtnExitQuick;
    private Border HubDrawerBorder => _dockBarWindow.HubDrawerBorder;
    private ScaleTransform DrawerScaleTransform => _dockBarWindow.DrawerScaleTransform;
    private TranslateTransform DrawerSlideTransform => _dockBarWindow.DrawerSlideTransform;
    private Grid SectionBoard => _dockBarWindow.SectionBoard;
    private Grid SectionSettings => _dockBarWindow.SectionSettings;
    private Border SectionPlugins => _dockBarWindow.SectionPlugins;
    private WrapPanel BoardsPillWrap => _dockBarWindow.BoardsPillWrap;
    private System.Windows.Controls.Button BtnDeleteBoard => _dockBarWindow.BtnDeleteBoard;
    private TextBlock ModeStatusText => _dockBarWindow.ModeStatusText;
    private System.Windows.Controls.Button BtnToggleBoardMode => _dockBarWindow.BtnToggleBoardMode;
    private StackPanel GridSizePanel => _dockBarWindow.GridSizePanel;
    private System.Windows.Controls.TextBox GridColsBox => _dockBarWindow.GridColsBox;
    private System.Windows.Controls.TextBox GridRowsBox => _dockBarWindow.GridRowsBox;
    private System.Windows.Controls.Button BtnAnchorDefault => _dockBarWindow.BtnAnchorDefault;
    private TextBlock AnchorStatusText => _dockBarWindow.AnchorStatusText;
    private Slider HiddenOpacitySlider => _dockBarWindow.HiddenOpacitySlider;
    private TextBlock HiddenOpacityText => _dockBarWindow.HiddenOpacityText;
    private StackPanel PerTileVisibilityStack => _dockBarWindow.PerTileVisibilityStack;
    private System.Windows.Controls.Button BtnHotkey => _dockBarWindow.BtnHotkey;
    private System.Windows.Controls.Button BtnCaptureHotkey => _dockBarWindow.BtnCaptureHotkey;
    private System.Windows.Controls.ComboBox MonitorCombo => _dockBarWindow.MonitorCombo;
    private System.Windows.Controls.ComboBox DockEdgeCombo => _dockBarWindow.DockEdgeCombo;
    private System.Windows.Controls.CheckBox ChkAutoHideBar => _dockBarWindow.ChkAutoHideBar;
    private System.Windows.Controls.CheckBox ChkShowBackdropDots => _dockBarWindow.ChkShowBackdropDots;
    private System.Windows.Controls.Button BtnNotifyAlways => _dockBarWindow.BtnNotifyAlways;
    private System.Windows.Controls.Button BtnNotifyOverlayOnly => _dockBarWindow.BtnNotifyOverlayOnly;
    private TextBlock NotifyModeStatusText => _dockBarWindow.NotifyModeStatusText;
    private TextBlock StatusHintText => _dockBarWindow.StatusHintText;
    private TextBlock PluginsSummaryTitle => _dockBarWindow.PluginsSummaryTitle;

    public PluginManager PluginManager { get; }
    public event Action? TrayMenuInvalidated;

    private BoardConfig ActiveBoardModel => _config.ActiveBoard;

    public OverlayWindow(bool safeMode = false)
    {
        InitializeComponent();

        _dockBarWindow = new DockBarWindow(this);
        _globalInputHook = new GlobalInputHook(Dispatcher, TryStartSpaceDrag, OnSpaceDragMove, OnSpaceDragEnd);

        _config = ConfigService.Load();

        PluginManager = new PluginManager(
            safeMode,
            boardService: this,
            windowService: this,
            hotkeyService: this,
            showStatusHint: msg => Dispatcher.Invoke(() =>
            {
                StatusHintText.Text = msg;
                ShowNotification("GridOverlay", msg, "ℹ");
            }),
            showNotification: (title, msg, icon) => Dispatcher.Invoke(() => ShowNotification(title, msg, icon)),
            requestUiRefresh: () => Dispatcher.Invoke(() =>
            {
                RebuildPluginSlots();
                UpdatePluginsSummary();
                RebuildGridUi();
                TrayMenuInvalidated?.Invoke();
            }),
            onPluginsStateChanged: () => Dispatcher.Invoke(() =>
            {
                if (PluginManager == null) return;
                _config.Plugins.EnabledIds = PluginManager.GetEnabledIds();
                _config.Plugins.PriorityOrder = PluginManager.GetPriorityOrderSnapshot();
                UpdatePluginsSummary();
                ConfigService.Save(_config);
            }));

        _dockManager.AttachPluginHooks(PluginManager.Hooks, BuildTileSnapshotById);
        _dockManager.DockedWindowClosed += OnDockedWindowClosed;
        _dockManager.DockedWindowActivated += OnDockedWindowActivated;
        _dockManager.SetActiveBoard(ActiveBoardModel.Id);

        HiddenOpacitySlider.Value = _config.HiddenOpacity;
        HiddenOpacityText.Text = $"{_config.HiddenOpacity}%";
        BtnHotkey.Content = _config.HotkeyDisplay;
        BtnCaptureHotkey.Content = _config.CaptureWindowHotkeyDisplay;

        PopulateMonitors();
        SyncDockEdgeCombo();
        SyncNotificationModeButtons();
        ApplyBackdropDotsVisibility();

        _watchdogTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(200) };
        _watchdogTimer.Tick += (_, _) =>
        {
            _dockManager.PeriodicGuard();
            if (_isOpen)
                RaiseTopChrome();
        };

        _edgeSensorTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(75) };
        _edgeSensorTimer.Tick += EdgeSensorTimer_Tick;

        SourceInitialized += OverlayWindow_SourceInitialized;
        Loaded += OverlayWindow_Loaded;
    }

    private void OverlayWindow_SourceInitialized(object? sender, EventArgs e)
    {
        _hwnd = new WindowInteropHelper(this).Handle;
        Win32.SetToolWindow(_hwnd);

        _hwndSource = HwndSource.FromHwnd(_hwnd);
        _hwndSource?.AddHook(WndProc);

        RegisterConfiguredHotkey();
        RegisterCaptureWindowHotkey();
    }

    private void OverlayWindow_Loaded(object? sender, RoutedEventArgs e)
    {
        ApplyMonitorBounds();
        _toastWindow.PositionOnMonitor(_config.MonitorIndex);
        ApplyDockBarPlacement();

        PluginManager.DiscoverAndRestore(_config.Plugins.EnabledIds, _config.Plugins.PriorityOrder);

        RebuildPluginSlots();
        UpdatePluginsSummary();
        SyncBoardHeaderControls();
        RebuildGridUi();
        SetOverlayOpen(true);
        _watchdogTimer.Start();
        _edgeSensorTimer.Start();

        ShowNotification("GridOverlay готов", $"Горячая клавиша: {_config.HotkeyDisplay}", "✦");
    }

    private void OnDockedWindowActivated(string tileId)
    {
        if (!_isOpen || _isShuttingDown) return;

        Dispatcher.BeginInvoke(() =>
        {
            if (!_isOpen || _isShuttingDown) return;

            if (_tileCards.TryGetValue(tileId, out var card))
                System.Windows.Controls.Panel.SetZIndex(card, ++_zCounter);

            if (_activeHubTab != null &&
                Win32.GetCursorPos(out var cur) &&
                !_dockBarWindow.ContainsScreenPoint(cur.X, cur.Y))
            {
                CloseHubDrawer();
            }

            RaiseTopChrome();
            // Follow-up re-assertion after 45ms for Chromium/Electron post-focus Z-order adjustments
            var t = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(45) };
            t.Tick += (_, _) =>
            {
                t.Stop();
                if (_isOpen && !_isShuttingDown)
                    RaiseTopChrome();
            };
            t.Start();
        });
    }

    /// <summary>
    /// Enforces flicker-free top-down Win32 Z-order layering:
    /// 1. DockBarWindow (configuration panel &amp; drawer) — ALWAYS above all cells and docked apps
    /// 2. Active TileBubbleSettingsWindow (when open)
    /// 3. Each docked tile in descending Z-order: its TileFloatingControlsWindow (resize frame + ⚙/✕) directly above its docked app
    /// Skips no-op SetWindowPos calls when the window is already in its exact Z-order slot.
    /// </summary>
    private void RaiseTopChrome()
    {
        if (!_isOpen || _isShuttingDown || _activeModalDialogCount > 0)
            return;

        IntPtr prevHwnd = IntPtr.Zero;

        if (_dockBarWindow.IsVisible)
        {
            var dockHwnd = _dockBarWindow.Hwnd;
            if (dockHwnd != IntPtr.Zero)
            {
                Win32.SetWindowPos(
                    dockHwnd,
                    Win32.HWND_TOPMOST,
                    0, 0, 0, 0,
                    Win32.SWP_NOMOVE | Win32.SWP_NOSIZE | Win32.SWP_NOACTIVATE);
                prevHwnd = dockHwnd;
            }
        }

        if (_activeBubble != null && _activeBubble.IsVisible)
        {
            var bHwnd = new WindowInteropHelper(_activeBubble).Handle;
            if (bHwnd != IntPtr.Zero)
            {
                PlaceWindowBelowOrTopMost(bHwnd, prevHwnd);
                prevHwnd = bHwnd;
            }
        }

        // Stack docked tiles from front-most to back-most so each tile's resize frame & ⚙/✕ sits right above
        // its own docked window without bleeding on top of higher-Z-order docked windows.
        var orderedTiles = ActiveBoardModel.Tiles
            .Where(t => _floatingControls.ContainsKey(t.Id))
            .OrderByDescending(t => _tileCards.TryGetValue(t.Id, out var c) ? System.Windows.Controls.Panel.GetZIndex(c) : 0)
            .ToList();

        foreach (var tile in orderedTiles)
        {
            if (_floatingControls.TryGetValue(tile.Id, out var fc) && fc.IsVisible)
            {
                var fcHwnd = fc.Hwnd;
                if (fcHwnd != IntPtr.Zero)
                {
                    PlaceWindowBelowOrTopMost(fcHwnd, prevHwnd);
                    prevHwnd = fcHwnd;
                }
            }

            var dockedHwnd = _dockManager.GetActiveDockedHandle(tile.Id);
            if (dockedHwnd != IntPtr.Zero)
            {
                PlaceWindowBelowOrTopMost(dockedHwnd, prevHwnd);
                prevHwnd = dockedHwnd;
            }
        }
    }

    private static void PlaceWindowBelowOrTopMost(IntPtr hwnd, IntPtr insertAfter)
    {
        if (insertAfter == IntPtr.Zero)
        {
            Win32.SetWindowPos(
                hwnd,
                Win32.HWND_TOPMOST,
                0, 0, 0, 0,
                Win32.SWP_NOMOVE | Win32.SWP_NOSIZE | Win32.SWP_NOACTIVATE);
            return;
        }

        bool isAlreadyTopMost = (Win32.GetWindowLong(hwnd, Win32.GWL_EXSTYLE) & Win32.WS_EX_TOPMOST) != 0;
        if (isAlreadyTopMost && Win32.GetWindow(hwnd, Win32.GW_HWNDPREV) == insertAfter)
            return;

        Win32.SetWindowPosTopMostBelow(
            hwnd,
            insertAfter,
            0, 0, 0, 0,
            Win32.SWP_NOMOVE | Win32.SWP_NOSIZE | Win32.SWP_NOACTIVATE);
    }

    private bool? ShowTopModalDialog(Window dialog)
    {
        _activeModalDialogCount++;
        try
        {
            return dialog.ShowDialog();
        }
        finally
        {
            _activeModalDialogCount--;
            if (_isOpen && !_isShuttingDown)
                RaiseTopChrome();
        }
    }

    private void ApplyBackdropDotsVisibility()
    {
        _suppressUiEvents = true;
        ChkShowBackdropDots.IsChecked = _config.ShowBackdropDots;
        _suppressUiEvents = false;
        BoardDotsLayer.Visibility = _config.ShowBackdropDots ? Visibility.Visible : Visibility.Collapsed;
    }

    public void ShowNotification(string title, string message, string icon = "ℹ")
    {
        if (_isShuttingDown) return;
        if (_config.NotificationMode == NotificationDisplayMode.OverlayOnly && !_isOpen)
            return;

        _toastWindow.PositionOnMonitor(_config.MonitorIndex);
        _toastWindow.ShowToast(title, message, icon);
    }

    private IntPtr WndProc(IntPtr hwnd, int msg, IntPtr wParam, IntPtr lParam, ref bool handled)
    {
        if (msg == Win32.WM_HOTKEY)
        {
            int id = wParam.ToInt32();
            if (id == MainHotkeyId)
            {
                ToggleOverlay();
                handled = true;
            }
            else if (id == CaptureWindowHotkeyId)
            {
                CaptureFocusedWindowToOverlay();
                handled = true;
            }
            else if (_pluginHotkeys.TryGetValue(id, out var cb))
            {
                try { cb(); } catch { }
                handled = true;
            }
        }
        return IntPtr.Zero;
    }

    private bool _mainHotkeyRegistered = true;
    private bool _captureHotkeyRegistered = true;

    private bool RegisterConfiguredHotkey()
    {
        if (_hwnd == IntPtr.Zero) return false;

        Win32.UnregisterHotKey(_hwnd, MainHotkeyId);
        _mainHotkeyRegistered = Win32.RegisterHotKey(
            _hwnd,
            MainHotkeyId,
            _config.HotkeyModifiers | Win32.MOD_NOREPEAT,
            _config.HotkeyVirtualKey);

        UpdateHotkeyStatusHint();
        return _mainHotkeyRegistered;
    }

    private bool RegisterCaptureWindowHotkey()
    {
        if (_hwnd == IntPtr.Zero) return false;

        Win32.UnregisterHotKey(_hwnd, CaptureWindowHotkeyId);
        _captureHotkeyRegistered = Win32.RegisterHotKey(
            _hwnd,
            CaptureWindowHotkeyId,
            _config.CaptureWindowHotkeyModifiers | Win32.MOD_NOREPEAT,
            _config.CaptureWindowHotkeyVirtualKey);

        UpdateHotkeyStatusHint();
        return _captureHotkeyRegistered;
    }

    private void UpdateHotkeyStatusHint()
    {
        if (_recordingHotkeyTarget != HotkeyRecordingTarget.None)
            return;

        var busy = new List<string>();
        if (!_mainHotkeyRegistered)
            busy.Add($"«{_config.HotkeyDisplay}»");
        if (!_captureHotkeyRegistered)
            busy.Add($"«{_config.CaptureWindowHotkeyDisplay}»");

        StatusHintText.Text = busy.Count == 0
            ? string.Empty
            : $"Комбинация {string.Join(", ", busy)} занята другой программой";
    }

    private void CaptureFocusedWindowToOverlay()
    {
        if (_isShuttingDown || _activeModalDialogCount > 0)
            return;

        IntPtr fgHwnd = Win32.GetForegroundWindow();
        if (fgHwnd != IntPtr.Zero)
        {
            IntPtr root = Win32.GetAncestor(fgHwnd, Win32.GA_ROOT);
            if (root != IntPtr.Zero)
                fgHwnd = root;
        }

        if (fgHwnd == IntPtr.Zero || !Win32.IsWindow(fgHwnd))
        {
            ShowNotification("Нет активного окна", "Сфокусируйтесь на окне приложения, чтобы добавить его", "⚠");
            return;
        }

        if (_dockManager.GetDockedHandles().Contains(fgHwnd))
        {
            ShowNotification("Окно уже в оверлее", "Сфокусированное окно уже добавлено на доску", "ℹ");
            return;
        }

        var win = WindowEnumerator.TryGetWindowInfo(fgHwnd);
        if (win == null)
        {
            Win32.GetWindowThreadProcessId(fgHwnd, out uint pid);
            string reason = pid == (uint)Environment.ProcessId
                ? "Сфокусируйтесь на внешнем окне приложения"
                : "Текущее сфокусированное окно нельзя добавить в оверлей";
            ShowNotification("Не удалось захватить окно", reason, "⚠");
            return;
        }

        var board = ActiveBoardModel;
        var tile = new TileItem
        {
            Kind = TileKind.Window,
            Title = win.Title,
            LastProcessName = win.ProcessName,
            LastWindowTitleHint = win.Title,
            WindowHandle = win.Handle
        };

        if (!_dockManager.DockWindow(board.Id, tile.Id, win.Handle, win.ProcessName, win.Title))
        {
            ShowNotification("Не удалось добавить окно", $"Окно «{win.Title}» не удалось прикрепить", "⚠");
            return;
        }

        bool placedInGrid = false;
        if (!board.IsBoardMode)
        {
            var freeCell = GridLayoutHelper.FindFirstFreeCell(board);
            if (freeCell != null)
            {
                tile.IsFreePositioned = false;
                tile.Row = freeCell.Value.Row;
                tile.Col = freeCell.Value.Col;
                tile.RowSpan = 1;
                tile.ColSpan = 1;
                placedInGrid = true;
            }
        }

        if (!placedInGrid)
        {
            AssignFreeStickerBounds(tile);
        }

        board.Tiles.Add(tile);
        ConfigService.Save(_config);
        RebuildGridUi();
        if (!_isOpen)
            SetOverlayOpen(false);

        string detail = placedInGrid
            ? $"«{win.Title}» помещено в ячейку ({tile.Row + 1}, {tile.Col + 1})"
            : (!board.IsBoardMode
                ? $"Сетка заполнена — «{win.Title}» добавлено поверх сетки"
                : $"«{win.Title}» добавлено на доску");
        ShowNotification("Окно добавлено в оверлей", detail, "⊞");
    }

    #region Caelestia Edge-Fused Hub Drawer & 4-Side Auto-Hide DockBar

    private void TabBtn_Click(object sender, RoutedEventArgs e)
    {
        if (sender is not System.Windows.Controls.Button btn || btn.Tag is not string tabName)
            return;

        if (_activeHubTab == tabName)
            CloseHubDrawer();
        else
            OpenHubDrawer(tabName);
    }

    private void OpenHubDrawer(string tabName)
    {
        CloseActiveBubble();
        _drawerAnimGen++;
        _activeHubTab = tabName;
        UpdateHubTabButtonStyles();

        SectionBoard.Visibility = tabName == "Board" ? Visibility.Visible : Visibility.Collapsed;
        SectionSettings.Visibility = tabName == "Settings" ? Visibility.Visible : Visibility.Collapsed;
        SectionPlugins.Visibility = tabName == "Plugins" ? Visibility.Visible : Visibility.Collapsed;

        FrameworkElement activeSection = tabName switch
        {
            "Board" => SectionBoard,
            "Settings" => SectionSettings,
            _ => SectionPlugins
        };

        if (tabName == "Board")
            RebuildBoardsPills();
        else if (tabName == "Settings")
            RebuildPerTileVisibilityList();
        else if (tabName == "Plugins")
            UpdatePluginsSummary();

        bool wasCollapsed = HubDrawerBorder.Visibility != Visibility.Visible;
        HubDrawerBorder.Visibility = Visibility.Visible;
        _dockBarWindow.RaiseAboveAll();

        double fromX = _config.DockBarEdge == DockEdge.Left ? -14 : _config.DockBarEdge == DockEdge.Right ? 14 : 0;
        double fromY = _config.DockBarEdge == DockEdge.Top ? -12 : _config.DockBarEdge == DockEdge.Bottom ? 12 : 0;

        if (wasCollapsed)
        {
            activeSection.BeginAnimation(OpacityProperty, null);
            activeSection.Opacity = 1.0;

            var dur = TimeSpan.FromMilliseconds(280);
            DrawerSlideTransform.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(fromX, 0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
            DrawerSlideTransform.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(fromY, 0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
            DrawerScaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(0.965, 1.0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
            DrawerScaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(0.965, 1.0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
            HubDrawerBorder.BeginAnimation(OpacityProperty, new DoubleAnimation(HubDrawerBorder.Opacity, 1.0, TimeSpan.FromMilliseconds(240)) { EasingFunction = UiMotion.EaseOutQuart });
        }
        else
        {
            HubDrawerBorder.BeginAnimation(OpacityProperty, new DoubleAnimation(HubDrawerBorder.Opacity, 1.0, TimeSpan.FromMilliseconds(160)) { EasingFunction = UiMotion.EaseOutQuart });
            UiMotion.AnimateSectionReveal(activeSection, fromX * 0.45, fromY * 0.45);
        }
    }

    private void CloseHubDrawer(bool immediate = false)
    {
        CancelHotkeyRecording();
        int gen = ++_drawerAnimGen;
        _activeHubTab = null;
        UpdateHubTabButtonStyles();

        if (immediate || HubDrawerBorder.Visibility != Visibility.Visible)
        {
            HubDrawerBorder.BeginAnimation(OpacityProperty, null);
            DrawerSlideTransform.BeginAnimation(TranslateTransform.XProperty, null);
            DrawerSlideTransform.BeginAnimation(TranslateTransform.YProperty, null);
            DrawerScaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, null);
            DrawerScaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, null);
            DrawerSlideTransform.X = 0;
            DrawerSlideTransform.Y = 0;
            DrawerScaleTransform.ScaleX = 1;
            DrawerScaleTransform.ScaleY = 1;
            HubDrawerBorder.Opacity = 0;
            HubDrawerBorder.Visibility = Visibility.Collapsed;
            return;
        }

        double toX = _config.DockBarEdge == DockEdge.Left ? -10 : _config.DockBarEdge == DockEdge.Right ? 10 : 0;
        double toY = _config.DockBarEdge == DockEdge.Top ? -10 : _config.DockBarEdge == DockEdge.Bottom ? 10 : 0;
        var dur = TimeSpan.FromMilliseconds(210);

        var fade = new DoubleAnimation(HubDrawerBorder.Opacity, 0, dur) { EasingFunction = UiMotion.EaseInOutSmooth };
        fade.Completed += (_, _) =>
        {
            if (gen == _drawerAnimGen && _activeHubTab == null)
                HubDrawerBorder.Visibility = Visibility.Collapsed;
        };
        DrawerSlideTransform.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(DrawerSlideTransform.X, toX, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        DrawerSlideTransform.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(DrawerSlideTransform.Y, toY, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        DrawerScaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(DrawerScaleTransform.ScaleX, 0.97, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        DrawerScaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(DrawerScaleTransform.ScaleY, 0.97, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        HubDrawerBorder.BeginAnimation(OpacityProperty, fade);
    }

    private void UpdateHubTabButtonStyles()
    {
        var active = (Style)FindResource("HubTabActiveButtonStyle");
        var normal = (Style)FindResource("HubTabButtonStyle");

        TabBtnBoard.Style = _activeHubTab == "Board" ? active : normal;
        TabBtnSettings.Style = _activeHubTab == "Settings" ? active : normal;
        TabBtnPlugins.Style = _activeHubTab == "Plugins" ? active : normal;
    }

    private void PopulateMonitors()
    {
        _suppressUiEvents = true;
        MonitorCombo.Items.Clear();
        var screens = WinForms.Screen.AllScreens;
        for (int i = 0; i < screens.Length; i++)
        {
            var s = screens[i];
            MonitorCombo.Items.Add(s.Primary ? $"Монитор {i + 1} (Осн.)" : $"Монитор {i + 1}");
        }
        if (_config.MonitorIndex < 0 || _config.MonitorIndex >= screens.Length)
            _config.MonitorIndex = 0;
        MonitorCombo.SelectedIndex = _config.MonitorIndex;
        _suppressUiEvents = false;
    }

    private void ApplyMonitorBounds()
    {
        var screens = WinForms.Screen.AllScreens;
        if (screens.Length == 0) return;
        int idx = Math.Clamp(_config.MonitorIndex, 0, screens.Length - 1);
        var bounds = screens[idx].Bounds;

        var source = PresentationSource.FromVisual(this);
        double dpiScaleX = source?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
        double dpiScaleY = source?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;

        Left = bounds.Left / dpiScaleX;
        Top = bounds.Top / dpiScaleY;
        Width = bounds.Width / dpiScaleX;
        Height = bounds.Height / dpiScaleY;
        _dockBarWindow.PositionOnMonitor(idx);
        _toastWindow.PositionOnMonitor(idx);
    }

    private void SyncDockEdgeCombo()
    {
        _suppressUiEvents = true;
        string targetTag = _config.DockBarEdge.ToString();
        for (int i = 0; i < DockEdgeCombo.Items.Count; i++)
        {
            if (DockEdgeCombo.Items[i] is ComboBoxItem item && string.Equals(item.Tag?.ToString(), targetTag, StringComparison.OrdinalIgnoreCase))
            {
                DockEdgeCombo.SelectedIndex = i;
                break;
            }
        }
        ChkAutoHideBar.IsChecked = _config.DockBarAutoHide;
        _suppressUiEvents = false;
    }

    private void ApplyDockBarPlacement()
    {
        var edge = _config.DockBarEdge;
        bool isVertical = edge is DockEdge.Left or DockEdge.Right;
        bool autoHide = _config.DockBarAutoHide;

        BtnPinQuick.Content = FindResource(autoHide ? "Icon.PinOff" : "Icon.Pin");
        BtnPinQuick.ToolTip = autoHide
            ? "Автоскрытие ВКЛ (появляется у края экрана). Нажмите, чтобы закрепить."
            : "Панель закреплена. Нажмите, чтобы включить автоскрытие.";
        BtnPinQuick.Style = (Style)FindResource(autoHide ? "PrimaryAccentButtonStyle" : "WidgetActionButtonStyle");

        _suppressUiEvents = true;
        ChkAutoHideBar.IsChecked = autoHide;
        _suppressUiEvents = false;

        var stripOrientation = isVertical ? System.Windows.Controls.Orientation.Vertical : System.Windows.Controls.Orientation.Horizontal;
        HubPillStack.Orientation = stripOrientation;
        HubNavStack.Orientation = stripOrientation;
        HubActionsStack.Orientation = stripOrientation;
        PluginDockStartSlot.Orientation = stripOrientation;
        PluginDockEndSlot.Orientation = stripOrientation;

        ActiveBoardPillBorder.Visibility = isVertical ? Visibility.Collapsed : Visibility.Visible;
        ActiveBoardPillBorder.Margin = isVertical ? new Thickness(0, 0, 0, 8) : new Thickness(0, 0, 10, 0);

        // Uniform, compact button scaling on vertical side rails (34x34 squares, 16px icons)
        // vs generous horizontal dock pill buttons (42x38, 18-20px icons).
        double btnW = isVertical ? 34 : 42;
        double btnH = isVertical ? 34 : 38;
        double navIconSize = isVertical ? 16 : 19;
        double actionIconSize = isVertical ? 16 : 18;
        double plusIconSize = isVertical ? 17 : 20;

        HubNavBorder.Padding = isVertical ? new Thickness(3) : new Thickness(4);
        HubNavBorder.CornerRadius = new CornerRadius(isVertical ? 13 : 14);

        var navButtons = new[] { TabBtnBoard, TabBtnSettings, TabBtnPlugins };
        for (int i = 0; i < navButtons.Length; i++)
        {
            bool isLast = i == navButtons.Length - 1;
            navButtons[i].Width = btnW;
            navButtons[i].Height = btnH;
            navButtons[i].FontSize = navIconSize;
            navButtons[i].Margin = isLast
                ? new Thickness(0)
                : isVertical
                    ? new Thickness(0, 0, 0, 3)
                    : new Thickness(0, 0, 4, 0);
        }

        var actionButtons = new[] { BtnAddQuick, BtnPinQuick, BtnHideQuick, BtnExitQuick };
        for (int i = 0; i < actionButtons.Length; i++)
        {
            bool isLast = i == actionButtons.Length - 1;
            actionButtons[i].Width = btnW;
            actionButtons[i].Height = btnH;
            actionButtons[i].FontSize = i == 0 ? plusIconSize : actionIconSize;
            actionButtons[i].Margin = isLast
                ? new Thickness(0)
                : isVertical
                    ? new Thickness(0, 0, 0, 5)
                    : new Thickness(0, 0, 6, 0);
        }

        PillDivider.Width = isVertical ? 22 : 1;
        PillDivider.Height = isVertical ? 1 : 22;
        PillDivider.Margin = isVertical ? new Thickness(0, 8, 0, 8) : new Thickness(12, 0, 12, 0);

        HubDrawerBorder.Width = isVertical ? 640 : 680;
        HubOuterStack.Orientation = isVertical ? System.Windows.Controls.Orientation.Horizontal : System.Windows.Controls.Orientation.Vertical;
        HubOuterStack.Children.Clear();
        if (edge is DockEdge.Bottom or DockEdge.Right)
        {
            HubOuterStack.Children.Add(HubDrawerBorder);
            HubOuterStack.Children.Add(HubPillStack);
            HubDrawerBorder.Margin = edge == DockEdge.Bottom ? new Thickness(0, 4, 0, 12) : new Thickness(0, 0, 10, 0);
            HubDrawerBorder.BorderThickness = edge == DockEdge.Bottom ? new Thickness(0, 0, 0, 1) : new Thickness(0, 0, 1, 0);
            HubDrawerBorder.Padding = edge == DockEdge.Bottom ? new Thickness(2, 2, 2, 12) : new Thickness(2, 2, 10, 2);
        }
        else
        {
            HubOuterStack.Children.Add(HubPillStack);
            HubOuterStack.Children.Add(HubDrawerBorder);
            HubDrawerBorder.Margin = edge == DockEdge.Top ? new Thickness(0, 12, 0, 4) : new Thickness(10, 0, 0, 0);
            HubDrawerBorder.BorderThickness = edge == DockEdge.Top ? new Thickness(0, 1, 0, 0) : new Thickness(1, 0, 0, 0);
            HubDrawerBorder.Padding = edge == DockEdge.Top ? new Thickness(2, 12, 2, 2) : new Thickness(10, 2, 2, 2);
        }

        HubDrawerBorder.RenderTransformOrigin = edge switch
        {
            DockEdge.Bottom => new System.Windows.Point(0.5, 1.0),
            DockEdge.Left => new System.Windows.Point(0.0, 0.5),
            DockEdge.Right => new System.Windows.Point(1.0, 0.5),
            _ => new System.Windows.Point(0.5, 0.0)
        };

        // Concave ears only on Top/Bottom flush notch; Left/Right flush side panel
        bool showEars = !isVertical;
        LeftConcaveEar.Visibility = showEars ? Visibility.Visible : Visibility.Collapsed;
        RightConcaveEar.Visibility = showEars ? Visibility.Visible : Visibility.Collapsed;

        // Keep WorkspaceArea full 3x3 with a constant margin so toggling panel visibility/auto-hide
        // or moving the panel edge NEVER shifts or resizes cells on the board.
        Grid.SetRow(WorkspaceArea, 0); Grid.SetColumn(WorkspaceArea, 0);
        Grid.SetRowSpan(WorkspaceArea, 3); Grid.SetColumnSpan(WorkspaceArea, 3);
        WorkspaceArea.Margin = new Thickness(12);

        switch (edge)
        {
            case DockEdge.Top:
                Grid.SetRow(DockBarContainer, 0); Grid.SetColumn(DockBarContainer, 0);
                Grid.SetRowSpan(DockBarContainer, 3); Grid.SetColumnSpan(DockBarContainer, 3);
                DockBarContainer.HorizontalAlignment = System.Windows.HorizontalAlignment.Center;
                DockBarContainer.VerticalAlignment = VerticalAlignment.Top;
                DockBarContainer.Margin = new Thickness(0); // Completely flush with top screen edge (zero flicker gap!)

                UnifiedHubShell.CornerRadius = new CornerRadius(0, 0, 26, 26);
                UnifiedHubShell.BorderThickness = new Thickness(1, 0, 1, 1);
                UnifiedHubShell.Padding = new Thickness(14, 8, 14, 10);
                LeftConcaveEar.VerticalAlignment = VerticalAlignment.Top;
                RightConcaveEar.VerticalAlignment = VerticalAlignment.Top;
                LeftConcaveEar.Data = Geometry.Parse("M 0,0 L 22,0 L 22,22 A 22,22 0 0 0 0,0 Z");
                RightConcaveEar.Data = Geometry.Parse("M 0,0 L 22,0 A 22,22 0 0 0 0,22 Z");

                Grid.SetRow(EdgeHotzone, 0); Grid.SetColumn(EdgeHotzone, 0);
                Grid.SetRowSpan(EdgeHotzone, 1); Grid.SetColumnSpan(EdgeHotzone, 3);
                EdgeHotzone.HorizontalAlignment = System.Windows.HorizontalAlignment.Stretch;
                EdgeHotzone.VerticalAlignment = VerticalAlignment.Top;
                EdgeHotzone.Height = 8; EdgeHotzone.Width = double.NaN;
                EdgeIndicatorLine.Width = 140; EdgeIndicatorLine.Height = 2.5;
                EdgeIndicatorLine.HorizontalAlignment = System.Windows.HorizontalAlignment.Center;
                EdgeIndicatorLine.VerticalAlignment = VerticalAlignment.Top;
                EdgeIndicatorLine.Margin = new Thickness(0, 2, 0, 0);
                break;

            case DockEdge.Bottom:
                Grid.SetRow(DockBarContainer, 0); Grid.SetColumn(DockBarContainer, 0);
                Grid.SetRowSpan(DockBarContainer, 3); Grid.SetColumnSpan(DockBarContainer, 3);
                DockBarContainer.HorizontalAlignment = System.Windows.HorizontalAlignment.Center;
                DockBarContainer.VerticalAlignment = VerticalAlignment.Bottom;
                DockBarContainer.Margin = new Thickness(0);

                UnifiedHubShell.CornerRadius = new CornerRadius(26, 26, 0, 0);
                UnifiedHubShell.BorderThickness = new Thickness(1, 1, 1, 0);
                UnifiedHubShell.Padding = new Thickness(14, 10, 14, 8);
                LeftConcaveEar.VerticalAlignment = VerticalAlignment.Bottom;
                RightConcaveEar.VerticalAlignment = VerticalAlignment.Bottom;
                LeftConcaveEar.Data = Geometry.Parse("M 0,22 L 22,22 L 22,0 A 22,22 0 0 1 0,22 Z");
                RightConcaveEar.Data = Geometry.Parse("M 0,0 L 0,22 L 22,22 A 22,22 0 0 1 0,0 Z");

                Grid.SetRow(EdgeHotzone, 2); Grid.SetColumn(EdgeHotzone, 0);
                Grid.SetRowSpan(EdgeHotzone, 1); Grid.SetColumnSpan(EdgeHotzone, 3);
                EdgeHotzone.HorizontalAlignment = System.Windows.HorizontalAlignment.Stretch;
                EdgeHotzone.VerticalAlignment = VerticalAlignment.Bottom;
                EdgeHotzone.Height = 8; EdgeHotzone.Width = double.NaN;
                EdgeIndicatorLine.Width = 140; EdgeIndicatorLine.Height = 2.5;
                EdgeIndicatorLine.HorizontalAlignment = System.Windows.HorizontalAlignment.Center;
                EdgeIndicatorLine.VerticalAlignment = VerticalAlignment.Bottom;
                EdgeIndicatorLine.Margin = new Thickness(0, 0, 0, 2);
                break;

            case DockEdge.Left:
                Grid.SetRow(DockBarContainer, 0); Grid.SetColumn(DockBarContainer, 0);
                Grid.SetRowSpan(DockBarContainer, 3); Grid.SetColumnSpan(DockBarContainer, 3);
                DockBarContainer.HorizontalAlignment = System.Windows.HorizontalAlignment.Left;
                DockBarContainer.VerticalAlignment = VerticalAlignment.Center;
                DockBarContainer.Margin = new Thickness(0);

                UnifiedHubShell.CornerRadius = new CornerRadius(0, 20, 20, 0);
                UnifiedHubShell.BorderThickness = new Thickness(0, 1, 1, 1);
                UnifiedHubShell.Padding = new Thickness(6, 10, 7, 10);

                Grid.SetRow(EdgeHotzone, 0); Grid.SetColumn(EdgeHotzone, 0);
                Grid.SetRowSpan(EdgeHotzone, 3); Grid.SetColumnSpan(EdgeHotzone, 1);
                EdgeHotzone.HorizontalAlignment = System.Windows.HorizontalAlignment.Left;
                EdgeHotzone.VerticalAlignment = VerticalAlignment.Stretch;
                EdgeHotzone.Width = 8; EdgeHotzone.Height = double.NaN;
                EdgeIndicatorLine.Width = 2.5; EdgeIndicatorLine.Height = 140;
                EdgeIndicatorLine.HorizontalAlignment = System.Windows.HorizontalAlignment.Left;
                EdgeIndicatorLine.VerticalAlignment = VerticalAlignment.Center;
                EdgeIndicatorLine.Margin = new Thickness(2, 0, 0, 0);
                break;

            case DockEdge.Right:
                Grid.SetRow(DockBarContainer, 0); Grid.SetColumn(DockBarContainer, 0);
                Grid.SetRowSpan(DockBarContainer, 3); Grid.SetColumnSpan(DockBarContainer, 3);
                DockBarContainer.HorizontalAlignment = System.Windows.HorizontalAlignment.Right;
                DockBarContainer.VerticalAlignment = VerticalAlignment.Center;
                DockBarContainer.Margin = new Thickness(0);

                UnifiedHubShell.CornerRadius = new CornerRadius(20, 0, 0, 20);
                UnifiedHubShell.BorderThickness = new Thickness(1, 1, 0, 1);
                UnifiedHubShell.Padding = new Thickness(7, 10, 6, 10);

                Grid.SetRow(EdgeHotzone, 0); Grid.SetColumn(EdgeHotzone, 2);
                Grid.SetRowSpan(EdgeHotzone, 3); Grid.SetColumnSpan(EdgeHotzone, 1);
                EdgeHotzone.HorizontalAlignment = System.Windows.HorizontalAlignment.Right;
                EdgeHotzone.VerticalAlignment = VerticalAlignment.Stretch;
                EdgeHotzone.Width = 8; EdgeHotzone.Height = double.NaN;
                EdgeIndicatorLine.Width = 2.5; EdgeIndicatorLine.Height = 140;
                EdgeIndicatorLine.HorizontalAlignment = System.Windows.HorizontalAlignment.Right;
                EdgeIndicatorLine.VerticalAlignment = VerticalAlignment.Center;
                EdgeIndicatorLine.Margin = new Thickness(0, 0, 2, 0);
                break;
        }

        UpdateDockBarVisibilityState(immediate: true);
        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => SyncDockedWindows(force: true));
    }

    private (double X, double Y) GetDockHiddenOffset() => _config.DockBarEdge switch
    {
        DockEdge.Left => (-24, 0),
        DockEdge.Right => (24, 0),
        DockEdge.Bottom => (0, 22),
        _ => (0, -22)
    };

    private void UpdateDockBarVisibilityState(bool immediate)
    {
        _dockOutsideSinceUtc = null;
        _dockAnimGen++;

        if (!_isOpen)
        {
            CloseHubDrawer(immediate: true);
            EdgeHotzone.Visibility = Visibility.Collapsed;
            DockBarContainer.Visibility = Visibility.Collapsed;
            return;
        }

        if (!_config.DockBarAutoHide)
        {
            EdgeHotzone.Visibility = Visibility.Collapsed;
            DockBarContainer.Visibility = Visibility.Visible;
            _isDockBarAutoRevealed = true;
            _dockBarWindow.RaiseAboveAll();

            if (immediate)
            {
                DockBarContainer.BeginAnimation(OpacityProperty, null);
                DockBarContainer.Opacity = 1.0;
                DockBarSlideTransform.BeginAnimation(TranslateTransform.XProperty, null);
                DockBarSlideTransform.BeginAnimation(TranslateTransform.YProperty, null);
                DockBarSlideTransform.X = 0;
                DockBarSlideTransform.Y = 0;
            }
            else
            {
                var (startX, startY) = GetDockHiddenOffset();
                var dur = TimeSpan.FromMilliseconds(260);
                DockBarSlideTransform.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(startX, 0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
                DockBarSlideTransform.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(startY, 0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
                DockBarContainer.BeginAnimation(OpacityProperty, new DoubleAnimation(0.0, 1.0, TimeSpan.FromMilliseconds(220)) { EasingFunction = UiMotion.EaseOutQuart });
            }
            return;
        }

        if (_isDockBarAutoRevealed)
            ShowAutoHiddenDockBar(immediate);
        else
            HideAutoHiddenDockBar(immediate);
    }

    private void ShowAutoHiddenDockBar(bool immediate = false)
    {
        if (_isDockBarAutoRevealed && DockBarContainer.Visibility == Visibility.Visible && DockBarContainer.Opacity > 0.99 && !immediate)
            return;

        if (PluginManager.Hooks.DockBarVisibilityChanging.HasSubscribers)
        {
            var ctx = new DockBarVisibilityContext { IsVisible = true, Edge = _config.DockBarEdge };
            PluginManager.Hooks.DockBarVisibilityChanging.Invoke(ctx);
            if (ctx.Cancel) return;
        }

        _dockAnimGen++;
        _dockOutsideSinceUtc = null;
        _isDockBarAutoRevealed = true;
        EdgeHotzone.Visibility = Visibility.Collapsed;
        bool wasCollapsed = DockBarContainer.Visibility != Visibility.Visible;
        DockBarContainer.Visibility = Visibility.Visible;
        _dockBarWindow.RaiseAboveAll();

        if (immediate)
        {
            DockBarContainer.BeginAnimation(OpacityProperty, null);
            DockBarContainer.Opacity = 1.0;
            DockBarSlideTransform.BeginAnimation(TranslateTransform.XProperty, null);
            DockBarSlideTransform.BeginAnimation(TranslateTransform.YProperty, null);
            DockBarSlideTransform.X = 0;
            DockBarSlideTransform.Y = 0;
            return;
        }

        var (offX, offY) = GetDockHiddenOffset();
        double fromX = wasCollapsed ? offX : DockBarSlideTransform.X;
        double fromY = wasCollapsed ? offY : DockBarSlideTransform.Y;
        double fromOpacity = wasCollapsed ? 0.0 : DockBarContainer.Opacity;

        var dur = TimeSpan.FromMilliseconds(260);
        DockBarSlideTransform.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(fromX, 0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
        DockBarSlideTransform.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(fromY, 0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
        DockBarContainer.BeginAnimation(OpacityProperty, new DoubleAnimation(fromOpacity, 1.0, TimeSpan.FromMilliseconds(220)) { EasingFunction = UiMotion.EaseOutQuart });
    }

    private void HideAutoHiddenDockBar(bool immediate = false)
    {
        if (!_isDockBarAutoRevealed && DockBarContainer.Visibility != Visibility.Visible && !immediate)
            return;

        if (PluginManager.Hooks.DockBarVisibilityChanging.HasSubscribers)
        {
            var ctx = new DockBarVisibilityContext { IsVisible = false, Edge = _config.DockBarEdge };
            PluginManager.Hooks.DockBarVisibilityChanging.Invoke(ctx);
            if (ctx.Cancel) return;
        }

        int gen = ++_dockAnimGen;
        _dockOutsideSinceUtc = null;
        _isDockBarAutoRevealed = false;
        CloseHubDrawer(immediate: immediate);

        if (_isOpen && _config.DockBarAutoHide)
        {
            EdgeHotzone.Visibility = Visibility.Visible;
            if (immediate)
            {
                EdgeIndicatorLine.BeginAnimation(OpacityProperty, null);
                EdgeIndicatorLine.Opacity = 0.45;
            }
            else
            {
                EdgeIndicatorLine.BeginAnimation(OpacityProperty, new DoubleAnimation(0.0, 0.45, TimeSpan.FromMilliseconds(260)) { EasingFunction = UiMotion.EaseOutQuart });
            }
        }

        if (immediate)
        {
            DockBarContainer.BeginAnimation(OpacityProperty, null);
            DockBarContainer.Opacity = 0.0;
            DockBarContainer.Visibility = Visibility.Collapsed;
            return;
        }

        var (toX, toY) = GetDockHiddenOffset();
        var dur = TimeSpan.FromMilliseconds(220);
        var fade = new DoubleAnimation(DockBarContainer.Opacity, 0.0, dur) { EasingFunction = UiMotion.EaseInOutSmooth };
        fade.Completed += (_, _) =>
        {
            if (gen == _dockAnimGen && !_isDockBarAutoRevealed && _config.DockBarAutoHide)
                DockBarContainer.Visibility = Visibility.Collapsed;
        };
        DockBarSlideTransform.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(DockBarSlideTransform.X, toX, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        DockBarSlideTransform.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(DockBarSlideTransform.Y, toY, dur) { EasingFunction = UiMotion.EaseInOutSmooth });
        DockBarContainer.BeginAnimation(OpacityProperty, fade);
    }

    private bool IsDockBarBusy()
    {
        return _recordingHotkeyTarget != HotkeyRecordingTarget.None
            || MonitorCombo.IsDropDownOpen
            || DockEdgeCombo.IsDropDownOpen
            || GridColsBox.IsKeyboardFocusWithin
            || GridRowsBox.IsKeyboardFocusWithin
            || Mouse.LeftButton == MouseButtonState.Pressed;
    }

    /// <summary>
    /// Flicker-free Win32 cursor edge-sensor state machine (like Windows Taskbar auto-hide):
    /// - Instant reveal when cursor touches within 6px of the docked screen edge.
    /// - Stays 100% solid while cursor is anywhere on the edge or inside the panel (+16px halo).
    /// - Smoothly hides only after cursor remains outside for 300ms continuously.
    /// </summary>
    private void EdgeSensorTimer_Tick(object? sender, EventArgs e)
    {
        if (!_isOpen || !_config.DockBarAutoHide || _isShuttingDown)
            return;

        if (!Win32.GetCursorPos(out var cur))
            return;

        var screens = WinForms.Screen.AllScreens;
        if (screens.Length == 0) return;
        var mon = screens[Math.Clamp(_config.MonitorIndex, 0, screens.Length - 1)].Bounds;

        const int triggerEdgePx = 7;
        bool atEdge = _config.DockBarEdge switch
        {
            DockEdge.Top => cur.X >= mon.Left && cur.X <= mon.Right && cur.Y <= mon.Top + triggerEdgePx,
            DockEdge.Bottom => cur.X >= mon.Left && cur.X <= mon.Right && cur.Y >= mon.Bottom - triggerEdgePx,
            DockEdge.Left => cur.Y >= mon.Top && cur.Y <= mon.Bottom && cur.X <= mon.Left + triggerEdgePx,
            DockEdge.Right => cur.Y >= mon.Top && cur.Y <= mon.Bottom && cur.X >= mon.Right - triggerEdgePx,
            _ => false
        };

        if (!_isDockBarAutoRevealed)
        {
            if (atEdge && Mouse.LeftButton != MouseButtonState.Pressed)
                ShowAutoHiddenDockBar();
            return;
        }

        // Currently revealed: stay open while at the screen edge, inside the panel (+16px halo), or interacting
        if (atEdge || IsDockBarBusy() || IsCursorInsideDockBar(cur, mon))
        {
            _dockOutsideSinceUtc = null;
            return;
        }

        _dockOutsideSinceUtc ??= DateTime.UtcNow;
        if ((DateTime.UtcNow - _dockOutsideSinceUtc.Value).TotalMilliseconds >= 300)
        {
            HideAutoHiddenDockBar();
        }
    }

    private bool IsCursorInsideDockBar(Win32.POINT cur, System.Drawing.Rectangle mon)
    {
        if (DockBarContainer.Visibility != Visibility.Visible || DockBarContainer.ActualWidth < 10)
            return false;

        try
        {
            var tl = DockBarContainer.PointToScreen(new System.Windows.Point(0, 0));
            var br = DockBarContainer.PointToScreen(new System.Windows.Point(DockBarContainer.ActualWidth, DockBarContainer.ActualHeight));

            const double halo = 16;
            double left = _config.DockBarEdge == DockEdge.Left ? mon.Left : tl.X - halo;
            double right = _config.DockBarEdge == DockEdge.Right ? mon.Right : br.X + halo;
            double top = _config.DockBarEdge == DockEdge.Top ? mon.Top : tl.Y - halo;
            double bottom = _config.DockBarEdge == DockEdge.Bottom ? mon.Bottom : br.Y + halo;

            return cur.X >= left && cur.X <= right && cur.Y >= top && cur.Y <= bottom;
        }
        catch
        {
            return false;
        }
    }

    #endregion

    #region Boards & Per-Tile Visibility Section Builders

    private void RebuildBoardsPills()
    {
        BoardsPillWrap.Children.Clear();
        BtnDeleteBoard.IsEnabled = _config.Boards.Count > 1;

        foreach (var board in _config.Boards)
        {
            bool isActive = board.Id == _config.ActiveBoardId;
            var btn = new System.Windows.Controls.Button
            {
                Content = isActive ? $"● {board.Name}" : board.Name,
                Padding = new Thickness(14, 0, 14, 0),
                Height = 36,
                Margin = new Thickness(0, 0, 8, 8),
                FontSize = 12.5,
                Style = (Style)FindResource(isActive ? "PrimaryAccentButtonStyle" : "WidgetActionButtonStyle")
            };
            var captured = board;
            btn.Click += (_, _) => SwitchToBoardInternal(captured);
            BoardsPillWrap.Children.Add(btn);
        }
    }

    private void RebuildPerTileVisibilityList()
    {
        PerTileVisibilityStack.Children.Clear();
        var tiles = ActiveBoardModel.Tiles;

        if (tiles.Count == 0)
        {
            var empty = new TextBlock
            {
                Text = "На текущей доске пока нет окон или виджетов.",
                FontSize = 12,
                HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
                Margin = new Thickness(0, 14, 0, 14)
            };
            empty.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Muted");
            PerTileVisibilityStack.Children.Add(empty);
            return;
        }

        foreach (var tile in tiles)
        {
            var rowBorder = new Border
            {
                CornerRadius = new CornerRadius(10),
                Padding = new Thickness(10, 7, 10, 7),
                Margin = new Thickness(0, 0, 0, 6)
            };
            rowBorder.SetResourceReference(BackgroundProperty, "Overlay.Surface.Header");

            var grid = new Grid();
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(42, GridUnitType.Pixel) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(175, GridUnitType.Pixel) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(1, GridUnitType.Star) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(54, GridUnitType.Pixel) });
            grid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(36, GridUnitType.Pixel) });

            var captured = tile;

            var btnVis = new System.Windows.Controls.Button
            {
                Content = FindResource(tile.VisibleWhenHidden ? "Icon.Eye" : "Icon.EyeOff"),
                Width = 34,
                Height = 34,
                FontSize = 16,
                ToolTip = tile.VisibleWhenHidden ? "Скрывать при скрытии оверлея" : "Показывать при скрытии оверлея",
                Style = (Style)FindResource(tile.VisibleWhenHidden ? "WidgetActionButtonStyle" : "DangerActionButtonStyle")
            };
            Grid.SetColumn(btnVis, 0);

            var nameTb = new TextBlock
            {
                Text = tile.Title,
                FontSize = 12,
                FontWeight = FontWeights.Medium,
                VerticalAlignment = VerticalAlignment.Center,
                TextTrimming = TextTrimming.CharacterEllipsis,
                Margin = new Thickness(6, 0, 8, 0),
                Opacity = tile.VisibleWhenHidden ? 1.0 : 0.45
            };
            nameTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
            Grid.SetColumn(nameTb, 1);

            var valTb = new TextBlock
            {
                Text = !tile.VisibleWhenHidden
                    ? "Выкл"
                    : tile.HiddenOpacityOverride.HasValue
                        ? $"{tile.HiddenOpacityOverride.Value}%"
                        : "Авто",
                FontSize = 11.5,
                FontWeight = FontWeights.SemiBold,
                VerticalAlignment = VerticalAlignment.Center,
                HorizontalAlignment = System.Windows.HorizontalAlignment.Right,
                Margin = new Thickness(6, 0, 6, 0)
            };
            valTb.SetResourceReference(TextBlock.ForegroundProperty, tile.HiddenOpacityOverride.HasValue ? "Overlay.Text.Primary" : "Overlay.Text.Secondary");
            Grid.SetColumn(valTb, 3);

            var slider = new Slider
            {
                Minimum = 0,
                Maximum = 100,
                Value = tile.HiddenOpacityOverride ?? _config.HiddenOpacity,
                IsEnabled = tile.VisibleWhenHidden,
                VerticalAlignment = VerticalAlignment.Center
            };
            slider.ValueChanged += (_, args) =>
            {
                if (!slider.IsLoaded) return;
                captured.HiddenOpacityOverride = (int)Math.Round(args.NewValue);
                valTb.Text = $"{captured.HiddenOpacityOverride}%";
                valTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
                ConfigService.Save(_config);
            };
            Grid.SetColumn(slider, 2);

            var btnAuto = new System.Windows.Controls.Button
            {
                Content = FindResource("Icon.Reset"),
                Width = 32,
                Height = 32,
                FontSize = 15,
                Style = (Style)FindResource("TileHeaderButtonStyle"),
                ToolTip = "Сбросить к общей прозрачности",
                IsEnabled = tile.HiddenOpacityOverride.HasValue
            };
            btnAuto.Click += (_, _) =>
            {
                captured.HiddenOpacityOverride = null;
                ConfigService.Save(_config);
                RebuildPerTileVisibilityList();
            };
            Grid.SetColumn(btnAuto, 4);

            btnVis.Click += (_, _) =>
            {
                captured.VisibleWhenHidden = !captured.VisibleWhenHidden;
                ConfigService.Save(_config);
                RebuildPerTileVisibilityList();
            };

            grid.Children.Add(btnVis);
            grid.Children.Add(nameTb);
            grid.Children.Add(slider);
            grid.Children.Add(valTb);
            grid.Children.Add(btnAuto);

            rowBorder.Child = grid;
            PerTileVisibilityStack.Children.Add(rowBorder);
        }
    }

    private void SyncBoardHeaderControls()
    {
        var board = ActiveBoardModel;
        ActiveBoardPillText.Text = board.Name;
        GridColsBox.Text = board.GridColumns.ToString();
        GridRowsBox.Text = board.GridRows.ToString();

        BtnToggleBoardMode.Content = FindResource(board.IsBoardMode ? "Icon.Grid" : "Icon.Board");
        BtnToggleBoardMode.Style = (Style)FindResource(board.IsBoardMode ? "PrimaryAccentButtonStyle" : "WidgetActionButtonStyle");
        BtnToggleBoardMode.ToolTip = board.IsBoardMode ? "Перейти к режиму сетки" : "Перейти к свободной доске";
        ModeStatusText.Text = board.IsBoardMode ? "Свободная доска" : $"Сетка {board.GridColumns} × {board.GridRows}";

        GridSizePanel.Visibility = board.IsBoardMode ? Visibility.Collapsed : Visibility.Visible;
        OverlayGrid.Visibility = board.IsBoardMode ? Visibility.Collapsed : Visibility.Visible;
        BoardBackdrop.Visibility = (_isOpen && board.IsBoardMode) ? Visibility.Visible : Visibility.Collapsed;
        BoardEmptyHint.Visibility = (board.IsBoardMode && board.Tiles.Count == 0) ? Visibility.Visible : Visibility.Collapsed;

        bool anchorDefault = board.AnchorToScreenByDefault;
        BtnAnchorDefault.Style = (Style)FindResource(anchorDefault ? "PrimaryAccentButtonStyle" : "WidgetActionButtonStyle");
        BtnAnchorDefault.ToolTip = anchorDefault
            ? "Энкоринг ВКЛ: окна удерживаются внутри экрана"
            : "Энкоринг ВЫКЛ: свободный вынос окон за края экрана";
        AnchorStatusText.Text = anchorDefault ? "Удержание внутри экрана (ВКЛ)" : "Свободный выход за края экрана";

        if (_activeHubTab == "Board")
            RebuildBoardsPills();
        else if (_activeHubTab == "Settings")
            RebuildPerTileVisibilityList();
    }

    private void SyncNotificationModeButtons()
    {
        bool always = _config.NotificationMode == NotificationDisplayMode.Always;
        BtnNotifyAlways.Style = (Style)FindResource(always ? "PrimaryAccentButtonStyle" : "WidgetActionButtonStyle");
        BtnNotifyOverlayOnly.Style = (Style)FindResource(always ? "WidgetActionButtonStyle" : "PrimaryAccentButtonStyle");
        NotifyModeStatusText.Text = always
            ? "Режим: всегда (даже при скрытом оверлее)"
            : "Режим: только при открытом оверлее";
    }

    private void UpdatePluginsSummary()
    {
        int active = PluginManager.Plugins.Count(p => p.Status == PluginStatus.Active);
        int total = PluginManager.Plugins.Count;
        PluginsSummaryTitle.Text = $"Плагины: {active} активных из {total}";
    }

    private bool SwitchToBoardInternal(BoardConfig targetBoard)
    {
        var current = ActiveBoardModel;
        if (targetBoard.Id == current.Id) return true;

        if (PluginManager.Hooks.BoardSwitching.HasSubscribers)
        {
            var ctx = new BoardSwitchContext
            {
                FromBoard = BuildBoardSnapshot(current),
                ToBoard = BuildBoardSnapshot(targetBoard)
            };
            PluginManager.Hooks.BoardSwitching.Invoke(ctx);
            if (ctx.Cancel) return false;
        }

        CloseActiveBubble();
        _config.ActiveBoardId = targetBoard.Id;
        _dockManager.SetActiveBoard(targetBoard.Id);

        SyncBoardHeaderControls();
        ConfigService.Save(_config);
        RebuildGridUi();
        ShowNotification("Доска переключена", $"Активная доска: «{targetBoard.Name}»", "⊞");
        return true;
    }

    private void BtnNewBoard_Click(object sender, RoutedEventArgs e)
    {
        string suggested = $"Доска {_config.Boards.Count + 1}";
        var dlg = new BoardNameWindow("Новая чистая доска", suggested, "Создать") { Owner = this };
        if (ShowTopModalDialog(dlg) != true) return;

        var fresh = new BoardConfig
        {
            Name = dlg.BoardName,
            IsBoardMode = ActiveBoardModel.IsBoardMode,
            GridColumns = 6,
            GridRows = 2,
            AnchorToScreenByDefault = false
        };
        fresh.EnsureValid();
        _config.Boards.Add(fresh);
        SwitchToBoardInternal(fresh);
    }

    private void BtnRenameBoard_Click(object sender, RoutedEventArgs e)
    {
        var board = ActiveBoardModel;
        var dlg = new BoardNameWindow("Переименовать доску", board.Name, "Сохранить") { Owner = this };
        if (ShowTopModalDialog(dlg) != true) return;

        board.Name = dlg.BoardName;
        SyncBoardHeaderControls();
        ConfigService.Save(_config);
    }

    private void BtnDeleteBoard_Click(object sender, RoutedEventArgs e)
    {
        if (_config.Boards.Count <= 1) return;
        var current = ActiveBoardModel;
        _dockManager.UndockBoard(current.Id);
        _config.Boards.Remove(current);
        _config.ActiveBoardId = _config.Boards[0].Id;
        _dockManager.SetActiveBoard(_config.ActiveBoardId);

        SyncBoardHeaderControls();
        ConfigService.Save(_config);
        RebuildGridUi();
        ShowNotification("Доска удалена", $"«{current.Name}» удалена, окна возвращены", "🗑");
    }

    #endregion

    #region Overlay Open / Hidden Mode

    public void ToggleOverlay() => SetOverlayOpen(!_isOpen);

    public void SetOverlayOpen(bool open)
    {
        int targetGlobalOpacity = _config.HiddenOpacity;
        if (PluginManager.Hooks.OverlayToggling.HasSubscribers)
        {
            var ctx = new OverlayToggleContext { TargetOpen = open, HiddenOpacity = targetGlobalOpacity };
            PluginManager.Hooks.OverlayToggling.Invoke(ctx);
            if (ctx.Cancel) return;
            open = ctx.TargetOpen;
            targetGlobalOpacity = Math.Clamp(ctx.HiddenOpacity, 0, 100);
        }

        bool wasOpen = _isOpen;
        int gen = ++_overlayTransitionGen;
        _isOpen = open;
        CloseActiveBubble();

        if (_isOpen)
        {
            if (Visibility != Visibility.Visible)
                Visibility = Visibility.Visible;

            if (_hwnd != IntPtr.Zero)
                Win32.SetClickThrough(_hwnd, false);

            BackdropLayer.Visibility = Visibility.Visible;
            BackdropLayer.BeginAnimation(OpacityProperty, null);
            BackdropLayer.Opacity = 1.0;
            ApplyBackdropDotsVisibility();
            SyncBoardHeaderControls();
            _dockBarWindow.PositionOnMonitor(_config.MonitorIndex);
            if (!_dockBarWindow.IsVisible)
                _dockBarWindow.Show();
            _dockBarWindow.PositionOnMonitor(_config.MonitorIndex);
            _dockManager.SetTopBarrierHwnd(_dockBarWindow.Hwnd);
            UpdateDockBarVisibilityState(immediate: false);

            foreach (var (el, restingOpacity) in _openModeOnlyChrome)
            {
                el.BeginAnimation(OpacityProperty, null);
                el.Opacity = restingOpacity;
                el.Visibility = Visibility.Visible;
            }

            foreach (var tile in ActiveBoardModel.Tiles)
            {
                if (_tileCards.TryGetValue(tile.Id, out var card))
                {
                    card.Visibility = Visibility.Visible;
                    UiMotion.AnimateOpacity(card, 1.0, 220, UiMotion.EaseOutQuart);
                }
            }

            var dur = TimeSpan.FromMilliseconds(260);
            RootContainer.BeginAnimation(OpacityProperty, new DoubleAnimation(wasOpen ? RootContainer.Opacity : 0.0, 1.0, TimeSpan.FromMilliseconds(240)) { EasingFunction = UiMotion.EaseOutQuart });
            WorkspaceScaleTransform.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(wasOpen ? WorkspaceScaleTransform.ScaleX : 0.985, 1.0, dur) { EasingFunction = UiMotion.EaseOutSmooth });
            WorkspaceScaleTransform.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(wasOpen ? WorkspaceScaleTransform.ScaleY : 0.985, 1.0, dur) { EasingFunction = UiMotion.EaseOutSmooth });

            Topmost = true;
            Activate();
            _globalInputHook.SetActive(true);
            Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () =>
            {
                if (gen != _overlayTransitionGen || !_isOpen) return;
                SyncDockedWindows(force: true);
                RaiseTopChrome();
            });
        }
        else
        {
            _globalInputHook.SetActive(false);
            CancelHotkeyRecording();

            if (!wasOpen || _isShuttingDown)
            {
                CloseHubDrawer(immediate: true);
                UpdateDockBarVisibilityState(immediate: true);
                _dockManager.SetTopBarrierHwnd(IntPtr.Zero);
                if (_dockBarWindow.IsVisible)
                    _dockBarWindow.Hide();
                foreach (var fc in _floatingControls.Values)
                    fc.HideControls();
                ApplyHiddenHudState(targetGlobalOpacity);
                return;
            }

            // Smooth close transition (no abrupt 1-frame snap)
            CloseHubDrawer(immediate: false);
            _dockManager.SetTopBarrierHwnd(IntPtr.Zero);

            foreach (var fc in _floatingControls.Values)
                fc.HideControls();

            var closeDur = TimeSpan.FromMilliseconds(195);
            foreach (var (el, _) in _openModeOnlyChrome)
            {
                if (el.Opacity > 0.01)
                    UiMotion.AnimateOpacity(el, 0.0, 160, UiMotion.EaseInOutSmooth);
            }

            if (_dockBarWindow.IsVisible && DockBarContainer.Visibility == Visibility.Visible)
            {
                var (toX, toY) = GetDockHiddenOffset();
                DockBarSlideTransform.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(DockBarSlideTransform.X, toX, closeDur) { EasingFunction = UiMotion.EaseInOutSmooth });
                DockBarSlideTransform.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(DockBarSlideTransform.Y, toY, closeDur) { EasingFunction = UiMotion.EaseInOutSmooth });
                DockBarContainer.BeginAnimation(OpacityProperty, new DoubleAnimation(DockBarContainer.Opacity, 0.0, closeDur) { EasingFunction = UiMotion.EaseInOutSmooth });
            }

            var backdropFade = new DoubleAnimation(BackdropLayer.Opacity, 0.0, closeDur) { EasingFunction = UiMotion.EaseInOutSmooth };
            backdropFade.Completed += (_, _) =>
            {
                if (gen != _overlayTransitionGen || _isOpen || _isShuttingDown)
                    return;

                UpdateDockBarVisibilityState(immediate: true);
                if (_dockBarWindow.IsVisible)
                    _dockBarWindow.Hide();

                BackdropLayer.BeginAnimation(OpacityProperty, null);
                BackdropLayer.Opacity = 1.0;

                foreach (var (el, restingOpacity) in _openModeOnlyChrome)
                {
                    el.BeginAnimation(OpacityProperty, null);
                    el.Opacity = restingOpacity;
                }

                ApplyHiddenHudState(targetGlobalOpacity);
            };
            BackdropLayer.BeginAnimation(OpacityProperty, backdropFade);
        }
    }

    private void ApplyHiddenHudState(int targetGlobalOpacity)
    {
        bool anyWidgetVisible = ActiveBoardModel.Tiles.Any(t =>
            t.Kind != TileKind.Window && t.GetEffectiveHiddenOpacity(targetGlobalOpacity) > 0);
        bool anyWindowVisible = ActiveBoardModel.Tiles.Any(t =>
            t.Kind == TileKind.Window && t.WindowHandle != IntPtr.Zero && t.GetEffectiveHiddenOpacity(targetGlobalOpacity) > 0);

        if (!anyWidgetVisible && !anyWindowVisible)
        {
            SyncDockedWindows(force: true, globalOpacityOverride: targetGlobalOpacity);
            Visibility = Visibility.Hidden;
            return;
        }

        if (_hwnd != IntPtr.Zero)
            Win32.SetClickThrough(_hwnd, true);

        if (Visibility != Visibility.Visible)
            Visibility = Visibility.Visible;

        BackdropLayer.Visibility = Visibility.Collapsed;
        BoardBackdrop.Visibility = Visibility.Collapsed;

        foreach (var (el, restingOpacity) in _openModeOnlyChrome)
        {
            el.BeginAnimation(OpacityProperty, null);
            el.Opacity = restingOpacity;
            el.Visibility = Visibility.Collapsed;
        }

        RootContainer.BeginAnimation(OpacityProperty, null);
        RootContainer.Opacity = 1.0;

        foreach (var tile in ActiveBoardModel.Tiles)
        {
            if (!_tileCards.TryGetValue(tile.Id, out var card)) continue;

            if (tile.Kind == TileKind.Window)
            {
                card.BeginAnimation(OpacityProperty, null);
                card.Visibility = Visibility.Hidden;
            }
            else
            {
                int eff = tile.GetEffectiveHiddenOpacity(targetGlobalOpacity);
                if (eff <= 0)
                {
                    card.BeginAnimation(OpacityProperty, null);
                    card.Visibility = Visibility.Hidden;
                }
                else
                {
                    card.Visibility = Visibility.Visible;
                    UiMotion.AnimateOpacity(card, eff / 100.0, 220, UiMotion.EaseOutQuart);
                }
            }
        }

        Topmost = true;
        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => SyncDockedWindows(force: true, globalOpacityOverride: targetGlobalOpacity));
    }

    #endregion

    #region Headerless Ultra-Thin Tiles, Floating ⚙/✕ Controls & Auto-Closing Bubble Settings

    private void CloseActiveBubble()
    {
        if (_activeBubble != null)
        {
            var b = _activeBubble;
            _activeBubble = null;
            b.CloseSmoothly();
        }
    }

    private void DisposeAllFloatingControls()
    {
        foreach (var fc in _floatingControls.Values)
        {
            try { fc.Close(); } catch { }
        }
        _floatingControls.Clear();
    }

    public void ResetGridWeights()
    {
        var board = ActiveBoardModel;
        for (int c = 0; c < board.GridColumns; c++)
            board.ColumnWeights[c] = 1.0;
        for (int r = 0; r < board.GridRows; r++)
            board.RowWeights[r] = 1.0;

        foreach (var tile in board.Tiles)
        {
            if (!tile.IsFreePositioned)
            {
                tile.CustomWidth = null;
                tile.CustomHeight = null;
            }
        }

        BringAllTilesIntoScreen();
        ConfigService.Save(_config);
        RebuildGridUi();
    }

    public void BringAllTilesIntoScreen()
    {
        double boardW = Math.Max(400, FreeBoardCanvas.ActualWidth);
        double boardH = Math.Max(300, FreeBoardCanvas.ActualHeight);
        bool changed = false;

        foreach (var tile in ActiveBoardModel.Tiles)
        {
            if (!tile.IsFreePositioned) continue;
            double w = tile.CustomWidth ?? 420;
            double h = tile.CustomHeight ?? 300;
            double clampedX = Math.Round(Math.Clamp(tile.FreeX, 0, Math.Max(0, boardW - Math.Min(w, boardW))));
            double clampedY = Math.Round(Math.Clamp(tile.FreeY, 0, Math.Max(0, boardH - Math.Min(h, boardH))));

            if (Math.Abs(clampedX - tile.FreeX) > 1 || Math.Abs(clampedY - tile.FreeY) > 1)
            {
                tile.FreeX = clampedX;
                tile.FreeY = clampedY;
                changed = true;
            }
        }

        if (changed)
        {
            ConfigService.Save(_config);
            RebuildGridUi();
        }
    }

    private void ApplyGridSizeFromInputs()
    {
        var board = ActiveBoardModel;
        if (!int.TryParse(GridColsBox.Text.Trim(), out int cols)) cols = board.GridColumns;
        if (!int.TryParse(GridRowsBox.Text.Trim(), out int rows)) rows = board.GridRows;

        cols = Math.Clamp(cols, BoardConfig.MinGridSize, BoardConfig.MaxGridSize);
        rows = Math.Clamp(rows, BoardConfig.MinGridSize, BoardConfig.MaxGridSize);

        GridColsBox.Text = cols.ToString();
        GridRowsBox.Text = rows.ToString();

        if (cols == board.GridColumns && rows == board.GridRows)
            return;

        board.ResizeGrid(cols, rows, removedTile =>
        {
            if (removedTile.Kind == TileKind.Window)
                _dockManager.UndockWindow(removedTile.Id);
        });

        ShowNotification("Сетка обновлена", $"Новый размер сетки: {cols} × {rows}", "⊞");
        SaveAndRebuild();
    }

    private void RebuildPluginSlots()
    {
        PluginDockStartSlot.Children.Clear();
        PluginDockEndSlot.Children.Clear();
        PluginBackgroundLayer.Children.Clear();
        PluginForegroundLayer.Children.Clear();

        foreach (var entry in PluginManager.GetSlotElements(UiSlot.DockBarStart))
            TryAddSlotChild(PluginDockStartSlot, entry.Factory);

        foreach (var entry in PluginManager.GetSlotElements(UiSlot.DockBarEnd))
            TryAddSlotChild(PluginDockEndSlot, entry.Factory);

        foreach (var entry in PluginManager.GetSlotElements(UiSlot.OverlayBackground))
            TryAddSlotChild(PluginBackgroundLayer, entry.Factory);

        foreach (var entry in PluginManager.GetSlotElements(UiSlot.OverlayForeground))
            TryAddSlotChild(PluginForegroundLayer, entry.Factory);
    }

    private static void TryAddSlotChild(System.Windows.Controls.Panel panel, Func<UIElement> factory)
    {
        try
        {
            var el = factory();
            if (el != null) panel.Children.Add(el);
        }
        catch { }
    }

    private void RebuildGridUi()
    {
        _spaceDragTile = null;
        _spaceDragCard = null;
        _spaceDragHasMoved = false;
        _spaceDragDetachedFromGrid = false;
        CloseActiveBubble();
        DisposeAllFloatingControls();

        var board = ActiveBoardModel;

        OverlayGrid.Children.Clear();
        OverlayGrid.ColumnDefinitions.Clear();
        OverlayGrid.RowDefinitions.Clear();
        FreeBoardCanvas.Children.Clear();

        _windowHostBorders.Clear();
        _tileCards.Clear();
        _openModeOnlyChrome.Clear();

        int cols = board.GridColumns;
        int rows = board.GridRows;

        double minColWidth = cols >= 8 ? 44 : 65;
        double minRowHeight = rows >= 6 ? 44 : 70;

        for (int c = 0; c < cols; c++)
        {
            OverlayGrid.ColumnDefinitions.Add(new ColumnDefinition
            {
                Width = new GridLength(board.ColumnWeights[c], GridUnitType.Star),
                MinWidth = minColWidth
            });

            if (c < cols - 1)
                OverlayGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(8, GridUnitType.Pixel) });
        }

        for (int r = 0; r < rows; r++)
        {
            OverlayGrid.RowDefinitions.Add(new RowDefinition
            {
                Height = new GridLength(board.RowWeights[r], GridUnitType.Star),
                MinHeight = minRowHeight
            });

            if (r < rows - 1)
                OverlayGrid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(8, GridUnitType.Pixel) });
        }

        for (int c = 0; c < cols - 1; c++)
        {
            var splitter = CreateSplitter(isVertical: true);
            Grid.SetColumn(splitter, c * 2 + 1);
            Grid.SetRow(splitter, 0);
            Grid.SetRowSpan(splitter, rows * 2 - 1);
            OverlayGrid.Children.Add(splitter);
            _openModeOnlyChrome.Add((splitter, 1.0));
        }

        for (int r = 0; r < rows - 1; r++)
        {
            var hSplitter = CreateSplitter(isVertical: false);
            Grid.SetRow(hSplitter, r * 2 + 1);
            Grid.SetColumn(hSplitter, 0);
            Grid.SetColumnSpan(hSplitter, cols * 2 - 1);
            OverlayGrid.Children.Add(hSplitter);
            _openModeOnlyChrome.Add((hSplitter, 1.0));
        }

        for (int r = 0; r < rows; r++)
        {
            for (int c = 0; c < cols; c++)
            {
                if (GridLayoutHelper.IsCellOccupied(board.Tiles, r, c))
                    continue;

                var emptyCell = CreateEmptyCellSlot(r, c);
                Grid.SetRow(emptyCell, r * 2);
                Grid.SetColumn(emptyCell, c * 2);
                OverlayGrid.Children.Add(emptyCell);
                _openModeOnlyChrome.Add((emptyCell, 1.0));
            }
        }

        foreach (var tile in board.Tiles)
        {
            var card = CreateHeaderlessTileCard(tile);
            if (tile.IsFreePositioned)
            {
                Canvas.SetLeft(card, tile.FreeX);
                Canvas.SetTop(card, tile.FreeY);
                System.Windows.Controls.Panel.SetZIndex(card, ++_zCounter);
                FreeBoardCanvas.Children.Add(card);
            }
            else
            {
                Grid.SetRow(card, tile.Row * 2);
                Grid.SetColumn(card, tile.Col * 2);
                Grid.SetRowSpan(card, tile.RowSpan * 2 - 1);
                Grid.SetColumnSpan(card, tile.ColSpan * 2 - 1);
                System.Windows.Controls.Panel.SetZIndex(card, tile.CustomWidth.HasValue || tile.CustomHeight.HasValue ? ++_zCounter : 10);
                OverlayGrid.Children.Add(card);
            }
            _tileCards[tile.Id] = card;
        }

        SyncBoardHeaderControls();

        if (!_isOpen)
        {
            foreach (var (el, _) in _openModeOnlyChrome)
                el.Visibility = Visibility.Collapsed;
        }

        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => SyncDockedWindows(force: true));
    }

    private GridSplitter CreateSplitter(bool isVertical)
    {
        var splitter = new GridSplitter
        {
            HorizontalAlignment = isVertical ? System.Windows.HorizontalAlignment.Center : System.Windows.HorizontalAlignment.Stretch,
            VerticalAlignment = isVertical ? VerticalAlignment.Stretch : VerticalAlignment.Center,
            Width = isVertical ? 4 : double.NaN,
            Height = isVertical ? double.NaN : 4,
            Background = System.Windows.Media.Brushes.Transparent,
            ResizeDirection = isVertical ? GridResizeDirection.Columns : GridResizeDirection.Rows,
            ResizeBehavior = GridResizeBehavior.PreviousAndNext,
            ShowsPreview = false
        };

        splitter.DragDelta += (_, _) => SyncDockedWindows(force: false);
        splitter.DragCompleted += (_, _) =>
        {
            CaptureGridWeightsFromDefinitions();
            ConfigService.Save(_config);
            SyncDockedWindows(force: true);
        };

        return splitter;
    }

    private void CaptureGridWeightsFromDefinitions()
    {
        var board = ActiveBoardModel;
        for (int c = 0; c < board.GridColumns; c++)
        {
            double val = OverlayGrid.ColumnDefinitions[c * 2].Width.Value;
            if (val > 0.1) board.ColumnWeights[c] = val;
        }
        for (int r = 0; r < board.GridRows; r++)
        {
            double val = OverlayGrid.RowDefinitions[r * 2].Height.Value;
            if (val > 0.1) board.RowWeights[r] = val;
        }
    }

    private Border CreateEmptyCellSlot(int row, int col)
    {
        var board = ActiveBoardModel;
        var border = new Border
        {
            Background = new SolidColorBrush(MediaColor.FromArgb(24, 255, 255, 255)),
            BorderBrush = new SolidColorBrush(MediaColor.FromArgb(32, 255, 255, 255)),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(12)
        };

        double btnSize = (board.GridColumns >= 8 || board.GridRows >= 6) ? 36 : 48;
        var addBtn = new System.Windows.Controls.Button
        {
            Content = FindResource("Icon.Plus"),
            FontSize = btnSize < 42 ? 17 : 22,
            Width = btnSize,
            Height = btnSize,
            Opacity = 0.78,
            Style = (Style)FindResource("WidgetActionButtonStyle"),
            ToolTip = $"Добавить окно или виджет (строка {row + 1}, столбец {col + 1})"
        };
        addBtn.Click += (_, _) => OpenPickerForGridCell(row, col);

        border.Child = addBtn;
        return border;
    }

    /// <summary>
    /// Creates an ultra-minimal headerless tile with a barely-visible 1px frame and ONLY two
    /// semi-transparent floating buttons (⚙ settings bubble + ✕ close).
    /// </summary>
    private Border CreateHeaderlessTileCard(TileItem tile)
    {
        bool isLiveWindow = tile.Kind == TileKind.Window && tile.WindowHandle != IntPtr.Zero;

        // Ultra-thin, subtly visible hairline border around the window/widget (NO top header bar!)
        var card = new Border
        {
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(12),
            ClipToBounds = true
        };

        if (isLiveWindow)
        {
            card.Background = new SolidColorBrush(MediaColor.FromArgb(20, 0, 0, 0));
            card.BorderBrush = new SolidColorBrush(MediaColor.FromArgb(46, 255, 255, 255));
        }
        else
        {
            card.SetResourceReference(BackgroundProperty, "Overlay.Surface.Card");
            card.BorderBrush = new SolidColorBrush(MediaColor.FromArgb(42, 255, 255, 255));
        }

        ApplyTileCustomSize(card, tile);

        card.PreviewMouseDown += (_, _) =>
        {
            System.Windows.Controls.Panel.SetZIndex(card, ++_zCounter);
            if (_activeHubTab != null)
                CloseHubDrawer();
        };

        var outerGrid = new Grid();

        // Full-bleed content (no header row!)
        UIElement content = tile.Kind switch
        {
            TileKind.MediaWidget => new MediaWidgetControl(),
            TileKind.NotesWidget => new NotesWidgetControl(tile, () => ConfigService.Save(_config)),
            TileKind.TimerWidget => new TimerWidgetControl(tile, () => ConfigService.Save(_config), (t, m) => ShowNotification(t, m, "⏱")),
            TileKind.PluginWidget => CreatePluginWidgetContent(tile),
            TileKind.Window => CreateWindowHostArea(tile),
            _ => new Border()
        };
        outerGrid.Children.Add(content);

        if (isLiveWindow)
        {
            // Full-perimeter TopMost resize frame + click-only ⚙/✕ capsule (sits ABOVE docked Chrome/Discord/etc.)
            TileResizeSession? resizeSession = null;

            var fc = new TileFloatingControlsWindow(
                onGearClick: anchorDip => OpenTileBubbleSettings(tile, card, anchorDip),
                onCloseClick: () => RemoveTile(tile),
                onResizeStart: edges => resizeSession = BeginTileResize(tile, card, edges),
                onResizeDeltaScreenPx: (edges, dxPx, dyPx) =>
                {
                    if (resizeSession == null) return;
                    var src = PresentationSource.FromVisual(this);
                    double dpiX = src?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
                    double dpiY = src?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;
                    UpdateTileResize(resizeSession, edges, dxPx / dpiX, dyPx / dpiY);
                },
                onResizeEnd: () =>
                {
                    if (resizeSession == null) return;
                    var s = resizeSession;
                    resizeSession = null;
                    EndTileResize(s);
                });

            _floatingControls[tile.Id] = fc;
        }
        else
        {
            // Semi-transparent floating ⚙ and ✕ capsule inside top-right corner (click-only; drag via Space + drag anywhere)
            var pill = CreateInlineFloatingCapsule(tile, card);
            System.Windows.Controls.Panel.SetZIndex(pill, 200);
            outerGrid.Children.Add(pill);
            _openModeOnlyChrome.Add((pill, 0.42));

            // Full 8-direction window-like mouse resizing along all 4 edges & 4 corners
            AttachWindowResizeHandles(outerGrid, card, tile);
        }

        card.Child = outerGrid;
        return card;
    }

    private Border CreateInlineFloatingCapsule(TileItem tile, Border card)
    {
        var pill = new Border
        {
            HorizontalAlignment = System.Windows.HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness(0, 10, 12, 0),
            CornerRadius = new CornerRadius(12),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(4, 3, 4, 3),
            Opacity = 0.42,
            ToolTip = "Настройки / Удалить (перемещение: Пробел + перетаскивание)"
        };
        pill.SetResourceReference(BackgroundProperty, "Overlay.Surface.Base");
        pill.SetResourceReference(BorderBrushProperty, "Overlay.Border.Subtle");

        pill.MouseEnter += (_, _) => UiMotion.AnimateOpacity(pill, 1.0, 200, UiMotion.EaseOutQuart);
        pill.MouseLeave += (_, _) => UiMotion.AnimateOpacity(pill, 0.42, 260, UiMotion.EaseOutCubic);

        var stack = new StackPanel { Orientation = System.Windows.Controls.Orientation.Horizontal };

        var btnGear = new System.Windows.Controls.Button
        {
            Content = FindResource("Icon.Gear"),
            Width = 32,
            Height = 32,
            FontSize = 16,
            Margin = new Thickness(0, 0, 2, 0),
            Style = (Style)FindResource("TileHeaderButtonStyle"),
            ToolTip = "Настройки ячейки"
        };
        btnGear.Click += (_, _) =>
        {
            var ptPx = btnGear.PointToScreen(new System.Windows.Point(btnGear.ActualWidth, btnGear.ActualHeight));
            var src = PresentationSource.FromVisual(this);
            double dx = src?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
            double dy = src?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;
            OpenTileBubbleSettings(tile, card, new System.Windows.Point(ptPx.X / dx, ptPx.Y / dy));
        };

        var btnClose = new System.Windows.Controls.Button
        {
            Content = FindResource("Icon.Close"),
            Width = 32,
            Height = 32,
            FontSize = 15,
            Style = (Style)FindResource("DangerHeaderButtonStyle"),
            ToolTip = "Удалить ячейку"
        };
        btnClose.Click += (_, _) => RemoveTile(tile);

        stack.Children.Add(btnGear);
        stack.Children.Add(btnClose);
        pill.Child = stack;

        return pill;
    }

    private void OpenTileBubbleSettings(TileItem tile, Border card, System.Windows.Point anchorScreenDip)
    {
        CloseActiveBubble();

        double curW = card.ActualWidth > 10 ? card.ActualWidth : (tile.CustomWidth ?? 420);
        double curH = card.ActualHeight > 10 ? card.ActualHeight : (tile.CustomHeight ?? 300);

        var bubble = new TileBubbleSettingsWindow(
            ActiveBoardModel,
            tile,
            curW,
            curH,
            _config.HiddenOpacity,
            PluginManager.RegisteredTileActions,
            new TileBubbleSettingsWindow.Callbacks
            {
                OnChanged = () =>
                {
                    ConfigService.Save(_config);
                    if (_activeHubTab == "Settings") RebuildPerTileVisibilityList();
                },
                OnAnchorChanged = () =>
                {
                    if (ActiveBoardModel.IsTileAnchored(tile) && tile.IsFreePositioned)
                    {
                        double boardW = Math.Max(300, FreeBoardCanvas.ActualWidth);
                        double boardH = Math.Max(200, FreeBoardCanvas.ActualHeight);
                        double w = tile.CustomWidth ?? card.ActualWidth;
                        double h = tile.CustomHeight ?? card.ActualHeight;
                        tile.FreeX = Math.Round(Math.Clamp(tile.FreeX, 0, Math.Max(0, boardW - w)));
                        tile.FreeY = Math.Round(Math.Clamp(tile.FreeY, 0, Math.Max(0, boardH - h)));
                        Canvas.SetLeft(card, tile.FreeX);
                        Canvas.SetTop(card, tile.FreeY);
                    }
                    ConfigService.Save(_config);
                    Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => SyncDockedWindows(force: true));
                },
                OnSizeApplied = () =>
                {
                    ApplyTileCustomSize(card, tile);
                    ConfigService.Save(_config);
                    Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => SyncDockedWindows(force: true));
                },
                OnSnapToGrid = () => SnapTileBackToGrid(tile),
                OnFocusWindow = () => _dockManager.BringDockedWindowToFront(tile.Id),
                OnRebindWindow = () => RebindWindowTile(tile),
                OnGridSpansChanged = () => SaveAndRebuild(),
                GetSnapshot = () => BuildTileSnapshot(tile)
            },
            anchorScreenDip);

        bubble.Closed += (_, _) =>
        {
            if (_activeBubble == bubble) _activeBubble = null;
        };

        _activeBubble = bubble;
        bubble.Show();
        RaiseTopChrome();
    }

    private void DetachGridTileToBoard(TileItem tile, Border card, double startLeft, double startTop)
    {
        double w = Math.Max(140, Math.Round(card.ActualWidth));
        double h = Math.Max(110, Math.Round(card.ActualHeight));

        tile.IsFreePositioned = true;
        tile.FreeX = startLeft;
        tile.FreeY = startTop;
        tile.CustomWidth = w;
        tile.CustomHeight = h;

        OverlayGrid.Children.Remove(card);
        ApplyTileCustomSize(card, tile);
        Canvas.SetLeft(card, tile.FreeX);
        Canvas.SetTop(card, tile.FreeY);
        System.Windows.Controls.Panel.SetZIndex(card, ++_zCounter);
        FreeBoardCanvas.Children.Add(card);
    }

    private void ApplyTileDragMove(TileItem tile, Border card, double proposedX, double proposedY)
    {
        double tileW = tile.CustomWidth ?? card.ActualWidth;
        double tileH = tile.CustomHeight ?? card.ActualHeight;
        bool anchored = ActiveBoardModel.IsTileAnchored(tile);

        if (PluginManager.Hooks.TileMoving.HasSubscribers)
        {
            var ctx = new TileMoveContext
            {
                Tile = BuildTileSnapshot(tile),
                ProposedX = proposedX,
                ProposedY = proposedY,
                AnchorToScreen = anchored
            };
            PluginManager.Hooks.TileMoving.Invoke(ctx);
            if (ctx.Cancel) return;
            proposedX = ctx.ProposedX;
            proposedY = ctx.ProposedY;
        }

        ClampFreePosition(tile, proposedX, proposedY, tileW, tileH, out double finalX, out double finalY);
        tile.FreeX = finalX;
        tile.FreeY = finalY;

        Canvas.SetLeft(card, tile.FreeX);
        Canvas.SetTop(card, tile.FreeY);
        SyncDockedWindows(force: false);
    }

    private bool TryStartSpaceDrag(int screenX, int screenY)
    {
        if (!_isOpen || _isShuttingDown || _recordingHotkeyTarget != HotkeyRecordingTarget.None || _activeModalDialogCount > 0)
            return false;

        if (_dockBarWindow.ContainsScreenPoint(screenX, screenY))
            return false;

        if (_activeBubble != null && _activeBubble.IsVisible)
        {
            try
            {
                var btl = _activeBubble.PointToScreen(new System.Windows.Point(0, 0));
                var bbr = _activeBubble.PointToScreen(new System.Windows.Point(_activeBubble.ActualWidth, _activeBubble.ActualHeight));
                if (screenX >= btl.X && screenX <= bbr.X && screenY >= btl.Y && screenY <= bbr.Y)
                    return false;
            }
            catch { }
        }

        // Hit-test tiles from front-most to back-most (free canvas sits above grid)
        var candidates = ActiveBoardModel.Tiles
            .Where(t => _tileCards.ContainsKey(t.Id))
            .OrderByDescending(t => t.IsFreePositioned ? 1 : 0)
            .ThenByDescending(t => System.Windows.Controls.Panel.GetZIndex(_tileCards[t.Id]))
            .ToList();

        foreach (var tile in candidates)
        {
            var card = _tileCards[tile.Id];
            if (!card.IsVisible || card.ActualWidth <= 4 || card.ActualHeight <= 4)
                continue;

            try
            {
                var tl = card.PointToScreen(new System.Windows.Point(0, 0));
                var br = card.PointToScreen(new System.Windows.Point(card.ActualWidth, card.ActualHeight));

                if (screenX >= tl.X && screenX <= br.X && screenY >= tl.Y && screenY <= br.Y)
                {
                    _spaceDragTile = tile;
                    _spaceDragCard = card;
                    _spaceDragStartMouseX = screenX;
                    _spaceDragStartMouseY = screenY;
                    _spaceDragHasMoved = false;
                    _spaceDragDetachedFromGrid = false;

                    if (tile.IsFreePositioned)
                    {
                        _spaceDragStartLeft = tile.FreeX;
                        _spaceDragStartTop = tile.FreeY;
                    }
                    else
                    {
                        var pt = card.TranslatePoint(new System.Windows.Point(0, 0), FreeBoardCanvas);
                        _spaceDragStartLeft = pt.X;
                        _spaceDragStartTop = pt.Y;
                    }

                    _spaceDragOrigBorderBrush = card.BorderBrush;
                    _spaceDragOrigBorderThickness = card.BorderThickness;

                    Dispatcher.BeginInvoke(DispatcherPriority.Input, () =>
                    {
                        if (_spaceDragCard != card) return;
                        CloseActiveBubble();
                        if (_activeHubTab != null) CloseHubDrawer();
                        System.Windows.Controls.Panel.SetZIndex(card, ++_zCounter);
                        card.SetResourceReference(Border.BorderBrushProperty, "Overlay.Accent.Glow");
                        card.BorderThickness = new Thickness(2);
                        if (_floatingControls.TryGetValue(tile.Id, out var fc))
                            fc.SetDragHighlight(true);
                        RaiseTopChrome();
                    });

                    return true;
                }
            }
            catch { }
        }

        return false;
    }

    private void OnSpaceDragMove(int screenX, int screenY)
    {
        var tile = _spaceDragTile;
        var card = _spaceDragCard;
        if (tile == null || card == null) return;

        int dxPx = screenX - _spaceDragStartMouseX;
        int dyPx = screenY - _spaceDragStartMouseY;

        if (!_spaceDragHasMoved)
        {
            if (Math.Abs(dxPx) < 4 && Math.Abs(dyPx) < 4)
                return;

            _spaceDragHasMoved = true;

            if (!tile.IsFreePositioned)
            {
                _spaceDragDetachedFromGrid = true;
                DetachGridTileToBoard(tile, card, _spaceDragStartLeft, _spaceDragStartTop);
            }
        }

        var src = PresentationSource.FromVisual(this);
        double dpiX = src?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
        double dpiY = src?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;
        ApplyTileDragMove(tile, card, _spaceDragStartLeft + dxPx / dpiX, _spaceDragStartTop + dyPx / dpiY);
    }

    private void OnSpaceDragEnd()
    {
        var tile = _spaceDragTile;
        var card = _spaceDragCard;
        bool moved = _spaceDragHasMoved;
        bool detached = _spaceDragDetachedFromGrid;
        var origBrush = _spaceDragOrigBorderBrush;
        var origThickness = _spaceDragOrigBorderThickness;

        _spaceDragTile = null;
        _spaceDragCard = null;
        _spaceDragHasMoved = false;
        _spaceDragDetachedFromGrid = false;

        if (tile == null || card == null) return;

        card.BorderBrush = origBrush;
        card.BorderThickness = origThickness;
        if (_floatingControls.TryGetValue(tile.Id, out var fc))
            fc.SetDragHighlight(false);

        if (moved)
        {
            ConfigService.Save(_config);
            if (detached)
                RebuildGridUi();
            else
                Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () =>
                {
                    SyncDockedWindows(force: true);
                    RaiseTopChrome();
                });
        }
        else
        {
            RaiseTopChrome();
        }
    }

    private UIElement CreatePluginWidgetContent(TileItem tile)
    {
        var entry = PluginManager.FindWidget(tile.PluginWidgetTypeId);
        if (entry != null)
        {
            try
            {
                return entry.Definition.CreateView(tile.PluginWidgetState, () => ConfigService.Save(_config));
            }
            catch (Exception ex)
            {
                return CreatePlaceholderBox($"⚠ Ошибка виджета:\n{ex.Message}");
            }
        }
        return CreatePlaceholderBox($"🧩 Виджет плагина неактивен\n({tile.PluginWidgetTypeId})");
    }

    private Border CreatePlaceholderBox(string text)
    {
        var tb = new TextBlock
        {
            Text = text,
            FontSize = 12,
            TextAlignment = TextAlignment.Center,
            TextWrapping = TextWrapping.Wrap,
            HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(12)
        };
        tb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");
        return new Border { Child = tb };
    }

    private void ClampFreePosition(TileItem tile, double rawX, double rawY, double w, double h, out double outX, out double outY)
    {
        double boardW = Math.Max(300, FreeBoardCanvas.ActualWidth);
        double boardH = Math.Max(200, FreeBoardCanvas.ActualHeight);
        bool anchored = ActiveBoardModel.IsTileAnchored(tile);

        if (anchored)
        {
            outX = Math.Round(Math.Clamp(rawX, 0, Math.Max(0, boardW - w)));
            outY = Math.Round(Math.Clamp(rawY, 0, Math.Max(0, boardH - h)));
        }
        else
        {
            double minX = -(w - 44);
            double maxX = boardW - 44;
            double minY = -(h - 32);
            double maxY = boardH - 28;
            outX = Math.Round(Math.Clamp(rawX, minX, maxX));
            outY = Math.Round(Math.Clamp(rawY, minY, maxY));
        }
    }

    private void SnapTileBackToGrid(TileItem tile)
    {
        var board = ActiveBoardModel;
        var slot = GridLayoutHelper.CanPlace(board, tile.Row, tile.Col, 1, 1, tile.Id)
            ? (tile.Row, tile.Col)
            : GridLayoutHelper.FindFirstFreeCell(board);

        if (slot == null)
        {
            ShowNotification("Сетка заполнена", "Нет свободной ячейки — увеличьте размер сетки", "⚠");
            return;
        }

        tile.IsFreePositioned = false;
        tile.Row = slot.Value.Row;
        tile.Col = slot.Value.Col;
        tile.RowSpan = 1;
        tile.ColSpan = 1;
        tile.CustomWidth = null;
        tile.CustomHeight = null;
        SaveAndRebuild();
    }

    private static void ApplyTileCustomSize(Border card, TileItem tile)
    {
        if (tile.IsFreePositioned)
        {
            card.Width = tile.CustomWidth ?? 440;
            card.Height = tile.CustomHeight ?? 310;
            card.HorizontalAlignment = System.Windows.HorizontalAlignment.Left;
            card.VerticalAlignment = VerticalAlignment.Top;
            return;
        }

        if (tile.CustomWidth.HasValue)
        {
            card.Width = tile.CustomWidth.Value;
            card.HorizontalAlignment = System.Windows.HorizontalAlignment.Left;
        }
        else
        {
            card.Width = double.NaN;
            card.HorizontalAlignment = System.Windows.HorizontalAlignment.Stretch;
        }

        if (tile.CustomHeight.HasValue)
        {
            card.Height = tile.CustomHeight.Value;
            card.VerticalAlignment = VerticalAlignment.Top;
        }
        else
        {
            card.Height = double.NaN;
            card.VerticalAlignment = VerticalAlignment.Stretch;
        }
    }

    private sealed class TileResizeSession
    {
        public required TileItem Tile { get; init; }
        public required Border Card { get; init; }
        public double StartLeft { get; init; }
        public double StartTop { get; init; }
        public double StartWidth { get; init; }
        public double StartHeight { get; init; }
        public bool DetachedDuringResize { get; init; }
    }

    private TileResizeSession BeginTileResize(TileItem tile, Border card, TileResizeEdges edges)
    {
        CloseActiveBubble();
        if (_activeHubTab != null) CloseHubDrawer();
        System.Windows.Controls.Panel.SetZIndex(card, ++_zCounter);

        double startWidth = Math.Max(120, Math.Round(card.ActualWidth));
        double startHeight = Math.Max(90, Math.Round(card.ActualHeight));
        double startLeft, startTop;

        if (tile.IsFreePositioned)
        {
            startLeft = tile.FreeX;
            startTop = tile.FreeY;
        }
        else
        {
            var pt = card.TranslatePoint(new System.Windows.Point(0, 0), FreeBoardCanvas);
            startLeft = Math.Round(pt.X);
            startTop = Math.Round(pt.Y);
        }

        bool detached = false;
        if ((edges.HasFlag(TileResizeEdges.Left) || edges.HasFlag(TileResizeEdges.Top)) && !tile.IsFreePositioned)
        {
            detached = true;
            DetachGridTileToBoard(tile, card, startLeft, startTop);
        }
        else
        {
            if (!tile.CustomWidth.HasValue) tile.CustomWidth = startWidth;
            if (!tile.CustomHeight.HasValue) tile.CustomHeight = startHeight;
            ApplyTileCustomSize(card, tile);
        }

        RaiseTopChrome();

        return new TileResizeSession
        {
            Tile = tile,
            Card = card,
            StartLeft = startLeft,
            StartTop = startTop,
            StartWidth = startWidth,
            StartHeight = startHeight,
            DetachedDuringResize = detached
        };
    }

    private void UpdateTileResize(TileResizeSession session, TileResizeEdges edges, double dx, double dy)
    {
        const double minW = 120;
        const double minH = 90;
        var tile = session.Tile;
        var card = session.Card;

        bool left = edges.HasFlag(TileResizeEdges.Left);
        bool right = edges.HasFlag(TileResizeEdges.Right);
        bool top = edges.HasFlag(TileResizeEdges.Top);
        bool bottom = edges.HasFlag(TileResizeEdges.Bottom);

        bool anchored = ActiveBoardModel.IsTileAnchored(tile);
        double boardW = Math.Max(320, FreeBoardCanvas.ActualWidth);
        double boardH = Math.Max(220, FreeBoardCanvas.ActualHeight);
        double maxW = anchored ? boardW : boardW * 1.5;
        double maxH = anchored ? boardH : boardH * 1.5;

        double proposedW = tile.CustomWidth ?? session.StartWidth;
        double proposedH = tile.CustomHeight ?? session.StartHeight;
        double proposedLeft = tile.FreeX;
        double proposedTop = tile.FreeY;

        if (right)
        {
            double limitW = anchored && tile.IsFreePositioned ? Math.Max(minW, boardW - session.StartLeft) : maxW;
            proposedW = Math.Clamp(session.StartWidth + dx, minW, limitW);
        }
        else if (left)
        {
            double rightEdge = session.StartLeft + session.StartWidth;
            double minLeft = anchored ? 0 : -(maxW - 60);
            proposedLeft = Math.Clamp(session.StartLeft + dx, minLeft, rightEdge - minW);
            proposedW = Math.Clamp(rightEdge - proposedLeft, minW, maxW);
        }

        if (bottom)
        {
            double limitH = anchored && tile.IsFreePositioned ? Math.Max(minH, boardH - session.StartTop) : maxH;
            proposedH = Math.Clamp(session.StartHeight + dy, minH, limitH);
        }
        else if (top)
        {
            double bottomEdge = session.StartTop + session.StartHeight;
            double minTop = anchored ? 0 : -(maxH - 40);
            proposedTop = Math.Clamp(session.StartTop + dy, minTop, bottomEdge - minH);
            proposedH = Math.Clamp(bottomEdge - proposedTop, minH, maxH);
        }

        if (PluginManager.Hooks.TileResizing.HasSubscribers)
        {
            var ctx = new TileResizeContext
            {
                Tile = BuildTileSnapshot(tile),
                ProposedWidth = proposedW,
                ProposedHeight = proposedH,
                IsShiftPressed = Keyboard.Modifiers.HasFlag(ModifierKeys.Shift)
            };
            PluginManager.Hooks.TileResizing.Invoke(ctx);
            if (ctx.Cancel) return;
            proposedW = Math.Clamp(ctx.ProposedWidth, minW, maxW);
            proposedH = Math.Clamp(ctx.ProposedHeight, minH, maxH);
        }

        tile.CustomWidth = Math.Round(proposedW);
        tile.CustomHeight = Math.Round(proposedH);
        if (left)
        {
            tile.FreeX = Math.Round(proposedLeft);
            Canvas.SetLeft(card, tile.FreeX);
        }
        if (top)
        {
            tile.FreeY = Math.Round(proposedTop);
            Canvas.SetTop(card, tile.FreeY);
        }

        ApplyTileCustomSize(card, tile);
        SyncDockedWindows(force: false);
    }

    private void EndTileResize(TileResizeSession session)
    {
        ConfigService.Save(_config);
        if (session.DetachedDuringResize)
            RebuildGridUi();
        else
            Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () =>
            {
                SyncDockedWindows(force: true);
                RaiseTopChrome();
            });
    }

    private void AttachWindowResizeHandles(Grid outerGrid, Border card, TileItem tile)
    {
        AddResizeEdge(outerGrid, card, tile, TileResizeEdges.Left);
        AddResizeEdge(outerGrid, card, tile, TileResizeEdges.Right);
        AddResizeEdge(outerGrid, card, tile, TileResizeEdges.Top);
        AddResizeEdge(outerGrid, card, tile, TileResizeEdges.Bottom);

        AddResizeEdge(outerGrid, card, tile, TileResizeEdges.Left | TileResizeEdges.Top);
        AddResizeEdge(outerGrid, card, tile, TileResizeEdges.Right | TileResizeEdges.Top);
        AddResizeEdge(outerGrid, card, tile, TileResizeEdges.Left | TileResizeEdges.Bottom);
        AddResizeEdge(outerGrid, card, tile, TileResizeEdges.Right | TileResizeEdges.Bottom);
    }

    private void AddResizeEdge(Grid outerGrid, Border card, TileItem tile, TileResizeEdges edges)
    {
        bool left = edges.HasFlag(TileResizeEdges.Left);
        bool right = edges.HasFlag(TileResizeEdges.Right);
        bool top = edges.HasFlag(TileResizeEdges.Top);
        bool bottom = edges.HasFlag(TileResizeEdges.Bottom);
        bool isCorner = (left || right) && (top || bottom);
        const double edgeThickness = 7;
        const double cornerSize = 14;

        var cursor = (left, right, top, bottom) switch
        {
            (true, false, true, false) or (false, true, false, true) => System.Windows.Input.Cursors.SizeNWSE,
            (false, true, true, false) or (true, false, false, true) => System.Windows.Input.Cursors.SizeNESW,
            (true, false, false, false) or (false, true, false, false) => System.Windows.Input.Cursors.SizeWE,
            _ => System.Windows.Input.Cursors.SizeNS
        };

        var thumb = new Thumb
        {
            Cursor = cursor,
            HorizontalAlignment = left ? System.Windows.HorizontalAlignment.Left
                                : right ? System.Windows.HorizontalAlignment.Right
                                : System.Windows.HorizontalAlignment.Stretch,
            VerticalAlignment = top ? VerticalAlignment.Top
                              : bottom ? VerticalAlignment.Bottom
                              : VerticalAlignment.Stretch,
            Width = isCorner ? cornerSize : (left || right ? edgeThickness : double.NaN),
            Height = isCorner ? cornerSize : (top || bottom ? edgeThickness : double.NaN),
            Margin = isCorner
                ? new Thickness(0)
                : (left || right)
                    ? new Thickness(0, cornerSize, 0, cornerSize)
                    : new Thickness(cornerSize, 0, cornerSize, 0)
        };

        var template = new ControlTemplate(typeof(Thumb));
        var gridFactory = new FrameworkElementFactory(typeof(Grid));
        gridFactory.SetValue(System.Windows.Controls.Panel.BackgroundProperty, System.Windows.Media.Brushes.Transparent);
        template.VisualTree = gridFactory;
        thumb.Template = template;

        // Subtle glowing accent bar matching docked window resize handles
        var glowBar = new Border
        {
            IsHitTestVisible = false,
            Opacity = 0.0,
            CornerRadius = new CornerRadius(isCorner ? 3 : 1.5),
            HorizontalAlignment = left ? System.Windows.HorizontalAlignment.Left
                                : right ? System.Windows.HorizontalAlignment.Right
                                : System.Windows.HorizontalAlignment.Stretch,
            VerticalAlignment = top ? VerticalAlignment.Top
                              : bottom ? VerticalAlignment.Bottom
                              : VerticalAlignment.Stretch,
            Width = isCorner ? 9 : ((left || right) ? 2.5 : double.NaN),
            Height = isCorner ? 9 : ((top || bottom) ? 2.5 : double.NaN),
            Margin = isCorner ? new Thickness(2) : ((left || right) ? new Thickness(1, 4, 1, 4) : new Thickness(4, 1, 4, 1))
        };
        if (isCorner)
        {
            glowBar.BorderThickness = new Thickness(left ? 2.5 : 0, top ? 2.5 : 0, right ? 2.5 : 0, bottom ? 2.5 : 0);
            glowBar.SetResourceReference(Border.BorderBrushProperty, "Overlay.Accent.Glow");
        }
        else
        {
            glowBar.SetResourceReference(Border.BackgroundProperty, "Overlay.Accent.Glow");
        }

        TileResizeSession? session = null;
        System.Windows.Point startMouse = default;

        thumb.MouseEnter += (_, _) => UiMotion.AnimateOpacity(glowBar, 0.85, 180, UiMotion.EaseOutQuart);
        thumb.MouseLeave += (_, _) =>
        {
            if (session == null)
                UiMotion.AnimateOpacity(glowBar, 0.0, 240, UiMotion.EaseOutCubic);
        };

        thumb.DragStarted += (_, _) =>
        {
            startMouse = Mouse.GetPosition(FreeBoardCanvas);
            session = BeginTileResize(tile, card, edges);
        };

        thumb.DragDelta += (_, _) =>
        {
            if (session == null) return;
            var curMouse = Mouse.GetPosition(FreeBoardCanvas);
            UpdateTileResize(session, edges, curMouse.X - startMouse.X, curMouse.Y - startMouse.Y);
        };

        thumb.DragCompleted += (_, _) =>
        {
            if (session == null) return;
            var s = session;
            session = null;
            if (!thumb.IsMouseOver)
                UiMotion.AnimateOpacity(glowBar, 0.0, 240, UiMotion.EaseOutCubic);
            EndTileResize(s);
        };

        System.Windows.Controls.Panel.SetZIndex(glowBar, isCorner ? 145 : 140);
        System.Windows.Controls.Panel.SetZIndex(thumb, isCorner ? 160 : 150);
        outerGrid.Children.Add(glowBar);
        outerGrid.Children.Add(thumb);
        _openModeOnlyChrome.Add((glowBar, 0.0));
        _openModeOnlyChrome.Add((thumb, 1.0));
    }

    private Border CreateWindowHostArea(TileItem tile)
    {
        // Thin 5px frame margin around the real window so all 4 edges & 4 corners remain smoothly resizable!
        var host = new Border
        {
            Background = System.Windows.Media.Brushes.Transparent,
            Margin = new Thickness(5)
        };

        if (tile.WindowHandle == IntPtr.Zero)
        {
            var sp = new StackPanel
            {
                HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
                VerticalAlignment = VerticalAlignment.Center
            };
            var lbl = new TextBlock
            {
                Text = string.IsNullOrWhiteSpace(tile.LastProcessName)
                    ? "Окно не привязано"
                    : $"Сохранённое окно [{tile.LastProcessName}]",
                FontSize = 12,
                HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
                Margin = new Thickness(0, 0, 0, 8)
            };
            lbl.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");

            var btnRebind = new System.Windows.Controls.Button
            {
                Content = FindResource("Icon.Refresh"),
                Width = 46,
                Height = 42,
                FontSize = 20,
                ToolTip = "Привязать окно Windows",
                Style = (Style)FindResource("PrimaryAccentButtonStyle")
            };
            btnRebind.Click += (_, _) => RebindWindowTile(tile);

            sp.Children.Add(lbl);
            sp.Children.Add(btnRebind);
            host.Child = sp;
        }
        else
        {
            host.MouseLeftButtonDown += (_, _) => _dockManager.BringDockedWindowToFront(tile.Id);
            _windowHostBorders[tile.Id] = host;
        }

        return host;
    }

    private void RebindWindowTile(TileItem tile)
    {
        var picker = new TilePickerWindow(
            _dockManager.GetDockedHandles(),
            windowsOnly: true,
            initialSearch: tile.LastProcessName)
        {
            Owner = this
        };

        if (ShowTopModalDialog(picker) != true || picker.SelectedWindow == null) return;

        var win = picker.SelectedWindow;
        if (!_dockManager.DockWindow(ActiveBoardModel.Id, tile.Id, win.Handle, win.ProcessName, win.Title))
            return;

        tile.Title = win.Title;
        tile.LastProcessName = win.ProcessName;
        tile.LastWindowTitleHint = win.Title;
        tile.WindowHandle = win.Handle;
        SaveAndRebuild();
    }

    private void OpenPickerForGridCell(int row, int col)
    {
        CloseHubDrawer(immediate: true);
        CloseActiveBubble();
        var tile = PickNewTile();
        if (tile == null) return;

        tile.IsFreePositioned = false;
        tile.Row = row;
        tile.Col = col;
        tile.RowSpan = 1;
        tile.ColSpan = 1;

        ActiveBoardModel.Tiles.Add(tile);
        SaveAndRebuild();
    }

    private void OpenPickerForFreeSticker(double? targetX = null, double? targetY = null)
    {
        CloseHubDrawer(immediate: true);
        CloseActiveBubble();
        var tile = PickNewTile();
        if (tile == null) return;

        AssignFreeStickerBounds(tile, targetX, targetY);

        ActiveBoardModel.Tiles.Add(tile);
        SaveAndRebuild();
    }

    private void AssignFreeStickerBounds(TileItem tile, double? targetX = null, double? targetY = null)
    {
        double defaultW = tile.CustomWidth ?? (tile.Kind == TileKind.Window ? 560 : 320);
        double defaultH = tile.CustomHeight ?? (tile.Kind == TileKind.Window ? 360 : 220);

        double boardW = FreeBoardCanvas.ActualWidth > 100
            ? FreeBoardCanvas.ActualWidth
            : Math.Max(600, Width - 40);
        double boardH = FreeBoardCanvas.ActualHeight > 100
            ? FreeBoardCanvas.ActualHeight
            : Math.Max(400, Height - 80);

        double x, y;
        if (targetX.HasValue && targetY.HasValue)
        {
            x = Math.Clamp(targetX.Value - defaultW / 2, 10, Math.Max(10, boardW - defaultW - 10));
            y = Math.Clamp(targetY.Value - 20, 10, Math.Max(10, boardH - defaultH - 10));
        }
        else
        {
            int offset = (_stickerCascadeIndex++ % 8) * 32;
            x = Math.Clamp((boardW - defaultW) / 2 + offset - 80, 20, Math.Max(20, boardW - defaultW - 20));
            y = Math.Clamp((boardH - defaultH) / 2 + offset - 60, 20, Math.Max(20, boardH - defaultH - 20));
        }

        tile.IsFreePositioned = true;
        tile.FreeX = Math.Round(x);
        tile.FreeY = Math.Round(y);
        tile.CustomWidth = defaultW;
        tile.CustomHeight = defaultH;
    }

    private TileItem? PickNewTile()
    {
        var picker = new TilePickerWindow(_dockManager.GetDockedHandles(), PluginManager.RegisteredWidgets)
        {
            Owner = this
        };

        if (ShowTopModalDialog(picker) != true || picker.SelectedKind == null)
            return null;

        var kind = picker.SelectedKind.Value;
        var tile = new TileItem { Kind = kind };

        switch (kind)
        {
            case TileKind.MediaWidget:
                tile.Title = "🎵 Медиа";
                break;
            case TileKind.NotesWidget:
                tile.Title = "📝 Заметки";
                break;
            case TileKind.TimerWidget:
                tile.Title = "⏱ Таймер";
                break;
            case TileKind.PluginWidget when picker.SelectedPluginWidget != null:
                tile.Title = $"{picker.SelectedPluginWidget.Definition.Icon} {picker.SelectedPluginWidget.Definition.DisplayName}";
                tile.PluginWidgetTypeId = picker.SelectedPluginWidget.QualifiedTypeId;
                tile.CustomWidth = picker.SelectedPluginWidget.Definition.DefaultWidth;
                tile.CustomHeight = picker.SelectedPluginWidget.Definition.DefaultHeight;
                break;
            case TileKind.Window when picker.SelectedWindow != null:
                var win = picker.SelectedWindow;
                if (!_dockManager.DockWindow(ActiveBoardModel.Id, tile.Id, win.Handle, win.ProcessName, win.Title))
                    return null;
                tile.Title = win.Title;
                tile.LastProcessName = win.ProcessName;
                tile.LastWindowTitleHint = win.Title;
                tile.WindowHandle = win.Handle;
                break;
            default:
                return null;
        }

        return tile;
    }

    private void RemoveTile(TileItem tile)
    {
        CloseActiveBubble();
        if (tile.Kind == TileKind.Window)
            _dockManager.UndockWindow(tile.Id);

        ActiveBoardModel.Tiles.Remove(tile);
        SaveAndRebuild();
    }

    private void OnDockedWindowClosed(string tileId)
    {
        Dispatcher.Invoke(() =>
        {
            foreach (var board in _config.Boards)
            {
                var tile = board.Tiles.FirstOrDefault(t => t.Id == tileId);
                if (tile != null)
                {
                    tile.WindowHandle = IntPtr.Zero;
                    if (board.Id == ActiveBoardModel.Id)
                        RebuildGridUi();
                    break;
                }
            }
        });
    }

    private void SaveAndRebuild()
    {
        ConfigService.Save(_config);
        RebuildGridUi();
    }

    private void SyncDockedWindows(bool force = false, int? globalOpacityOverride = null)
    {
        if (_isShuttingDown) return;

        int globalOp = globalOpacityOverride ?? _config.HiddenOpacity;
        var rects = new Dictionary<string, Win32.RECT>();
        var perTileOpacities = new Dictionary<string, int>();
        var perTileVis = new Dictionary<string, bool>();

        foreach (var tile in ActiveBoardModel.Tiles)
        {
            perTileVis[tile.Id] = tile.VisibleWhenHidden;
            perTileOpacities[tile.Id] = tile.GetEffectiveHiddenOpacity(globalOp);
        }

        foreach (var (tileId, hostBorder) in _windowHostBorders)
        {
            if (hostBorder.ActualWidth <= 4 || hostBorder.ActualHeight <= 4)
                continue;

            try
            {
                var tl = hostBorder.PointToScreen(new System.Windows.Point(0, 0));
                var br = hostBorder.PointToScreen(new System.Windows.Point(hostBorder.ActualWidth, hostBorder.ActualHeight));
                var r = new Win32.RECT
                {
                    Left = (int)Math.Round(tl.X),
                    Top = (int)Math.Round(tl.Y),
                    Right = (int)Math.Round(br.X),
                    Bottom = (int)Math.Round(br.Y)
                };
                rects[tileId] = r;
            }
            catch { }
        }

        _dockManager.SyncAll(_isOpen, globalOp, rects, perTileOpacities, perTileVis, force);

        // Keep each docked window's full-perimeter resize frame + ⚙/✕ capsule positioned cleanly around the cell
        var topBarrier = (_isOpen && _dockBarWindow.IsVisible) ? _dockBarWindow.Hwnd : IntPtr.Zero;
        foreach (var (tileId, fc) in _floatingControls)
        {
            if (_isOpen && _tileCards.TryGetValue(tileId, out var card) && card.ActualWidth > 4 && card.ActualHeight > 4)
            {
                try
                {
                    var tl = card.PointToScreen(new System.Windows.Point(0, 0));
                    var br = card.PointToScreen(new System.Windows.Point(card.ActualWidth, card.ActualHeight));
                    fc.UpdateFrameBounds(
                        (int)Math.Round(tl.X),
                        (int)Math.Round(tl.Y),
                        (int)Math.Round(br.X - tl.X),
                        (int)Math.Round(br.Y - tl.Y),
                        topBarrier);
                }
                catch { }
            }
            else
            {
                fc.HideControls();
            }
        }

        if (_isOpen)
            RaiseTopChrome();
    }

    #endregion

    #region Hub Control Event Handlers

    public void OpenPluginManager()
    {
        if (!_isOpen) SetOverlayOpen(true);
        CloseHubDrawer(immediate: true);
        CloseActiveBubble();
        var win = new PluginManagerWindow(PluginManager) { Owner = this };
        ShowTopModalDialog(win);
        UpdatePluginsSummary();
    }

    private void BtnPlugins_Click(object sender, RoutedEventArgs e) => OpenPluginManager();

    private void BtnQuickResetPlugins_Click(object sender, RoutedEventArgs e)
    {
        PluginManager.ResetAllPlugins(deleteInstalledFiles: false);
        UpdatePluginsSummary();
        ShowNotification("Плагины сброшены", "Все плагины отключены, восстановлен стандартный вид", "🧩");
    }

    private void BtnAnchorDefault_Click(object sender, RoutedEventArgs e)
    {
        ActiveBoardModel.AnchorToScreenByDefault = !ActiveBoardModel.AnchorToScreenByDefault;
        ShowNotification("Энкоринг доски",
            ActiveBoardModel.AnchorToScreenByDefault ? "Включён: окна удерживаются в экране" : "Выключен: свободный вынос за края экрана", "⚓");
        SaveAndRebuild();
    }

    private void BtnBringAllInScreen_Click(object sender, RoutedEventArgs e)
    {
        BringAllTilesIntoScreen();
        ShowNotification("Окна возвращены", "Все ячейки перемещены внутрь границ экрана", "⚓");
    }

    private void BtnToggleBoardMode_Click(object sender, RoutedEventArgs e)
    {
        var board = ActiveBoardModel;
        bool switchingToBoard = !board.IsBoardMode;

        if (switchingToBoard)
        {
            foreach (var tile in board.Tiles)
            {
                if (!tile.IsFreePositioned && _tileCards.TryGetValue(tile.Id, out var card) && card.ActualWidth > 10)
                {
                    var pt = card.TranslatePoint(new System.Windows.Point(0, 0), FreeBoardCanvas);
                    tile.IsFreePositioned = true;
                    tile.FreeX = Math.Round(pt.X);
                    tile.FreeY = Math.Round(pt.Y);
                    tile.CustomWidth = Math.Round(card.ActualWidth);
                    tile.CustomHeight = Math.Round(card.ActualHeight);
                }
            }
        }

        board.IsBoardMode = switchingToBoard;
        SaveAndRebuild();
    }

    private void BtnAddSticker_Click(object sender, RoutedEventArgs e) => OpenPickerForFreeSticker();

    private void BoardBackdrop_MouseLeftButtonDown(object sender, MouseButtonEventArgs e)
    {
        if (_activeHubTab != null) CloseHubDrawer();
        CloseActiveBubble();

        if (e.ClickCount == 2)
        {
            var pt = e.GetPosition(FreeBoardCanvas);
            OpenPickerForFreeSticker(pt.X, pt.Y);
        }
    }

    private void GridSizeBox_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Enter)
        {
            e.Handled = true;
            ApplyGridSizeFromInputs();
        }
    }

    private void BtnApplyGridSize_Click(object sender, RoutedEventArgs e) => ApplyGridSizeFromInputs();

    private void HiddenOpacitySlider_ValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (!IsLoaded) return;
        int val = (int)Math.Round(e.NewValue);
        _config.HiddenOpacity = val;
        HiddenOpacityText.Text = $"{val}%";
        ConfigService.Save(_config);
    }

    private void ChkShowBackdropDots_Changed(object sender, RoutedEventArgs e)
    {
        if (_suppressUiEvents || !IsLoaded) return;
        _config.ShowBackdropDots = ChkShowBackdropDots.IsChecked == true;
        BoardDotsLayer.Visibility = _config.ShowBackdropDots ? Visibility.Visible : Visibility.Collapsed;
        ConfigService.Save(_config);
    }

    private void BtnNotifyAlways_Click(object sender, RoutedEventArgs e)
    {
        _config.NotificationMode = NotificationDisplayMode.Always;
        SyncNotificationModeButtons();
        ConfigService.Save(_config);
        ShowNotification("Режим оповещений", "Оповещения отображаются всегда (даже при скрытом оверлее)", "🔔");
    }

    private void BtnNotifyOverlayOnly_Click(object sender, RoutedEventArgs e)
    {
        _config.NotificationMode = NotificationDisplayMode.OverlayOnly;
        SyncNotificationModeButtons();
        ConfigService.Save(_config);
        ShowNotification("Режим оповещений", "Оповещения отображаются только при открытом оверлее", "🔔");
    }

    private void BtnTestNotification_Click(object sender, RoutedEventArgs e)
    {
        string mode = _config.NotificationMode == NotificationDisplayMode.Always ? "всегда" : "только в оверлее";
        ShowNotification("Тестовое оповещение", $"Оповещения активны ({mode}). Плавная анимация и стиль готовы.", "🔔");
    }

    private void CancelHotkeyRecording()
    {
        if (_recordingHotkeyTarget == HotkeyRecordingTarget.None)
            return;

        _recordingHotkeyTarget = HotkeyRecordingTarget.None;
        BtnHotkey.Content = _config.HotkeyDisplay;
        BtnCaptureHotkey.Content = _config.CaptureWindowHotkeyDisplay;
        UpdateHotkeyStatusHint();
    }

    private void BeginOrToggleHotkeyRecording(HotkeyRecordingTarget target)
    {
        if (_recordingHotkeyTarget == target)
        {
            CancelHotkeyRecording();
            return;
        }

        _recordingHotkeyTarget = target;
        BtnHotkey.Content = target == HotkeyRecordingTarget.ToggleOverlay ? "Нажмите клавиши..." : _config.HotkeyDisplay;
        BtnCaptureHotkey.Content = target == HotkeyRecordingTarget.CaptureFocusedWindow ? "Нажмите клавиши..." : _config.CaptureWindowHotkeyDisplay;
        StatusHintText.Text = "Нажмите модификатор + клавишу (Esc — отмена)";
    }

    private void BtnHotkey_Click(object sender, RoutedEventArgs e) =>
        BeginOrToggleHotkeyRecording(HotkeyRecordingTarget.ToggleOverlay);

    private void BtnCaptureHotkey_Click(object sender, RoutedEventArgs e) =>
        BeginOrToggleHotkeyRecording(HotkeyRecordingTarget.CaptureFocusedWindow);

    private void Window_PreviewKeyDown(object sender, System.Windows.Input.KeyEventArgs e) => HandleOverlayPreviewKeyDown(e);

    internal void HandleOverlayPreviewKeyDown(System.Windows.Input.KeyEventArgs e)
    {
        if (_recordingHotkeyTarget == HotkeyRecordingTarget.None)
        {
            if (e.Key == Key.Escape)
            {
                if (_activeBubble != null) { CloseActiveBubble(); e.Handled = true; }
                else if (_activeHubTab != null) { CloseHubDrawer(); e.Handled = true; }
            }
            else if (e.Key == Key.Space && Keyboard.FocusedElement is not System.Windows.Controls.Primitives.TextBoxBase)
            {
                // Prevent holding Space to drag a cell from accidentally clicking a previously focused WPF button
                e.Handled = true;
            }
            return;
        }

        e.Handled = true;
        var key = e.Key == Key.System ? e.SystemKey : e.Key;

        if (key == Key.Escape)
        {
            CancelHotkeyRecording();
            return;
        }

        if (key is Key.LeftCtrl or Key.RightCtrl or Key.LeftAlt or Key.RightAlt or Key.LeftShift or Key.RightShift or Key.LWin or Key.RWin)
            return;

        uint mods = 0;
        var parts = new List<string>();
        if (Keyboard.Modifiers.HasFlag(ModifierKeys.Control)) { mods |= Win32.MOD_CONTROL; parts.Add("Ctrl"); }
        if (Keyboard.Modifiers.HasFlag(ModifierKeys.Alt)) { mods |= Win32.MOD_ALT; parts.Add("Alt"); }
        if (Keyboard.Modifiers.HasFlag(ModifierKeys.Shift)) { mods |= Win32.MOD_SHIFT; parts.Add("Shift"); }
        if (Keyboard.Modifiers.HasFlag(ModifierKeys.Windows)) { mods |= Win32.MOD_WIN; parts.Add("Win"); }

        bool isFunctionKey = key >= Key.F1 && key <= Key.F24;
        if (mods == 0 && !isFunctionKey)
        {
            StatusHintText.Text = "Добавьте Ctrl, Alt или Shift (или F1–F12)";
            return;
        }

        uint vk = (uint)KeyInterop.VirtualKeyFromKey(key);
        parts.Add(key.ToString());
        string display = string.Join(" + ", parts);

        var target = _recordingHotkeyTarget;
        if (target == HotkeyRecordingTarget.ToggleOverlay)
        {
            if (mods == _config.CaptureWindowHotkeyModifiers && vk == _config.CaptureWindowHotkeyVirtualKey)
            {
                StatusHintText.Text = $"Комбинация {display} уже назначена на захват окна";
                return;
            }

            uint prevMods = _config.HotkeyModifiers;
            uint prevVk = _config.HotkeyVirtualKey;
            string prevDisplay = _config.HotkeyDisplay;

            _config.HotkeyModifiers = mods;
            _config.HotkeyVirtualKey = vk;
            _config.HotkeyDisplay = display;

            _recordingHotkeyTarget = HotkeyRecordingTarget.None;

            if (RegisterConfiguredHotkey())
            {
                BtnHotkey.Content = display;
                ConfigService.Save(_config);
                ShowNotification("Горячая клавиша обновлена", $"Оверлей: {display}", "⌨");
            }
            else
            {
                _config.HotkeyModifiers = prevMods;
                _config.HotkeyVirtualKey = prevVk;
                _config.HotkeyDisplay = prevDisplay;
                RegisterConfiguredHotkey();
                BtnHotkey.Content = prevDisplay;
                ShowNotification("Комбинация занята", $"{display} используется другой программой", "⚠");
            }
        }
        else if (target == HotkeyRecordingTarget.CaptureFocusedWindow)
        {
            if (mods == _config.HotkeyModifiers && vk == _config.HotkeyVirtualKey)
            {
                StatusHintText.Text = $"Комбинация {display} уже назначена на переключение оверлея";
                return;
            }

            uint prevMods = _config.CaptureWindowHotkeyModifiers;
            uint prevVk = _config.CaptureWindowHotkeyVirtualKey;
            string prevDisplay = _config.CaptureWindowHotkeyDisplay;

            _config.CaptureWindowHotkeyModifiers = mods;
            _config.CaptureWindowHotkeyVirtualKey = vk;
            _config.CaptureWindowHotkeyDisplay = display;

            _recordingHotkeyTarget = HotkeyRecordingTarget.None;

            if (RegisterCaptureWindowHotkey())
            {
                BtnCaptureHotkey.Content = display;
                ConfigService.Save(_config);
                ShowNotification("Горячая клавиша обновлена", $"Захват окна: {display}", "⌨");
            }
            else
            {
                _config.CaptureWindowHotkeyModifiers = prevMods;
                _config.CaptureWindowHotkeyVirtualKey = prevVk;
                _config.CaptureWindowHotkeyDisplay = prevDisplay;
                RegisterCaptureWindowHotkey();
                BtnCaptureHotkey.Content = prevDisplay;
                ShowNotification("Комбинация занята", $"{display} используется другой программой", "⚠");
            }
        }
    }

    private void MonitorCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_suppressUiEvents || !IsLoaded) return;
        _config.MonitorIndex = MonitorCombo.SelectedIndex;
        ConfigService.Save(_config);
        ApplyMonitorBounds();
        Dispatcher.BeginInvoke(DispatcherPriority.Loaded, () => SyncDockedWindows(force: true));
    }

    private void DockEdgeCombo_SelectionChanged(object sender, SelectionChangedEventArgs e)
    {
        if (_suppressUiEvents || !IsLoaded) return;
        if (DockEdgeCombo.SelectedItem is ComboBoxItem item && Enum.TryParse<DockEdge>(item.Tag?.ToString(), out var edge))
        {
            _config.DockBarEdge = edge;
            ConfigService.Save(_config);
            ApplyDockBarPlacement();
        }
    }

    private void ChkAutoHideBar_Changed(object sender, RoutedEventArgs e)
    {
        if (_suppressUiEvents || !IsLoaded) return;
        _config.DockBarAutoHide = ChkAutoHideBar.IsChecked == true;
        _isDockBarAutoRevealed = _config.DockBarAutoHide;
        ConfigService.Save(_config);
        ApplyDockBarPlacement();
    }

    private void BtnPinDockBar_Click(object sender, RoutedEventArgs e)
    {
        _config.DockBarAutoHide = !_config.DockBarAutoHide;
        _isDockBarAutoRevealed = _config.DockBarAutoHide;
        ConfigService.Save(_config);
        ApplyDockBarPlacement();
    }

    private void BtnResetGrid_Click(object sender, RoutedEventArgs e) => ResetGridWeights();
    private void BtnHide_Click(object sender, RoutedEventArgs e) => SetOverlayOpen(false);

    private void BtnExit_Click(object sender, RoutedEventArgs e)
    {
        if (System.Windows.Application.Current is App app)
            app.ExitApplication();
        else
            Close();
    }

    // Internal event forwarders used by the dedicated always-on-top DockBarWindow
    internal void HandleTabBtnClick(object sender, RoutedEventArgs e) => TabBtn_Click(sender, e);
    internal void HandleBtnAddStickerClick(object sender, RoutedEventArgs e) => BtnAddSticker_Click(sender, e);
    internal void HandleBtnPinDockBarClick(object sender, RoutedEventArgs e) => BtnPinDockBar_Click(sender, e);
    internal void HandleBtnHideClick(object sender, RoutedEventArgs e) => BtnHide_Click(sender, e);
    internal void HandleBtnExitClick(object sender, RoutedEventArgs e) => BtnExit_Click(sender, e);
    internal void HandleBtnNewBoardClick(object sender, RoutedEventArgs e) => BtnNewBoard_Click(sender, e);
    internal void HandleBtnRenameBoardClick(object sender, RoutedEventArgs e) => BtnRenameBoard_Click(sender, e);
    internal void HandleBtnDeleteBoardClick(object sender, RoutedEventArgs e) => BtnDeleteBoard_Click(sender, e);
    internal void HandleBtnToggleBoardModeClick(object sender, RoutedEventArgs e) => BtnToggleBoardMode_Click(sender, e);
    internal void HandleGridSizeBoxKeyDown(object sender, System.Windows.Input.KeyEventArgs e) => GridSizeBox_KeyDown(sender, e);
    internal void HandleBtnApplyGridSizeClick(object sender, RoutedEventArgs e) => BtnApplyGridSize_Click(sender, e);
    internal void HandleBtnResetGridClick(object sender, RoutedEventArgs e) => BtnResetGrid_Click(sender, e);
    internal void HandleBtnAnchorDefaultClick(object sender, RoutedEventArgs e) => BtnAnchorDefault_Click(sender, e);
    internal void HandleBtnBringAllInScreenClick(object sender, RoutedEventArgs e) => BtnBringAllInScreen_Click(sender, e);
    internal void HandleHiddenOpacitySliderValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e) => HiddenOpacitySlider_ValueChanged(sender, e);
    internal void HandleBtnHotkeyClick(object sender, RoutedEventArgs e) => BtnHotkey_Click(sender, e);
    internal void HandleBtnCaptureHotkeyClick(object sender, RoutedEventArgs e) => BtnCaptureHotkey_Click(sender, e);
    internal void HandleMonitorComboSelectionChanged(object sender, SelectionChangedEventArgs e) => MonitorCombo_SelectionChanged(sender, e);
    internal void HandleDockEdgeComboSelectionChanged(object sender, SelectionChangedEventArgs e) => DockEdgeCombo_SelectionChanged(sender, e);
    internal void HandleChkAutoHideBarChanged(object sender, RoutedEventArgs e) => ChkAutoHideBar_Changed(sender, e);
    internal void HandleChkShowBackdropDotsChanged(object sender, RoutedEventArgs e) => ChkShowBackdropDots_Changed(sender, e);
    internal void HandleBtnNotifyAlwaysClick(object sender, RoutedEventArgs e) => BtnNotifyAlways_Click(sender, e);
    internal void HandleBtnNotifyOverlayOnlyClick(object sender, RoutedEventArgs e) => BtnNotifyOverlayOnly_Click(sender, e);
    internal void HandleBtnTestNotificationClick(object sender, RoutedEventArgs e) => BtnTestNotification_Click(sender, e);
    internal void HandleBtnPluginsClick(object sender, RoutedEventArgs e) => BtnPlugins_Click(sender, e);
    internal void HandleBtnQuickResetPluginsClick(object sender, RoutedEventArgs e) => BtnQuickResetPlugins_Click(sender, e);

    #endregion

    #region Plugin SDK Host Interfaces

    private TileSnapshot BuildTileSnapshot(TileItem t)
    {
        double x = t.FreeX, y = t.FreeY, w = t.CustomWidth ?? 0, h = t.CustomHeight ?? 0;
        if (_tileCards.TryGetValue(t.Id, out var card))
        {
            w = card.ActualWidth > 0 ? card.ActualWidth : w;
            h = card.ActualHeight > 0 ? card.ActualHeight : h;
            if (!t.IsFreePositioned)
            {
                try
                {
                    var pt = card.TranslatePoint(new System.Windows.Point(0, 0), FreeBoardCanvas);
                    x = pt.X; y = pt.Y;
                }
                catch { }
            }
        }
        return new TileSnapshot
        {
            Id = t.Id,
            Title = t.Title,
            Kind = t.Kind.ToString(),
            PluginWidgetTypeId = t.PluginWidgetTypeId,
            IsFreePositioned = t.IsFreePositioned,
            AnchorToScreen = ActiveBoardModel.IsTileAnchored(t),
            X = x, Y = y, Width = w, Height = h,
            WindowHandle = t.WindowHandle,
            ProcessName = t.LastProcessName
        };
    }

    private TileSnapshot? BuildTileSnapshotById(string tileId)
    {
        var t = ActiveBoardModel.Tiles.FirstOrDefault(x => x.Id == tileId);
        return t != null ? BuildTileSnapshot(t) : null;
    }

    private static BoardSnapshot BuildBoardSnapshot(BoardConfig b) => new()
    {
        Id = b.Id,
        Name = b.Name,
        IsBoardMode = b.IsBoardMode,
        GridColumns = b.GridColumns,
        GridRows = b.GridRows,
        TileCount = b.Tiles.Count
    };

    BoardSnapshot IBoardService.ActiveBoard => BuildBoardSnapshot(ActiveBoardModel);

    IReadOnlyList<BoardSnapshot> IBoardService.GetBoards() =>
        _config.Boards.Select(BuildBoardSnapshot).ToList();

    bool IBoardService.SwitchBoard(string boardIdOrName)
    {
        var target = _config.Boards.FirstOrDefault(b =>
            string.Equals(b.Id, boardIdOrName, StringComparison.OrdinalIgnoreCase) ||
            string.Equals(b.Name, boardIdOrName, StringComparison.OrdinalIgnoreCase));
        return target != null && SwitchToBoardInternal(target);
    }

    BoardSnapshot IBoardService.CreateBoard(string name, bool switchToIt)
    {
        var fresh = new BoardConfig { Name = string.IsNullOrWhiteSpace(name) ? $"Доска {_config.Boards.Count + 1}" : name };
        fresh.EnsureValid();
        _config.Boards.Add(fresh);
        if (switchToIt)
            SwitchToBoardInternal(fresh);
        else
        {
            SyncBoardHeaderControls();
            ConfigService.Save(_config);
        }
        return BuildBoardSnapshot(fresh);
    }

    IReadOnlyList<TileSnapshot> IWindowService.GetActiveTiles() =>
        ActiveBoardModel.Tiles.Select(BuildTileSnapshot).ToList();

    bool IWindowService.IsOverlayOpen => _isOpen;

    int IWindowService.HiddenOpacity
    {
        get => _config.HiddenOpacity;
        set
        {
            _config.HiddenOpacity = Math.Clamp(value, 0, 100);
            HiddenOpacitySlider.Value = _config.HiddenOpacity;
            HiddenOpacityText.Text = $"{_config.HiddenOpacity}%";
            ConfigService.Save(_config);
            if (!_isOpen) SetOverlayOpen(false);
        }
    }

    DockEdge IWindowService.DockBarEdge
    {
        get => _config.DockBarEdge;
        set
        {
            _config.DockBarEdge = value;
            SyncDockEdgeCombo();
            ConfigService.Save(_config);
            ApplyDockBarPlacement();
        }
    }

    bool IWindowService.DockBarAutoHide
    {
        get => _config.DockBarAutoHide;
        set
        {
            _config.DockBarAutoHide = value;
            ConfigService.Save(_config);
            ApplyDockBarPlacement();
        }
    }

    IDisposable IHotkeyService.RegisterHotkey(uint modifiers, uint virtualKey, Action callback)
    {
        int id = _nextPluginHotkeyId++;
        _pluginHotkeys[id] = callback;
        if (_hwnd != IntPtr.Zero)
            Win32.RegisterHotKey(_hwnd, id, modifiers | Win32.MOD_NOREPEAT, virtualKey);

        return new PluginHotkeyUnsub(() =>
        {
            _pluginHotkeys.Remove(id);
            if (_hwnd != IntPtr.Zero)
                Win32.UnregisterHotKey(_hwnd, id);
        });
    }

    private sealed class PluginHotkeyUnsub(Action dispose) : IDisposable
    {
        private Action? _dispose = dispose;
        public void Dispose() => Interlocked.Exchange(ref _dispose, null)?.Invoke();
    }

    #endregion

    public void ShutdownCleanly()
    {
        if (_isShuttingDown) return;
        _isShuttingDown = true;

        _watchdogTimer.Stop();
        _edgeSensorTimer.Stop();
        _globalInputHook.Dispose();

        CloseActiveBubble();
        DisposeAllFloatingControls();
        try { _dockBarWindow.Close(); } catch { }
        try { _toastWindow.Close(); } catch { }

        if (_hwnd != IntPtr.Zero)
        {
            Win32.UnregisterHotKey(_hwnd, MainHotkeyId);
            Win32.UnregisterHotKey(_hwnd, CaptureWindowHotkeyId);
            foreach (var id in _pluginHotkeys.Keys.ToList())
                Win32.UnregisterHotKey(_hwnd, id);
        }
        _pluginHotkeys.Clear();
        _hwndSource?.RemoveHook(WndProc);

        PluginManager.Dispose();
        _dockManager.Dispose();
        ConfigService.Save(_config);
    }
}
