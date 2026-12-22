using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Interop;
using System.Windows.Media;
using System.Windows.Media.Animation;
using GridOverlay.Native;

namespace GridOverlay.Windows;

/// <summary>
/// Full-width transparent TopMost overlay sitting across the top of a docked Windows app:
/// - Top 12px strip: hold left mouse button anywhere along the top of the window to drag it across the board.
/// - Top-right corner: semi-transparent ⚙ (bubble settings) and ✕ (close) buttons.
/// - All remaining space is null-background click-through so tabs/content underneath stay clickable.
/// - Re-asserts HWND_TOPMOST (SWP_NOACTIVATE) whenever the docked app gets focus so controls ALWAYS stay on top!
/// </summary>
public sealed class TileFloatingControlsWindow : Window
{
    private readonly Border _pill;
    private readonly Border _dragHandleHint;
    private readonly Action<System.Windows.Point> _onGearClick;
    private readonly Action _onCloseClick;
    private readonly Action _onDragStart;
    private readonly Action<double, double> _onDragDeltaScreenPx;
    private readonly Action _onDragEnd;

    private bool _pointerDown;
    private bool _isDragging;
    private Win32.POINT _dragStartCursor;
    private IntPtr _hwnd = IntPtr.Zero;

    public TileFloatingControlsWindow(
        Action<System.Windows.Point> onGearClick,
        Action onCloseClick,
        Action onDragStart,
        Action<double, double> onDragDeltaScreenPx,
        Action onDragEnd)
    {
        _onGearClick = onGearClick;
        _onCloseClick = onCloseClick;
        _onDragStart = onDragStart;
        _onDragDeltaScreenPx = onDragDeltaScreenPx;
        _onDragEnd = onDragEnd;

        WindowStyle = WindowStyle.None;
        AllowsTransparency = true;
        Background = System.Windows.Media.Brushes.Transparent;
        Topmost = true;
        ShowInTaskbar = false;
        ShowActivated = false;
        ResizeMode = ResizeMode.NoResize;
        Width = 300;
        Height = 30;

        var root = new Grid { Background = null }; // Null background = click-through outside strip & pill!

        // 1. Top 12px full-width drag strip across the top of the docked window
        var topDragStrip = new Border
        {
            Height = 12,
            VerticalAlignment = VerticalAlignment.Top,
            HorizontalAlignment = System.Windows.HorizontalAlignment.Stretch,
            Background = new SolidColorBrush(System.Windows.Media.Color.FromArgb(2, 255, 255, 255)), // Hit-testable invisible strip
            Cursor = System.Windows.Input.Cursors.SizeAll,
            ToolTip = "Зажмите и потяните, чтобы переместить окно по доске"
        };

        _dragHandleHint = new Border
        {
            Width = 38,
            Height = 3,
            CornerRadius = new CornerRadius(1.5),
            HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness(0, 3, 0, 0),
            Opacity = 0.0,
            IsHitTestVisible = false
        };
        _dragHandleHint.SetResourceReference(BackgroundProperty, "Overlay.Accent.Glow");
        topDragStrip.Child = _dragHandleHint;

        topDragStrip.MouseEnter += (_, _) => _dragHandleHint.BeginAnimation(OpacityProperty, new DoubleAnimation(0.55, TimeSpan.FromMilliseconds(140)));
        topDragStrip.MouseLeave += (_, _) =>
        {
            if (!_isDragging)
                _dragHandleHint.BeginAnimation(OpacityProperty, new DoubleAnimation(0.0, TimeSpan.FromMilliseconds(180)));
        };

        AttachDragElement(topDragStrip, onClick: null);
        root.Children.Add(topDragStrip);

        // 2. Semi-transparent ⚙ & ✕ capsule at the top-right corner (always on top!)
        _pill = new Border
        {
            HorizontalAlignment = System.Windows.HorizontalAlignment.Right,
            VerticalAlignment = VerticalAlignment.Top,
            Margin = new Thickness(0, 3, 5, 0),
            CornerRadius = new CornerRadius(10),
            BorderThickness = new Thickness(1),
            Padding = new Thickness(3, 2, 3, 2),
            Opacity = 0.50,
            Cursor = System.Windows.Input.Cursors.SizeAll
        };
        _pill.SetResourceReference(BackgroundProperty, "Overlay.Surface.Base");
        _pill.SetResourceReference(BorderBrushProperty, "Overlay.Border.Subtle");

        var stack = new StackPanel
        {
            Orientation = System.Windows.Controls.Orientation.Horizontal,
            HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };

        var btnGear = MakeMiniButton("⚙", "Настройки окна (прозрачность, энкоринг, размер)", isDanger: false);
        var btnClose = MakeMiniButton("✕", "Убрать окно с доски", isDanger: true);

        AttachDragElement(btnGear, () =>
        {
            var pt = btnGear.PointToScreen(new System.Windows.Point(btnGear.ActualWidth, btnGear.ActualHeight));
            var src = PresentationSource.FromVisual(this);
            double dx = src?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
            double dy = src?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;
            _onGearClick(new System.Windows.Point(pt.X / dx, pt.Y / dy));
        });

        AttachDragElement(btnClose, () => _onCloseClick());

        stack.Children.Add(btnGear);
        stack.Children.Add(btnClose);
        _pill.Child = stack;

        _pill.MouseEnter += (_, _) => _pill.BeginAnimation(OpacityProperty, new DoubleAnimation(1.0, TimeSpan.FromMilliseconds(120)));
        _pill.MouseLeave += (_, _) =>
        {
            if (!_isDragging)
                _pill.BeginAnimation(OpacityProperty, new DoubleAnimation(0.50, TimeSpan.FromMilliseconds(180)));
        };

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

    private Border MakeMiniButton(string glyph, string tooltip, bool isDanger)
    {
        var bd = new Border
        {
            Width = 24,
            Height = 22,
            CornerRadius = new CornerRadius(7),
            Background = System.Windows.Media.Brushes.Transparent,
            Cursor = System.Windows.Input.Cursors.Hand,
            ToolTip = tooltip,
            Margin = new Thickness(1, 0, 1, 0)
        };

        var tb = new TextBlock
        {
            Text = glyph,
            FontSize = 11.5,
            HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
            VerticalAlignment = VerticalAlignment.Center
        };
        tb.SetResourceReference(TextBlock.ForegroundProperty, "Overlay.Text.Primary");
        bd.Child = tb;

        bd.MouseEnter += (_, _) => bd.SetResourceReference(BackgroundProperty, isDanger ? "Overlay.Danger.Base" : "Overlay.Control.Hover");
        bd.MouseLeave += (_, _) => bd.Background = System.Windows.Media.Brushes.Transparent;
        return bd;
    }

    private void AttachDragElement(FrameworkElement element, Action? onClick)
    {
        element.MouseLeftButtonDown += (_, e) =>
        {
            _pointerDown = true;
            _isDragging = false;
            Win32.GetCursorPos(out _dragStartCursor);
            element.CaptureMouse();
            e.Handled = true;
        };

        element.MouseMove += (_, _) =>
        {
            if (!_pointerDown) return;
            Win32.GetCursorPos(out var cur);
            int dx = cur.X - _dragStartCursor.X;
            int dy = cur.Y - _dragStartCursor.Y;

            if (!_isDragging)
            {
                if (Math.Abs(dx) < 5 && Math.Abs(dy) < 5) return;
                _isDragging = true;
                _onDragStart();
            }

            _onDragDeltaScreenPx(dx, dy);
        };

        element.MouseLeftButtonUp += (_, e) =>
        {
            if (!_pointerDown) return;
            _pointerDown = false;
            element.ReleaseMouseCapture();

            if (_isDragging)
            {
                _isDragging = false;
                _onDragEnd();
            }
            else
            {
                onClick?.Invoke();
            }
            e.Handled = true;
        };
    }

    public void UpdatePositionTopBar(int cellLeftPx, int cellTopPx, int cellWidthPx)
    {
        if (cellWidthPx < 70) return;

        if (!IsVisible)
            Show();

        if (_hwnd == IntPtr.Zero)
            _hwnd = new WindowInteropHelper(this).Handle;

        var src = PresentationSource.FromVisual(this);
        double dpiY = src?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;
        int hPx = (int)Math.Round(Height * dpiY);

        Win32.SetWindowPos(
            _hwnd,
            Win32.HWND_TOPMOST,
            cellLeftPx, cellTopPx, cellWidthPx, hPx,
            Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW);
    }

    /// <summary>
    /// Instantly re-promotes the ⚙/✕ pill and top drag strip ABOVE any newly focused docked app window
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
