using System.Drawing;
using System.Windows;
using System.Windows.Input;
using GridOverlay.Windows;
using WinForms = System.Windows.Forms;

namespace GridOverlay;

public partial class App : System.Windows.Application
{
    private const string SingleInstanceMutexName = @"Local\GridOverlay_SingleInstance_Mutex_v2";
    private const string ActivateInstanceEventName = @"Local\GridOverlay_ActivateExisting_Event_v2";

    private Mutex? _singleInstanceMutex;
    private bool _ownsSingleInstanceMutex;
    private EventWaitHandle? _activateInstanceEvent;
    private ManualResetEvent? _shutdownSignalEvent;

    private OverlayWindow? _overlayWindow;
    private WinForms.NotifyIcon? _trayIcon;

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        _singleInstanceMutex = new Mutex(initiallyOwned: true, name: SingleInstanceMutexName, out bool createdNew);
        if (!createdNew)
        {
            // Another instance is already running: wake it up and exit immediately
            try
            {
                if (EventWaitHandle.TryOpenExisting(ActivateInstanceEventName, out var existingEvent))
                {
                    using (existingEvent)
                        existingEvent.Set();
                }
            }
            catch { }

            _singleInstanceMutex.Dispose();
            _singleInstanceMutex = null;
            Shutdown(0);
            return;
        }

        _ownsSingleInstanceMutex = true;
        StartSingleInstanceListener();

        DispatcherUnhandledException += (_, _) => _overlayWindow?.ShutdownCleanly();
        AppDomain.CurrentDomain.UnhandledException += (_, _) => _overlayWindow?.ShutdownCleanly();

        bool safeMode = e.Args.Any(a => a.Equals("--safe-mode", StringComparison.OrdinalIgnoreCase))
                        || Keyboard.Modifiers.HasFlag(ModifierKeys.Shift);

        _overlayWindow = new OverlayWindow(safeMode);
        _overlayWindow.TrayMenuInvalidated += RebuildTrayMenu;
        _overlayWindow.Show();

        SetupTrayIcon();
    }

    private void StartSingleInstanceListener()
    {
        try
        {
            _activateInstanceEvent = new EventWaitHandle(false, EventResetMode.AutoReset, ActivateInstanceEventName);
            _shutdownSignalEvent = new ManualResetEvent(false);

            var listenerThread = new Thread(() =>
            {
                var handles = new WaitHandle[] { _activateInstanceEvent, _shutdownSignalEvent };
                while (true)
                {
                    int signaled;
                    try
                    {
                        signaled = WaitHandle.WaitAny(handles);
                    }
                    catch
                    {
                        break;
                    }

                    if (signaled == 1)
                        break;

                    if (signaled == 0)
                    {
                        try
                        {
                            Dispatcher.BeginInvoke(() =>
                            {
                                if (_overlayWindow == null) return;
                                _overlayWindow.SetOverlayOpen(true);
                                _overlayWindow.ShowNotification(
                                    "GridOverlay уже запущен",
                                    "Активирован текущий экземпляр приложения",
                                    "ℹ");
                            });
                        }
                        catch { }
                    }
                }
            })
            {
                Name = "GridOverlay.SingleInstanceListener",
                IsBackground = true
            };
            listenerThread.Start();
        }
        catch { }
    }

    private void ReleaseSingleInstanceResources()
    {
        try { _shutdownSignalEvent?.Set(); } catch { }
        try { _activateInstanceEvent?.Dispose(); } catch { }
        try { _shutdownSignalEvent?.Dispose(); } catch { }
        _activateInstanceEvent = null;
        _shutdownSignalEvent = null;

        if (_singleInstanceMutex != null)
        {
            if (_ownsSingleInstanceMutex)
            {
                try { _singleInstanceMutex.ReleaseMutex(); } catch { }
                _ownsSingleInstanceMutex = false;
            }
            try { _singleInstanceMutex.Dispose(); } catch { }
            _singleInstanceMutex = null;
        }
    }

    private void SetupTrayIcon()
    {
        _trayIcon = new WinForms.NotifyIcon
        {
            Icon = LoadAppTrayIcon(),
            Text = "Overgrid",
            Visible = true
        };

        RebuildTrayMenu();
        _trayIcon.DoubleClick += (_, _) => Dispatcher.Invoke(() => _overlayWindow?.ToggleOverlay());
    }

    private void RebuildTrayMenu()
    {
        if (_trayIcon == null) return;

        var menu = new WinForms.ContextMenuStrip();
        menu.Items.Add("Открыть / Скрыть оверлей", null, (_, _) => Dispatcher.Invoke(() => _overlayWindow?.ToggleOverlay()));
        menu.Items.Add("🧩 Менеджер плагинов...", null, (_, _) => Dispatcher.Invoke(() => _overlayWindow?.OpenPluginManager()));
        menu.Items.Add("⚓ Вернуть окна в границы экрана", null, (_, _) => Dispatcher.Invoke(() => _overlayWindow?.BringAllTilesIntoScreen()));
        menu.Items.Add("↺ Сбросить пропорции сетки", null, (_, _) => Dispatcher.Invoke(() => _overlayWindow?.ResetGridWeights()));

        var pluginItems = _overlayWindow?.PluginManager.RegisteredTrayItems;
        if (pluginItems != null && pluginItems.Count > 0)
        {
            menu.Items.Add(new WinForms.ToolStripSeparator());
            foreach (var item in pluginItems)
            {
                var captured = item;
                menu.Items.Add($"🧩 {captured.Text}", null, (_, _) => Dispatcher.Invoke(() =>
                {
                    try { captured.OnClick(); } catch { }
                }));
            }
        }

        menu.Items.Add(new WinForms.ToolStripSeparator());
        menu.Items.Add("Выход", null, (_, _) => Dispatcher.Invoke(ExitApplication));

        _trayIcon.ContextMenuStrip = menu;
    }

    public void ExitApplication()
    {
        _overlayWindow?.ShutdownCleanly();
        if (_trayIcon != null)
        {
            _trayIcon.Visible = false;
            _trayIcon.Dispose();
            _trayIcon = null;
        }
        ReleaseSingleInstanceResources();
        Shutdown();
    }

    private static Icon LoadAppTrayIcon()
    {
        try
        {
            var res = GetResourceStream(new Uri("pack://application:,,,/Assets/Overgrid.ico", UriKind.Absolute));
            if (res?.Stream != null)
            {
                using var stream = res.Stream;
                return new Icon(stream, WinForms.SystemInformation.SmallIconSize);
            }
        }
        catch { }

        return CreateFallbackGridIcon();
    }

    private static Icon CreateFallbackGridIcon()
    {
        using var bmp = new Bitmap(32, 32);
        using var g = Graphics.FromImage(bmp);
        g.Clear(Color.FromArgb(28, 18, 52));
        using var pen = new Pen(Color.FromArgb(192, 132, 252), 2);
        g.DrawRectangle(pen, 2, 2, 27, 27);
        g.DrawLine(pen, 15, 2, 15, 29);
        g.DrawLine(pen, 15, 16, 29, 16);
        return Icon.FromHandle(bmp.GetHicon());
    }

    protected override void OnExit(ExitEventArgs e)
    {
        _overlayWindow?.ShutdownCleanly();
        if (_trayIcon != null)
        {
            _trayIcon.Visible = false;
            _trayIcon.Dispose();
        }
        ReleaseSingleInstanceResources();
        base.OnExit(e);
    }
}
