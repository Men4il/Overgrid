using System.Windows;
using System.Windows.Controls;
using System.Windows.Media;
using System.Windows.Media.Animation;

namespace GridOverlay.Services;

/// <summary>
/// Centralized motion system with smooth deceleration curves (Quintic/Quartic/Cubic)
/// so every transition across windows, drawers, buttons, toasts, and overlays feels
/// cohesive, fluid, and free of abrupt jumps.
/// </summary>
public static class UiMotion
{
    public static readonly IEasingFunction EaseOutSmooth = CreateFrozenEase(new QuinticEase { EasingMode = EasingMode.EaseOut });
    public static readonly IEasingFunction EaseOutQuart = CreateFrozenEase(new QuarticEase { EasingMode = EasingMode.EaseOut });
    public static readonly IEasingFunction EaseOutCubic = CreateFrozenEase(new CubicEase { EasingMode = EasingMode.EaseOut });
    public static readonly IEasingFunction EaseInOutSmooth = CreateFrozenEase(new QuarticEase { EasingMode = EasingMode.EaseInOut });
    public static readonly IEasingFunction EaseInGentle = CreateFrozenEase(new CubicEase { EasingMode = EasingMode.EaseIn });

    private static IEasingFunction CreateFrozenEase(EasingFunctionBase ease)
    {
        if (ease.CanFreeze) ease.Freeze();
        return ease;
    }

    public static void AnimateOpacity(
        UIElement element,
        double toOpacity,
        int durationMs = 200,
        IEasingFunction? easing = null,
        Action? onCompleted = null)
    {
        var anim = new DoubleAnimation
        {
            To = toOpacity,
            Duration = TimeSpan.FromMilliseconds(durationMs),
            EasingFunction = easing ?? EaseOutCubic
        };
        if (onCompleted != null)
            anim.Completed += (_, _) => onCompleted();
        element.BeginAnimation(UIElement.OpacityProperty, anim);
    }

    public static void AnimateDialogEntrance(FrameworkElement rootSurface)
    {
        var scale = new ScaleTransform(0.955, 0.955);
        var translate = new TranslateTransform(0, 10);
        var group = new TransformGroup();
        group.Children.Add(scale);
        group.Children.Add(translate);

        rootSurface.RenderTransformOrigin = new System.Windows.Point(0.5, 0.5);
        rootSurface.RenderTransform = group;
        rootSurface.Opacity = 0;

        var dur = TimeSpan.FromMilliseconds(260);
        rootSurface.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(220)) { EasingFunction = EaseOutQuart });
        scale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(0.955, 1.0, dur) { EasingFunction = EaseOutSmooth });
        scale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(0.955, 1.0, dur) { EasingFunction = EaseOutSmooth });
        translate.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(10, 0, dur) { EasingFunction = EaseOutSmooth });
    }

    public static void AnimateSectionReveal(FrameworkElement section, double fromX = 0, double fromY = 8)
    {
        if (section.RenderTransform is not TranslateTransform tt)
        {
            tt = new TranslateTransform();
            section.RenderTransform = tt;
        }

        section.BeginAnimation(UIElement.OpacityProperty, new DoubleAnimation(0, 1, TimeSpan.FromMilliseconds(220)) { EasingFunction = EaseOutQuart });
        if (Math.Abs(fromX) > 0.01)
            tt.BeginAnimation(TranslateTransform.XProperty, new DoubleAnimation(fromX, 0, TimeSpan.FromMilliseconds(250)) { EasingFunction = EaseOutSmooth });
        else
            tt.BeginAnimation(TranslateTransform.XProperty, null);

        if (Math.Abs(fromY) > 0.01)
            tt.BeginAnimation(TranslateTransform.YProperty, new DoubleAnimation(fromY, 0, TimeSpan.FromMilliseconds(250)) { EasingFunction = EaseOutSmooth });
        else
            tt.BeginAnimation(TranslateTransform.YProperty, null);
    }
}
