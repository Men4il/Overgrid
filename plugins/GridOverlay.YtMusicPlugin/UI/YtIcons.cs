using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Media;
using System.Windows.Shapes;

namespace GridOverlay.YtMusicPlugin.UI;

/// <summary>
/// Crisp 24x24 Lucide/SF-style vector iconography matching GridOverlay's uniform stroke system
/// (StrokeThickness 1.85, round caps/joins, bound automatically to host Foreground).
/// </summary>
internal static class YtIcons
{
    // Filled primary transport glyphs (standard media player focal point)
    public const string PlayFilled = "M 7,4.8 C 7,4.1 7.75,3.7 8.35,4.05 L 19.6,11.25 C 20.15,11.6 20.15,12.4 19.6,12.75 L 8.35,19.95 C 7.75,20.3 7,19.9 7,19.2 Z";
    public const string PauseFilled = "M 6.5,5 A 1.5,1.5 0 0 1 8,3.5 H 9.5 A 1.5,1.5 0 0 1 11,5 V 19 A 1.5,1.5 0 0 1 9.5,20.5 H 8 A 1.5,1.5 0 0 1 6.5,19 Z M 13,5 A 1.5,1.5 0 0 1 14.5,3.5 H 16 A 1.5,1.5 0 0 1 17.5,5 V 19 A 1.5,1.5 0 0 1 16,20.5 H 14.5 A 1.5,1.5 0 0 1 13,19 Z";

    // Uniform 24x24 stroke icons (matching GridOverlay Themes/DarkPurpleTheme.xaml)
    public const string Prev = "M 6,5.5 V 18.5 M 18.5,6 L 10,12 L 18.5,18 Z";
    public const string Next = "M 18,5.5 V 18.5 M 5.5,6 L 14,12 L 5.5,18 Z";

    public const string Shuffle = "M 16,3 H 21 V 8 M 4,20 L 21,3 M 21,16 V 21 H 16 M 15,15 L 21,21 M 4,4 L 9,9";
    public const string Repeat = "M 17,2 L 21,6 L 17,10 M 3,11 V 9 A 4,4 0 0 1 7,5 H 21 M 7,22 L 3,18 L 7,14 M 21,13 V 15 A 4,4 0 0 1 17,19 H 3";
    public const string RepeatOne = "M 17,2 L 21,6 L 17,10 M 3,11 V 9 A 4,4 0 0 1 7,5 H 21 M 7,22 L 3,18 L 7,14 M 21,13 V 15 A 4,4 0 0 1 17,19 H 3 M 11,10 H 12.2 V 14.5";

    public const string ThumbUp = "M 7,10 V 21 M 15,5.88 L 14,10 H 19.83 A 2,2 0 0 1 21.75,12.56 L 19.42,19.56 A 2,2 0 0 1 17.5,21 H 4 A 1,1 0 0 1 3,20 V 11 A 1,1 0 0 1 4,10 H 6.76 A 2,2 0 0 0 8.55,8.89 L 11.4,3.2 A 1.8,1.8 0 0 1 14.7,4.2 Z";
    public const string ThumbDown = "M 17,14 V 3 M 9,18.12 L 10,14 H 4.17 A 2,2 0 0 1 2.25,11.44 L 4.58,4.44 A 2,2 0 0 1 6.5,3 H 20 A 1,1 0 0 1 21,4 V 13 A 1,1 0 0 1 20,14 H 17.24 A 2,2 0 0 0 15.45,15.11 L 12.6,20.8 A 1.8,1.8 0 0 1 9.3,19.8 Z";

    public const string VolumeHigh = "M 4.5,9.5 H 8 L 12.5,5.5 V 18.5 L 8,14.5 H 4.5 Z M 16,8.5 A 5,5 0 0 1 16,15.5 M 18.5,6 A 8.5,8.5 0 0 1 18.5,18";
    public const string VolumeLow = "M 4.5,9.5 H 8 L 12.5,5.5 V 18.5 L 8,14.5 H 4.5 Z M 16,9 A 4.5,4.5 0 0 1 16,15";
    public const string VolumeMute = "M 4.5,9.5 H 8 L 12.5,5.5 V 18.5 L 8,14.5 H 4.5 Z M 16,9.5 L 20.5,14.5 M 20.5,9.5 L 16,14.5";

    public const string MusicNote = "M 9,18 A 2.5,2.5 0 1 0 9,13 A 2.5,2.5 0 1 0 9,18 M 18,16 A 2.5,2.5 0 1 0 18,11 A 2.5,2.5 0 1 0 18,16 M 11.5,15.5 V 6 L 20.5,4.5 V 13.5";
    public const string Library = "M 4,6 H 16 M 4,11 H 13 M 4,16 H 10 M 16,18 A 2,2 0 1 0 16,14 A 2,2 0 1 0 16,18 M 18,16 V 9 L 21.5,8";
    public const string Queue = "M 4,6 H 20 M 4,12 H 15 M 4,18 H 12 M 17,15 L 21,17.5 L 17,20 Z";
    public const string Search = "M 11,4 A 7,7 0 1 0 11,18 A 7,7 0 1 0 11,4 M 20,20 L 16.2,16.2";

    public const string Plus = "M 12,5 V 19 M 5,12 H 19";
    public const string Close = "M 6,6 L 18,18 M 18,6 L 6,18";
    public const string Refresh = "M 19.5,10.5 A 7.5,7.5 0 1 0 17.8,16.8 M 19.5,5.5 V 10.5 H 14.5";
    public const string ExternalLink = "M 14,5 H 19 V 10 M 19,5 L 10.5,13.5 M 16,13.5 V 18 A 1.5,1.5 0 0 1 14.5,19.5 H 6 A 1.5,1.5 0 0 1 4.5,18 V 9.5 A 1.5,1.5 0 0 1 6,8 H 10.5";
    public const string Trash = "M 4.5,7 H 19.5 M 9.5,4.5 H 14.5 M 7,7 L 8,19.5 A 1.5,1.5 0 0 0 9.5,21 H 14.5 A 1.5,1.5 0 0 0 16,19.5 L 17,7 M 10.2,11 V 16.5 M 13.8,11 V 16.5";
    public const string User = "M 12,5 A 3.5,3.5 0 1 0 12,12 A 3.5,3.5 0 1 0 12,5 M 5,20 C 5,16.5 8,14.5 12,14.5 C 16,14.5 19,16.5 19,20";

    public const string ChevronUp = "M 6,15 L 12,9 L 18,15";
    public const string ChevronDown = "M 6,9 L 12,15 L 18,9";
    public const string ArrowLeft = "M 15,6 L 9,12 L 15,18";

    public const string Globe = "M 12,3.5 A 8.5,8.5 0 1 0 12,20.5 A 8.5,8.5 0 1 0 12,3.5 M 3.5,12 H 20.5 M 12,3.5 C 14.6,6 16,8.8 16,12 C 16,15.2 14.6,18 12,20.5 C 9.4,18 8,15.2 8,12 C 8,8.8 9.4,6 12,3.5 Z";
    public const string Plugins = "M 12,3 L 19.5,7.2 V 16.8 L 12,21 L 4.5,16.8 V 7.2 Z M 4.5,7.2 L 12,11.5 L 19.5,7.2 M 12,11.5 V 21";
    public const string Folder = "M 3.5,7 A 1.5,1.5 0 0 1 5,5.5 H 9.5 L 11.5,8 H 19 A 1.5,1.5 0 0 1 20.5,9.5 V 17.5 A 1.5,1.5 0 0 1 19,19 H 5 A 1.5,1.5 0 0 1 3.5,17.5 Z";
    public const string Sliders = "M 4,7 H 10 M 14,7 H 20 M 10,7 A 2,2 0 1 0 14,7 A 2,2 0 1 0 10,7 M 4,17 H 14 M 18,17 H 20 M 14,17 A 2,2 0 1 0 18,17 A 2,2 0 1 0 14,17";
    public const string Home = "M 4,11 L 12,4 L 20,11 V 19.5 A 1,1 0 0 1 19,20.5 H 14.5 V 14.5 H 9.5 V 20.5 H 5 A 1,1 0 0 1 4,19.5 Z";

    public const string LayoutStandard = "M 5,4 H 19 A 1.5,1.5 0 0 1 20.5,5.5 V 18.5 A 1.5,1.5 0 0 1 19,20 H 5 A 1.5,1.5 0 0 1 3.5,18.5 V 5.5 A 1.5,1.5 0 0 1 5,4 Z M 3.5,12 H 20.5";
    public const string LayoutCompact = "M 4.5,8 H 19.5 A 1.5,1.5 0 0 1 21,9.5 V 14.5 A 1.5,1.5 0 0 1 19.5,16 H 4.5 A 1.5,1.5 0 0 1 3,14.5 V 9.5 A 1.5,1.5 0 0 1 4.5,8 Z M 8,12 H 16";
    public const string LayoutStudio = "M 5,4 H 19 A 1.5,1.5 0 0 1 20.5,5.5 V 18.5 A 1.5,1.5 0 0 1 19,20 H 5 A 1.5,1.5 0 0 1 3.5,18.5 V 5.5 A 1.5,1.5 0 0 1 5,4 Z M 11,4 V 20";

    // Semantic playlist icons (replacing raw emojis)
    public const string Heart = "M 12,20.2 C 12,20.2 4,15 4,9.3 A 4.3,4.3 0 0 1 12,6.9 A 4.3,4.3 0 0 1 20,9.3 C 20,15 12,20.2 12,20.2 Z";
    public const string Flame = "M 12,3 C 14.5,6.2 18,8.5 18,13.2 A 6,6 0 1 1 6,13.2 C 6,10.8 7.2,8.8 8.7,7.4 C 8.7,9.5 9.8,10.6 10.6,10.6 C 10.2,8.2 10.8,5.2 12,3 Z";
    public const string Headphones = "M 4,14 V 12 A 8,8 0 0 1 20,12 V 14 M 4,14 A 2,2 0 0 1 6,12 H 7 A 1.5,1.5 0 0 1 8.5,13.5 V 18 A 1.5,1.5 0 0 1 7,19.5 H 6 A 2,2 0 0 1 4,17.5 Z M 20,14 A 2,2 0 0 0 18,12 H 17 A 1.5,1.5 0 0 0 15.5,13.5 V 18 A 1.5,1.5 0 0 0 17,19.5 H 18 A 2,2 0 0 0 20,17.5 Z";
    public const string Spark = "M 13,3 L 5,13.5 H 12 L 11,21 L 19,10.5 H 12 Z";
    public const string Star = "M 12,3.5 L 14.7,9 L 20.8,9.9 L 16.4,14.1 L 17.4,20.2 L 12,17.3 L 6.6,20.2 L 7.6,14.1 L 3.2,9.9 L 9.3,9 Z";
    public const string Disc = "M 12,3.5 A 8.5,8.5 0 1 0 12,20.5 A 8.5,8.5 0 1 0 12,3.5 M 12,9.5 A 2.5,2.5 0 1 0 12,14.5 A 2.5,2.5 0 1 0 12,9.5";

    private static readonly Dictionary<string, Geometry> Cache = new(StringComparer.Ordinal);

    private static Geometry GetGeometry(string pathData)
    {
        if (!Cache.TryGetValue(pathData, out var geo))
        {
            geo = Geometry.Parse(pathData);
            if (geo.CanFreeze) geo.Freeze();
            Cache[pathData] = geo;
        }
        return geo;
    }

    /// <summary>
    /// Creates a crisp 24x24 vector stroke icon that automatically binds to its ancestor ContentControl's Foreground.
    /// </summary>
    public static UIElement Stroke(string pathData, double size = 16, double strokeThickness = 1.85, Brush? explicitBrush = null)
    {
        var path = new Path
        {
            Data = GetGeometry(pathData),
            StrokeThickness = strokeThickness,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round
        };

        if (explicitBrush != null)
        {
            path.Stroke = explicitBrush;
        }
        else
        {
            path.SetBinding(Shape.StrokeProperty, new Binding("Foreground")
            {
                RelativeSource = new RelativeSource(RelativeSourceMode.FindAncestor, typeof(ContentControl), 1)
            });
        }

        return WrapInCanvas(path, size);
    }

    /// <summary>
    /// Creates a crisp 24x24 vector stroke icon bound to a DynamicResource foreground token.
    /// </summary>
    public static UIElement StrokeResource(string pathData, double size, string foregroundResourceKey, double strokeThickness = 1.85)
    {
        var path = new Path
        {
            Data = GetGeometry(pathData),
            StrokeThickness = strokeThickness,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round
        };
        path.SetResourceReference(Shape.StrokeProperty, foregroundResourceKey);
        return WrapInCanvas(path, size);
    }

    /// <summary>
    /// Creates a crisp 24x24 filled vector glyph bound to ancestor ContentControl's Foreground (or explicit Brush).
    /// </summary>
    public static UIElement Filled(string pathData, double size = 16, Brush? explicitBrush = null)
    {
        var path = new Path
        {
            Data = GetGeometry(pathData)
        };

        if (explicitBrush != null)
        {
            path.Fill = explicitBrush;
        }
        else
        {
            path.SetBinding(Shape.FillProperty, new Binding("Foreground")
            {
                RelativeSource = new RelativeSource(RelativeSourceMode.FindAncestor, typeof(ContentControl), 1)
            });
        }

        return WrapInCanvas(path, size);
    }

    /// <summary>
    /// Creates a crisp 24x24 filled vector glyph bound to a DynamicResource foreground token.
    /// </summary>
    public static UIElement FilledResource(string pathData, double size, string foregroundResourceKey)
    {
        var path = new Path
        {
            Data = GetGeometry(pathData)
        };
        path.SetResourceReference(Shape.FillProperty, foregroundResourceKey);
        return WrapInCanvas(path, size);
    }

    /// <summary>
    /// Maps a playlist semantic icon key (or legacy emoji badge from old settings) to a crisp vector icon path.
    /// </summary>
    public static string ResolvePlaylistIconPath(string? badge, bool isCustom)
    {
        if (string.IsNullOrWhiteSpace(badge))
            return isCustom ? Star : Library;

        return badge.Trim().ToLowerInvariant() switch
        {
            "liked" or "heart" or "❤️" or "❤" => Heart,
            "hits" or "flame" or "🔥" => Flame,
            "focus" or "headphones" or "🎧" => Headphones,
            "synth" or "spark" or "⚡" => Spark,
            "custom" or "star" or "⭐" => Star,
            "disc" or "album" or "💿" => Disc,
            _ => isCustom ? Star : Library
        };
    }

    private static Viewbox WrapInCanvas(Path path, double size) => new()
    {
        Width = size,
        Height = size,
        Stretch = Stretch.Uniform,
        HorizontalAlignment = HorizontalAlignment.Center,
        VerticalAlignment = VerticalAlignment.Center,
        IsHitTestVisible = false,
        Child = new Canvas
        {
            Width = 24,
            Height = 24,
            Children = { path }
        }
    };
}
