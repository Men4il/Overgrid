using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Threading;
using GridOverlay.PluginSdk;

namespace GridOverlay.SamplePlugin;

public sealed class AspectClockPlugin : IGridOverlayPlugin
{
    public void Initialize(IPluginContext ctx)
    {
        // 1. Hook tile resizing: hold Shift to lock exact 16:9 aspect ratio (ideal for YouTube/video tiles!)
        ctx.Scope.Add(ctx.Hooks.OnTileResizing.Register(priority: 100, e =>
        {
            if (e.IsShiftPressed)
            {
                e.ProposedHeight = Math.Round(e.ProposedWidth * 9.0 / 16.0);
            }
        }));

        // 2. Register custom Clock widget in TilePickerWindow
        ctx.Scope.Add(ctx.UI.RegisterWidget(new WidgetDefinition
        {
            TypeId = "digital-clock",
            DisplayName = "Часы",
            Icon = "🕒",
            DefaultWidth = 260,
            DefaultHeight = 140,
            CreateView = (_, _) => CreateClockView()
        }));

        // 3. Add subtle indicator pill in DockBarEnd slot
        ctx.Scope.Add(ctx.UI.AddSlotElement(UiSlot.DockBarEnd, () =>
        {
            var badge = new Border
            {
                CornerRadius = new CornerRadius(5),
                Padding = new Thickness(6, 2, 6, 2),
                Margin = new Thickness(0, 0, 6, 0),
                VerticalAlignment = VerticalAlignment.Center,
                ToolTip = "Плагин Aspect Lock: удерживайте Shift при ресайзе ячейки для фиксации 16:9"
            };
            badge.SetResourceReference(Border.BackgroundProperty, "Overlay.Accent.Soft");
            var tb = new TextBlock
            {
                Text = "16:9",
                FontSize = 10.5,
                FontWeight = FontWeights.SemiBold
            };
            tb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Accent.Glow");
            badge.Child = tb;
            return badge;
        }));
    }

    public void Shutdown()
    {
        // All registrations are automatically cleaned up by ctx.Scope!
    }

    private static UIElement CreateClockView()
    {
        var grid = new Grid { Margin = new Thickness(10) };
        var stack = new StackPanel
        {
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };

        var timeText = new TextBlock
        {
            Text = DateTime.Now.ToString("HH:mm:ss"),
            FontFamily = new FontFamily("Consolas"),
            FontSize = 32,
            FontWeight = FontWeights.Bold,
            HorizontalAlignment = HorizontalAlignment.Center
        };
        timeText.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");

        var dateText = new TextBlock
        {
            Text = DateTime.Now.ToString("dd MMMM yyyy, dddd"),
            FontSize = 12,
            Margin = new Thickness(0, 4, 0, 0),
            HorizontalAlignment = HorizontalAlignment.Center
        };
        dateText.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Secondary");

        stack.Children.Add(timeText);
        stack.Children.Add(dateText);
        grid.Children.Add(stack);

        var timer = new DispatcherTimer { Interval = TimeSpan.FromSeconds(1) };
        timer.Tick += (_, _) =>
        {
            var now = DateTime.Now;
            timeText.Text = now.ToString("HH:mm:ss");
            dateText.Text = now.ToString("dd MMMM yyyy, dddd");
        };

        grid.Loaded += (_, _) => timer.Start();
        grid.Unloaded += (_, _) => timer.Stop();
        return grid;
    }
}
