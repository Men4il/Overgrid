using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using GridOverlay.Native;
using GridOverlay.Services;

namespace GridOverlay.Windows;

[Flags]
public enum TileResizeEdges
{
    None = 0,
    Left = 1,
    Right = 2,
    Top = 4,
    Bottom = 8
}

/// <summary>
/// Full-perimeter transparent TopMost overlay sitting cleanly around a docked Windows app:
/// - All 4 edges &amp; 4 corners: hover any edge/corner of the cell to resize smoothly ABOVE the docked app's DWM frame.
/// - Top-right corner: semi-transparent ⚙ (bubble settings) and ✕ (close) click buttons (no dragging by header/pill).
/// - Entire interior is null-background click-through so tabs, videos, scrollbars, and content underneath stay 100% interactive.
/// - Moving the cell happens exclusively via Space + Left-Click-Drag anywhere on the cell.
/// </summary>
public sealed class TileFloatingControlsWindow : Window
{
    private const double EdgeThickness = 9;
    private const double CornerSize = 15;

    private readonly Border _pill;
    private readonly Border _dragHighlightBorder;
    private readonly Action<System.Windows.Point> _onGearClick;
    private readonly Action _onCloseClick;
    private readonly Action<TileResizeEdges> _onResizeStart;
    private readonly Action<TileResizeEdges, double, double> _onResizeDeltaScreenPx;
    private readonly Action _onResizeEnd;

    private bool _isResizing;
    private TileResizeEdges _activeResizeEdges;
    private Win32.POINT _resizeStartCursor;
    private IntPtr _hwnd = IntPtr.Zero;

    public IntPtr Hwnd => _hwnd != IntPtr.Zero ? _hwnd : (_hwnd = new WindowInteropHelper(this).Handle);

    public TileFloatingControlsWindow(
        Action<System.Windows.Point> onGearClick,
        Action onCloseClick,
        Action<TileResizeEdges> onResizeStart,
        Action<TileResizeEdges, double, double> onResizeDeltaScreenPx,
        Action onResizeEnd)
    {
        _onGearClick = onGearClick;
        _onCloseClick = onCloseClick;
        _onResizeStart = onResizeStart;
        _onResizeDeltaScreenPx = onResizeDeltaScreenPx;
        _onResizeEnd = onResizeEnd;

        WindowStyle = WindowStyle.None;
        AllowsTransparency = true;
        Background = System.Windows.Media.Brushes.Transparent;
        Topmost = true;
        ShowInTaskbar = false;
        ShowActivated = false;
        ResizeMode = ResizeMode.NoResize;
        Width = 300;
        Height = 200;

        // Null background = 100% click-through inside the docked application area!
        var root = new Grid { Background = null };

        // Subtle Space+Drag active border highlight (purely visual, click-through)
        _dragHighlightBorder = new Border
        {
            Margin = new Thickness(2),
            CornerRadius = new CornerRadius(12),
            BorderThickness = new Thickness(2),
            Background = null,
            Opacity = 0.0,
            IsHitTestVisible = false
        };
        _dragHighlightBorder.SetResourceReference(BorderBrushProperty, "Overlay.Accent.Glow");
        System.Windows.Controls.Panel.SetZIndex(_dragHighlightBorder, 50);
        root.Children.Add(_dragHighlightBorder);

        // 1. All 4 edges & 4 corners for resizing from ANY side of the cell
        AddResizeHandle(root, TileResizeEdges.Left);
        AddResizeHandle(root, TileResizeEdges.Right);
        AddResizeHandle(root, TileResizeEdges.Top);
        AddResizeHandle(root, TileResizeEdges.Bottom);

        AddResizeHandle(root, TileResizeEdges.Left | TileResizeEdges.Top);
        AddResizeHandle(root, TileResizeEdges.Right | TileResizeEdges.Top);
        AddResizeHandle(root, TileResizeEdges.Left | TileResizeEdges.Bottom);
        AddResizeHandle(root, TileResizeEdges.Right | TileResizeEdges.Bottom);

        // 2. Semi-transparent vector Gear & Close capsule tucked cleanly inside the top-right corner (click-only)
        _pill = new Border
        {
            HorizontalAlignment = System.Windows.HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness(0, 10, 12, 0),
            CornerRadius = new CornerRadius(12),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(4, 3, 4, 3),
            Opacity = 0.45
        };
        _pill.SetResourceReference(BackgroundProperty, "Overlay.Surface.Base");
        _pill.SetResourceReference(BorderBrushProperty, "Overlay.Border.Subtle");

        var stack = new StackPanel
        {
            Orientation = System.Windows.Controls.Orientation.Horizontal,
            HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };

        var btnGear = MakeMiniButton("Icon.Gear", "Настройки окна (прозрачность, энкоринг, размер)", isDanger: false);
        var btnClose = MakeMiniButton("Icon.Close", "Убрать окно с доски", isDanger: true);

        AttachClickOnly(btnGear, () =>
        {
            var pt = btnGear.PointToScreen(new System.Windows.Point(btnGear.ActualWidth, btnGear.ActualHeight));
            var src = PresentationSource.FromVisual(this);
            double dx = src?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
            double dy = src?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;
            _onGearClick(new System.Windows.Point(pt.X / dx, pt.Y / dy));
        });

        AttachClickOnly(btnClose, () => _onCloseClick());

        stack.Children.Add(btnGear);
        stack.Children.Add(btnClose);
        _pill.Child = stack;

        _pill.MouseEnter += (_, _) => UiMotion.AnimateOpacity(_pill, 1.0, 200, UiMotion.EaseOutQuart);
        _pill.MouseLeave += (_, _) => UiMotion.AnimateOpacity(_pill, 0.45, 260, UiMotion.EaseOutCubic);

        System.Windows.Controls.Panel.SetZIndex(_pill, 200);
        root.Children.Add(_pill);
        Content = root;

        SourceInitialized += (_, _) =>
        {
            _hwnd = new WindowInteropHelper(this).Handle;
            int ex = Win32.GetWindowLong(_hwnd, Win32.GWL_EXSTYLE);
            ex |= Win32.WS_EX_TOOLWINDOW | Win32.WS_EX_NOACTIVATE | Win32.WS_EX_TOPMOST;
            Win32.SetWindowLong(_hwnd, Win32.GWL_EXSTYLE, ex);
        };
    }

    private void AddResizeHandle(Grid root, TileResizeEdges edges)
    {
        bool left = edges.HasFlag(TileResizeEdges.Left);
        bool right = edges.HasFlag(TileResizeEdges.Right);
        bool top = edges.HasFlag(TileResizeEdges.Top);
        bool bottom = edges.HasFlag(TileResizeEdges.Bottom);
        bool isCorner = (left || right) && (top || bottom);

        var cursor = (left, right, top, bottom) switch
        {
            (true, false, true, false) or (false, true, false, true) => System.Windows.Input.Cursors.SizeNWSE,
            (false, true, true, false) or (true, false, false, true) => System.Windows.Input.Cursors.SizeNESW,
            (true, false, false, false) or (false, true, false, false) => System.Windows.Input.Cursors.SizeWE,
            _ => System.Windows.Input.Cursors.SizeNS
        };

        var hitZone = new Grid
        {
            // Alpha = 2 (imperceptible to eye, non-zero so Win32 layered hit-testing reliably intercepts hover & drag!)
            Background = new SolidColorBrush(System.Windows.Media.Color.FromArgb(2, 255, 255, 255)),
            Cursor = cursor,
            HorizontalAlignment = left ? System.Windows.HorizontalAlignment.Left
                                : right ? System.Windows.HorizontalAlignment.Right
                                : System.Windows.HorizontalAlignment.Stretch,
            VerticalAlignment = top ? VerticalAlignment.Top
                              : bottom ? VerticalAlignment.Bottom
                              : VerticalAlignment.Stretch,
            Width = isCorner ? CornerSize : (left || right ? EdgeThickness : double.NaN),
            Height = isCorner ? CornerSize : (top || bottom ? EdgeThickness : double.NaN),
            Margin = isCorner
                ? new Thickness(0)
                : (left || right)
                    ? new Thickness(0, CornerSize, 0, CornerSize)
                    : new Thickness(CornerSize, 0, CornerSize, 0)
        };

        // Subtle glowing edge indicator that appears when hovering the resize edge
        Border glowBar;
        if (isCorner)
        {
            glowBar = new Border
            {
                Width = 9,
                Height = 9,
                CornerRadius = new CornerRadius(3),
                BorderThickness = new Thickness(left ? 2.5 : 0, top ? 2.5 : 0, right ? 2.5 : 0, bottom ? 2.5 : 0),
                HorizontalAlignment = left ? System.Windows.HorizontalAlignment.Left : System.Windows.HorizontalAlignment.Right,
                VerticalAlignment = top ? VerticalAlignment.Top : VerticalAlignment.Bottom,
                Margin = new Thickness(2),
                Opacity = 0.0,
                IsHitTestVisible = false
            };
            glowBar.SetResourceReference(BorderBrushProperty, "Overlay.Accent.Glow");
        }
        else
        {
            glowBar = new Border
            {
                CornerRadius = new CornerRadius(1.5),
                Width = (left || right) ? 2.5 : double.NaN,
                Height = (top || bottom) ? 2.5 : double.NaN,
                HorizontalAlignment = left ? System.Windows.HorizontalAlignment.Left
                                    : right ? System.Windows.HorizontalAlignment.Right
                                    : System.Windows.HorizontalAlignment.Stretch,
                VerticalAlignment = top ? VerticalAlignment.Top
                                  : bottom ? VerticalAlignment.Bottom
                                  : VerticalAlignment.Stretch,
                Margin = (left || right) ? new Thickness(2, 4, 2, 4) : new Thickness(4, 2, 4, 2),
                Opacity = 0.0,
                IsHitTestVisible = false
            };
            glowBar.SetResourceReference(BackgroundProperty, "Overlay.Accent.Glow");
        }
        hitZone.Children.Add(glowBar);

        hitZone.MouseEnter += (_, _) => UiMotion.AnimateOpacity(glowBar, 0.85, 180, UiMotion.EaseOutQuart);
        hitZone.MouseLeave += (_, _) =>
        {
            if (!_isResizing || _activeResizeEdges != edges)
                UiMotion.AnimateOpacity(glowBar, 0.0, 240, UiMotion.EaseOutCubic);
        };

        hitZone.MouseLeftButtonDown += (_, e) =>
        {
            _isResizing = true;
            _activeResizeEdges = edges;
            Win32.GetCursorPos(out _resizeStartCursor);
            hitZone.CaptureMouse();
            _onResizeStart(edges);
            e.Handled = true;
        };

        hitZone.MouseMove += (_, _) =>
        {
            if (!_isResizing || _activeResizeEdges != edges) return;
            Win32.GetCursorPos(out var cur);
            _onResizeDeltaScreenPx(edges, cur.X - _resizeStartCursor.X, cur.Y - _resizeStartCursor.Y);
        };

        void FinishResize()
        {
            if (!_isResizing || _activeResizeEdges != edges) return;
            _isResizing = false;
            _activeResizeEdges = TileResizeEdges.None;
            if (hitZone.IsMouseCaptured)
                hitZone.ReleaseMouseCapture();
            if (!hitZone.IsMouseOver)
                UiMotion.AnimateOpacity(glowBar, 0.0, 240, UiMotion.EaseOutCubic);
            _onResizeEnd();
        }

        hitZone.MouseLeftButtonUp += (_, e) =>
        {
            FinishResize();
            e.Handled = true;
        };

        hitZone.LostMouseCapture += (_, _) => FinishResize();

        System.Windows.Controls.Panel.SetZIndex(hitZone, isCorner ? 130 : 120);
        root.Children.Add(hitZone);
    }

    private Grid MakeMiniButton(string iconKey, string tooltip, bool isDanger)
    {
        var scale = new ScaleTransform(1, 1);
        var host = new Grid
        {
            Width = 32,
            Height = 32,
            Cursor = System.Windows.Input.Cursors.Hand,
            ToolTip = tooltip,
            Margin = new Thickness(1, 0, 1, 0),
            Background = System.Windows.Media.Brushes.Transparent,
            RenderTransformOrigin = new System.Windows.Point(0.5, 0.5),
            RenderTransform = scale
        };

        var hoverBg = new Border
        {
            CornerRadius = new CornerRadius(9),
            Opacity = 0.0,
            IsHitTestVisible = false
        };
        hoverBg.SetResourceReference(BackgroundProperty, isDanger ? "Overlay.Danger.Base" : "Overlay.Control.Hover");

        var icon = UiIcons.CreateForElement(iconKey, size: isDanger ? 15 : 16, foregroundResourceKey: "Overlay.Text.Primary");
        host.Children.Add(hoverBg);
        host.Children.Add(icon);

        host.MouseEnter += (_, _) => UiMotion.AnimateOpacity(hoverBg, 1.0, 160, UiMotion.EaseOutQuart);
        host.MouseLeave += (_, _) => UiMotion.AnimateOpacity(hoverBg, 0.0, 220, UiMotion.EaseOutCubic);
        host.MouseLeftButtonDown += (_, _) =>
        {
            scale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(0.92, TimeSpan.FromMilliseconds(85)) { EasingFunction = UiMotion.EaseOutCubic });
            scale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(0.92, TimeSpan.FromMilliseconds(85)) { EasingFunction = UiMotion.EaseOutCubic });
        };
        host.MouseLeftButtonUp += (_, _) =>
        {
            scale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(200)) { EasingFunction = UiMotion.EaseOutQuart });
            scale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(200)) { EasingFunction = UiMotion.EaseOutQuart });
        };
        host.LostMouseCapture += (_, _) =>
        {
            scale.BeginAnimation(ScaleTransform.ScaleXProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(180)) { EasingFunction = UiMotion.EaseOutQuart });
            scale.BeginAnimation(ScaleTransform.ScaleYProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(180)) { EasingFunction = UiMotion.EaseOutQuart });
        };

        return host;
    }

    private static void AttachClickOnly(FrameworkElement element, Action onClick)
    {
        bool pressed = false;

        element.MouseLeftButtonDown += (_, e) =>
        {
            pressed = true;
            element.CaptureMouse();
            e.Handled = true;
        };

        element.MouseLeftButtonUp += (_, e) =>
        {
            if (!pressed) return;
            pressed = false;
            bool inside = element.IsMouseOver;
            if (element.IsMouseCaptured)
                element.ReleaseMouseCapture();
            if (inside)
                onClick();
            e.Handled = true;
        };

        element.LostMouseCapture += (_, _) => pressed = false;
    }

    public void SetDragHighlight(bool active)
    {
        UiMotion.AnimateOpacity(_dragHighlightBorder, active ? 0.9 : 0.0, active ? 160 : 220, UiMotion.EaseOutQuart);
    }

    public void UpdateFrameBounds(int cardLeftPx, int cardTopPx, int cardWidthPx, int cardHeightPx, IntPtr insertAfterHwnd = default)
    {
        if (cardWidthPx < 70 || cardHeightPx < 50) return;

        if (!IsVisible)
            Show();

        if (_hwnd == IntPtr.Zero)
            _hwnd = new WindowInteropHelper(this).Handle;

        var src = PresentationSource.FromVisual(this);
        double dpiX = src?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
        double dpiY = src?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;
        int outsetX = Math.Max(2, (int)Math.Round(2 * dpiX));
        int outsetY = Math.Max(2, (int)Math.Round(2 * dpiY));

        Win32.SetWindowPosTopMostBelow(
            _hwnd,
            insertAfterHwnd,
            cardLeftPx - outsetX,
            cardTopPx - outsetY,
            cardWidthPx + outsetX * 2,
            cardHeightPx + outsetY * 2,
            Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW);
    }

    /// <summary>
    /// Re-promotes this resize frame &amp; ⚙/✕ pill ABOVE its docked app window
    /// without stealing keyboard focus from that app.
    /// </summary>
    public void RaiseAboveDockedWindow()
    {
        if (!IsVisible || _hwnd == IntPtr.Zero) return;
        Win32.SetWindowPos(
            _hwnd,
            Win32.HWND_TOPMOST,
            0, 0, 0, 0,
            Win32.SWP_NOMOVE | Win32.SWP_NOSIZE | Win32.SWP_NOACTIVATE);
    }

    public void HideControls()
    {
        if (IsVisible) Hide();
    }
}
