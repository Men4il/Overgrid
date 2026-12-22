using System.Windows.Controls;
using System.Windows.Threading;
using GridOverlay.Models;

namespace GridOverlay.Controls;

public partial class NotesWidgetControl : System.Windows.Controls.UserControl
{
    private readonly TileItem _tile;
    private readonly Action _onSaveRequested;
    private readonly DispatcherTimer _debounceTimer;

    public NotesWidgetControl(TileItem tile, Action onSaveRequested)
    {
        InitializeComponent();
        _tile = tile;
        _onSaveRequested = onSaveRequested;
        NotesBox.Text = tile.NotesText ?? string.Empty;

        _debounceTimer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(450) };
        _debounceTimer.Tick += (_, _) =>
        {
            _debounceTimer.Stop();
            _onSaveRequested();
        };
    }

    private void NotesBox_TextChanged(object sender, TextChangedEventArgs e)
    {
        _tile.NotesText = NotesBox.Text;
        _debounceTimer.Stop();
        _debounceTimer.Start();
    }
}
