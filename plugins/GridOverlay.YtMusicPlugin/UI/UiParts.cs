using System.Globalization;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Markup;
using System.Windows.Media;
using System.Windows.Media.Animation;
using System.Windows.Media.Effects;
using System.Windows.Media.Imaging;
using System.Windows.Shapes;
using System.Windows.Threading;
using GridOverlay.YtMusicPlugin.Models;

namespace GridOverlay.YtMusicPlugin.UI;

/// <summary>
/// Theme-native UI primitives matching Overgrid's Milanote Charcoal + Caelestia Shell system.
/// Every surface, text, border, and accent binds via DynamicResource to Overlay.* tokens so
/// custom Theme Plugins re-skin the entire YouTube Music plugin live.
/// </summary>
internal static class UiParts
{
    public static readonly IEasingFunction EaseOutCubic = FreezeEase(new CubicEase { EasingMode = EasingMode.EaseOut });
    public static readonly IEasingFunction EaseOutQuart = FreezeEase(new QuarticEase { EasingMode = EasingMode.EaseOut });

    private static IEasingFunction FreezeEase(EasingFunctionBase ease)
    {
        if (ease.CanFreeze) ease.Freeze();
        return ease;
    }

    public static SolidColorBrush BrushFromHex(string hex)
    {
        var b = new SolidColorBrush((Color)ColorConverter.ConvertFromString(hex));
        b.Freeze();
        return b;
    }

    // -------------------------------------------------------------------------
    // LAYOUT MODE HELPERS (with backward-compatible parsing of legacy styles)
    // -------------------------------------------------------------------------

    public static YtPlayerDesignStyle ParseStyle(string? raw, YtPlayerDesignStyle fallback)
    {
        if (string.IsNullOrWhiteSpace(raw)) return fallback;

        return raw.Trim().ToLowerInvariant() switch
        {
            "compact" or "compactcapsule" or "mini" => YtPlayerDesignStyle.Compact,
            "studio" or "standard" or "glassdeck" or "applecard" or "vinylstudio" or "neonsplitdeck" => YtPlayerDesignStyle.Studio,
            _ => Enum.TryParse<YtPlayerDesignStyle>(raw, ignoreCase: true, out var parsed) ? parsed : fallback
        };
    }

    public static YtPlayerDesignStyle NextStyle(YtPlayerDesignStyle current) => current switch
    {
        YtPlayerDesignStyle.Studio => YtPlayerDesignStyle.Compact,
        YtPlayerDesignStyle.Compact => YtPlayerDesignStyle.Studio,
        _ => YtPlayerDesignStyle.Studio
    };

    public static string StyleDisplayName(YtPlayerDesignStyle style) => style switch
    {
        YtPlayerDesignStyle.Compact => "Мини",
        YtPlayerDesignStyle.Studio => "Студия",
        _ => "Студия"
    };

    public static string StyleIconPath(YtPlayerDesignStyle style) => style switch
    {
        YtPlayerDesignStyle.Compact => YtIcons.LayoutCompact,
        YtPlayerDesignStyle.Studio => YtIcons.LayoutStudio,
        _ => YtIcons.LayoutStudio
    };

    // -------------------------------------------------------------------------
    // THEME-NATIVE TACTILE BUTTONS (Smooth Hover + Scale Press Micro-Animation)
    // -------------------------------------------------------------------------

    private static ControlTemplate CreateTactileTemplate(
        double cornerRadius,
        string hoverBgResource,
        string? pressedBgResource = null,
        string? hoverBorderResource = null,
        bool isPrimaryAccent = false,
        bool isDanger = false)
    {
        var ci = CultureInfo.InvariantCulture;
        string cr = cornerRadius.ToString(ci);

        string hoverLayer = isPrimaryAccent
            ? $@"<Border x:Name=""HoverBd"" Background=""#30FFFFFF"" CornerRadius=""{cr}"" Opacity=""0"" IsHitTestVisible=""False""/>"
            : isDanger
                ? $@"<Border x:Name=""HoverBd"" Background=""{{DynamicResource Overlay.Danger.Base}}"" CornerRadius=""{cr}"" Opacity=""0"" IsHitTestVisible=""False""/>"
                : string.IsNullOrEmpty(hoverBorderResource)
                    ? $@"<Border x:Name=""HoverBd"" Background=""{{DynamicResource {hoverBgResource}}}"" CornerRadius=""{cr}"" Opacity=""0"" IsHitTestVisible=""False""/>"
                    : $@"<Border x:Name=""HoverBd"" Background=""{{DynamicResource {hoverBgResource}}}"" BorderBrush=""{{DynamicResource {hoverBorderResource}}}"" BorderThickness=""{{TemplateBinding BorderThickness}}"" CornerRadius=""{cr}"" Opacity=""0"" IsHitTestVisible=""False""/>";

        string pressLayer = isPrimaryAccent
            ? $@"<Border x:Name=""PressBd"" Background=""#28000000"" CornerRadius=""{cr}"" Opacity=""0"" IsHitTestVisible=""False""/>"
            : !string.IsNullOrEmpty(pressedBgResource)
                ? $@"<Border x:Name=""PressBd"" Background=""{{DynamicResource {pressedBgResource}}}"" CornerRadius=""{cr}"" Opacity=""0"" IsHitTestVisible=""False""/>"
                : $@"<Border x:Name=""PressBd"" Background=""#1AFFFFFF"" CornerRadius=""{cr}"" Opacity=""0"" IsHitTestVisible=""False""/>";

        string hoverFgSetter = isDanger
            ? @"<Setter Property=""Foreground"" Value=""#FFFFFF""/>"
            : !isPrimaryAccent
                ? @"<Setter Property=""Foreground"" Value=""{DynamicResource Overlay.Text.Primary}""/>"
                : "";

        string xaml = $@"
<ControlTemplate xmlns=""http://schemas.microsoft.com/winfx/2006/xaml/presentation""
                 xmlns:x=""http://schemas.microsoft.com/winfx/2006/xaml""
                 TargetType=""Button"">
    <Grid x:Name=""Root"" RenderTransformOrigin=""0.5,0.5"">
        <Grid.RenderTransform>
            <ScaleTransform x:Name=""PressScale"" ScaleX=""1"" ScaleY=""1""/>
        </Grid.RenderTransform>
        <Border x:Name=""Bd""
                Background=""{{TemplateBinding Background}}""
                BorderBrush=""{{TemplateBinding BorderBrush}}""
                BorderThickness=""{{TemplateBinding BorderThickness}}""
                CornerRadius=""{cr}""/>
        {hoverLayer}
        {pressLayer}
        <ContentPresenter Margin=""{{TemplateBinding Padding}}""
                          HorizontalAlignment=""Center""
                          VerticalAlignment=""Center""/>
    </Grid>
    <ControlTemplate.Triggers>
        <Trigger Property=""IsMouseOver"" Value=""True"">
            {hoverFgSetter}
            <Trigger.EnterActions>
                <BeginStoryboard>
                    <Storyboard>
                        <DoubleAnimation Storyboard.TargetName=""HoverBd"" Storyboard.TargetProperty=""Opacity"" To=""1"" Duration=""0:0:0.15"">
                            <DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction>
                        </DoubleAnimation>
                    </Storyboard>
                </BeginStoryboard>
            </Trigger.EnterActions>
            <Trigger.ExitActions>
                <BeginStoryboard>
                    <Storyboard>
                        <DoubleAnimation Storyboard.TargetName=""HoverBd"" Storyboard.TargetProperty=""Opacity"" To=""0"" Duration=""0:0:0.20"">
                            <DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction>
                        </DoubleAnimation>
                    </Storyboard>
                </BeginStoryboard>
            </Trigger.ExitActions>
        </Trigger>
        <Trigger Property=""IsPressed"" Value=""True"">
            <Trigger.EnterActions>
                <BeginStoryboard>
                    <Storyboard>
                        <DoubleAnimation Storyboard.TargetName=""PressBd"" Storyboard.TargetProperty=""Opacity"" To=""1"" Duration=""0:0:0.07""/>
                        <DoubleAnimation Storyboard.TargetName=""PressScale"" Storyboard.TargetProperty=""ScaleX"" To=""0.93"" Duration=""0:0:0.08"">
                            <DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction>
                        </DoubleAnimation>
                        <DoubleAnimation Storyboard.TargetName=""PressScale"" Storyboard.TargetProperty=""ScaleY"" To=""0.93"" Duration=""0:0:0.08"">
                            <DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction>
                        </DoubleAnimation>
                    </Storyboard>
                </BeginStoryboard>
            </Trigger.EnterActions>
            <Trigger.ExitActions>
                <BeginStoryboard>
                    <Storyboard>
                        <DoubleAnimation Storyboard.TargetName=""PressBd"" Storyboard.TargetProperty=""Opacity"" To=""0"" Duration=""0:0:0.16""/>
                        <DoubleAnimation Storyboard.TargetName=""PressScale"" Storyboard.TargetProperty=""ScaleX"" To=""1.0"" Duration=""0:0:0.20"">
                            <DoubleAnimation.EasingFunction><QuarticEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction>
                        </DoubleAnimation>
                        <DoubleAnimation Storyboard.TargetName=""PressScale"" Storyboard.TargetProperty=""ScaleY"" To=""1.0"" Duration=""0:0:0.20"">
                            <DoubleAnimation.EasingFunction><QuarticEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction>
                        </DoubleAnimation>
                    </Storyboard>
                </BeginStoryboard>
            </Trigger.ExitActions>
        </Trigger>
        <Trigger Property=""IsEnabled"" Value=""False"">
            <Setter Property=""Opacity"" Value=""0.32""/>
        </Trigger>
    </ControlTemplate.Triggers>
</ControlTemplate>";

        return (ControlTemplate)XamlReader.Parse(xaml);
    }

    /// <summary>
    /// Primary focal-point Play/Pause button matching GridOverlay's PrimaryAccentButtonStyle
    /// (Overlay.Accent.Glow surface with high-contrast #141414 glyph).
    /// </summary>
    public static Button MakePrimaryPlayButton(double size, double iconSize, bool isPlaying, Action onClick)
    {
        var btn = new Button
        {
            Width = size,
            Height = size,
            Foreground = BrushFromHex("#141414"),
            BorderThickness = new Thickness(0),
            Cursor = Cursors.Hand,
            Padding = new Thickness(0),
            ToolTip = "Воспроизведение / Пауза",
            Template = CreateTactileTemplate(size / 2.0, "Overlay.Control.Hover", isPrimaryAccent: true),
            Content = CreatePlayPauseGlyph(isPlaying, iconSize)
        };
        btn.SetResourceReference(Control.BackgroundProperty, "Overlay.Accent.Glow");
        btn.Click += (_, _) => onClick();
        return btn;
    }

    public static UIElement CreatePlayPauseGlyph(bool isPlaying, double iconSize)
    {
        var glyph = YtIcons.Filled(isPlaying ? YtIcons.PauseFilled : YtIcons.PlayFilled, iconSize);
        if (!isPlaying && glyph is FrameworkElement fe)
            fe.Margin = new Thickness(Math.Round(iconSize * 0.08), 0, 0, 0); // Optical centering for play triangle
        return glyph;
    }

    /// <summary>
    /// Secondary circular/squircle icon button (Prev, Next, utility icon actions) matching TileHeaderButtonStyle.
    /// </summary>
    public static Button MakeGhostIconButton(
        UIElement icon,
        double size,
        string tooltip,
        Action onClick,
        double? cornerRadius = null,
        bool subtleSurface = false,
        bool dangerHover = false)
    {
        var btn = new Button
        {
            Content = icon,
            Width = size,
            Height = size,
            BorderThickness = new Thickness(subtleSurface ? 1 : 0),
            Cursor = Cursors.Hand,
            ToolTip = tooltip,
            Padding = new Thickness(0),
            Template = CreateTactileTemplate(
                cornerRadius ?? Math.Min(11, size / 3.0),
                subtleSurface ? "Overlay.Control.Hover" : "Overlay.Control.Idle",
                "Overlay.Control.Pressed",
                subtleSurface ? "Overlay.Border.Accent" : null,
                isDanger: dangerHover)
        };

        if (subtleSurface)
        {
            btn.SetResourceReference(Control.BackgroundProperty, "Overlay.Control.Idle");
            btn.SetResourceReference(Control.BorderBrushProperty, "Overlay.Border.Subtle");
            btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Primary");
        }
        else
        {
            btn.Background = Brushes.Transparent;
            btn.BorderBrush = Brushes.Transparent;
            btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Secondary");
        }

        btn.Click += (_, _) => onClick();
        return btn;
    }

    /// <summary>
    /// Toggleable icon button (Shuffle, Repeat, Like, Dislike, Drawer) with clear active highlight
    /// and a subtle 3.5px accent dot underneath when active (matching Spotify & HubTabActiveButtonStyle).
    /// </summary>
    public static (Button Button, Ellipse ActiveDot) MakeToggleIconButton(
        UIElement icon,
        double size,
        string tooltip,
        Action onClick,
        double? cornerRadius = null,
        bool withIndicatorDot = true)
    {
        var grid = new Grid { Width = size, Height = size };

        var iconHost = new ContentPresenter
        {
            Content = icon,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(0, 0, 0, withIndicatorDot ? 2 : 0)
        };

        var dot = new Ellipse
        {
            Width = 3.5,
            Height = 3.5,
            HorizontalAlignment = HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Bottom,
            Margin = new Thickness(0, 0, 0, 2.5),
            Visibility = Visibility.Collapsed,
            IsHitTestVisible = false
        };
        dot.SetResourceReference(Shape.FillProperty, "Overlay.Accent.Glow");

        grid.Children.Add(iconHost);
        if (withIndicatorDot)
            grid.Children.Add(dot);

        var btn = new Button
        {
            Content = grid,
            Width = size,
            Height = size,
            Background = Brushes.Transparent,
            BorderBrush = Brushes.Transparent,
            BorderThickness = new Thickness(0),
            Cursor = Cursors.Hand,
            ToolTip = tooltip,
            Padding = new Thickness(0),
            Template = CreateTactileTemplate(cornerRadius ?? 10, "Overlay.Control.Idle", "Overlay.Control.Pressed")
        };
        btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Secondary");
        btn.Click += (_, _) => onClick();

        return (btn, dot);
    }

    public static void SetToggleButtonActive(Button? btn, Ellipse? dot, bool active)
    {
        if (btn == null) return;
        if (active)
        {
            btn.SetResourceReference(Control.BackgroundProperty, "Overlay.Accent.Soft");
            btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Primary");
        }
        else
        {
            btn.Background = Brushes.Transparent;
            btn.BorderBrush = Brushes.Transparent;
            btn.BorderThickness = new Thickness(0);
            btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Secondary");
        }

        if (dot != null)
            dot.Visibility = active ? Visibility.Visible : Visibility.Collapsed;
    }

    /// <summary>
    /// Applies vivid semantic feedback styling (emerald for Like, crimson for Dislike)
    /// and an optional spring pop animation so rating actions feel immediate and unmistakable.
    /// </summary>
    public static void SetReactionButtonState(
        Button? btn,
        string iconPath,
        double iconSize,
        bool active,
        bool isPositive,
        bool playPopAnimation)
    {
        if (btn == null) return;

        if (active)
        {
            btn.Background = BrushFromHex(isPositive ? "#264ADE80" : "#26EF4444");
            btn.BorderBrush = BrushFromHex(isPositive ? "#6E4ADE80" : "#6EEF4444");
            btn.BorderThickness = new Thickness(1);
            btn.SetResourceReference(Control.ForegroundProperty, isPositive ? "Overlay.Success.Brush" : "Overlay.Danger.Hover");
        }
        else
        {
            btn.Background = Brushes.Transparent;
            btn.BorderBrush = Brushes.Transparent;
            btn.BorderThickness = new Thickness(0);
            btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Secondary");
        }

        if (btn.Content is Grid g && g.Children.Count > 0 && g.Children[0] is ContentPresenter cp)
        {
            cp.Content = active
                ? YtIcons.Filled(iconPath, iconSize)
                : YtIcons.Stroke(iconPath, iconSize, 1.85);

            if (playPopAnimation)
            {
                var scale = new ScaleTransform(1.0, 1.0);
                cp.RenderTransformOrigin = new Point(0.5, 0.5);
                cp.RenderTransform = scale;

                var keyframesX = new DoubleAnimationUsingKeyFrames();
                keyframesX.KeyFrames.Add(new EasingDoubleKeyFrame(active ? 1.32 : 0.84, KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(105)), EaseOutCubic));
                keyframesX.KeyFrames.Add(new EasingDoubleKeyFrame(1.0, KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(270)), EaseOutQuart));

                var keyframesY = new DoubleAnimationUsingKeyFrames();
                keyframesY.KeyFrames.Add(new EasingDoubleKeyFrame(active ? 1.32 : 0.84, KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(105)), EaseOutCubic));
                keyframesY.KeyFrames.Add(new EasingDoubleKeyFrame(1.0, KeyTime.FromTimeSpan(TimeSpan.FromMilliseconds(270)), EaseOutQuart));

                scale.BeginAnimation(ScaleTransform.ScaleXProperty, keyframesX);
                scale.BeginAnimation(ScaleTransform.ScaleYProperty, keyframesY);
            }
        }
    }

    /// <summary>
    /// Clean rounded pill button (for Sign-In CTA, Save/Search actions, Drawer toggle pill).
    /// </summary>
    public static Button MakePillButton(
        UIElement content,
        string tooltip,
        Action onClick,
        bool primary = false,
        Thickness? padding = null,
        double height = 30,
        double cornerRadius = 10)
    {
        var btn = new Button
        {
            Content = content,
            Height = height,
            Padding = padding ?? new Thickness(11, 0, 11, 0),
            FontSize = 11.5,
            FontWeight = FontWeights.SemiBold,
            BorderThickness = new Thickness(primary ? 0 : 1),
            Cursor = Cursors.Hand,
            ToolTip = tooltip,
            Template = CreateTactileTemplate(
                cornerRadius,
                "Overlay.Control.Hover",
                "Overlay.Control.Pressed",
                primary ? null : "Overlay.Border.Accent",
                isPrimaryAccent: primary)
        };
        btn.SetResourceReference(Control.FontFamilyProperty, "Overlay.Font.UI");

        if (primary)
        {
            btn.SetResourceReference(Control.BackgroundProperty, "Overlay.Accent.Glow");
            btn.Foreground = BrushFromHex("#141414");
            btn.BorderBrush = Brushes.Transparent;
        }
        else
        {
            btn.SetResourceReference(Control.BackgroundProperty, "Overlay.Control.Idle");
            btn.SetResourceReference(Control.BorderBrushProperty, "Overlay.Border.Subtle");
            btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Primary");
        }

        btn.Click += (_, _) => onClick();
        return btn;
    }

    /// <summary>
    /// Segmented tab button for recessed tab bars (Playlists / Queue / Search).
    /// </summary>
    public static Button MakeSegmentedTabButton(string label, string iconPath, string tooltip, Action onClick)
    {
        var panel = new StackPanel
        {
            Orientation = Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        var icon = YtIcons.Stroke(iconPath, 13.5, 1.85);
        if (icon is FrameworkElement fe)
            fe.Margin = new Thickness(0, 0, 5, 0);

        var tb = new TextBlock
        {
            Text = label,
            FontSize = 11.5,
            FontWeight = FontWeights.Medium,
            VerticalAlignment = VerticalAlignment.Center
        };
        tb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        panel.Children.Add(icon);
        panel.Children.Add(tb);

        var btn = new Button
        {
            Content = panel,
            Tag = tb,
            Height = 28,
            Padding = new Thickness(10, 0, 10, 0),
            Background = Brushes.Transparent,
            BorderBrush = Brushes.Transparent,
            BorderThickness = new Thickness(1),
            Cursor = Cursors.Hand,
            ToolTip = tooltip,
            Template = CreateTactileTemplate(8, "Overlay.Control.Idle", "Overlay.Control.Pressed")
        };
        btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Secondary");
        btn.Click += (_, _) => onClick();
        return btn;
    }

    public static void SetSegmentedTabActive(Button? btn, bool active)
    {
        if (btn == null) return;
        if (active)
        {
            btn.SetResourceReference(Control.BackgroundProperty, "Overlay.Control.Hover");
            btn.SetResourceReference(Control.BorderBrushProperty, "Overlay.Border.Subtle");
            btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Primary");
            if (btn.Tag is TextBlock tb) tb.FontWeight = FontWeights.SemiBold;
        }
        else
        {
            btn.Background = Brushes.Transparent;
            btn.BorderBrush = Brushes.Transparent;
            btn.SetResourceReference(Control.ForegroundProperty, "Overlay.Text.Secondary");
            if (btn.Tag is TextBlock tb) tb.FontWeight = FontWeights.Medium;
        }
    }

    // -------------------------------------------------------------------------
    // PRECISION MEDIA SLIDER (Spotify / Apple Music / Caelestia Scrubber)
    // -------------------------------------------------------------------------

    /// <summary>
    /// Sleek media slider using Overlay.Accent.Glow progress fill, subtle translucent track,
    /// generous click hit area, and smooth hover-scaling (or hover-reveal) circular thumb.
    /// </summary>
    public static ControlTemplate CreateMediaSliderTemplate(
        double trackHeight = 4,
        double thumbSize = 12,
        bool hideThumbUntilHover = false)
    {
        var ci = CultureInfo.InvariantCulture;
        string th = trackHeight.ToString(ci);
        string tr = (trackHeight / 2.0).ToString(ci);
        string ts = thumbSize.ToString(ci);
        string minH = Math.Max(thumbSize + 8, 20.0).ToString(ci);
        string initialThumbOpacity = hideThumbUntilHover ? "0" : "1";

        string hoverThumbAnims = hideThumbUntilHover
            ? @"<DoubleAnimation Storyboard.TargetName=""ThumbHost"" Storyboard.TargetProperty=""Opacity"" To=""1"" Duration=""0:0:0.14""/>
                <DoubleAnimation Storyboard.TargetName=""ThumbScale"" Storyboard.TargetProperty=""ScaleX"" To=""1.12"" Duration=""0:0:0.15""><DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction></DoubleAnimation>
                <DoubleAnimation Storyboard.TargetName=""ThumbScale"" Storyboard.TargetProperty=""ScaleY"" To=""1.12"" Duration=""0:0:0.15""><DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction></DoubleAnimation>"
            : @"<DoubleAnimation Storyboard.TargetName=""ThumbScale"" Storyboard.TargetProperty=""ScaleX"" To=""1.18"" Duration=""0:0:0.15""><DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction></DoubleAnimation>
                <DoubleAnimation Storyboard.TargetName=""ThumbScale"" Storyboard.TargetProperty=""ScaleY"" To=""1.18"" Duration=""0:0:0.15""><DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction></DoubleAnimation>";

        string exitThumbAnims = hideThumbUntilHover
            ? @"<DoubleAnimation Storyboard.TargetName=""ThumbHost"" Storyboard.TargetProperty=""Opacity"" To=""0"" Duration=""0:0:0.20""/>
                <DoubleAnimation Storyboard.TargetName=""ThumbScale"" Storyboard.TargetProperty=""ScaleX"" To=""0.85"" Duration=""0:0:0.18""/>
                <DoubleAnimation Storyboard.TargetName=""ThumbScale"" Storyboard.TargetProperty=""ScaleY"" To=""0.85"" Duration=""0:0:0.18""/>"
            : @"<DoubleAnimation Storyboard.TargetName=""ThumbScale"" Storyboard.TargetProperty=""ScaleX"" To=""1.0"" Duration=""0:0:0.18""><DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction></DoubleAnimation>
                <DoubleAnimation Storyboard.TargetName=""ThumbScale"" Storyboard.TargetProperty=""ScaleY"" To=""1.0"" Duration=""0:0:0.18""><DoubleAnimation.EasingFunction><CubicEase EasingMode=""EaseOut""/></DoubleAnimation.EasingFunction></DoubleAnimation>";

        string xaml = $@"
<ControlTemplate xmlns=""http://schemas.microsoft.com/winfx/2006/xaml/presentation""
                 xmlns:x=""http://schemas.microsoft.com/winfx/2006/xaml""
                 TargetType=""Slider"">
    <Grid x:Name=""SliderRoot"" Background=""Transparent"" VerticalAlignment=""Center"" MinHeight=""{minH}"">
        <Border Height=""{th}"" CornerRadius=""{tr}"" Background=""#28FFFFFF"" VerticalAlignment=""Center""/>
        <Track x:Name=""PART_Track"">
            <Track.DecreaseRepeatButton>
                <RepeatButton Command=""Slider.DecreaseLarge"" Focusable=""False"">
                    <RepeatButton.Template>
                        <ControlTemplate TargetType=""RepeatButton"">
                            <Grid Background=""Transparent"" Height=""{minH}"">
                                <Border Height=""{th}"" CornerRadius=""{tr}""
                                        Background=""{{DynamicResource Overlay.Accent.Glow}}""
                                        VerticalAlignment=""Center""/>
                            </Grid>
                        </ControlTemplate>
                    </RepeatButton.Template>
                </RepeatButton>
            </Track.DecreaseRepeatButton>
            <Track.IncreaseRepeatButton>
                <RepeatButton Command=""Slider.IncreaseLarge"" Focusable=""False"">
                    <RepeatButton.Template>
                        <ControlTemplate TargetType=""RepeatButton"">
                            <Border Height=""{minH}"" Background=""Transparent""/>
                        </ControlTemplate>
                    </RepeatButton.Template>
                </RepeatButton>
            </Track.IncreaseRepeatButton>
            <Track.Thumb>
                <Thumb Width=""{ts}"" Height=""{ts}"">
                    <Thumb.Template>
                        <ControlTemplate TargetType=""Thumb"">
                            <Grid x:Name=""ThumbHost"" Opacity=""{initialThumbOpacity}"" RenderTransformOrigin=""0.5,0.5"">
                                <Grid.RenderTransform>
                                    <ScaleTransform x:Name=""ThumbScale"" ScaleX=""1"" ScaleY=""1""/>
                                </Grid.RenderTransform>
                                <Ellipse Fill=""{{DynamicResource Overlay.Accent.Glow}}""
                                         Stroke=""{{DynamicResource Overlay.Surface.Base}}""
                                         StrokeThickness=""1.5""/>
                            </Grid>
                        </ControlTemplate>
                    </Thumb.Template>
                </Thumb>
            </Track.Thumb>
        </Track>
    </Grid>
    <ControlTemplate.Triggers>
        <Trigger Property=""IsMouseOver"" Value=""True"">
            <Trigger.EnterActions>
                <BeginStoryboard><Storyboard>{hoverThumbAnims}</Storyboard></BeginStoryboard>
            </Trigger.EnterActions>
            <Trigger.ExitActions>
                <BeginStoryboard><Storyboard>{exitThumbAnims}</Storyboard></BeginStoryboard>
            </Trigger.ExitActions>
        </Trigger>
    </ControlTemplate.Triggers>
</ControlTemplate>";

        return (ControlTemplate)XamlReader.Parse(xaml);
    }

    /// <summary>
    /// Precision click-and-drag media slider with direct mouse capture, smooth hover thumb
    /// reveal/scale animations, and full DynamicResource live theme reactivity.
    /// </summary>
    public sealed class SmoothSlider : Canvas
    {
        private readonly Border _trackBg;
        private readonly Border _trackFill;
        private readonly Grid _thumbHost;
        private readonly ScaleTransform _thumbScale;
        private readonly double _trackHeight;
        private readonly double _thumbSize;
        private readonly bool _hideThumbUntilHover;

        private double _minimum;
        private double _maximum = 100;
        private double _value;

        public bool IsDragging { get; private set; }

        public event Action? DragStarted;
        public event Action<double>? UserValueChanged;
        public event Action<double>? DragCompleted;

        public double Minimum
        {
            get => _minimum;
            set { _minimum = value; UpdateVisuals(); }
        }

        public double Maximum
        {
            get => _maximum;
            set { _maximum = Math.Max(_minimum, value); _value = Clamp(_value); UpdateVisuals(); }
        }

        public double Value
        {
            get => _value;
            set
            {
                double clamped = Clamp(value);
                if (Math.Abs(_value - clamped) < 0.0001) return;
                _value = clamped;
                UpdateVisuals();
            }
        }

        public SmoothSlider(
            double trackHeight = 4,
            double thumbSize = 12,
            bool hideThumbUntilHover = false)
        {
            _trackHeight = trackHeight;
            _thumbSize = thumbSize;
            _hideThumbUntilHover = hideThumbUntilHover;

            Height = Math.Max(thumbSize + 8, 20);
            Background = Brushes.Transparent;
            Cursor = Cursors.Hand;
            ClipToBounds = false;
            VerticalAlignment = VerticalAlignment.Center;

            _trackBg = new Border
            {
                Height = trackHeight,
                CornerRadius = new CornerRadius(trackHeight / 2.0),
                Background = BrushFromHex("#28FFFFFF"),
                IsHitTestVisible = false
            };

            _trackFill = new Border
            {
                Height = trackHeight,
                CornerRadius = new CornerRadius(trackHeight / 2.0),
                IsHitTestVisible = false
            };
            _trackFill.SetResourceReference(Border.BackgroundProperty, "Overlay.Accent.Glow");

            _thumbScale = new ScaleTransform(1.0, 1.0);
            var dot = new Ellipse
            {
                Width = thumbSize,
                Height = thumbSize,
                StrokeThickness = 1.5,
                IsHitTestVisible = false
            };
            dot.SetResourceReference(Shape.FillProperty, "Overlay.Accent.Glow");
            dot.SetResourceReference(Shape.StrokeProperty, "Overlay.Surface.Base");

            _thumbHost = new Grid
            {
                Width = thumbSize,
                Height = thumbSize,
                Opacity = hideThumbUntilHover ? 0.0 : 1.0,
                RenderTransformOrigin = new Point(0.5, 0.5),
                RenderTransform = _thumbScale,
                IsHitTestVisible = false
            };
            _thumbHost.Children.Add(dot);

            Children.Add(_trackBg);
            Children.Add(_trackFill);
            Children.Add(_thumbHost);

            SizeChanged += (_, _) => UpdateVisuals();
        }

        protected override void OnMouseEnter(MouseEventArgs e)
        {
            base.OnMouseEnter(e);
            AnimateThumbHover(hovered: true);
        }

        protected override void OnMouseLeave(MouseEventArgs e)
        {
            base.OnMouseLeave(e);
            if (!IsDragging)
                AnimateThumbHover(hovered: false);
        }

        private void AnimateThumbHover(bool hovered)
        {
            double targetScale = hovered ? (_hideThumbUntilHover ? 1.12 : 1.18) : (_hideThumbUntilHover ? 0.85 : 1.0);
            var dur = TimeSpan.FromMilliseconds(hovered ? 140 : 180);
            _thumbScale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(targetScale, dur) { EasingFunction = EaseOutCubic });
            _thumbScale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(targetScale, dur) { EasingFunction = EaseOutCubic });

            if (_hideThumbUntilHover)
            {
                _thumbHost.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(hovered ? 1.0 : 0.0, dur) { EasingFunction = EaseOutCubic });
            }
        }

        protected override void OnMouseLeftButtonDown(MouseButtonEventArgs e)
        {
            base.OnMouseLeftButtonDown(e);
            IsDragging = true;
            CaptureMouse();
            AnimateThumbHover(hovered: true);

            double v = ValueFromX(e.GetPosition(this).X);
            _value = v;
            UpdateVisuals();

            DragStarted?.Invoke();
            UserValueChanged?.Invoke(v);
            e.Handled = true;
        }

        protected override void OnMouseMove(MouseEventArgs e)
        {
            base.OnMouseMove(e);
            if (!IsDragging || !IsMouseCaptured) return;

            double v = ValueFromX(e.GetPosition(this).X);
            if (Math.Abs(v - _value) > 0.0001)
            {
                _value = v;
                UpdateVisuals();
                UserValueChanged?.Invoke(v);
            }
            e.Handled = true;
        }

        protected override void OnMouseLeftButtonUp(MouseButtonEventArgs e)
        {
            base.OnMouseLeftButtonUp(e);
            if (!IsDragging) return;

            double v = ValueFromX(e.GetPosition(this).X);
            _value = v;
            UpdateVisuals();

            IsDragging = false;
            if (IsMouseCaptured) ReleaseMouseCapture();
            if (!IsMouseOver) AnimateThumbHover(hovered: false);

            DragCompleted?.Invoke(v);
            e.Handled = true;
        }

        protected override void OnLostMouseCapture(MouseEventArgs e)
        {
            base.OnLostMouseCapture(e);
            if (!IsDragging) return;

            IsDragging = false;
            if (!IsMouseOver) AnimateThumbHover(hovered: false);
            DragCompleted?.Invoke(_value);
        }

        private double Clamp(double v)
        {
            if (double.IsNaN(v) || double.IsInfinity(v)) return _minimum;
            if (_maximum <= _minimum) return _minimum;
            return Math.Clamp(v, _minimum, _maximum);
        }

        private double ValueFromX(double x)
        {
            double w = ActualWidth;
            if (w <= _thumbSize || _maximum <= _minimum) return _minimum;
            double usable = w - _thumbSize;
            double ratio = Math.Clamp((x - _thumbSize * 0.5) / usable, 0.0, 1.0);
            return _minimum + ratio * (_maximum - _minimum);
        }

        private void UpdateVisuals()
        {
            double w = ActualWidth;
            double h = ActualHeight;
            if (w <= 0 || h <= 0) return;

            double ratio = _maximum > _minimum
                ? Math.Clamp((_value - _minimum) / (_maximum - _minimum), 0.0, 1.0)
                : 0.0;

            double usable = Math.Max(0.0, w - _thumbSize);
            double thumbLeft = ratio * usable;
            double thumbTop = (h - _thumbSize) * 0.5;
            double trackTop = (h - _trackHeight) * 0.5;

            _trackBg.Width = w;
            SetLeft(_trackBg, 0);
            SetTop(_trackBg, trackTop);

            double fillWidth = ratio <= 0.0001 ? 0.0 : Math.Min(w, thumbLeft + _thumbSize * 0.5);
            _trackFill.Width = Math.Max(0.0, fillWidth);
            SetLeft(_trackFill, 0);
            SetTop(_trackFill, trackTop);

            SetLeft(_thumbHost, thumbLeft);
            SetTop(_thumbHost, thumbTop);
        }
    }

    // -------------------------------------------------------------------------
    // PLACEHOLDER TEXTBOX (Clean Inline Inputs with Watermark & Leading Icon)
    // -------------------------------------------------------------------------

    public static (Grid Container, TextBox Input) CreatePlaceholderTextBox(
        string placeholder,
        string? leadingIconPath = null,
        string initialText = "",
        double height = 32,
        bool showClearButton = false,
        Action? onClear = null)
    {
        var host = new Grid { Height = height };

        var box = new TextBox
        {
            Text = initialText,
            FontSize = 12,
            VerticalContentAlignment = VerticalAlignment.Center,
            Padding = new Thickness(
                leadingIconPath != null ? 30 : 10,
                0,
                showClearButton ? 28 : 10,
                0)
        };

        var placeholderTb = new TextBlock
        {
            Text = placeholder,
            FontSize = 12,
            IsHitTestVisible = false,
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(leadingIconPath != null ? 32 : 12, 0, showClearButton ? 28 : 10, 0),
            TextTrimming = TextTrimming.CharacterEllipsis,
            Visibility = string.IsNullOrEmpty(initialText) ? Visibility.Visible : Visibility.Collapsed
        };
        placeholderTb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Muted");
        placeholderTb.SetResourceReference(TextBlock.FontFamilyProperty, "Overlay.Font.UI");

        host.Children.Add(box);
        host.Children.Add(placeholderTb);

        if (leadingIconPath != null)
        {
            var lead = YtIcons.StrokeResource(leadingIconPath, 14, "Overlay.Text.Secondary", 1.85);
            if (lead is FrameworkElement fe)
            {
                fe.HorizontalAlignment = HorizontalAlignment.Left;
                fe.VerticalAlignment = VerticalAlignment.Center;
                fe.Margin = new Thickness(10, 0, 0, 0);
            }
            host.Children.Add(lead);
        }

        Button? clearBtn = null;
        if (showClearButton)
        {
            clearBtn = MakeGhostIconButton(
                YtIcons.Stroke(YtIcons.Close, 12, 2.0),
                22,
                "Очистить",
                () =>
                {
                    box.Text = string.Empty;
                    box.Focus();
                    onClear?.Invoke();
                },
                cornerRadius: 6);
            clearBtn.HorizontalAlignment = HorizontalAlignment.Right;
            clearBtn.VerticalAlignment = VerticalAlignment.Center;
            clearBtn.Margin = new Thickness(0, 0, 5, 0);
            clearBtn.Visibility = string.IsNullOrEmpty(initialText) ? Visibility.Collapsed : Visibility.Visible;
            host.Children.Add(clearBtn);
        }

        box.TextChanged += (_, _) =>
        {
            bool empty = string.IsNullOrEmpty(box.Text);
            placeholderTb.Visibility = empty ? Visibility.Visible : Visibility.Collapsed;
            if (clearBtn != null)
                clearBtn.Visibility = empty ? Visibility.Collapsed : Visibility.Visible;
        };

        return (host, box);
    }

    // -------------------------------------------------------------------------
    // COVER ART CONTAINER (Rounded, Clipped, Theme-Native Placeholder)
    // -------------------------------------------------------------------------

    public static (Border Container, Image ImageControl, UIElement PlaceholderGlyph) CreateCoverBox(
        double width,
        double height,
        double cornerRadius,
        BitmapImage? initialArt,
        bool withShadow = true)
    {
        var grid = new Grid();

        var placeholder = YtIcons.StrokeResource(
            YtIcons.MusicNote,
            Math.Clamp(width * 0.42, 14, 34),
            "Overlay.Text.Muted",
            1.7);
        if (placeholder is FrameworkElement phFe)
            phFe.Visibility = initialArt == null ? Visibility.Visible : Visibility.Collapsed;

        var img = new Image
        {
            Source = initialArt,
            Stretch = Stretch.UniformToFill,
            Visibility = initialArt != null ? Visibility.Visible : Visibility.Collapsed
        };
        RenderOptions.SetBitmapScalingMode(img, BitmapScalingMode.HighQuality);

        grid.Children.Add(placeholder);
        grid.Children.Add(img);

        var innerClip = new Border
        {
            CornerRadius = new CornerRadius(cornerRadius),
            ClipToBounds = true,
            Child = grid
        };
        innerClip.SizeChanged += (_, _) =>
        {
            if (innerClip.ActualWidth > 0 && innerClip.ActualHeight > 0)
            {
                innerClip.Clip = new RectangleGeometry(
                    new Rect(0, 0, innerClip.ActualWidth, innerClip.ActualHeight),
                    cornerRadius,
                    cornerRadius);
            }
        };

        var container = new Border
        {
            Width = width,
            Height = height,
            CornerRadius = new CornerRadius(cornerRadius),
            BorderThickness = new Thickness(1),
            Child = innerClip
        };
        container.SetResourceReference(Border.BackgroundProperty, "Overlay.Control.Idle");
        container.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");

        if (withShadow)
        {
            container.Effect = new DropShadowEffect
            {
                Color = Colors.Black,
                BlurRadius = 14,
                ShadowDepth = 3,
                Opacity = 0.38
            };
        }

        return (container, img, placeholder);
    }

    // -------------------------------------------------------------------------
    // SMOOTH INTERPOLATED AUDIO EQUALIZER (Fluid 30fps Lerp, Zero Jitter)
    // -------------------------------------------------------------------------

    public sealed class EqualizerControl : StackPanel
    {
        private readonly List<Border> _bars = new();
        private readonly double[] _current;
        private readonly double[] _target;
        private readonly double _maxHeight;
        private readonly DispatcherTimer _timer;
        private readonly Random _rng = new();
        private int _tickCount;
        private bool _isPlaying;

        public EqualizerControl(
            int barCount,
            double barWidth,
            double maxHeight,
            string brushResourceKey = "Overlay.Accent.Glow",
            double spacing = 2.5)
        {
            _maxHeight = maxHeight;
            _current = new double[barCount];
            _target = new double[barCount];

            Orientation = Orientation.Horizontal;
            VerticalAlignment = VerticalAlignment.Bottom;
            Height = maxHeight;
            IsHitTestVisible = false;

            double resting = Math.Max(2.5, maxHeight * 0.22);
            for (int i = 0; i < barCount; i++)
            {
                _current[i] = resting;
                _target[i] = resting;

                var bar = new Border
                {
                    Width = barWidth,
                    Height = resting,
                    CornerRadius = new CornerRadius(barWidth / 2.0),
                    VerticalAlignment = VerticalAlignment.Bottom,
                    Margin = new Thickness(i == 0 ? 0 : spacing, 0, 0, 0)
                };
                bar.SetResourceReference(Border.BackgroundProperty, brushResourceKey);
                _bars.Add(bar);
                Children.Add(bar);
            }

            _timer = new DispatcherTimer(DispatcherPriority.Render) { Interval = TimeSpan.FromMilliseconds(33) };
            _timer.Tick += OnTick;

            Unloaded += (_, _) => _timer.Stop();
        }

        public void SetPlaying(bool playing)
        {
            _isPlaying = playing;
            if (playing)
            {
                // Immediate organic waveform silhouette on frame 1 (avoid looking like three flat dots)
                double[] initialProfile = [0.48, 0.88, 0.62, 0.78, 0.42];
                for (int i = 0; i < _bars.Count; i++)
                {
                    double h = Math.Max(3.0, _maxHeight * initialProfile[i % initialProfile.Length]);
                    _current[i] = h;
                    _target[i] = h;
                    _bars[i].Height = h;
                }
                if (!_timer.IsEnabled) _timer.Start();
            }
            else
            {
                double resting = Math.Max(2.5, _maxHeight * 0.22);
                for (int i = 0; i < _bars.Count; i++)
                    _target[i] = resting;
                if (!_timer.IsEnabled) _timer.Start();
            }
        }

        private void OnTick(object? sender, EventArgs e)
        {
            _tickCount++;
            if (_isPlaying && _tickCount % 5 == 0)
            {
                for (int i = 0; i < _bars.Count; i++)
                {
                    double phaseBias = i == _bars.Count / 2 ? 0.14 : 0.0;
                    double factor = Math.Clamp(0.24 + phaseBias + _rng.NextDouble() * 0.72, 0.2, 1.0);
                    _target[i] = Math.Max(2.5, _maxHeight * factor);
                }
            }

            bool settled = true;
            for (int i = 0; i < _bars.Count; i++)
            {
                double delta = _target[i] - _current[i];
                if (Math.Abs(delta) > 0.25)
                {
                    _current[i] += delta * 0.24;
                    _bars[i].Height = _current[i];
                    settled = false;
                }
                else
                {
                    _current[i] = _target[i];
                    _bars[i].Height = _current[i];
                }
            }

            if (!_isPlaying && settled)
                _timer.Stop();
        }
    }

    // -------------------------------------------------------------------------
    // HOVER-ANIMATED LIST ROW CONTAINER
    // -------------------------------------------------------------------------

    /// <summary>
    /// Creates a crisp rounded interactive row with smooth 150ms hover overlay and active left accent pill,
    /// matching Spotify / Linear / GridOverlay ListBoxItem design standards.
    /// </summary>
    public static Border CreateInteractiveRow(UIElement content, bool isActive, Action<MouseButtonEventArgs> onClick, double cornerRadius = 10)
    {
        var grid = new Grid();

        var hoverBg = new Border
        {
            CornerRadius = new CornerRadius(cornerRadius),
            Opacity = 0,
            IsHitTestVisible = false
        };
        hoverBg.SetResourceReference(Border.BackgroundProperty, isActive ? "Overlay.Control.Hover" : "Overlay.Control.Idle");

        grid.Children.Add(hoverBg);

        if (isActive)
        {
            var activeBar = new Border
            {
                Width = 3,
                Height = 18,
                CornerRadius = new CornerRadius(1.5),
                HorizontalAlignment = HorizontalAlignment.Left,
                VerticalAlignment = VerticalAlignment.Center,
                Margin = new Thickness(3, 0, 0, 0),
                IsHitTestVisible = false
            };
            activeBar.SetResourceReference(Border.BackgroundProperty, "Overlay.Accent.Glow");
            grid.Children.Add(activeBar);
        }

        grid.Children.Add(content);

        var row = new Border
        {
            CornerRadius = new CornerRadius(cornerRadius),
            BorderThickness = new Thickness(1),
            Margin = new Thickness(0, 0, 0, 3),
            Cursor = Cursors.Hand,
            Child = grid
        };

        if (isActive)
        {
            row.SetResourceReference(Border.BackgroundProperty, "Overlay.Control.Idle");
            row.SetResourceReference(Border.BorderBrushProperty, "Overlay.Border.Subtle");
        }
        else
        {
            row.Background = Brushes.Transparent;
            row.BorderBrush = Brushes.Transparent;
        }

        row.MouseEnter += (_, _) =>
        {
            hoverBg.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(140)) { EasingFunction = EaseOutCubic });
        };
        row.MouseLeave += (_, _) =>
        {
            hoverBg.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(0.0, TimeSpan.FromMilliseconds(190)) { EasingFunction = EaseOutCubic });
        };
        row.MouseLeftButtonUp += (_, e) => onClick(e);

        return row;
    }
}
