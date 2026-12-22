using GridOverlay.PluginSdk;

namespace GridOverlay.Plugins;

public sealed class HostHookEvent<TContext> : IHookEvent<TContext> where TContext : CancelableHookContext
{
    private sealed record Entry(string PluginId, int Priority, int PluginOrder, Action<TContext> Handler);

    private readonly List<Entry> _entries = new();
    private readonly Func<string, int> _getPluginOrder;
    private readonly Action<string, Exception> _onPluginFault;

    public HostHookEvent(Func<string, int> getPluginOrder, Action<string, Exception> onPluginFault)
    {
        _getPluginOrder = getPluginOrder;
        _onPluginFault = onPluginFault;
    }

    public bool HasSubscribers => _entries.Count > 0;

    public IDisposable Register(int priority, Action<TContext> handler)
        => RegisterForPlugin("core", priority, handler);

    public IDisposable RegisterForPlugin(string pluginId, int priority, Action<TContext> handler)
    {
        var entry = new Entry(pluginId, priority, _getPluginOrder(pluginId), handler);
        _entries.Add(entry);
        Sort();
        return new Unsub(() => _entries.Remove(entry));
    }

    public void Reorder()
    {
        for (int i = 0; i < _entries.Count; i++)
        {
            var e = _entries[i];
            _entries[i] = e with { PluginOrder = _getPluginOrder(e.PluginId) };
        }
        Sort();
    }

    private void Sort()
    {
        _entries.Sort((a, b) =>
        {
            int cmp = a.Priority.CompareTo(b.Priority);
            return cmp != 0 ? cmp : a.PluginOrder.CompareTo(b.PluginOrder);
        });
    }

    public void Invoke(TContext context)
    {
        if (_entries.Count == 0) return;

        // Snapshot to tolerate plugin self-unsubscribing or circuit-breaker disabling during invoke
        var snapshot = _entries.ToArray();
        foreach (var entry in snapshot)
        {
            try
            {
                entry.Handler(context);
            }
            catch (Exception ex)
            {
                _onPluginFault(entry.PluginId, ex);
            }
            if (context.Cancel) break;
        }
    }

    private sealed class Unsub(Action action) : IDisposable
    {
        private Action? _action = action;
        public void Dispose() => Interlocked.Exchange(ref _action, null)?.Invoke();
    }
}

public sealed class HostHookPipeline : IHookPipeline
{
    public HostHookEvent<OverlayToggleContext> OverlayToggling { get; }
    public HostHookEvent<TileMoveContext> TileMoving { get; }
    public HostHookEvent<TileResizeContext> TileResizing { get; }
    public HostHookEvent<WindowDockContext> WindowDocking { get; }
    public HostHookEvent<WindowPositionContext> WindowPositioning { get; }
    public HostHookEvent<BoardSwitchContext> BoardSwitching { get; }
    public HostHookEvent<DockBarVisibilityContext> DockBarVisibilityChanging { get; }

    IHookEvent<OverlayToggleContext> IHookPipeline.OnOverlayToggling => OverlayToggling;
    IHookEvent<TileMoveContext> IHookPipeline.OnTileMoving => TileMoving;
    IHookEvent<TileResizeContext> IHookPipeline.OnTileResizing => TileResizing;
    IHookEvent<WindowDockContext> IHookPipeline.OnWindowDocking => WindowDocking;
    IHookEvent<WindowPositionContext> IHookPipeline.OnWindowPositioning => WindowPositioning;
    IHookEvent<BoardSwitchContext> IHookPipeline.OnBoardSwitching => BoardSwitching;
    IHookEvent<DockBarVisibilityContext> IHookPipeline.OnDockBarVisibilityChanging => DockBarVisibilityChanging;

    public HostHookPipeline(Func<string, int> getPluginOrder, Action<string, Exception> onPluginFault)
    {
        OverlayToggling = new(getPluginOrder, onPluginFault);
        TileMoving = new(getPluginOrder, onPluginFault);
        TileResizing = new(getPluginOrder, onPluginFault);
        WindowDocking = new(getPluginOrder, onPluginFault);
        WindowPositioning = new(getPluginOrder, onPluginFault);
        BoardSwitching = new(getPluginOrder, onPluginFault);
        DockBarVisibilityChanging = new(getPluginOrder, onPluginFault);
    }

    public IHookPipeline CreateScopedView(string pluginId) => new ScopedHookPipeline(this, pluginId);

    public void ReorderAll()
    {
        OverlayToggling.Reorder();
        TileMoving.Reorder();
        TileResizing.Reorder();
        WindowDocking.Reorder();
        WindowPositioning.Reorder();
        BoardSwitching.Reorder();
        DockBarVisibilityChanging.Reorder();
    }

    private sealed class ScopedHookPipeline(HostHookPipeline root, string pluginId) : IHookPipeline
    {
        public IHookEvent<OverlayToggleContext> OnOverlayToggling => new ScopedEvent<OverlayToggleContext>(root.OverlayToggling, pluginId);
        public IHookEvent<TileMoveContext> OnTileMoving => new ScopedEvent<TileMoveContext>(root.TileMoving, pluginId);
        public IHookEvent<TileResizeContext> OnTileResizing => new ScopedEvent<TileResizeContext>(root.TileResizing, pluginId);
        public IHookEvent<WindowDockContext> OnWindowDocking => new ScopedEvent<WindowDockContext>(root.WindowDocking, pluginId);
        public IHookEvent<WindowPositionContext> OnWindowPositioning => new ScopedEvent<WindowPositionContext>(root.WindowPositioning, pluginId);
        public IHookEvent<BoardSwitchContext> OnBoardSwitching => new ScopedEvent<BoardSwitchContext>(root.BoardSwitching, pluginId);
        public IHookEvent<DockBarVisibilityContext> OnDockBarVisibilityChanging => new ScopedEvent<DockBarVisibilityContext>(root.DockBarVisibilityChanging, pluginId);
    }

    private sealed class ScopedEvent<TContext>(HostHookEvent<TContext> target, string pluginId) : IHookEvent<TContext>
        where TContext : CancelableHookContext
    {
        public bool HasSubscribers => target.HasSubscribers;
        public IDisposable Register(int priority, Action<TContext> handler)
            => target.RegisterForPlugin(pluginId, priority, handler);
    }
}
