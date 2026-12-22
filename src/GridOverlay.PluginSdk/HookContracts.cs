namespace GridOverlay.PluginSdk;

public abstract class CancelableHookContext
{
    public bool Cancel { get; set; }
}

public sealed class OverlayToggleContext : CancelableHookContext
{
    public bool TargetOpen { get; set; }
    public int HiddenOpacity { get; set; }
}

public sealed class TileMoveContext : CancelableHookContext
{
    public required TileSnapshot Tile { get; init; }
    public double ProposedX { get; set; }
    public double ProposedY { get; set; }
    public bool AnchorToScreen { get; set; }
}

public sealed class TileResizeContext : CancelableHookContext
{
    public required TileSnapshot Tile { get; init; }
    public double ProposedWidth { get; set; }
    public double ProposedHeight { get; set; }
    public bool IsShiftPressed { get; init; }
}

public sealed class WindowDockContext : CancelableHookContext
{
    public required TileSnapshot Tile { get; init; }
    public IntPtr WindowHandle { get; init; }
    public string ProcessName { get; init; } = string.Empty;
    public string Title { get; init; } = string.Empty;
}

public sealed class WindowPositionContext : CancelableHookContext
{
    public required TileSnapshot Tile { get; init; }
    public IntPtr WindowHandle { get; init; }
    public int Left { get; set; }
    public int Top { get; set; }
    public int Width { get; set; }
    public int Height { get; set; }
    public bool IsFullscreen { get; init; }
    public int Opacity { get; set; }
}

public sealed class BoardSwitchContext : CancelableHookContext
{
    public required BoardSnapshot FromBoard { get; init; }
    public required BoardSnapshot ToBoard { get; init; }
}

public sealed class DockBarVisibilityContext : CancelableHookContext
{
    public bool IsVisible { get; set; }
    public DockEdge Edge { get; init; }
}

public interface IHookEvent<TContext>
{
    bool HasSubscribers { get; }
    IDisposable Register(int priority, Action<TContext> handler);
}

public interface IHookPipeline
{
    IHookEvent<OverlayToggleContext> OnOverlayToggling { get; }
    IHookEvent<TileMoveContext> OnTileMoving { get; }
    IHookEvent<TileResizeContext> OnTileResizing { get; }
    IHookEvent<WindowDockContext> OnWindowDocking { get; }
    IHookEvent<WindowPositionContext> OnWindowPositioning { get; }
    IHookEvent<BoardSwitchContext> OnBoardSwitching { get; }
    IHookEvent<DockBarVisibilityContext> OnDockBarVisibilityChanging { get; }
}
