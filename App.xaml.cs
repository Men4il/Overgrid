using System.Drawing;
using System.Windows;
using System.Windows.Input;
using GridOverlay.Windows;
using WinForms = System.Windows.Forms;

namespace GridOverlay;

public partial class App : System.Windows.Application
{
    private OverlayWindow? _overlayWindow;
    private WinForms.NotifyIcon? _trayIcon;

    protected override void OnStartup(StartupEventArgs e)
    {
        base.OnStartup(e);

        DispatcherUnhandledException += (_, _) => _overlayWindow?.ShutdownCleanly();
        AppDomain.CurrentDomain.UnhandledException += (_, _) => _overlayWindow?.ShutdownCleanly();

        bool safeMode = e.Args.Any(a => a.Equals("--safe-mode", StringComparison.OrdinalIgnoreCase))
                        || Keyboard.Modifiers.HasFlag(ModifierKeys.Shift);

        _overlayWindow = new OverlayWindow(safeMode);
        _overlayWindow.TrayMenuInvalidated += RebuildTrayMenu;
        _overlayWindow.Show();

        SetupTrayIcon();
    }

    private void SetupTrayIcon()
    {
        _trayIcon = new WinForms.NotifyIcon
        {
            Icon = CreateGridIcon(),
            Text = "GridOverlay v2.0",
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
        Shutdown();
    }

    private static Icon CreateGridIcon()
    {
        using var bmp = new Bitmap(32, 32);
        using var g = Graphics.FromImage(bmp);
        g.Clear(Color.FromArgb(28, 28, 28));
        using var pen = new Pen(Color.FromArgb(228, 228, 231), 2);
        g.DrawRectangle(pen, 2, 2, 27, 27);
        g.DrawLine(pen, 11, 2, 11, 29);
        g.DrawLine(pen, 20, 2, 20, 29);
        g.DrawLine(pen, 2, 16, 29, 16);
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
        base.OnExit(e);
    }
}
