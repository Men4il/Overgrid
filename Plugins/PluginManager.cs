using System.IO;
using System.IO.Compression;
using System.Text.Json;
using System.Windows;
using GridOverlay.PluginSdk;

namespace GridOverlay.Plugins;

public enum PluginStatus
{
    Disabled,
    Active,
    Faulted
}

public sealed class InstalledPluginRecord
{
    public required PluginManifest Manifest { get; init; }
    public required string DirectoryPath { get; init; }
    public PluginStatus Status { get; set; } = PluginStatus.Disabled;
    public string? ErrorMessage { get; set; }
    public int FaultCount { get; set; }
    public List<string> ActiveConflicts { get; } = new();

    internal PluginLoadContext? LoadContext { get; set; }
    internal IGridOverlayPlugin? Instance { get; set; }
    internal PluginScope? Scope { get; set; }
}

public sealed record RegisteredWidgetEntry(string PluginId, string QualifiedTypeId, WidgetDefinition Definition);
public sealed record RegisteredSlotEntry(string PluginId, UiSlot Slot, Func<UIElement> Factory);
public sealed record RegisteredTileActionEntry(string PluginId, TileHeaderActionDefinition Definition);
public sealed record RegisteredTrayItemEntry(string PluginId, string Text, Action OnClick);

public sealed class PluginManager : IDisposable
{
    private const int CircuitBreakerThreshold = 5;

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNameCaseInsensitive = true,
        WriteIndented = true
    };

    public static readonly string PluginsRootDir = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "GridOverlay",
        "plugins");

    public static readonly string PluginDataRootDir = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "GridOverlay",
        "plugins-data");

    private readonly List<InstalledPluginRecord> _plugins = new();
    private readonly List<string> _priorityOrder = new();
    private readonly List<RegisteredWidgetEntry> _widgets = new();
    private readonly List<RegisteredSlotEntry> _slotElements = new();
    private readonly List<RegisteredTileActionEntry> _tileActions = new();
    private readonly List<RegisteredTrayItemEntry> _trayItems = new();

    private readonly IBoardService _boardService;
    private readonly IWindowService _windowService;
    private readonly IHotkeyService _hotkeyService;
    private readonly Action<string> _showStatusHint;
    private readonly Action<string, string, string> _showNotification;
    private readonly Action _requestUiRefresh;
    private readonly Action _onPluginsStateChanged;

    public HostHookPipeline Hooks { get; }
    public HostThemeService Theme { get; }
    public bool IsSafeMode { get; }

    public IReadOnlyList<InstalledPluginRecord> Plugins => _plugins;
    public IReadOnlyList<RegisteredWidgetEntry> RegisteredWidgets => _widgets;
    public IReadOnlyList<RegisteredTileActionEntry> RegisteredTileActions => _tileActions;
    public IReadOnlyList<RegisteredTrayItemEntry> RegisteredTrayItems => _trayItems;

    public PluginManager(
        bool safeMode,
        IBoardService boardService,
        IWindowService windowService,
        IHotkeyService hotkeyService,
        Action<string> showStatusHint,
        Action<string, string, string> showNotification,
        Action requestUiRefresh,
        Action onPluginsStateChanged)
    {
        IsSafeMode = safeMode;
        _boardService = boardService;
        _windowService = windowService;
        _hotkeyService = hotkeyService;
        _showStatusHint = showStatusHint;
        _showNotification = showNotification;
        _requestUiRefresh = requestUiRefresh;
        _onPluginsStateChanged = onPluginsStateChanged;

        Directory.CreateDirectory(PluginsRootDir);
        Directory.CreateDirectory(PluginDataRootDir);

        Hooks = new HostHookPipeline(GetPluginOrder, OnPluginFault);
        Theme = new HostThemeService(GetPluginOrder);
    }

    public IEnumerable<RegisteredSlotEntry> GetSlotElements(UiSlot slot) =>
        _slotElements.Where(e => e.Slot == slot);

    public RegisteredWidgetEntry? FindWidget(string? qualifiedTypeId) =>
        string.IsNullOrWhiteSpace(qualifiedTypeId)
            ? null
            : _widgets.FirstOrDefault(w => string.Equals(w.QualifiedTypeId, qualifiedTypeId, StringComparison.OrdinalIgnoreCase));

    public int GetPluginOrder(string pluginId)
    {
        int idx = _priorityOrder.FindIndex(id => string.Equals(id, pluginId, StringComparison.OrdinalIgnoreCase));
        return idx >= 0 ? idx : 1000;
    }

    public List<string> GetEnabledIds() =>
        _plugins.Where(p => p.Status == PluginStatus.Active).Select(p => p.Manifest.Id).ToList();

    public List<string> GetPriorityOrderSnapshot() => _priorityOrder.ToList();

    public void DiscoverAndRestore(IEnumerable<string> enabledIds, IEnumerable<string> priorityOrder)
    {
        _priorityOrder.Clear();
        _priorityOrder.AddRange(priorityOrder.Distinct(StringComparer.OrdinalIgnoreCase));

        DiscoverPlugins();

        if (IsSafeMode)
        {
            _showStatusHint("Безопасный режим: плагины отключены");
            return;
        }

        var enabledSet = new HashSet<string>(enabledIds, StringComparer.OrdinalIgnoreCase);
        // Enable in deterministic priority order
        foreach (var rec in _plugins.OrderBy(p => GetPluginOrder(p.Manifest.Id)))
        {
            if (enabledSet.Contains(rec.Manifest.Id))
                EnablePlugin(rec.Manifest.Id, notifyUi: false);
        }

        RecomputeConflicts();
        _requestUiRefresh();
    }

    public void DiscoverPlugins()
    {
        Directory.CreateDirectory(PluginsRootDir);

        var knownIds = _plugins.Select(p => p.Manifest.Id).ToHashSet(StringComparer.OrdinalIgnoreCase);

        foreach (var dir in Directory.GetDirectories(PluginsRootDir))
        {
            var pendingMarker = Path.Combine(dir, ".pending-delete");
            if (File.Exists(pendingMarker))
            {
                try { Directory.Delete(dir, recursive: true); } catch { }
                continue;
            }

            var manifestPath = Path.Combine(dir, "plugin.json");
            if (!File.Exists(manifestPath)) continue;

            try
            {
                var manifest = JsonSerializer.Deserialize<PluginManifest>(File.ReadAllText(manifestPath), JsonOptions);
                if (manifest == null || string.IsNullOrWhiteSpace(manifest.Id)) continue;
                if (knownIds.Contains(manifest.Id)) continue;

                if (string.IsNullOrWhiteSpace(manifest.Name))
                    manifest.Name = manifest.Id;

                _plugins.Add(new InstalledPluginRecord
                {
                    Manifest = manifest,
                    DirectoryPath = dir,
                    Status = PluginStatus.Disabled
                });
                knownIds.Add(manifest.Id);

                if (!_priorityOrder.Any(x => string.Equals(x, manifest.Id, StringComparison.OrdinalIgnoreCase)))
                    _priorityOrder.Add(manifest.Id);
            }
            catch
            {
                // Skip invalid plugin folder
            }
        }

        SortPluginListByPriority();
        RecomputeConflicts();
    }

    /// <summary>
    /// Installs a plugin from a .zip / .goplugin archive or a directory containing plugin.json.
    /// </summary>
    public (bool Success, string Message, InstalledPluginRecord? Record) InstallFromPath(string path)
    {
        try
        {
            string? tempExtractDir = null;
            string sourceDir;

            if (File.Exists(path) && (path.EndsWith(".zip", StringComparison.OrdinalIgnoreCase) ||
                                      path.EndsWith(".goplugin", StringComparison.OrdinalIgnoreCase)))
            {
                tempExtractDir = Path.Combine(Path.GetTempPath(), "GridOverlay_PluginInstall_" + Guid.NewGuid().ToString("N"));
                ZipFile.ExtractToDirectory(path, tempExtractDir, overwriteFiles: true);
                sourceDir = FindManifestDirectory(tempExtractDir) ?? tempExtractDir;
            }
            else if (File.Exists(path) && Path.GetFileName(path).Equals("plugin.json", StringComparison.OrdinalIgnoreCase))
            {
                sourceDir = Path.GetDirectoryName(path)!;
            }
            else if (Directory.Exists(path))
            {
                sourceDir = FindManifestDirectory(path) ?? path;
            }
            else
            {
                return (false, "Выберите файл .goplugin / .zip или папку с plugin.json.", null);
            }

            try
            {
                var manifestFile = Path.Combine(sourceDir, "plugin.json");
                if (!File.Exists(manifestFile))
                    return (false, "В архиве или папке не найден файл plugin.json.", null);

                var manifest = JsonSerializer.Deserialize<PluginManifest>(File.ReadAllText(manifestFile), JsonOptions);
                if (manifest == null || string.IsNullOrWhiteSpace(manifest.Id))
                    return (false, "Некорректный plugin.json: отсутствует обязательное поле id.", null);

                // Validate API major version
                string apiMajor = (manifest.ApiVersion ?? "2.0").Split('.')[0];
                string hostMajor = PluginManifest.CurrentApiVersion.Split('.')[0];
                if (!string.Equals(apiMajor, hostMajor, StringComparison.Ordinal))
                    return (false, $"Несовместимая версия SDK API ({manifest.ApiVersion}, требуется {hostMajor}.x).", null);

                // Sanitize folder name from plugin id
                string safeFolder = string.Concat(manifest.Id.Select(ch => char.IsLetterOrDigit(ch) || ch is '.' or '-' or '_' ? ch : '_'));
                string targetDir = Path.Combine(PluginsRootDir, safeFolder);

                bool isSameFolder = string.Equals(
                    Path.GetFullPath(sourceDir).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar),
                    Path.GetFullPath(targetDir).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar),
                    StringComparison.OrdinalIgnoreCase);

                // If plugin with same ID already exists, disable & unload it first before overwriting files
                var existing = _plugins.FirstOrDefault(p => string.Equals(p.Manifest.Id, manifest.Id, StringComparison.OrdinalIgnoreCase));
                bool wasActive = existing?.Status == PluginStatus.Active;
                string? previousDir = existing?.DirectoryPath;
                if (existing != null)
                {
                    DisablePlugin(existing.Manifest.Id, notifyUi: false);
                    _plugins.Remove(existing);
                }

                GC.Collect();
                GC.WaitForPendingFinalizers();

                if (!isSameFolder)
                {
                    if (!string.IsNullOrWhiteSpace(previousDir) &&
                        !string.Equals(previousDir, targetDir, StringComparison.OrdinalIgnoreCase) &&
                        Directory.Exists(previousDir))
                    {
                        TryDeleteOrMarkPending(previousDir);
                    }

                    if (Directory.Exists(targetDir))
                    {
                        if (!TryDeleteOrMarkPending(targetDir))
                        {
                            // Locked native DLL (e.g. WebView2Loader.dll) still held by process — install into a fresh sibling folder
                            targetDir = Path.Combine(PluginsRootDir, $"{safeFolder}_{Guid.NewGuid().ToString("N")[..8]}");
                        }
                    }

                    CopyDirectory(sourceDir, targetDir);
                }

                var record = new InstalledPluginRecord
                {
                    Manifest = manifest,
                    DirectoryPath = targetDir,
                    Status = PluginStatus.Disabled
                };
                _plugins.Add(record);

                if (!_priorityOrder.Any(x => string.Equals(x, manifest.Id, StringComparison.OrdinalIgnoreCase)))
                    _priorityOrder.Add(manifest.Id);

                SortPluginListByPriority();
                RecomputeConflicts();

                if (wasActive)
                    EnablePlugin(manifest.Id, notifyUi: false);

                _onPluginsStateChanged();
                _requestUiRefresh();

                return (true, $"Плагин «{manifest.Name}» ({manifest.Version}) успешно загружен.", record);
            }
            finally
            {
                if (tempExtractDir != null && Directory.Exists(tempExtractDir))
                {
                    try { Directory.Delete(tempExtractDir, recursive: true); } catch { }
                }
            }
        }
        catch (Exception ex)
        {
            return (false, $"Ошибка установки плагина: {ex.Message}", null);
        }
    }

    public bool EnablePlugin(string pluginId, bool notifyUi = true)
    {
        var rec = _plugins.FirstOrDefault(p => string.Equals(p.Manifest.Id, pluginId, StringComparison.OrdinalIgnoreCase));
        if (rec == null) return false;
        if (rec.Status == PluginStatus.Active) return true;

        rec.ErrorMessage = null;
        rec.FaultCount = 0;

        var scope = new PluginScope();
        rec.Scope = scope;

        try
        {
            // 1. Optional Zero-Code Theme File (theme.json or theme.xaml)
            string? themeFile = rec.Manifest.ThemeFile;
            if (string.IsNullOrWhiteSpace(themeFile))
            {
                if (File.Exists(Path.Combine(rec.DirectoryPath, "theme.xaml")))
                    themeFile = "theme.xaml";
                else if (File.Exists(Path.Combine(rec.DirectoryPath, "theme.json")))
                    themeFile = "theme.json";
            }

            if (!string.IsNullOrWhiteSpace(themeFile))
            {
                var fullThemePath = Path.Combine(rec.DirectoryPath, themeFile);
                var themeDisp = Theme.LoadThemeFile(rec.Manifest.Id, fullThemePath, priority: 50);
                if (themeDisp != null)
                    scope.Add(themeDisp);
            }

            // 2. Optional Managed C# Entry Assembly (isolated collectible AssemblyLoadContext)
            if (!string.IsNullOrWhiteSpace(rec.Manifest.EntryAssembly))
            {
                string dllPath = Path.Combine(rec.DirectoryPath, rec.Manifest.EntryAssembly);
                if (!File.Exists(dllPath))
                    throw new FileNotFoundException($"Сборка плагина не найдена: {rec.Manifest.EntryAssembly}");

                var alc = new PluginLoadContext(dllPath);
                rec.LoadContext = alc;

                var asm = alc.LoadFromAssemblyPath(dllPath);
                Type? pluginType = !string.IsNullOrWhiteSpace(rec.Manifest.EntryType)
                    ? asm.GetType(rec.Manifest.EntryType)
                    : asm.GetTypes().FirstOrDefault(t => typeof(IGridOverlayPlugin).IsAssignableFrom(t) && !t.IsAbstract && !t.IsInterface);

                if (pluginType == null)
                    throw new InvalidOperationException("В сборке не найден класс, реализующий IGridOverlayPlugin.");

                var instance = (IGridOverlayPlugin?)Activator.CreateInstance(pluginType)
                    ?? throw new InvalidOperationException($"Не удалось создать экземпляр {pluginType.FullName}.");

                rec.Instance = instance;

                var context = new HostPluginContext(
                    rec.Manifest,
                    scope,
                    Theme.CreateScopedView(rec.Manifest.Id),
                    new ScopedUIService(this, rec.Manifest.Id),
                    Hooks.CreateScopedView(rec.Manifest.Id),
                    _boardService,
                    _windowService,
                    _hotkeyService,
                    new FilePluginStorage(Path.Combine(PluginDataRootDir, SanitizeId(rec.Manifest.Id))),
                    new ConsolePluginLogger(rec.Manifest.Id, _showStatusHint));

                instance.Initialize(context);
            }

            rec.Status = PluginStatus.Active;
            RecomputeConflicts();

            if (notifyUi)
            {
                _onPluginsStateChanged();
                _requestUiRefresh();
            }
            return true;
        }
        catch (Exception ex)
        {
            rec.Status = PluginStatus.Faulted;
            rec.ErrorMessage = ex.Message;
            CleanupPluginRuntime(rec);
            RecomputeConflicts();

            if (notifyUi)
            {
                _showStatusHint($"Ошибка плагина {rec.Manifest.Name}: {ex.Message}");
                _onPluginsStateChanged();
                _requestUiRefresh();
            }
            return false;
        }
    }

    public void DisablePlugin(string pluginId, bool notifyUi = true)
    {
        var rec = _plugins.FirstOrDefault(p => string.Equals(p.Manifest.Id, pluginId, StringComparison.OrdinalIgnoreCase));
        if (rec == null) return;

        CleanupPluginRuntime(rec);
        rec.Status = PluginStatus.Disabled;
        rec.ErrorMessage = null;
        rec.FaultCount = 0;

        RecomputeConflicts();

        if (notifyUi)
        {
            _onPluginsStateChanged();
            _requestUiRefresh();
        }
    }

    public void MovePriority(string pluginId, int delta)
    {
        int idx = _priorityOrder.FindIndex(id => string.Equals(id, pluginId, StringComparison.OrdinalIgnoreCase));
        if (idx < 0) return;

        int next = Math.Clamp(idx + delta, 0, _priorityOrder.Count - 1);
        if (next == idx) return;

        var id = _priorityOrder[idx];
        _priorityOrder.RemoveAt(idx);
        _priorityOrder.Insert(next, id);

        SortPluginListByPriority();
        Hooks.ReorderAll();
        Theme.ReorderAndReapply();
        _onPluginsStateChanged();
        _requestUiRefresh();
    }

    public void ResetAllPlugins(bool deleteInstalledFiles = false)
    {
        foreach (var rec in _plugins.ToList())
        {
            CleanupPluginRuntime(rec);
            rec.Status = PluginStatus.Disabled;
            rec.ErrorMessage = null;
            rec.FaultCount = 0;
        }

        _widgets.Clear();
        _slotElements.Clear();
        _tileActions.Clear();
        _trayItems.Clear();
        Theme.ClearAllPluginLayers();

        if (deleteInstalledFiles)
        {
            _plugins.Clear();
            _priorityOrder.Clear();

            GC.Collect();
            GC.WaitForPendingFinalizers();

            TryCleanDirectory(PluginsRootDir);
            TryCleanDirectory(PluginDataRootDir);
        }

        RecomputeConflicts();
        _onPluginsStateChanged();
        _requestUiRefresh();
        _showStatusHint(deleteInstalledFiles
            ? "Все плагины отключены и удалены"
            : "Все плагины сброшены и отключены");
    }

    private void OnPluginFault(string pluginId, Exception ex)
    {
        var rec = _plugins.FirstOrDefault(p => string.Equals(p.Manifest.Id, pluginId, StringComparison.OrdinalIgnoreCase));
        if (rec == null) return;

        rec.FaultCount++;
        rec.ErrorMessage = ex.Message;

        if (rec.FaultCount >= CircuitBreakerThreshold)
        {
            CleanupPluginRuntime(rec);
            rec.Status = PluginStatus.Faulted;
            rec.ErrorMessage = $"Автоотключён после {CircuitBreakerThreshold} ошибок: {ex.Message}";
            _showStatusHint($"Плагин «{rec.Manifest.Name}» отключён из-за ошибок");
            _onPluginsStateChanged();
            _requestUiRefresh();
        }
    }

    private void CleanupPluginRuntime(InstalledPluginRecord rec)
    {
        try { rec.Instance?.Shutdown(); } catch { }
        rec.Instance = null;

        try { rec.Scope?.Dispose(); } catch { }
        rec.Scope = null;

        _widgets.RemoveAll(w => string.Equals(w.PluginId, rec.Manifest.Id, StringComparison.OrdinalIgnoreCase));
        _slotElements.RemoveAll(e => string.Equals(e.PluginId, rec.Manifest.Id, StringComparison.OrdinalIgnoreCase));
        _tileActions.RemoveAll(a => string.Equals(a.PluginId, rec.Manifest.Id, StringComparison.OrdinalIgnoreCase));
        _trayItems.RemoveAll(t => string.Equals(t.PluginId, rec.Manifest.Id, StringComparison.OrdinalIgnoreCase));

        if (rec.LoadContext != null)
        {
            try { rec.LoadContext.Unload(); } catch { }
            rec.LoadContext = null;
        }
    }

    private void RecomputeConflicts()
    {
        foreach (var p in _plugins)
            p.ActiveConflicts.Clear();

        var active = _plugins.Where(p => p.Status == PluginStatus.Active).ToList();
        for (int i = 0; i < active.Count; i++)
        {
            for (int j = i + 1; j < active.Count; j++)
            {
                var a = active[i];
                var b = active[j];

                bool explicitConflict =
                    a.Manifest.ConflictsWith.Any(c => string.Equals(c, b.Manifest.Id, StringComparison.OrdinalIgnoreCase)) ||
                    b.Manifest.ConflictsWith.Any(c => string.Equals(c, a.Manifest.Id, StringComparison.OrdinalIgnoreCase));

                var sharedSlots = a.Manifest.ExclusiveSlots
                    .Intersect(b.Manifest.ExclusiveSlots, StringComparer.OrdinalIgnoreCase)
                    .ToList();

                if (explicitConflict)
                {
                    a.ActiveConflicts.Add($"Конфликт с {b.Manifest.Name}");
                    b.ActiveConflicts.Add($"Конфликт с {a.Manifest.Name}");
                }
                else if (sharedSlots.Count > 0)
                {
                    string slotList = string.Join(", ", sharedSlots);
                    a.ActiveConflicts.Add($"Общий слот ({slotList}) с {b.Manifest.Name}");
                    b.ActiveConflicts.Add($"Общий слот ({slotList}) с {a.Manifest.Name}");
                }
            }
        }
    }

    private void SortPluginListByPriority()
    {
        _plugins.Sort((a, b) => GetPluginOrder(a.Manifest.Id).CompareTo(GetPluginOrder(b.Manifest.Id)));
    }

    private static string? FindManifestDirectory(string root)
    {
        if (File.Exists(Path.Combine(root, "plugin.json"))) return root;
        foreach (var sub in Directory.GetDirectories(root))
        {
            if (File.Exists(Path.Combine(sub, "plugin.json")))
                return sub;
        }
        return null;
    }

    private static void CopyDirectory(string sourceDir, string destDir)
    {
        Directory.CreateDirectory(destDir);
        foreach (var file in Directory.GetFiles(sourceDir))
            File.Copy(file, Path.Combine(destDir, Path.GetFileName(file)), overwrite: true);
        foreach (var sub in Directory.GetDirectories(sourceDir))
            CopyDirectory(sub, Path.Combine(destDir, Path.GetFileName(sub)));
    }

    private static bool TryDeleteOrMarkPending(string dir)
    {
        try
        {
            Directory.Delete(dir, recursive: true);
            return true;
        }
        catch
        {
            // Mark folder so DiscoverPlugins cleans it up on next launch after Windows releases native DLL locks
            try { File.WriteAllText(Path.Combine(dir, ".pending-delete"), DateTime.UtcNow.ToString("O")); } catch { }
            try
            {
                var manifestPath = Path.Combine(dir, "plugin.json");
                if (File.Exists(manifestPath)) File.Delete(manifestPath);
            }
            catch { }
            return false;
        }
    }

    private static void TryCleanDirectory(string dir)
    {
        if (!Directory.Exists(dir)) return;
        foreach (var sub in Directory.GetDirectories(dir))
        {
            try { Directory.Delete(sub, recursive: true); } catch { }
        }
        foreach (var file in Directory.GetFiles(dir))
        {
            try { File.Delete(file); } catch { }
        }
    }

    private static string SanitizeId(string id) =>
        string.Concat(id.Select(ch => char.IsLetterOrDigit(ch) || ch is '.' or '-' or '_' ? ch : '_'));

    public void Dispose()
    {
        foreach (var rec in _plugins)
            CleanupPluginRuntime(rec);
    }

    private sealed class ScopedUIService(PluginManager manager, string pluginId) : IUIService
    {
        public IDisposable RegisterWidget(WidgetDefinition widget)
        {
            string qualifiedId = $"{pluginId}:{widget.TypeId}";
            var entry = new RegisteredWidgetEntry(pluginId, qualifiedId, widget);
            manager._widgets.Add(entry);
            return new ActionDisp(() => manager._widgets.Remove(entry));
        }

        public IDisposable AddSlotElement(UiSlot slot, Func<UIElement> elementFactory)
        {
            var entry = new RegisteredSlotEntry(pluginId, slot, elementFactory);
            manager._slotElements.Add(entry);
            return new ActionDisp(() => manager._slotElements.Remove(entry));
        }

        public IDisposable AddTileHeaderAction(TileHeaderActionDefinition action)
        {
            var entry = new RegisteredTileActionEntry(pluginId, action);
            manager._tileActions.Add(entry);
            return new ActionDisp(() => manager._tileActions.Remove(entry));
        }

        public IDisposable AddTrayMenuItem(string text, Action onClick)
        {
            var entry = new RegisteredTrayItemEntry(pluginId, text, onClick);
            manager._trayItems.Add(entry);
            return new ActionDisp(() => manager._trayItems.Remove(entry));
        }

        public void ShowStatusHint(string message) => manager._showStatusHint(message);
        public void ShowNotification(string title, string message) => manager._showNotification(title, message, "🧩");
        public void RequestUiRefresh() => manager._requestUiRefresh();
    }

    private sealed class FilePluginStorage : IPluginStorage
    {
        public string PluginDataDirectory { get; }

        public FilePluginStorage(string dir)
        {
            PluginDataDirectory = dir;
            Directory.CreateDirectory(dir);
        }

        public T Load<T>(string fileName = "settings.json") where T : new()
        {
            try
            {
                string path = Path.Combine(PluginDataDirectory, Path.GetFileName(fileName));
                if (File.Exists(path))
                    return JsonSerializer.Deserialize<T>(File.ReadAllText(path), JsonOptions) ?? new T();
            }
            catch { }
            return new T();
        }

        public void Save<T>(T data, string fileName = "settings.json")
        {
            try
            {
                Directory.CreateDirectory(PluginDataDirectory);
                string path = Path.Combine(PluginDataDirectory, Path.GetFileName(fileName));
                File.WriteAllText(path, JsonSerializer.Serialize(data, JsonOptions));
            }
            catch { }
        }
    }

    private sealed class ConsolePluginLogger(string pluginId, Action<string> statusHint) : IPluginLogger
    {
        public void Info(string message) => System.Diagnostics.Debug.WriteLine($"[Plugin:{pluginId}] INFO: {message}");
        public void Warn(string message) => System.Diagnostics.Debug.WriteLine($"[Plugin:{pluginId}] WARN: {message}");
        public void Error(string message, Exception? ex = null)
        {
            System.Diagnostics.Debug.WriteLine($"[Plugin:{pluginId}] ERROR: {message} {ex}");
            statusHint($"[{pluginId}] {message}");
        }
    }

    private sealed class HostPluginContext(
        PluginManifest manifest,
        PluginScope scope,
        IThemeService theme,
        IUIService ui,
        IHookPipeline hooks,
        IBoardService boards,
        IWindowService windows,
        IHotkeyService hotkeys,
        IPluginStorage storage,
        IPluginLogger logger) : IPluginContext
    {
        public PluginManifest Manifest => manifest;
        public PluginScope Scope => scope;
        public IThemeService Theme => theme;
        public IUIService UI => ui;
        public IHookPipeline Hooks => hooks;
        public IBoardService Boards => boards;
        public IWindowService Windows => windows;
        public IHotkeyService Hotkeys => hotkeys;
        public IPluginStorage Storage => storage;
        public IPluginLogger Logger => logger;
    }

    private sealed class ActionDisp(Action action) : IDisposable
    {
        private Action? _action = action;
        public void Dispose() => Interlocked.Exchange(ref _action, null)?.Invoke();
    }
}
