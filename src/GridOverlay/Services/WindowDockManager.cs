using System.Runtime.InteropServices;
using System.Windows.Threading;
using GridOverlay.Native;
using GridOverlay.Plugins;
using GridOverlay.PluginSdk;
using GridOverlay.Windows;
using WinForms = System.Windows.Forms;

namespace GridOverlay.Services;

/// <summary>
/// Manages board-aware hybrid window docking with:
/// 1. Multi-board support: switching boards smoothly parks inactive board windows without losing them
///    and immediately restores the target board's live windows.
/// 2. Direct native WS_EX_LAYERED + LWA_ALPHA + WS_EX_TRANSPARENT transparency in Hidden mode so
///    browsers (YouTube, Twitch, etc.) stay on-screen, TopMost, unoccluded, and play at 60 FPS!
/// 3. TopMost 1px edge anti-occlusion parking + live 60 FPS DWM Thumbnail when a cell is smaller
///    than the app's normal minimum window size.
/// 4. Bulletproof browser/YouTube fullscreen confinement via SetWinEventHook + 200ms PeriodicGuard
///    + SWP_NOSENDCHANGING.
/// 5. Plugin hook integration (OnWindowDocking, OnWindowPositioning) with zero-allocation fast-path.
/// </summary>
public class WindowDockManager : IDisposable
{
    private class DockedState
    {
        public string BoardId { get; init; } = string.Empty;
        public string TileId { get; init; } = string.Empty;
        public IntPtr Handle { get; init; }
        public Win32.RECT OriginalRect { get; init; }
        public int OriginalStyle { get; init; }
        public int OriginalExStyle { get; init; }
        public bool WasTopMost { get; init; }
        public bool HadLayeredStyle { get; init; }
        public bool OriginallyHadCaption { get; init; }

        public bool IsNativeResizeLocked { get; set; }
        public bool IsSystemMenuLocked { get; set; }
        public uint OrigMoveMenuState { get; set; }
        public uint OrigSizeMenuState { get; set; }
        public uint OrigMaximizeMenuState { get; set; }
        public bool IsRegionClipped { get; set; }
        public bool HasCachedShadows { get; set; }
        public int ShadowLeft { get; set; }
        public int ShadowTop { get; set; }
        public int ShadowRight { get; set; }
        public int ShadowBottom { get; set; }
        public bool IsDirectLayeredApplied { get; set; }
        public bool IsParkedAntiOcclusion { get; set; }
        public bool IsParkedForInactiveBoard { get; set; }
        public bool IsScaledPreview { get; set; }
        public bool IsFullscreenConfined { get; set; }

        public Win32.RECT? LastTargetRect { get; set; }
        public bool? LastOverlayOpen { get; set; }
        public int LastOpacity { get; set; } = -1;
        public bool LastVisibleWhenHidden { get; set; } = true;
        public int CurrentTileHiddenOpacity { get; set; } = 35;
        public bool CurrentTileVisibleWhenHidden { get; set; } = true;
        public DateTime IgnoreEventsUntilUtc { get; set; } = DateTime.MinValue;
        public DateTime LastNativeSnapUtc { get; set; } = DateTime.MinValue;
        public int RapidResizeFightCount { get; set; }
        public DateTime LastFightCheckUtc { get; set; } = DateTime.MinValue;

        public DwmThumbnailWindow? ThumbnailHost { get; set; }
    }

    private readonly Dictionary<string, DockedState> _docked = new();
    private readonly Dictionary<IntPtr, DockedState> _byHwnd = new();
    private readonly Win32.WinEventDelegate _winEventCallback;
    private readonly IntPtr _locationHook;
    private readonly IntPtr _foregroundHook;
    private readonly IntPtr _moveSizeHook;

    private HostHookPipeline? _hooks;
    private Func<string, TileSnapshot?>? _tileSnapshotProvider;

    private string _activeBoardId = string.Empty;
    private IntPtr _topBarrierHwnd = IntPtr.Zero;
    private bool _isApplyingPos;
    private bool _currentOverlayOpen = true;
    private int _currentHiddenOpacity = 35;

    public void SetTopBarrierHwnd(IntPtr hwnd) => _topBarrierHwnd = hwnd;

    private IntPtr GetOpenModeInsertAfter() =>
        (_currentOverlayOpen && _topBarrierHwnd != IntPtr.Zero && Win32.IsWindow(_topBarrierHwnd) && Win32.IsWindowVisible(_topBarrierHwnd))
            ? _topBarrierHwnd
            : Win32.HWND_TOPMOST;

    public event Action<string>? DockedWindowClosed;
    public event Action<string, bool>? ScaledPreviewStateChanged;
    public event Action<string>? DockedWindowActivated;

    public WindowDockManager()
    {
        _winEventCallback = OnWinEvent;
        _locationHook = Win32.SetWinEventHook(
            Win32.EVENT_OBJECT_LOCATIONCHANGE,
            Win32.EVENT_OBJECT_LOCATIONCHANGE,
            IntPtr.Zero,
            _winEventCallback,
            0,
            0,
            Win32.WINEVENT_OUTOFCONTEXT | Win32.WINEVENT_SKIPOWNPROCESS);

        _foregroundHook = Win32.SetWinEventHook(
            Win32.EVENT_SYSTEM_FOREGROUND,
            Win32.EVENT_SYSTEM_FOREGROUND,
            IntPtr.Zero,
            _winEventCallback,
            0,
            0,
            Win32.WINEVENT_OUTOFCONTEXT | Win32.WINEVENT_SKIPOWNPROCESS);

        _moveSizeHook = Win32.SetWinEventHook(
            Win32.EVENT_SYSTEM_MOVESIZESTART,
            Win32.EVENT_SYSTEM_MOVESIZEEND,
            IntPtr.Zero,
            _winEventCallback,
            0,
            0,
            Win32.WINEVENT_OUTOFCONTEXT | Win32.WINEVENT_SKIPOWNPROCESS);
    }

    public void AttachPluginHooks(HostHookPipeline hooks, Func<string, TileSnapshot?> tileSnapshotProvider)
    {
        _hooks = hooks;
        _tileSnapshotProvider = tileSnapshotProvider;
    }

    public HashSet<IntPtr> GetDockedHandles() => _docked.Values.Select(d => d.Handle).ToHashSet();

    public IntPtr GetActiveDockedHandle(string tileId)
    {
        if (!_docked.TryGetValue(tileId, out var state)) return IntPtr.Zero;
        if (state.BoardId != _activeBoardId || state.IsParkedForInactiveBoard)
            return IntPtr.Zero;
        if (state.IsScaledPreview)
        {
            return (state.ThumbnailHost != null && !state.ThumbnailHost.IsDisposed && state.ThumbnailHost.Visible)
                ? state.ThumbnailHost.Handle
                : IntPtr.Zero;
        }
        if (state.IsParkedAntiOcclusion)
            return IntPtr.Zero;
        return Win32.IsWindow(state.Handle) ? state.Handle : IntPtr.Zero;
    }

    public bool IsDocked(string tileId) => _docked.ContainsKey(tileId);

    public bool IsScaledPreview(string tileId) =>
        _docked.TryGetValue(tileId, out var state) && state.IsScaledPreview;

    public void SetActiveBoard(string boardId)
    {
        _activeBoardId = boardId;

        foreach (var state in _docked.Values)
        {
            if (!Win32.IsWindow(state.Handle)) continue;

            if (state.BoardId != _activeBoardId)
            {
                // Park inactive board windows invisibly out of the way (preserving HWND & state)
                state.ThumbnailHost?.HideHost();
                ParkInactiveBoardWindow(state);
            }
            else if (state.IsParkedForInactiveBoard)
            {
                state.IsParkedForInactiveBoard = false;
                state.LastTargetRect = null; // Force reposition on next SyncAll
            }
        }
    }

    public bool DockWindow(string boardId, string tileId, IntPtr hwnd, string processName = "", string title = "")
    {
        if (hwnd == IntPtr.Zero || !Win32.IsWindow(hwnd)) return false;

        if (_hooks?.WindowDocking.HasSubscribers == true)
        {
            var snap = _tileSnapshotProvider?.Invoke(tileId) ?? new TileSnapshot
            {
                Id = tileId,
                Title = title,
                Kind = "Window",
                WindowHandle = hwnd,
                ProcessName = processName
            };
            var ctx = new WindowDockContext
            {
                Tile = snap,
                WindowHandle = hwnd,
                ProcessName = processName,
                Title = title
            };
            _hooks.WindowDocking.Invoke(ctx);
            if (ctx.Cancel) return false;
        }

        UndockWindow(tileId);

        if (_byHwnd.TryGetValue(hwnd, out var existing))
            UndockWindow(existing.TileId);

        if (Win32.IsIconic(hwnd) || Win32.IsZoomed(hwnd))
            Win32.ShowWindow(hwnd, Win32.SW_RESTORE);

        Win32.GetWindowRect(hwnd, out var origRect);
        int exStyle = Win32.GetWindowLong(hwnd, Win32.GWL_EXSTYLE);
        int style = Win32.GetWindowLong(hwnd, Win32.GWL_STYLE);
        bool wasTopMost = (exStyle & Win32.WS_EX_TOPMOST) != 0;
        bool hadLayered = (exStyle & Win32.WS_EX_LAYERED) != 0;
        bool hadCaption = (style & Win32.WS_CAPTION) == Win32.WS_CAPTION;

        var state = new DockedState
        {
            BoardId = boardId,
            TileId = tileId,
            Handle = hwnd,
            OriginalRect = origRect,
            OriginalStyle = style,
            OriginalExStyle = exStyle,
            WasTopMost = wasTopMost,
            HadLayeredStyle = hadLayered,
            OriginallyHadCaption = hadCaption
        };

        _docked[tileId] = state;
        _byHwnd[hwnd] = state;
        LockNativeWindowsResize(state);
        RefreshShadowMargins(state);
        return true;
    }

    public void UndockBoard(string boardId)
    {
        var ids = _docked.Where(kv => kv.Value.BoardId == boardId).Select(kv => kv.Key).ToList();
        foreach (var id in ids)
            CleanupEntry(id, restoreWindow: true);
    }

    private void OnWinEvent(
        IntPtr hWinEventHook, uint eventType, IntPtr hwnd,
        int idObject, int idChild, uint dwEventThread, uint dwmsEventTime)
    {
        if (eventType == Win32.EVENT_SYSTEM_FOREGROUND)
        {
            if (_currentOverlayOpen && _byHwnd.TryGetValue(hwnd, out var activeState) && activeState.BoardId == _activeBoardId)
            {
                // Immediately notify OverlayWindow to keep floating controls & top hub bar ABOVE the focused window!
                DockedWindowActivated?.Invoke(activeState.TileId);

                // Guard against apps that expand/reset their size on activation/focus!
                if (!activeState.IsParkedForInactiveBoard && !activeState.IsParkedAntiOcclusion && activeState.LastTargetRect != null)
                {
                    EvaluateWindowBoundsAndFullscreen(activeState, fromHook: true);
                    RunAfterDelay(55, () =>
                    {
                        if (Win32.IsWindow(activeState.Handle) && activeState.BoardId == _activeBoardId && !activeState.IsParkedForInactiveBoard)
                            EvaluateWindowBoundsAndFullscreen(activeState, fromHook: false);
                    });
                }
            }
            return;
        }

        if (eventType is Win32.EVENT_SYSTEM_MOVESIZESTART or Win32.EVENT_SYSTEM_MOVESIZEEND)
        {
            if (_isApplyingPos || !_byHwnd.TryGetValue(hwnd, out var moveState))
                return;
            if (moveState.BoardId != _activeBoardId || moveState.IsParkedForInactiveBoard)
                return;
            if (moveState.LastTargetRect == null || !Win32.IsWindow(hwnd) || Win32.IsIconic(hwnd))
                return;

            if (eventType == Win32.EVENT_SYSTEM_MOVESIZESTART)
            {
                // Immediately abort native Windows move/resize modal loop so window cannot leave its cell!
                Win32.PostMessage(hwnd, Win32.WM_CANCELMODE, IntPtr.Zero, IntPtr.Zero);
                SnapDockedWindowToCell(moveState, forceCancelMode: true);
                RunAfterDelay(25, () =>
                {
                    if (Win32.IsWindow(moveState.Handle) && moveState.BoardId == _activeBoardId)
                        SnapDockedWindowToCell(moveState, forceCancelMode: true);
                });
            }
            else
            {
                SnapDockedWindowToCell(moveState, forceCancelMode: false);
            }
            return;
        }

        if (_isApplyingPos || idObject != Win32.OBJID_WINDOW || idChild != 0)
            return;

        if (!_byHwnd.TryGetValue(hwnd, out var state))
            return;

        if (state.BoardId != _activeBoardId || state.IsParkedForInactiveBoard)
            return;

        if (state.LastTargetRect == null || !Win32.IsWindow(hwnd) || Win32.IsIconic(hwnd))
            return;

        if (DateTime.UtcNow < state.IgnoreEventsUntilUtc)
            return;

        EvaluateWindowBoundsAndFullscreen(state, fromHook: true);
    }

    public void PeriodicGuard()
    {
        CheckAliveWindows();

        if (_isApplyingPos) return;

        foreach (var state in _docked.Values.ToList())
        {
            if (state.BoardId != _activeBoardId || state.IsParkedForInactiveBoard)
                continue;

            if (state.LastTargetRect == null || !Win32.IsWindow(state.Handle) || Win32.IsIconic(state.Handle))
                continue;

            EvaluateWindowBoundsAndFullscreen(state, fromHook: false);
        }
    }

    private void EvaluateWindowBoundsAndFullscreen(DockedState state, bool fromHook)
    {
        if (state.LastTargetRect == null) return;
        if (!Win32.GetWindowRect(state.Handle, out var curRect)) return;

        var cellRect = state.LastTargetRect.Value;
        bool isFullscreenNow = IsBorderlessFullscreen(state, curRect);

        if (isFullscreenNow)
        {
            bool outsideCell =
                Math.Abs(curRect.Left - cellRect.Left) > 4 ||
                Math.Abs(curRect.Top - cellRect.Top) > 4 ||
                Math.Abs(curRect.Width - cellRect.Width) > 8 ||
                Math.Abs(curRect.Height - cellRect.Height) > 8;
            bool lostTopMost = (Win32.GetWindowLong(state.Handle, Win32.GWL_EXSTYLE) & Win32.WS_EX_TOPMOST) == 0;

            if (state.IsParkedAntiOcclusion && state.IsFullscreenConfined)
                return;

            if (!state.IsFullscreenConfined || outsideCell || lostTopMost)
            {
                state.IsFullscreenConfined = true;
                state.IsParkedAntiOcclusion = false;
                if (state.IsScaledPreview)
                {
                    state.IsScaledPreview = false;
                    ScaledPreviewStateChanged?.Invoke(state.TileId, false);
                }
                state.ThumbnailHost?.HideHost();

                if (fromHook)
                {
                    ApplyFullscreenClamp(state, cellRect, allowDwmFallback: false);
                    RunAfterDelay(45, () => ApplyFullscreenClamp(state, cellRect, allowDwmFallback: false));
                    RunAfterDelay(180, () => ApplyFullscreenClamp(state, cellRect, allowDwmFallback: true));
                }
                else
                {
                    ApplyFullscreenClamp(state, cellRect, allowDwmFallback: true);
                }
            }
            return;
        }

        if (state.IsFullscreenConfined && !isFullscreenNow)
        {
            state.IsFullscreenConfined = false;
            state.IsParkedAntiOcclusion = false;
            state.IgnoreEventsUntilUtc = DateTime.UtcNow.AddMilliseconds(150);
            RunAfterDelay(60, () =>
            {
                if (!Win32.IsWindow(state.Handle) || state.BoardId != _activeBoardId) return;
                LockNativeWindowsResize(state);
                var target = state.LastTargetRect ?? cellRect;
                if (_currentOverlayOpen)
                    SyncOpenMode(state, target);
                else if (!state.CurrentTileVisibleWhenHidden)
                    ParkInactiveBoardWindow(state);
                else
                    SyncHiddenMode(state, target, state.CurrentTileHiddenOpacity);
            });
            return;
        }

        // Non-fullscreen docked window: enforce that it CANNOT be moved, resized, or protrude beyond the cell!
        if (!state.IsParkedAntiOcclusion && !state.IsScaledPreview)
        {
            LockNativeWindowsResize(state);

            var visible = GetVisibleRect(state.Handle);
            var unclipped = GetUnclippedVisibleRect(state);
            bool isZoomed = Win32.IsZoomed(state.Handle);
            bool lostTopMost = (Win32.GetWindowLong(state.Handle, Win32.GWL_EXSTYLE) & Win32.WS_EX_TOPMOST) == 0;

            bool outOfBounds;
            if (state.IsRegionClipped)
            {
                // Window is hard-clipped to cellRect: ensure its anchor hasn't drifted and its active window region still matches cellRect
                bool anchorDrifted =
                    Math.Abs(unclipped.Left - cellRect.Left) > 2 ||
                    Math.Abs(unclipped.Top - cellRect.Top) > 2;
                int rgnType = Win32.GetWindowRgnBox(state.Handle, out var rgnBox);
                bool clipBroken =
                    rgnType == 0 ||
                    curRect.Left + rgnBox.Left < cellRect.Left - 2 ||
                    curRect.Top + rgnBox.Top < cellRect.Top - 2 ||
                    curRect.Left + rgnBox.Right > cellRect.Right + 2 ||
                    curRect.Top + rgnBox.Bottom > cellRect.Bottom + 2;
                outOfBounds = isZoomed || lostTopMost || anchorDrifted || clipBroken;
            }
            else
            {
                outOfBounds =
                    isZoomed ||
                    lostTopMost ||
                    Math.Abs(visible.Left - cellRect.Left) > 2 ||
                    Math.Abs(visible.Top - cellRect.Top) > 2 ||
                    Math.Abs(visible.Width - cellRect.Width) > 4 ||
                    Math.Abs(visible.Height - cellRect.Height) > 4;
            }

            if (outOfBounds)
            {
                if (fromHook && (DateTime.UtcNow - state.LastNativeSnapUtc).TotalMilliseconds < 16)
                    return;

                SnapDockedWindowToCell(state, forceCancelMode: fromHook);
            }
        }
    }

    private void SnapDockedWindowToCell(DockedState state, bool forceCancelMode)
    {
        if (state.LastTargetRect == null || !Win32.IsWindow(state.Handle)) return;
        if (state.IsParkedAntiOcclusion || state.IsParkedForInactiveBoard || state.IsScaledPreview)
            return;

        var cellRect = state.LastTargetRect.Value;
        var now = DateTime.UtcNow;
        if ((now - state.LastFightCheckUtc).TotalMilliseconds < 650)
            state.RapidResizeFightCount++;
        else
            state.RapidResizeFightCount = 1;
        state.LastFightCheckUtc = now;
        state.LastNativeSnapUtc = now;

        if (forceCancelMode)
            Win32.PostMessage(state.Handle, Win32.WM_CANCELMODE, IntPtr.Zero, IntPtr.Zero);

        LockNativeWindowsResize(state);

        bool shouldOnlyRepositionClipped = state.IsRegionClipped && state.RapidResizeFightCount >= 3;

        _isApplyingPos = true;
        try
        {
            if (Win32.IsZoomed(state.Handle))
                Win32.ShowWindow(state.Handle, Win32.SW_RESTORE);

            var adjusted = CompensateShadowMargins(state, cellRect);
            uint swpFlags = Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW | Win32.SWP_NOSENDCHANGING;
            if (shouldOnlyRepositionClipped)
                swpFlags |= Win32.SWP_NOSIZE;

            Win32.SetWindowPosTopMostBelow(
                state.Handle,
                GetOpenModeInsertAfter(),
                adjusted.Left,
                adjusted.Top,
                Math.Max(60, adjusted.Width),
                Math.Max(50, adjusted.Height),
                swpFlags);
        }
        finally
        {
            _isApplyingPos = false;
        }

        // Verify the window actually fit inside cellRect; if the app enforces a fixed/minimum size, hard-clip it to the cell!
        EnforceContainmentAfterPosition(state, cellRect, _currentOverlayOpen ? 100 : state.CurrentTileHiddenOpacity);

        if (_currentOverlayOpen)
            DockedWindowActivated?.Invoke(state.TileId);
    }

    private void EnforceContainmentAfterPosition(DockedState state, Win32.RECT cellRect, int opacityPercent)
    {
        var unclipped = GetUnclippedVisibleRect(state);
        bool overflows =
            unclipped.Width > cellRect.Width + 2 ||
            unclipped.Height > cellRect.Height + 2 ||
            unclipped.Left < cellRect.Left - 2 ||
            unclipped.Top < cellRect.Top - 2 ||
            unclipped.Right > cellRect.Right + 2 ||
            unclipped.Bottom > cellRect.Bottom + 2;

        if (overflows || state.RapidResizeFightCount >= 2)
        {
            if (ApplyCellClipRegion(state, cellRect))
            {
                state.ThumbnailHost?.HideHost();
                state.IsParkedAntiOcclusion = false;
                if (state.IsScaledPreview)
                {
                    state.IsScaledPreview = false;
                    ScaledPreviewStateChanged?.Invoke(state.TileId, false);
                }
            }
            else
            {
                // Only if Win32 SetWindowRgn itself is rejected by the target window, fall back to DWM scaled preview
                EnterScaledPreview(state, cellRect, opacityPercent);
            }
        }
        else
        {
            ClearCellClipRegion(state);
            RefreshShadowMargins(state);
            state.IsParkedAntiOcclusion = false;
            if (state.IsScaledPreview)
            {
                state.IsScaledPreview = false;
                ScaledPreviewStateChanged?.Invoke(state.TileId, false);
            }
        }
    }

    private void ApplyFullscreenClamp(DockedState state, Win32.RECT cellRect, bool allowDwmFallback)
    {
        if (!Win32.IsWindow(state.Handle) || state.BoardId != _activeBoardId) return;

        if (Win32.GetWindowRect(state.Handle, out var curRect) && !IsBorderlessFullscreen(state, curRect))
        {
            state.IsFullscreenConfined = false;
            return;
        }

        var target = state.LastTargetRect ?? cellRect;
        int opacity = _currentOverlayOpen ? 100 : (state.CurrentTileVisibleWhenHidden ? state.CurrentTileHiddenOpacity : 0);
        if (!_currentOverlayOpen && !state.CurrentTileVisibleWhenHidden)
        {
            ParkInactiveBoardWindow(state);
            return;
        }
        if (!ApplyPositionHook(state, ref target, isFullscreen: true, ref opacity))
            return;

        _isApplyingPos = true;
        try
        {
            state.IgnoreEventsUntilUtc = DateTime.UtcNow.AddMilliseconds(90);

            // Clear any pre-fullscreen clip region so fullscreen content fills the entire cell cleanly
            ClearCellClipRegion(state);

            if (_currentOverlayOpen && opacity >= 100)
                RestoreDirectTransparency(state);

            // Always promote back into TopMost (fullscreen transitions frequently drop WS_EX_TOPMOST!)
            // and place directly below the top DockBarWindow barrier, filling the exact cell rect.
            Win32.SetWindowPosTopMostBelow(
                state.Handle,
                GetOpenModeInsertAfter(),
                target.Left,
                target.Top,
                Math.Max(80, target.Width),
                Math.Max(60, target.Height),
                Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW | Win32.SWP_NOSENDCHANGING);

            if (!_currentOverlayOpen || opacity < 100)
                ApplyDirectHiddenTransparency(state, opacity, clickThrough: !_currentOverlayOpen);
        }
        finally
        {
            _isApplyingPos = false;
        }

        if (allowDwmFallback)
        {
            Win32.GetWindowRect(state.Handle, out var actual);
            bool stillTooBig = actual.Width > target.Width + 16 || actual.Height > target.Height + 16;
            if (stillTooBig)
            {
                // For stubborn fullscreen apps that refuse to shrink below monitor size, DWM thumbnail
                // scales the entire fullscreen frame cleanly into the cell instead of cropping it.
                EnterScaledPreview(state, target, opacity);
            }
            else
            {
                ClearCellClipRegion(state);
            }
        }

        if (_currentOverlayOpen)
            DockedWindowActivated?.Invoke(state.TileId);
    }

    private bool ApplyPositionHook(DockedState state, ref Win32.RECT target, bool isFullscreen, ref int opacity)
    {
        if (_hooks?.WindowPositioning.HasSubscribers != true) return true;

        var snap = _tileSnapshotProvider?.Invoke(state.TileId);
        if (snap == null) return true;

        var ctx = new WindowPositionContext
        {
            Tile = snap,
            WindowHandle = state.Handle,
            Left = target.Left,
            Top = target.Top,
            Width = target.Width,
            Height = target.Height,
            IsFullscreen = isFullscreen,
            Opacity = opacity
        };
        _hooks.WindowPositioning.Invoke(ctx);
        if (ctx.Cancel) return false;

        target = new Win32.RECT
        {
            Left = ctx.Left,
            Top = ctx.Top,
            Right = ctx.Left + Math.Max(60, ctx.Width),
            Bottom = ctx.Top + Math.Max(50, ctx.Height)
        };
        opacity = Math.Clamp(ctx.Opacity, 0, 100);
        return true;
    }

    private static void RunAfterDelay(int ms, Action action)
    {
        var timer = new DispatcherTimer { Interval = TimeSpan.FromMilliseconds(ms) };
        timer.Tick += (_, _) =>
        {
            timer.Stop();
            action();
        };
        timer.Start();
    }

    public void CheckAliveWindows()
    {
        var deadIds = new List<string>();
        foreach (var (tileId, state) in _docked)
        {
            if (!Win32.IsWindow(state.Handle))
                deadIds.Add(tileId);
        }

        foreach (var id in deadIds)
        {
            CleanupEntry(id, restoreWindow: false);
            DockedWindowClosed?.Invoke(id);
        }
    }

    public void SyncAll(
        bool isOverlayOpen,
        int defaultHiddenOpacity,
        Dictionary<string, Win32.RECT> cellContentRects,
        Dictionary<string, int>? perTileHiddenOpacities = null,
        Dictionary<string, bool>? perTileVisibleWhenHidden = null,
        bool force = false)
    {
        _currentOverlayOpen = isOverlayOpen;
        _currentHiddenOpacity = defaultHiddenOpacity;

        CheckAliveWindows();

        foreach (var (tileId, state) in _docked)
        {
            if (state.BoardId != _activeBoardId)
            {
                if (!state.IsParkedForInactiveBoard)
                    ParkInactiveBoardWindow(state);
                continue;
            }

            bool visibleWhenHidden = perTileVisibleWhenHidden != null && perTileVisibleWhenHidden.TryGetValue(tileId, out var vis)
                ? vis
                : true;
            int tileOpacity = perTileHiddenOpacities != null && perTileHiddenOpacities.TryGetValue(tileId, out var op)
                ? op
                : defaultHiddenOpacity;
            int effectiveHiddenOpacity = visibleWhenHidden ? Math.Clamp(tileOpacity, 0, 100) : 0;

            if (!cellContentRects.TryGetValue(tileId, out var rect))
            {
                if (!isOverlayOpen && (!visibleWhenHidden || effectiveHiddenOpacity <= 0))
                {
                    state.CurrentTileHiddenOpacity = effectiveHiddenOpacity;
                    state.CurrentTileVisibleWhenHidden = visibleWhenHidden;
                    state.LastOverlayOpen = isOverlayOpen;
                    state.LastOpacity = effectiveHiddenOpacity;
                    state.LastVisibleWhenHidden = visibleWhenHidden;
                    ParkInactiveBoardWindow(state);
                }
                continue;
            }

            bool rectChanged = force || state.IsParkedForInactiveBoard || RectChanged(state.LastTargetRect, rect);
            bool modeChanged = force || state.LastOverlayOpen != isOverlayOpen;
            bool opacityChanged = force || (!isOverlayOpen && (state.LastOpacity != effectiveHiddenOpacity || state.LastVisibleWhenHidden != visibleWhenHidden));

            if (!rectChanged && !modeChanged && !opacityChanged)
                continue;

            if (rectChanged || modeChanged)
                state.RapidResizeFightCount = 0;

            state.CurrentTileHiddenOpacity = effectiveHiddenOpacity;
            state.CurrentTileVisibleWhenHidden = visibleWhenHidden;
            state.IsParkedForInactiveBoard = false;
            state.LastTargetRect = rect;
            state.LastOverlayOpen = isOverlayOpen;
            state.LastOpacity = isOverlayOpen ? 100 : effectiveHiddenOpacity;
            state.LastVisibleWhenHidden = visibleWhenHidden;

            if (isOverlayOpen)
                SyncOpenMode(state, rect);
            else if (!visibleWhenHidden)
                ParkInactiveBoardWindow(state);
            else
                SyncHiddenMode(state, rect, effectiveHiddenOpacity);
        }
    }

    private void SyncOpenMode(DockedState state, Win32.RECT rect)
    {
        RestoreDirectTransparency(state);

        if (Win32.GetWindowRect(state.Handle, out var curRect) && IsBorderlessFullscreen(state, curRect))
        {
            state.IsFullscreenConfined = true;
            if (state.IsScaledPreview)
            {
                EnterScaledPreview(state, rect, opacityPercent: 100);
                return;
            }
            state.IsParkedAntiOcclusion = false;
            state.ThumbnailHost?.HideHost();
            ApplyFullscreenClamp(state, rect, allowDwmFallback: true);
            return;
        }

        state.IsFullscreenConfined = false;

        int opacity = 100;
        if (!ApplyPositionHook(state, ref rect, isFullscreen: false, ref opacity))
            return;

        state.ThumbnailHost?.HideHost();
        LockNativeWindowsResize(state);

        if (!state.IsRegionClipped)
            RefreshShadowMargins(state);

        _isApplyingPos = true;
        try
        {
            state.IgnoreEventsUntilUtc = DateTime.UtcNow.AddMilliseconds(50);

            if (Win32.IsIconic(state.Handle) || Win32.IsZoomed(state.Handle))
                Win32.ShowWindow(state.Handle, Win32.SW_RESTORE);

            var adjusted = CompensateShadowMargins(state, rect);

            // SWP_NOSENDCHANGING bypasses WM_WINDOWPOSCHANGING / WM_GETMINMAXINFO so GridOverlay dictates exact size!
            Win32.SetWindowPosTopMostBelow(
                state.Handle,
                GetOpenModeInsertAfter(),
                adjusted.Left,
                adjusted.Top,
                Math.Max(60, adjusted.Width),
                Math.Max(50, adjusted.Height),
                Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW | Win32.SWP_NOSENDCHANGING);

            if (opacity < 100)
                ApplyDirectHiddenTransparency(state, opacity, clickThrough: false);
        }
        finally
        {
            _isApplyingPos = false;
        }

        // If the app STILL refused to shrink below its hardcoded size, hard-clip it strictly to cell bounds
        EnforceContainmentAfterPosition(state, rect, opacity);
    }

    private void SyncHiddenMode(DockedState state, Win32.RECT rect, int hiddenOpacity)
    {
        bool isFs = state.IsFullscreenConfined ||
                    (Win32.GetWindowRect(state.Handle, out var curRect) && IsBorderlessFullscreen(state, curRect));
        state.IsFullscreenConfined = isFs;

        int opacity = hiddenOpacity;
        if (!ApplyPositionHook(state, ref rect, isFullscreen: isFs, ref opacity))
            return;

        if (state.IsScaledPreview && !isFs)
        {
            ParkTopMost1Px(state);

            if (opacity > 0)
            {
                state.ThumbnailHost ??= new DwmThumbnailWindow();
                state.ThumbnailHost.AttachSource(state.Handle);
                state.ThumbnailHost.UpdateBoundsAndOpacity(rect.Left, rect.Top, rect.Width, rect.Height, opacity);
            }
            else
            {
                state.ThumbnailHost?.HideHost();
            }
            return;
        }

        state.ThumbnailHost?.HideHost();
        state.IsParkedAntiOcclusion = false;

        if (ApplyDirectHiddenTransparency(state, opacity, clickThrough: true))
        {
            _isApplyingPos = true;
            try
            {
                state.IgnoreEventsUntilUtc = DateTime.UtcNow.AddMilliseconds(120);
                var target = isFs ? rect : CompensateShadowMargins(state, rect);
                uint flags = Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW | Win32.SWP_NOSENDCHANGING;

                Win32.SetWindowPos(
                    state.Handle,
                    Win32.HWND_TOPMOST,
                    target.Left,
                    target.Top,
                    Math.Max(60, target.Width),
                    Math.Max(50, target.Height),
                    flags);
            }
            finally
            {
                _isApplyingPos = false;
            }

            EnforceContainmentAfterPosition(state, rect, opacity);
        }
        else
        {
            ParkTopMost1Px(state);
            if (opacity > 0)
            {
                state.ThumbnailHost ??= new DwmThumbnailWindow();
                state.ThumbnailHost.AttachSource(state.Handle);
                state.ThumbnailHost.UpdateBoundsAndOpacity(rect.Left, rect.Top, rect.Width, rect.Height, opacity);
            }
            else
            {
                state.ThumbnailHost?.HideHost();
            }
        }
    }

    private static bool ApplyDirectHiddenTransparency(DockedState state, int opacityPercent, bool clickThrough)
    {
        try
        {
            int curEx = Win32.GetWindowLong(state.Handle, Win32.GWL_EXSTYLE);
            int targetEx = curEx | Win32.WS_EX_LAYERED;
            if (clickThrough)
                targetEx |= Win32.WS_EX_TRANSPARENT | Win32.WS_EX_NOACTIVATE;
            else
                targetEx &= ~(Win32.WS_EX_TRANSPARENT | Win32.WS_EX_NOACTIVATE);

            Win32.SetWindowLong(state.Handle, Win32.GWL_EXSTYLE, targetEx);

            byte alpha = opacityPercent <= 0
                ? (byte)1
                : (byte)Math.Clamp((int)Math.Round(opacityPercent * 2.55), 2, 255);

            bool ok = Win32.SetLayeredWindowAttributes(state.Handle, 0, alpha, Win32.LWA_ALPHA);
            if (ok)
                state.IsDirectLayeredApplied = true;
            return ok;
        }
        catch
        {
            return false;
        }
    }

    private static void RestoreDirectTransparency(DockedState state)
    {
        if (!state.IsDirectLayeredApplied) return;
        state.IsDirectLayeredApplied = false;

        if (!Win32.IsWindow(state.Handle)) return;

        Win32.SetLayeredWindowAttributes(state.Handle, 0, 255, Win32.LWA_ALPHA);

        int curEx = Win32.GetWindowLong(state.Handle, Win32.GWL_EXSTYLE);
        curEx &= ~(Win32.WS_EX_TRANSPARENT | Win32.WS_EX_NOACTIVATE);
        if (!state.HadLayeredStyle)
            curEx &= ~Win32.WS_EX_LAYERED;
        Win32.SetWindowLong(state.Handle, Win32.GWL_EXSTYLE, curEx);
    }

    private void EnterScaledPreview(DockedState state, Win32.RECT rect, int opacityPercent)
    {
        ParkTopMost1Px(state);

        if (opacityPercent > 0)
        {
            state.ThumbnailHost ??= new DwmThumbnailWindow();
            state.ThumbnailHost.AttachSource(state.Handle);
            state.ThumbnailHost.UpdateBoundsAndOpacity(rect.Left, rect.Top, rect.Width, rect.Height, opacityPercent);
        }
        else
        {
            state.ThumbnailHost?.HideHost();
        }

        if (!state.IsScaledPreview)
        {
            state.IsScaledPreview = true;
            ScaledPreviewStateChanged?.Invoke(state.TileId, true);
        }

        if (_currentOverlayOpen)
            DockedWindowActivated?.Invoke(state.TileId);
    }

    private void ParkInactiveBoardWindow(DockedState state)
    {
        if (state.IsParkedForInactiveBoard) return;
        state.ThumbnailHost?.HideHost();
        ClearCellClipRegion(state);

        var rightmost = WinForms.Screen.AllScreens.OrderByDescending(s => s.Bounds.Right).First().Bounds;
        _isApplyingPos = true;
        try
        {
            state.IgnoreEventsUntilUtc = DateTime.UtcNow.AddMilliseconds(220);
            ApplyDirectHiddenTransparency(state, 0, clickThrough: true);
            Win32.SetWindowPos(
                state.Handle,
                Win32.HWND_BOTTOM,
                rightmost.Right + 100, rightmost.Top + 40, 0, 0,
                Win32.SWP_NOSIZE | Win32.SWP_NOACTIVATE | Win32.SWP_NOSENDCHANGING);
            state.IsParkedForInactiveBoard = true;
        }
        finally
        {
            _isApplyingPos = false;
        }
    }

    private void ParkTopMost1Px(DockedState state)
    {
        ClearCellClipRegion(state);
        var rightmost = WinForms.Screen.AllScreens
            .OrderByDescending(s => s.Bounds.Right)
            .First().Bounds;
        int parkX = rightmost.Right - 1;
        int parkY = rightmost.Top + 80;

        _isApplyingPos = true;
        try
        {
            state.IgnoreEventsUntilUtc = DateTime.UtcNow.AddMilliseconds(220);

            int curEx = Win32.GetWindowLong(state.Handle, Win32.GWL_EXSTYLE);
            int targetEx = curEx | Win32.WS_EX_LAYERED | Win32.WS_EX_TRANSPARENT | Win32.WS_EX_NOACTIVATE;
            Win32.SetWindowLong(state.Handle, Win32.GWL_EXSTYLE, targetEx);
            if (Win32.SetLayeredWindowAttributes(state.Handle, 0, 255, Win32.LWA_ALPHA))
                state.IsDirectLayeredApplied = true;

            Win32.SetWindowPos(
                state.Handle,
                Win32.HWND_TOPMOST,
                parkX, parkY, 0, 0,
                Win32.SWP_NOSIZE | Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW | Win32.SWP_NOSENDCHANGING);

            state.IsParkedAntiOcclusion = true;
        }
        finally
        {
            _isApplyingPos = false;
        }
    }

    public void BringDockedWindowToFront(string tileId)
    {
        if (!_docked.TryGetValue(tileId, out var state) || !Win32.IsWindow(state.Handle))
            return;

        if (state.BoardId != _activeBoardId || state.IsParkedForInactiveBoard)
            return;

        // NEVER pop a docked window out of its cell! If it's in scaled-preview fallback, keep it confined in the cell.
        if (state.IsScaledPreview || state.IsParkedAntiOcclusion)
            return;

        RestoreDirectTransparency(state);
        Win32.SetForegroundWindow(state.Handle);

        if (_currentOverlayOpen)
        {
            DockedWindowActivated?.Invoke(tileId);
            if (state.LastTargetRect != null)
            {
                EvaluateWindowBoundsAndFullscreen(state, fromHook: true);
                RunAfterDelay(55, () =>
                {
                    if (Win32.IsWindow(state.Handle) && state.BoardId == _activeBoardId && !state.IsParkedForInactiveBoard)
                        EvaluateWindowBoundsAndFullscreen(state, fromHook: false);
                });
            }
        }
    }

    public void UndockWindow(string tileId) => CleanupEntry(tileId, restoreWindow: true);

    public void UndockAll()
    {
        var keys = _docked.Keys.ToList();
        foreach (var key in keys)
            CleanupEntry(key, restoreWindow: true);
    }

    private static void LockNativeWindowsResize(DockedState state)
    {
        if (!Win32.IsWindow(state.Handle)) return;
        int curStyle = Win32.GetWindowLong(state.Handle, Win32.GWL_STYLE);
        int locked = curStyle & ~(Win32.WS_THICKFRAME | Win32.WS_MAXIMIZEBOX);
        if (locked != curStyle)
        {
            Win32.SetWindowLong(state.Handle, Win32.GWL_STYLE, locked);
            Win32.SetWindowPos(
                state.Handle, IntPtr.Zero, 0, 0, 0, 0,
                Win32.SWP_NOMOVE | Win32.SWP_NOSIZE | Win32.SWP_NOZORDER | Win32.SWP_NOACTIVATE | Win32.SWP_FRAMECHANGED);
        }
        state.IsNativeResizeLocked = true;

        // Disable SC_MOVE, SC_SIZE, SC_MAXIMIZE in the window's system menu to block native titlebar dragging & snapping
        IntPtr hMenu = Win32.GetSystemMenu(state.Handle, false);
        if (hMenu != IntPtr.Zero)
        {
            if (!state.IsSystemMenuLocked)
            {
                state.OrigMoveMenuState = Win32.GetMenuState(hMenu, Win32.SC_MOVE, Win32.MF_BYCOMMAND);
                state.OrigSizeMenuState = Win32.GetMenuState(hMenu, Win32.SC_SIZE, Win32.MF_BYCOMMAND);
                state.OrigMaximizeMenuState = Win32.GetMenuState(hMenu, Win32.SC_MAXIMIZE, Win32.MF_BYCOMMAND);
                state.IsSystemMenuLocked = true;
            }
            const uint disabledFlags = Win32.MF_BYCOMMAND | Win32.MF_GRAYED | Win32.MF_DISABLED;
            Win32.EnableMenuItem(hMenu, Win32.SC_MOVE, disabledFlags);
            Win32.EnableMenuItem(hMenu, Win32.SC_SIZE, disabledFlags);
            Win32.EnableMenuItem(hMenu, Win32.SC_MAXIMIZE, disabledFlags);
        }
    }

    private static void RestoreNativeWindowsResize(DockedState state)
    {
        if (!Win32.IsWindow(state.Handle)) return;

        if (state.IsNativeResizeLocked)
        {
            state.IsNativeResizeLocked = false;
            int curStyle = Win32.GetWindowLong(state.Handle, Win32.GWL_STYLE);
            int restoreMask = state.OriginalStyle & (Win32.WS_THICKFRAME | Win32.WS_MAXIMIZEBOX);
            Win32.SetWindowLong(state.Handle, Win32.GWL_STYLE, curStyle | restoreMask);
            Win32.SetWindowPos(
                state.Handle, IntPtr.Zero, 0, 0, 0, 0,
                Win32.SWP_NOMOVE | Win32.SWP_NOSIZE | Win32.SWP_NOZORDER | Win32.SWP_NOACTIVATE | Win32.SWP_FRAMECHANGED);
        }

        if (state.IsSystemMenuLocked)
        {
            state.IsSystemMenuLocked = false;
            IntPtr hMenu = Win32.GetSystemMenu(state.Handle, false);
            if (hMenu != IntPtr.Zero)
            {
                RestoreMenuItemState(hMenu, Win32.SC_MOVE, state.OrigMoveMenuState);
                RestoreMenuItemState(hMenu, Win32.SC_SIZE, state.OrigSizeMenuState);
                RestoreMenuItemState(hMenu, Win32.SC_MAXIMIZE, state.OrigMaximizeMenuState);
            }
        }
    }

    private static void RestoreMenuItemState(IntPtr hMenu, uint command, uint origState)
    {
        if (origState == uint.MaxValue) return;
        bool wasDisabled = (origState & (Win32.MF_GRAYED | Win32.MF_DISABLED)) != 0;
        Win32.EnableMenuItem(hMenu, command, Win32.MF_BYCOMMAND | (wasDisabled ? (Win32.MF_GRAYED | Win32.MF_DISABLED) : Win32.MF_ENABLED));
    }

    private void CleanupEntry(string tileId, bool restoreWindow)
    {
        if (!_docked.TryGetValue(tileId, out var state)) return;
        _docked.Remove(tileId);
        _byHwnd.Remove(state.Handle);

        if (state.ThumbnailHost != null)
        {
            state.ThumbnailHost.UnregisterThumbnail();
            state.ThumbnailHost.Close();
            state.ThumbnailHost.Dispose();
            state.ThumbnailHost = null;
        }

        if (restoreWindow && Win32.IsWindow(state.Handle))
        {
            ClearCellClipRegion(state);
            RestoreDirectTransparency(state);
            RestoreNativeWindowsResize(state);

            var insertAfter = state.WasTopMost ? Win32.HWND_TOPMOST : Win32.HWND_NOTOPMOST;
            Win32.SetWindowPos(
                state.Handle,
                insertAfter,
                state.OriginalRect.Left,
                state.OriginalRect.Top,
                Math.Max(200, state.OriginalRect.Width),
                Math.Max(150, state.OriginalRect.Height),
                Win32.SWP_NOACTIVATE | Win32.SWP_SHOWWINDOW);
        }
    }

    private static bool IsBorderlessFullscreen(DockedState state, Win32.RECT curRect)
    {
        int style = Win32.GetWindowLong(state.Handle, Win32.GWL_STYLE);
        bool hasCaption = (style & Win32.WS_CAPTION) == Win32.WS_CAPTION;

        var screen = WinForms.Screen.FromRectangle(
            new System.Drawing.Rectangle(curRect.Left, curRect.Top, Math.Max(1, curRect.Width), Math.Max(1, curRect.Height)));
        var mb = screen.Bounds;

        bool coversMonitor = curRect.Width >= mb.Width - 24 && curRect.Height >= mb.Height - 24;
        return coversMonitor || (state.OriginallyHadCaption && !hasCaption);
    }

    private static bool RectChanged(Win32.RECT? a, Win32.RECT b)
    {
        if (a == null) return true;
        var prev = a.Value;
        return Math.Abs(prev.Left - b.Left) > 2 ||
               Math.Abs(prev.Top - b.Top) > 2 ||
               Math.Abs(prev.Right - b.Right) > 2 ||
               Math.Abs(prev.Bottom - b.Bottom) > 2;
    }

    private static bool ApplyCellClipRegion(DockedState state, Win32.RECT cellRect)
    {
        if (!Win32.IsWindow(state.Handle) || !Win32.GetWindowRect(state.Handle, out var winRect))
            return false;

        int rgnLeft = Math.Max(0, cellRect.Left - winRect.Left);
        int rgnTop = Math.Max(0, cellRect.Top - winRect.Top);
        int rgnRight = Math.Max(rgnLeft + 1, cellRect.Right - winRect.Left);
        int rgnBottom = Math.Max(rgnTop + 1, cellRect.Bottom - winRect.Top);

        IntPtr hRgn = Win32.CreateRectRgn(rgnLeft, rgnTop, rgnRight, rgnBottom);
        if (hRgn == IntPtr.Zero)
            return false;

        int res = Win32.SetWindowRgn(state.Handle, hRgn, true);
        if (res == 0)
        {
            Win32.DeleteObject(hRgn);
            return false;
        }

        state.IsRegionClipped = true;
        return true;
    }

    private static void ClearCellClipRegion(DockedState state)
    {
        if (!state.IsRegionClipped) return;
        state.IsRegionClipped = false;
        if (Win32.IsWindow(state.Handle))
            Win32.SetWindowRgn(state.Handle, IntPtr.Zero, true);
    }

    private static void RefreshShadowMargins(DockedState state)
    {
        if (state.IsRegionClipped || !Win32.IsWindow(state.Handle)) return;

        if (Win32.GetWindowRect(state.Handle, out var winRect) &&
            Win32.DwmGetWindowAttribute(state.Handle, Win32.DWMWA_EXTENDED_FRAME_BOUNDS, out Win32.RECT extRect, Marshal.SizeOf<Win32.RECT>()) == 0)
        {
            state.ShadowLeft = Math.Clamp(extRect.Left - winRect.Left, 0, 16);
            state.ShadowTop = Math.Clamp(extRect.Top - winRect.Top, 0, 16);
            state.ShadowRight = Math.Clamp(winRect.Right - extRect.Right, 0, 16);
            state.ShadowBottom = Math.Clamp(winRect.Bottom - extRect.Bottom, 0, 16);
            state.HasCachedShadows = true;
        }
    }

    private static Win32.RECT GetUnclippedVisibleRect(DockedState state)
    {
        if (Win32.GetWindowRect(state.Handle, out var winRect))
        {
            if (state.HasCachedShadows)
            {
                return new Win32.RECT
                {
                    Left = winRect.Left + state.ShadowLeft,
                    Top = winRect.Top + state.ShadowTop,
                    Right = winRect.Right - state.ShadowRight,
                    Bottom = winRect.Bottom - state.ShadowBottom
                };
            }
            return winRect;
        }
        return GetVisibleRect(state.Handle);
    }

    private static Win32.RECT GetVisibleRect(IntPtr hwnd)
    {
        if (Win32.DwmGetWindowAttribute(hwnd, Win32.DWMWA_EXTENDED_FRAME_BOUNDS, out Win32.RECT extRect, Marshal.SizeOf<Win32.RECT>()) == 0)
            return extRect;

        Win32.GetWindowRect(hwnd, out var rect);
        return rect;
    }

    private static Win32.RECT CompensateShadowMargins(DockedState state, Win32.RECT target)
    {
        if (!state.HasCachedShadows && !state.IsRegionClipped)
            RefreshShadowMargins(state);

        if (state.HasCachedShadows)
        {
            return new Win32.RECT
            {
                Left = target.Left - state.ShadowLeft,
                Top = target.Top - state.ShadowTop,
                Right = target.Right + state.ShadowRight,
                Bottom = target.Bottom + state.ShadowBottom
            };
        }

        return target;
    }

    public void Dispose()
    {
        if (_locationHook != IntPtr.Zero)
            Win32.UnhookWinEvent(_locationHook);
        if (_foregroundHook != IntPtr.Zero)
            Win32.UnhookWinEvent(_foregroundHook);
        if (_moveSizeHook != IntPtr.Zero)
            Win32.UnhookWinEvent(_moveSizeHook);
        UndockAll();
    }
}
