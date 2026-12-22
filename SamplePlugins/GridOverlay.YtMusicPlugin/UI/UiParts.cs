using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using GridOverlay.YtMusicPlugin.Models;

namespace GridOverlay.YtMusicPlugin.UI;

internal static class UiParts
{
    public static SolidColorBrush BrushFromHex(string hex)
    {
        var b = new SolidColorBrush((Color)ColorConverter.ConvertFromString(hex));
        b.Freeze();
        return b;
    }

    public static Button MakeRoundButton(
        string text,
        double size,
        double fontSize,
        Brush bg,
        Brush fg,
        Brush? border,
        string tooltip,
        Action onClick)
    {
        var btn = new Button
        {
            Content = text,
            Width = size,
            Height = size,
            FontSize = fontSize,
            FontWeight = FontWeights.SemiBold,
            Background = bg,
            Foreground = fg,
            BorderBrush = border ?? Brushes.Transparent,
            BorderThickness = new Thickness(border != null ? 1 : 0),
            Cursor = Cursors.Hand,
            ToolTip = tooltip,
            Padding = new Thickness(0)
        };

        btn.Template = CreateRoundedButtonTemplate(size / 2.0);
        btn.Click += (_, _) => onClick();
        return btn;
    }

    public static Button MakePillButton(
        string text,
        Brush bg,
        Brush fg,
        Brush? border,
        string tooltip,
        Action onClick,
        double fontSize = 11,
        Thickness? padding = null)
    {
        var btn = new Button
        {
            Content = text,
            FontSize = fontSize,
            FontWeight = FontWeights.SemiBold,
            Background = bg,
            Foreground = fg,
            BorderBrush = border ?? Brushes.Transparent,
            BorderThickness = new Thickness(border != null ? 1 : 0),
            Cursor = Cursors.Hand,
            ToolTip = tooltip,
            Padding = padding ?? new Thickness(8, 3, 8, 3)
        };

        btn.Template = CreateRoundedButtonTemplate(7);
        btn.Click += (_, _) => onClick();
        return btn;
    }

    public static ControlTemplate CreateRoundedButtonTemplate(double radius)
    {
        var template = new ControlTemplate(typeof(Button));
        var borderFactory = new FrameworkElementFactory(typeof(Border), "Bd");
        borderFactory.SetValue(Border.BackgroundProperty, new TemplateBindingExtension(Button.BackgroundProperty));
        borderFactory.SetValue(Border.BorderBrushProperty, new TemplateBindingExtension(Button.BorderBrushProperty));
        borderFactory.SetValue(Border.BorderThicknessProperty, new TemplateBindingExtension(Button.BorderThicknessProperty));
        borderFactory.SetValue(Border.CornerRadiusProperty, new CornerRadius(radius));
        borderFactory.SetValue(Border.PaddingProperty, new TemplateBindingExtension(Button.PaddingProperty));

        var presenterFactory = new FrameworkElementFactory(typeof(ContentPresenter));
        presenterFactory.SetValue(FrameworkElement.HorizontalAlignmentProperty, HorizontalAlignment.Center);
        presenterFactory.SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Center);
        borderFactory.AppendChild(presenterFactory);

        template.VisualTree = borderFactory;

        var hoverTrigger = new Trigger { Property = UIElement.IsMouseOverProperty, Value = true };
        hoverTrigger.Setters.Add(new Setter(UIElement.OpacityProperty, 0.88));
        template.Triggers.Add(hoverTrigger);

        var pressTrigger = new Trigger { Property = Button.IsPressedProperty, Value = true };
        pressTrigger.Setters.Add(new Setter(UIElement.OpacityProperty, 0.70));
        template.Triggers.Add(pressTrigger);

        var disabledTrigger = new Trigger { Property = UIElement.IsEnabledProperty, Value = false };
        disabledTrigger.Setters.Add(new Setter(UIElement.OpacityProperty, 0.35));
        template.Triggers.Add(disabledTrigger);

        return template;
    }

    public static string StyleDisplayName(YtPlayerDesignStyle style) => style switch
    {
        YtPlayerDesignStyle.GlassDeck => "Glass",
        YtPlayerDesignStyle.CompactCapsule => "Mini",
        YtPlayerDesignStyle.VinylStudio => "Vinyl",
        YtPlayerDesignStyle.NeonSplitDeck => "Neon",
        YtPlayerDesignStyle.AppleCard => "Card",
        _ => "Glass"
    };

    public static string StyleIcon(YtPlayerDesignStyle style) => style switch
    {
        YtPlayerDesignStyle.GlassDeck => "✨",
        YtPlayerDesignStyle.CompactCapsule => "💊",
        YtPlayerDesignStyle.VinylStudio => "💿",
        YtPlayerDesignStyle.NeonSplitDeck => "⚡",
        YtPlayerDesignStyle.AppleCard => "🍎",
        _ => "✨"
    };

    public static YtPlayerDesignStyle ParseStyle(string? raw, YtPlayerDesignStyle fallback)
    {
        if (!string.IsNullOrWhiteSpace(raw) && Enum.TryParse<YtPlayerDesignStyle>(raw, ignoreCase: true, out var parsed))
            return parsed;
        return fallback;
    }

    public static YtPlayerDesignStyle NextStyle(YtPlayerDesignStyle current) => current switch
    {
        YtPlayerDesignStyle.GlassDeck => YtPlayerDesignStyle.CompactCapsule,
        YtPlayerDesignStyle.CompactCapsule => YtPlayerDesignStyle.VinylStudio,
        YtPlayerDesignStyle.VinylStudio => YtPlayerDesignStyle.NeonSplitDeck,
        YtPlayerDesignStyle.NeonSplitDeck => YtPlayerDesignStyle.AppleCard,
        YtPlayerDesignStyle.AppleCard => YtPlayerDesignStyle.GlassDeck,
        _ => YtPlayerDesignStyle.GlassDeck
    };

    /// <summary>
    /// Creates a crisp scalable vector Path element from SVG path geometry data.
    /// </summary>
    public static Viewbox CreateVectorGlyph(string pathData, double size, Brush fill)
    {
        var path = new Path
        {
            Data = Geometry.Parse(pathData),
            Fill = fill,
            Stretch = Stretch.Uniform
        };
        return new Viewbox
        {
            Width = size,
            Height = size,
            Stretch = Stretch.Uniform,
            Child = path
        };
    }

    /// <summary>
    /// Creates a clean borderless icon button with subtle circular hover feedback (iOS Control Center style).
    /// </summary>
    public static Button MakeGhostIconButton(
        UIElement content,
        double hitSize,
        string tooltip,
        Action onClick)
    {
        var btn = new Button
        {
            Content = content,
            Width = hitSize,
            Height = hitSize,
            Background = Brushes.Transparent,
            BorderThickness = new Thickness(0),
            Cursor = Cursors.Hand,
            ToolTip = tooltip,
            Padding = new Thickness(0)
        };

        var template = new ControlTemplate(typeof(Button));
        var bd = new FrameworkElementFactory(typeof(Border), "Bd");
        bd.SetValue(Border.BackgroundProperty, Brushes.Transparent);
        bd.SetValue(Border.CornerRadiusProperty, new CornerRadius(hitSize / 2.0));

        var presenter = new FrameworkElementFactory(typeof(ContentPresenter));
        presenter.SetValue(FrameworkElement.HorizontalAlignmentProperty, HorizontalAlignment.Center);
        presenter.SetValue(FrameworkElement.VerticalAlignmentProperty, VerticalAlignment.Center);
        bd.AppendChild(presenter);

        template.VisualTree = bd;

        var hover = new Trigger { Property = UIElement.IsMouseOverProperty, Value = true };
        hover.Setters.Add(new Setter(Border.BackgroundProperty, BrushFromHex("#22FFFFFF"), "Bd"));
        template.Triggers.Add(hover);

        var pressed = new Trigger { Property = Button.IsPressedProperty, Value = true };
        pressed.Setters.Add(new Setter(Border.BackgroundProperty, BrushFromHex("#36FFFFFF"), "Bd"));
        pressed.Setters.Add(new Setter(UIElement.OpacityProperty, 0.8));
        template.Triggers.Add(pressed);

        btn.Template = template;
        btn.Click += (_, _) => onClick();
        return btn;
    }

    /// <summary>
    /// Creates a custom iOS-style white-on-translucent Slider ControlTemplate for seek & volume bars.
    /// </summary>
    public static ControlTemplate CreateIosSliderTemplate(double trackHeight, double thumbSize, bool withThumbShadow)
    {
        var ci = System.Globalization.CultureInfo.InvariantCulture;
        string th = trackHeight.ToString(ci);
        string tr = (trackHeight / 2.0).ToString(ci);
        string ts = thumbSize.ToString(ci);
        string minH = Math.Max(thumbSize + 4, 20.0).ToString(ci);
        string hitH = Math.Max(14.0, thumbSize).ToString(ci);
        string shadowXaml = withThumbShadow
            ? "<Ellipse.Effect><DropShadowEffect Color=\"Black\" BlurRadius=\"8\" ShadowDepth=\"1.5\" Opacity=\"0.45\"/></Ellipse.Effect>"
            : "";

        string xaml = $@"
<ControlTemplate xmlns=""http://schemas.microsoft.com/winfx/2006/xaml/presentation""
                 xmlns:x=""http://schemas.microsoft.com/winfx/2006/xaml""
                 TargetType=""Slider"">
    <Grid VerticalAlignment=""Center"" MinHeight=""{minH}"">
        <Border Height=""{th}"" CornerRadius=""{tr}"" Background=""#3DFFFFFF"" VerticalAlignment=""Center""/>
        <Track x:Name=""PART_Track"">
            <Track.DecreaseRepeatButton>
                <RepeatButton Command=""Slider.DecreaseLarge"" Focusable=""False"">
                    <RepeatButton.Template>
                        <ControlTemplate TargetType=""RepeatButton"">
                            <Border Height=""{th}"" CornerRadius=""{tr}"" Background=""#EBFFFFFF"" VerticalAlignment=""Center""/>
                        </ControlTemplate>
                    </RepeatButton.Template>
                </RepeatButton>
            </Track.DecreaseRepeatButton>
            <Track.IncreaseRepeatButton>
                <RepeatButton Command=""Slider.IncreaseLarge"" Focusable=""False"">
                    <RepeatButton.Template>
                        <ControlTemplate TargetType=""RepeatButton"">
                            <Border Height=""{hitH}"" Background=""Transparent""/>
                        </ControlTemplate>
                    </RepeatButton.Template>
                </RepeatButton>
            </Track.IncreaseRepeatButton>
            <Track.Thumb>
                <Thumb Width=""{ts}"" Height=""{ts}"">
                    <Thumb.Template>
                        <ControlTemplate TargetType=""Thumb"">
                            <Ellipse x:Name=""Dot"" Fill=""#FFFFFF"">
                                {shadowXaml}
                            </Ellipse>
                            <ControlTemplate.Triggers>
                                <Trigger Property=""IsMouseOver"" Value=""True"">
                                    <Setter TargetName=""Dot"" Property=""Opacity"" Value=""0.92""/>
                                </Trigger>
                            </ControlTemplate.Triggers>
                        </ControlTemplate>
                    </Thumb.Template>
                </Thumb>
            </Track.Thumb>
        </Track>
    </Grid>
</ControlTemplate>";

        return (ControlTemplate)System.Windows.Markup.XamlReader.Parse(xaml);
    }

    /// <summary>
    /// Creates an artwork placeholder or live cover image inside a rounded clipped container.
    /// </summary>
    public static (Border Container, Image ImageControl, TextBlock PlaceholderGlyph) CreateCoverBox(
        double width,
        double height,
        double cornerRadius,
        Brush bg,
        Brush border,
        BitmapImage? initialArt)
    {
        var grid = new Grid();

        var placeholder = new TextBlock
        {
            Text = "♫",
            FontSize = Math.Max(18, width * 0.36),
            Foreground = BrushFromHex("#77FFFFFF"),
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Visibility = initialArt == null ? Visibility.Visible : Visibility.Collapsed
        };

        var img = new Image
        {
            Source = initialArt,
            Stretch = Stretch.UniformToFill,
            Visibility = initialArt != null ? Visibility.Visible : Visibility.Collapsed
        };
        RenderOptions.SetBitmapScalingMode(img, BitmapScalingMode.HighQuality);

        grid.Children.Add(placeholder);
        grid.Children.Add(img);

        var container = new Border
        {
            Width = width,
            Height = height,
            CornerRadius = new CornerRadius(cornerRadius),
            Background = bg,
            BorderBrush = border,
            BorderThickness = new Thickness(1),
            ClipToBounds = true,
            Child = grid
        };

        container.SizeChanged += (_, _) =>
        {
            container.Clip = new RectangleGeometry(
                new Rect(0, 0, container.ActualWidth, container.ActualHeight),
                cornerRadius,
                cornerRadius);
        };

        return (container, img, placeholder);
    }

    /// <summary>
    /// Lightweight reactive multi-bar equalizer visualizer driven by a DispatcherTimer while playing.
    /// </summary>
    public sealed class EqualizerControl : StackPanel
    {
        private readonly List<Border> _bars = new();
        private readonly double _maxHeight;
        private readonly DispatcherTimer _timer;
        private readonly Random _rng = new();
        private bool _isPlaying;

        public EqualizerControl(int barCount, double barWidth, double maxHeight, Brush barBrush, double spacing = 2.5)
        {
            _maxHeight = maxHeight;
            Orientation = Orientation.Horizontal;
            VerticalAlignment = VerticalAlignment.Bottom;
            Height = maxHeight;

            for (int i = 0; i < barCount; i++)
            {
                var bar = new Border
                {
                    Width = barWidth,
                    Height = Math.Max(3, maxHeight * 0.2),
                    CornerRadius = new CornerRadius(barWidth / 2),
                    Background = barBrush,
                    VerticalAlignment = VerticalAlignment.Bottom,
                    Margin = new Thickness(i == 0 ? 0 : spacing, 0, 0, 0)
                };
                _bars.Add(bar);
                Children.Add(bar);
            }

            _timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(140) };
            _timer.Tick += OnTick;

            Unloaded += (_, _) => _timer.Stop();
        }

        public void SetPlaying(bool playing)
        {
            _isPlaying = playing;
            if (playing)
            {
                if (!_timer.IsEnabled) _timer.Start();
            }
            else
            {
                _timer.Stop();
                for (int i = 0; i < _bars.Count; i++)
                    _bars[i].Height = Math.Max(3, _maxHeight * 0.16);
            }
        }

        private void OnTick(object? sender, EventArgs e)
        {
            if (!_isPlaying) return;
            for (int i = 0; i < _bars.Count; i++)
            {
                double factor = 0.22 + _rng.NextDouble() * 0.78;
                _bars[i].Height = Math.Max(3, _maxHeight * factor);
            }
        }
    }
}
