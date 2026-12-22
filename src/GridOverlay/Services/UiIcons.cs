using System.Windows;
using System.Windows.Controls;
using System.Windows.Data;
using System.Windows.Media;
using System.Windows.Shapes;

namespace GridOverlay.Services;

/// <summary>
/// Creates crisp, uniform-stroke 24x24 vector icons bound automatically to their host
/// control's Foreground so all buttons share consistent geometry and adapt live to themes.
/// </summary>
public static class UiIcons
{
    public static UIElement Create(string resourceKey, double size = 18, double strokeThickness = 1.85)
    {
        return new Viewbox
        {
            Width = size,
            Height = size,
            Stretch = Stretch.Uniform,
            HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Child = new Canvas
            {
                Width = 24,
                Height = 24,
                Children = { CreateCanvasPath(resourceKey, strokeThickness) }
            }
        };
    }

    public static UIElement CreateForElement(string resourceKey, double size = 16, string foregroundResourceKey = "Overlay.Text.Primary", double strokeThickness = 1.85)
    {
        var p = new Path
        {
            StrokeThickness = strokeThickness,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round
        };
        p.SetResourceReference(Path.DataProperty, resourceKey);
        p.SetResourceReference(Shape.StrokeProperty, foregroundResourceKey);

        return new Viewbox
        {
            Width = size,
            Height = size,
            Stretch = Stretch.Uniform,
            HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center,
            Child = new Canvas
            {
                Width = 24,
                Height = 24,
                Children = { p }
            }
        };
    }

    private static Path CreateCanvasPath(string resourceKey, double strokeThickness)
    {
        var p = new Path
        {
            StrokeThickness = strokeThickness,
            StrokeStartLineCap = PenLineCap.Round,
            StrokeEndLineCap = PenLineCap.Round,
            StrokeLineJoin = PenLineJoin.Round
        };
        p.SetResourceReference(Path.DataProperty, resourceKey);
        p.SetBinding(Shape.StrokeProperty, new System.Windows.Data.Binding("Foreground")
        {
            RelativeSource = new RelativeSource(RelativeSourceMode.FindAncestor, typeof(ContentControl), 1)
        });
        return p;
    }
}
