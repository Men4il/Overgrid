using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Shapes;
using GridOverlay.YtMusicPlugin.Engine;
using GridOverlay.YtMusicPlugin.Models;

namespace GridOverlay.YtMusicPlugin.UI;

/// <summary>
/// Sleek mini now-playing pill embedded in GridOverlay's DockBar (UiSlot.DockBarEnd).
/// Lets the user see the playing track and skip/pause from any board.
/// </summary>
public sealed class DockBarMiniPlayer : Border
{
    private readonly YtMusicEngine _engine;
    private readonly Ellipse _dot;
    private readonly TextBlock _trackLabel;
    private readonly Button _playBtn;
    private bool _subscribed;

    public DockBarMiniPlayer(YtMusicEngine engine)
    {
        _engine = engine;

        CornerRadius = new CornerRadius(7);
        Padding = new Thickness(7, 2.5, 5, 2.5);
        Margin = new Thickness(0, 0, 6, 0);
        VerticalAlignment = VerticalAlignment.Center;
        BorderThickness = new Thickness(1);
        Background = UiParts.BrushFromHex("#24FF2D55");
        BorderBrush = UiParts.BrushFromHex("#55FF2D55");

        var stack = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };

        _dot = new Ellipse
        {
            Width = 6.5,
            Height = 6.5,
            Fill = UiParts.BrushFromHex("#FF2D55"),
            Margin = new Thickness(0, 0, 5, 0),
            VerticalAlignment = VerticalAlignment.Center
        };

        _trackLabel = new TextBlock
        {
            Text = "YT Music",
            FontSize = 11,
            FontWeight = FontWeights.SemiBold,
            Foreground = UiParts.BrushFromHex("#F4F0FF"),
            MaxWidth = 148,
            TextTrimming = TextTrimming.CharacterEllipsis,
            VerticalAlignment = VerticalAlignment.Center,
            Cursor = Cursors.Hand,
            ToolTip = "Кликните, чтобы открыть окно YouTube Music"
        };
        _trackLabel.MouseLeftButtonUp += (_, _) => _engine.OpenInteractiveWindow();

        var prevBtn = UiParts.MakeRoundButton("⏮", 20, 9.5, UiParts.BrushFromHex("#22FFFFFF"), Brushes.White, null, "Предыдущий трек", () => _ = _engine.PrevAsync());
        prevBtn.Margin = new Thickness(6, 0, 2, 0);

        _playBtn = UiParts.MakeRoundButton("▶", 20, 9.5, UiParts.BrushFromHex("#FF2D55"), Brushes.White, null, "Воспроизведение / Пауза", () => _ = _engine.PlayPauseAsync());
        _playBtn.Margin = new Thickness(0, 0, 2, 0);

        var nextBtn = UiParts.MakeRoundButton("⏭", 20, 9.5, UiParts.BrushFromHex("#22FFFFFF"), Brushes.White, null, "Следующий трек", () => _ = _engine.NextAsync());

        stack.Children.Add(_dot);
        stack.Children.Add(_trackLabel);
        stack.Children.Add(prevBtn);
        stack.Children.Add(_playBtn);
        stack.Children.Add(nextBtn);

        Child = stack;

        Loaded += (_, _) =>
        {
            if (!_subscribed)
            {
                _engine.StateChanged += OnStateChanged;
                _subscribed = true;
            }
            Apply(_engine.State);
        };
        Unloaded += (_, _) =>
        {
            if (_subscribed)
            {
                _engine.StateChanged -= OnStateChanged;
                _subscribed = false;
            }
        };
    }

    private void OnStateChanged(YtPlayerState state) => Apply(state);

    private void Apply(YtPlayerState state)
    {
        _playBtn.Content = state.IsPlaying ? "⏸" : "▶";
        _dot.Fill = state.IsPlaying
            ? UiParts.BrushFromHex("#34D399")
            : UiParts.BrushFromHex("#FF2D55");

        if (state.HasActiveTrack)
        {
            _trackLabel.Text = string.IsNullOrWhiteSpace(state.Artist)
                ? state.Title
                : $"{state.Title} — {state.Artist}";
        }
        else
        {
            _trackLabel.Text = "YT Music";
        }
    }
}
