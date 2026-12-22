using System.Runtime.InteropServices;
using System.Windows.Threading;
using GridOverlay.Native;

namespace GridOverlay.Services;

/// <summary>
/// Active-overlay-only low-level mouse &amp; keyboard hook that enables Space + Left-Click-Drag
/// anywhere on any cell (both WPF widgets and docked external Win32 windows) without
/// interfering with normal typing or clicking when Space is not held.
/// Automatically unhooks whenever the overlay is hidden so there is zero overhead in HUD mode.
/// </summary>
public sealed class GlobalInputHook : IDisposable
{
    private readonly Dispatcher _dispatcher;
    private readonly Func<int, int, bool> _tryStartSpaceDrag;
    private readonly Action<int, int> _onSpaceDragMove;
    private readonly Action _onSpaceDragEnd;

    // Keep strong references to hook delegates so GC never collects them while installed
    private readonly Win32.LowLevelHookProc _mouseProc;
    private readonly Win32.LowLevelHookProc _keyboardProc;

    private IntPtr _mouseHook = IntPtr.Zero;
    private IntPtr _keyboardHook = IntPtr.Zero;

    private volatile bool _isDragging;
    private int _latestX;
    private int _latestY;
    private int _moveQueued;
    private bool _disposed;

    public bool IsDragging => _isDragging;

    public GlobalInputHook(
        Dispatcher dispatcher,
        Func<int, int, bool> tryStartSpaceDrag,
        Action<int, int> onSpaceDragMove,
        Action onSpaceDragEnd)
    {
        _dispatcher = dispatcher;
        _tryStartSpaceDrag = tryStartSpaceDrag;
        _onSpaceDragMove = onSpaceDragMove;
        _onSpaceDragEnd = onSpaceDragEnd;

        _mouseProc = MouseHookCallback;
        _keyboardProc = KeyboardHookCallback;
    }

    public void SetActive(bool active)
    {
        if (_disposed) return;

        if (active)
            Install();
        else
            Uninstall();
    }

    private void Install()
    {
        IntPtr hMod = Win32.GetModuleHandle(null);

        if (_mouseHook == IntPtr.Zero)
            _mouseHook = Win32.SetWindowsHookEx(Win32.WH_MOUSE_LL, _mouseProc, hMod, 0);

        if (_keyboardHook == IntPtr.Zero)
            _keyboardHook = Win32.SetWindowsHookEx(Win32.WH_KEYBOARD_LL, _keyboardProc, hMod, 0);
    }

    private void Uninstall()
    {
        if (_isDragging)
        {
            _isDragging = false;
            _dispatcher.BeginInvoke(DispatcherPriority.Input, _onSpaceDragEnd);
        }

        if (_mouseHook != IntPtr.Zero)
        {
            Win32.UnhookWindowsHookEx(_mouseHook);
            _mouseHook = IntPtr.Zero;
        }

        if (_keyboardHook != IntPtr.Zero)
        {
            Win32.UnhookWindowsHookEx(_keyboardHook);
            _keyboardHook = IntPtr.Zero;
        }
    }

    private static bool IsSpaceDragModifierDown()
    {
        bool spaceDown = (Win32.GetAsyncKeyState(Win32.VK_SPACE) & 0x8000) != 0;
        if (!spaceDown) return false;

        bool ctrlDown = (Win32.GetAsyncKeyState(Win32.VK_CONTROL) & 0x8000) != 0;
        bool altDown = (Win32.GetAsyncKeyState(Win32.VK_MENU) & 0x8000) != 0;
        return !ctrlDown && !altDown;
    }

    private IntPtr MouseHookCallback(int nCode, IntPtr wParam, IntPtr lParam)
    {
        if (nCode >= 0)
        {
            int msg = wParam.ToInt32();
            try
            {
                if (msg == Win32.WM_LBUTTONDOWN && !_isDragging)
                {
                    var info = Marshal.PtrToStructure<Win32.MSLLHOOKSTRUCT>(lParam);
                    if ((info.flags & Win32.LLMHF_INJECTED) == 0 && IsSpaceDragModifierDown())
                    {
                        if (_tryStartSpaceDrag(info.pt.X, info.pt.Y))
                        {
                            _isDragging = true;
                            _latestX = info.pt.X;
                            _latestY = info.pt.Y;
                            return (IntPtr)1; // Consume click so docked app / widget never receives it
                        }
                    }
                }
                else if (msg == Win32.WM_MOUSEMOVE && _isDragging)
                {
                    var info = Marshal.PtrToStructure<Win32.MSLLHOOKSTRUCT>(lParam);
                    _latestX = info.pt.X;
                    _latestY = info.pt.Y;

                    if (Interlocked.Exchange(ref _moveQueued, 1) == 0)
                    {
                        _dispatcher.BeginInvoke(DispatcherPriority.Input, () =>
                        {
                            Interlocked.Exchange(ref _moveQueued, 0);
                            if (_isDragging)
                                _onSpaceDragMove(_latestX, _latestY);
                        });
                    }
                }
                else if (msg == Win32.WM_LBUTTONUP && _isDragging)
                {
                    _isDragging = false;
                    _dispatcher.BeginInvoke(DispatcherPriority.Input, _onSpaceDragEnd);
                    return (IntPtr)1; // Consume matching mouse-up
                }
            }
            catch
            {
                // Never throw out of a low-level hook
            }
        }

        return Win32.CallNextHookEx(_mouseHook, nCode, wParam, lParam);
    }

    private IntPtr KeyboardHookCallback(int nCode, IntPtr wParam, IntPtr lParam)
    {
        if (nCode >= 0 && _isDragging)
        {
            int msg = wParam.ToInt32();
            try
            {
                var kb = Marshal.PtrToStructure<Win32.KBDLLHOOKSTRUCT>(lParam);

                // Suppress Space auto-repeat keydowns while actively dragging so spaces don't flood the app
                // (Allow WM_KEYUP through so the focused window never thinks Space is stuck down.)
                if (kb.vkCode == Win32.VK_SPACE && (msg == Win32.WM_KEYDOWN || msg == Win32.WM_SYSKEYDOWN))
                    return (IntPtr)1;

                if (kb.vkCode == Win32.VK_ESCAPE && msg == Win32.WM_KEYDOWN)
                {
                    _isDragging = false;
                    _dispatcher.BeginInvoke(DispatcherPriority.Input, _onSpaceDragEnd);
                    return (IntPtr)1;
                }
            }
            catch
            {
                // Never throw out of a low-level hook
            }
        }

        return Win32.CallNextHookEx(_keyboardHook, nCode, wParam, lParam);
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        Uninstall();
    }
}
