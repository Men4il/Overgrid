using System.Windows;

namespace GridOverlay.PluginSdk;

public enum DockEdge
{
    Top,
    Bottom,
    Left,
    Right
}

public enum UiSlot
{
    DockBarStart,
    DockBarEnd,
    OverlayBackground,
    OverlayForeground
}

public sealed class PluginManifest
{
    public const string CurrentApiVersion = "2.0";

    public string Id { get; set; } = string.Empty;
    public string Name { get; set; } = string.Empty;
    public string Version { get; set; } = "1.0.0";
    public string ApiVersion { get; set; } = CurrentApiVersion;
    public string Author { get; set; } = "Unknown";
    public string Description { get; set; } = string.Empty;

    /// <summary>
    /// "theme" (zero-code), "widget", "logic", or "bundle"
    /// </summary>
    public string Kind { get; set; } = "logic";

    public string? EntryAssembly { get; set; }
    public string? EntryType { get; set; }
    public string? ThemeFile { get; set; }

    public List<string> ActivationEvents { get; set; } = new();
    public List<string> Capabilities { get; set; } = new();
    public List<string> ExclusiveSlots { get; set; } = new();
    public List<string> ConflictsWith { get; set; } = new();
}

public sealed class PluginScope : IDisposable
{
    private readonly List<IDisposable> _disposables = new();
    private bool _disposed;

    public void Add(IDisposable disposable)
    {
        if (_disposed)
        {
            disposable.Dispose();
            return;
        }
        _disposables.Add(disposable);
    }

    public void Add(Action onDispose) => Add(new ActionDisposable(onDispose));

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;
        for (int i = _disposables.Count - 1; i >= 0; i--)
        {
            try { _disposables[i].Dispose(); } catch { }
        }
        _disposables.Clear();
    }

    private sealed class ActionDisposable(Action action) : IDisposable
    {
        private Action? _action = action;
        public void Dispose() => Interlocked.Exchange(ref _action, null)?.Invoke();
    }
}

public sealed class TileSnapshot
{
    public string Id { get; init; } = string.Empty;
    public string Title { get; init; } = string.Empty;
    public string Kind { get; init; } = string.Empty;
    public string? PluginWidgetTypeId { get; init; }
    public bool IsFreePositioned { get; init; }
    public bool AnchorToScreen { get; init; }
    public double X { get; init; }
    public double Y { get; init; }
    public double Width { get; init; }
    public double Height { get; init; }
    public IntPtr WindowHandle { get; init; }
    public string? ProcessName { get; init; }
}

public sealed class BoardSnapshot
{
    public string Id { get; init; } = string.Empty;
    public string Name { get; init; } = string.Empty;
    public bool IsBoardMode { get; init; }
    public int GridColumns { get; init; }
    public int GridRows { get; init; }
    public int TileCount { get; init; }
}

public sealed class WidgetDefinition
{
    public required string TypeId { get; init; }
    public required string DisplayName { get; init; }
    public string Icon { get; init; } = "🧩";
    public double DefaultWidth { get; init; } = 320;
    public double DefaultHeight { get; init; } = 220;
    public required Func<IDictionary<string, string>, Action, UIElement> CreateView { get; init; }
}

public sealed class TileHeaderActionDefinition
{
    public required string Id { get; init; }
    public required string Icon { get; init; }
    public string Tooltip { get; init; } = string.Empty;
    public bool ForWindows { get; init; } = true;
    public bool ForWidgets { get; init; } = true;
    public required Action<TileSnapshot> OnClick { get; init; }
}

public interface IThemeService
{
    IDisposable PushTokenOverrides(IDictionary<string, string> tokenHexMap, int priority = 100);
    IDisposable PushResourceDictionary(ResourceDictionary dictionary, int priority = 100);
}

public interface IUIService
{
    IDisposable RegisterWidget(WidgetDefinition widget);
    IDisposable AddSlotElement(UiSlot slot, Func<UIElement> elementFactory);
    IDisposable AddTileHeaderAction(TileHeaderActionDefinition action);
    IDisposable AddTrayMenuItem(string text, Action onClick);
    void ShowStatusHint(string message);
    void ShowNotification(string title, string message);
    void RequestUiRefresh();
}

public interface IBoardService
{
    BoardSnapshot ActiveBoard { get; }
    IReadOnlyList<BoardSnapshot> GetBoards();
    bool SwitchBoard(string boardIdOrName);
    BoardSnapshot CreateBoard(string name, bool switchToIt = true);
}

public interface IWindowService
{
    IReadOnlyList<TileSnapshot> GetActiveTiles();
    void SetOverlayOpen(bool open);
    bool IsOverlayOpen { get; }
    int HiddenOpacity { get; set; }
    DockEdge DockBarEdge { get; set; }
    bool DockBarAutoHide { get; set; }
    void BringAllTilesIntoScreen();
}

public interface IHotkeyService
{
    IDisposable RegisterHotkey(uint modifiers, uint virtualKey, Action callback);
}

public interface IPluginStorage
{
    string PluginDataDirectory { get; }
    T Load<T>(string fileName = "settings.json") where T : new();
    void Save<T>(T data, string fileName = "settings.json");
}

public interface IPluginLogger
{
    void Info(string message);
    void Warn(string message);
    void Error(string message, Exception? ex = null);
}

public interface IPluginContext
{
    PluginManifest Manifest { get; }
    PluginScope Scope { get; }
    IThemeService Theme { get; }
    IUIService UI { get; }
    IHookPipeline Hooks { get; }
    IBoardService Boards { get; }
    IWindowService Windows { get; }
    IHotkeyService Hotkeys { get; }
    IPluginStorage Storage { get; }
    IPluginLogger Logger { get; }
}

public interface IGridOverlayPlugin
{
    void Initialize(IPluginContext context);
    void Shutdown();
}
