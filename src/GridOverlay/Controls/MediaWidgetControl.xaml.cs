using System.Windows;
using System.Windows.Threading;
using GridOverlay.Native;

namespace GridOverlay.Controls;

public partial class MediaWidgetControl : System.Windows.Controls.UserControl
{
    private readonly DispatcherTimer _syncTimer;
    private bool _suppressVolumeChange;

    public MediaWidgetControl()
    {
        InitializeComponent();

        SyncAudioState();
        _syncTimer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        _syncTimer.Tick += (_, _) => SyncAudioState();
        Loaded += (_, _) => _syncTimer.Start();
        Unloaded += (_, _) => _syncTimer.Stop();
    }

    private void SyncAudioState()
    {
        try
        {
            _suppressVolumeChange = true;
            int vol = (int)Math.Round(CoreAudioVolume.GetVolume() * 100f);
            bool muted = CoreAudioVolume.GetMute();
            VolumeSlider.Value = vol;
            VolumeText.Text = muted ? "MUTE" : $"{vol}%";
            BtnMute.Content = FindResource(muted || vol == 0 ? "Icon.VolumeMute" : vol < 50 ? "Icon.VolumeLow" : "Icon.VolumeHigh");
        }
        finally
        {
            _suppressVolumeChange = false;
        }
    }

    private void BtnPrev_Click(object sender, RoutedEventArgs e) => Win32.SendMediaKey(Win32.VK_MEDIA_PREV_TRACK);
    private void BtnPlayPause_Click(object sender, RoutedEventArgs e) => Win32.SendMediaKey(Win32.VK_MEDIA_PLAY_PAUSE);
    private void BtnNext_Click(object sender, RoutedEventArgs e) => Win32.SendMediaKey(Win32.VK_MEDIA_NEXT_TRACK);

    private void BtnMute_Click(object sender, RoutedEventArgs e)
    {
        bool next = !CoreAudioVolume.GetMute();
        CoreAudioVolume.SetMute(next);
        SyncAudioState();
    }

    private void VolumeSlider_ValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (_suppressVolumeChange || !IsLoaded) return;
        float scalar = (float)(e.NewValue / 100.0);
        CoreAudioVolume.SetVolume(scalar);
        if (scalar > 0 && CoreAudioVolume.GetMute())
            CoreAudioVolume.SetMute(false);
        VolumeText.Text = $"{(int)Math.Round(e.NewValue)}%";
        BtnMute.Content = FindResource(e.NewValue < 1 ? "Icon.VolumeMute" : e.NewValue < 50 ? "Icon.VolumeLow" : "Icon.VolumeHigh");
    }
}
