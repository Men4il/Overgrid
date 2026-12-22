using System.Drawing;
using GridOverlay.Native;
using WinForms = System.Windows.Forms;

namespace GridOverlay.Windows;

/// <summary>
/// Pure WinForms (GDI) borderless TopMost click-through window dedicated to hosting a live
/// DWM Thumbnail with true 0-100% alpha transparency (LWA_ALPHA) and zero DirectX/WPF conflicts.
/// </summary>
public class DwmThumbnailWindow : WinForms.Form
{
    private IntPtr _sourceHwnd = IntPtr.Zero;
    private IntPtr _thumbnailHandle = IntPtr.Zero;
    private int _lastOpacity = -1;

    public DwmThumbnailWindow()
    {
        FormBorderStyle = WinForms.FormBorderStyle.None;
        ShowInTaskbar = false;
        TopMost = true;
        StartPosition = WinForms.FormStartPosition.Manual;
        BackColor = Color.Black;
        Bounds = new Rectangle(-32000, -32000, 10, 10);
    }

    protected override bool ShowWithoutActivation => true;

    protected override WinForms.CreateParams CreateParams
    {
        get
        {
            var cp = base.CreateParams;
            cp.ExStyle |= Win32.WS_EX_TOOLWINDOW
                        | Win32.WS_EX_TRANSPARENT
                        | Win32.WS_EX_NOACTIVATE
                        | Win32.WS_EX_LAYERED
                        | Win32.WS_EX_TOPMOST;
            return cp;
        }
    }

    public void AttachSource(IntPtr sourceHwnd)
    {
        if (IsDisposed) return;
        if (_sourceHwnd == sourceHwnd && _thumbnailHandle != IntPtr.Zero)
            return;

        UnregisterThumbnail();
        _sourceHwnd = sourceHwnd;

        if (!IsHandleCreated)
            CreateHandle();

        RegisterThumbnail(sourceHwnd);
    }

    private void RegisterThumbnail(IntPtr sourceHwnd)
    {
        if (IsDisposed || !IsHandleCreated || sourceHwnd == IntPtr.Zero) return;
        if (!Win32.IsWindow(sourceHwnd)) return;

        int hr = Win32.DwmRegisterThumbnail(Handle, sourceHwnd, out _thumbnailHandle);
        if (hr != 0)
            _thumbnailHandle = IntPtr.Zero;
    }

    public void UpdateBoundsAndOpacity(int screenX, int screenY, int screenW, int screenH, int opacityPercent)
    {
        if (IsDisposed) return;

        if (screenW <= 4 || screenH <= 4 || opacityPercent <= 0)
        {
            HideHost();
            return;
        }

        if (!IsHandleCreated)
            CreateHandle();

        if (_thumbnailHandle == IntPtr.Zero && _sourceHwnd != IntPtr.Zero)
            RegisterThumbnail(_sourceHwnd);

        // Fit tightly to source aspect ratio so there are no opaque black letterbox bars
        int drawX = screenX;
        int drawY = screenY;
        int drawW = screenW;
        int drawH = screenH;

        if (_thumbnailHandle != IntPtr.Zero &&
            Win32.DwmQueryThumbnailSourceSize(_thumbnailHandle, out var srcSize) == 0 &&
            srcSize.x > 0 && srcSize.y > 0)
        {
            double scaleX = (double)screenW / srcSize.x;
            double scaleY = (double)screenH / srcSize.y;
            double scale = Math.Min(scaleX, scaleY);
            drawW = Math.Max(8, (int)Math.Round(srcSize.x * scale));
            drawH = Math.Max(8, (int)Math.Round(srcSize.y * scale));
            drawX = screenX + (screenW - drawW) / 2;
            drawY = screenY + (screenH - drawH) / 2;
        }

        if (!Visible)
        {
            _lastOpacity = -1; // Always re-apply layered alpha after Hide()->Show()
            Show();
        }

        // Position in physical screen pixels without activating
        Win32.SetWindowPos(
            Handle,
            Win32.HWND_TOPMOST,
            drawX, drawY, drawW, drawH,
            Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW);

        // Ensure layered & click-through flags are intact and apply exact 0-255 alpha
        byte alpha = (byte)Math.Clamp((int)Math.Round(opacityPercent * 2.55), 0, 255);
        if (_lastOpacity != alpha)
        {
            _lastOpacity = alpha;
            Opacity = Math.Clamp(opacityPercent / 100.0, 0.0, 1.0);
            Win32.SetLayeredWindowAttributes(Handle, 0, alpha, Win32.LWA_ALPHA);
        }

        if (_thumbnailHandle != IntPtr.Zero)
        {
            var props = new Win32.DWM_THUMBNAIL_PROPERTIES
            {
                dwFlags = Win32.DWM_TNP_RECTDESTINATION
                        | Win32.DWM_TNP_OPACITY
                        | Win32.DWM_TNP_VISIBLE
                        | Win32.DWM_TNP_SOURCECLIENTAREAONLY,
                rcDestination = new Win32.RECT { Left = 0, Top = 0, Right = drawW, Bottom = drawH },
                opacity = 255, // Window-level LWA_ALPHA controls the exact composite opacity
                fVisible = true,
                fSourceClientAreaOnly = false
            };
            Win32.DwmUpdateThumbnailProperties(_thumbnailHandle, ref props);
        }
    }

    public void HideHost()
    {
        if (!IsDisposed && Visible)
            Hide();
    }

    public void UnregisterThumbnail()
    {
        if (_thumbnailHandle != IntPtr.Zero)
        {
            Win32.DwmUnregisterThumbnail(_thumbnailHandle);
            _thumbnailHandle = IntPtr.Zero;
        }
    }

    protected override void Dispose(bool disposing)
    {
        UnregisterThumbnail();
        base.Dispose(disposing);
    }
}
