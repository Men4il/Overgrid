using System.Media;
using System.Windows;
using System.Windows.Media;
using System.Windows.Threading;
using GridOverlay.Models;
using GridOverlay.Services;

namespace GridOverlay.Controls;

public partial class TimerWidgetControl : System.Windows.Controls.UserControl
{
    private readonly TileItem _tile;
    private readonly Action _onSaveRequested;
    private readonly Action<string, string>? _onNotify;
    private readonly DispatcherTimer _timer;

    private bool _isCountdown;
    private bool _isRunning;
    private TimeSpan _elapsed = TimeSpan.Zero;
    private TimeSpan _remaining;

    public TimerWidgetControl(TileItem tile, Action onSaveRequested, Action<string, string>? onNotify = null)
    {
        InitializeComponent();
        _tile = tile;
        _onSaveRequested = onSaveRequested;
        _onNotify = onNotify;
        _remaining = TimeSpan.FromSeconds(Math.Max(10, tile.TimerPresetSeconds));

        _timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(100) };
        _timer.Tick += Timer_Tick;

        UpdateModeUi();
        UpdateDisplay();

        Unloaded += (_, _) => _timer.Stop();
    }

    private void Timer_Tick(object? sender, EventArgs e)
    {
        if (!_isRunning) return;

        if (_isCountdown)
        {
            _remaining -= TimeSpan.FromMilliseconds(100);
            if (_remaining <= TimeSpan.Zero)
            {
                _remaining = TimeSpan.Zero;
                _isRunning = false;
                _timer.Stop();
                SetStartPauseIcon(running: false);
                TimeDisplay.Foreground = new SolidColorBrush(System.Windows.Media.Color.FromRgb(248, 113, 113));
                try { SystemSounds.Exclamation.Play(); } catch { }
                _onNotify?.Invoke("Таймер завершён", $"Отсчёт ({_tile.Title}) достиг 00:00");
            }
        }
        else
        {
            _elapsed += TimeSpan.FromMilliseconds(100);
        }

        UpdateDisplay();
    }

    private void UpdateDisplay()
    {
        var ts = _isCountdown ? _remaining : _elapsed;
        TimeDisplay.Text = ts.TotalHours >= 1
            ? $"{(int)ts.TotalHours:D2}:{ts.Minutes:D2}:{ts.Seconds:D2}"
            : $"{ts.Minutes:D2}:{ts.Seconds:D2}";
    }

    private void SetStartPauseIcon(bool running)
    {
        BtnStartPause.Content = FindResource(running ? "Icon.Pause" : "Icon.Play");
        BtnStartPause.ToolTip = running ? "Пауза" : "Старт";
    }

    private void UpdateModeUi()
    {
        bool wasVisible = PresetsPanel.Visibility == Visibility.Visible;
        PresetsPanel.Visibility = _isCountdown ? Visibility.Visible : Visibility.Collapsed;
        if (_isCountdown && !wasVisible && IsLoaded)
            UiMotion.AnimateSectionReveal(PresetsPanel, 0, 6);

        BtnModeStopwatch.Style = (Style)FindResource(_isCountdown ? "WidgetActionButtonStyle" : "PrimaryAccentButtonStyle");
        BtnModeCountdown.Style = (Style)FindResource(_isCountdown ? "PrimaryAccentButtonStyle" : "WidgetActionButtonStyle");
        TimeDisplay.Foreground = new SolidColorBrush(System.Windows.Media.Color.FromRgb(248, 250, 252));
    }

    private void BtnModeStopwatch_Click(object sender, RoutedEventArgs e)
    {
        _isCountdown = false;
        _isRunning = false;
        _timer.Stop();
        SetStartPauseIcon(running: false);
        UpdateModeUi();
        UpdateDisplay();
    }

    private void BtnModeCountdown_Click(object sender, RoutedEventArgs e)
    {
        _isCountdown = true;
        _isRunning = false;
        _timer.Stop();
        SetStartPauseIcon(running: false);
        if (_remaining <= TimeSpan.Zero)
            _remaining = TimeSpan.FromSeconds(Math.Max(10, _tile.TimerPresetSeconds));
        UpdateModeUi();
        UpdateDisplay();
    }

    private void Preset_Click(object sender, RoutedEventArgs e)
    {
        if (sender is System.Windows.Controls.Button btn && int.TryParse(btn.Tag?.ToString(), out int secs))
        {
            _isRunning = false;
            _timer.Stop();
            SetStartPauseIcon(running: false);
            _tile.TimerPresetSeconds = secs;
            _remaining = TimeSpan.FromSeconds(secs);
            TimeDisplay.Foreground = new SolidColorBrush(System.Windows.Media.Color.FromRgb(248, 250, 252));
            UpdateDisplay();
            _onSaveRequested();
        }
    }

    private void BtnStartPause_Click(object sender, RoutedEventArgs e)
    {
        if (_isCountdown && _remaining <= TimeSpan.Zero)
            _remaining = TimeSpan.FromSeconds(Math.Max(10, _tile.TimerPresetSeconds));

        _isRunning = !_isRunning;
        if (_isRunning)
        {
            TimeDisplay.Foreground = new SolidColorBrush(System.Windows.Media.Color.FromRgb(56, 189, 248));
            SetStartPauseIcon(running: true);
            _timer.Start();
        }
        else
        {
            TimeDisplay.Foreground = new SolidColorBrush(System.Windows.Media.Color.FromRgb(248, 250, 252));
            SetStartPauseIcon(running: false);
            _timer.Stop();
        }
    }

    private void BtnReset_Click(object sender, RoutedEventArgs e)
    {
        _isRunning = false;
        _timer.Stop();
        SetStartPauseIcon(running: false);
        _elapsed = TimeSpan.Zero;
        _remaining = TimeSpan.FromSeconds(Math.Max(10, _tile.TimerPresetSeconds));
        TimeDisplay.Foreground = new SolidColorBrush(System.Windows.Media.Color.FromRgb(248, 250, 252));
        UpdateDisplay();
    }
}
