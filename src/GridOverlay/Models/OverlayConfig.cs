using System.Text.Json.Serialization;
using GridOverlay.Native;
using GridOverlay.PluginSdk;

namespace GridOverlay.Models;

public enum TileKind
{
    Window,
    MediaWidget,
    NotesWidget,
    TimerWidget,
    PluginWidget
}

public class TileItem
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N");
    public int Row { get; set; }
    public int Col { get; set; }
    public int RowSpan { get; set; } = 1;
    public int ColSpan { get; set; } = 1;
    public TileKind Kind { get; set; }
    public string Title { get; set; } = string.Empty;

    public double? CustomWidth { get; set; }
    public double? CustomHeight { get; set; }

    public bool IsFreePositioned { get; set; }
    public double FreeX { get; set; }
    public double FreeY { get; set; }

    /// <summary>
    /// Per-tile screen anchoring override:
    /// null = inherit board default, true = anchored inside screen edges, false = free off-screen dragging.
    /// </summary>
    public bool? AnchorOverride { get; set; }

    /// <summary>
    /// Whether this specific window/widget stays visible when the overlay is hidden.
    /// </summary>
    public bool VisibleWhenHidden { get; set; } = true;

    /// <summary>
    /// Optional per-tile opacity (0..100%) in hidden mode (null = inherit global HiddenOpacity).
    /// </summary>
    public int? HiddenOpacityOverride { get; set; }

    public int GetEffectiveHiddenOpacity(int globalHiddenOpacity)
    {
        if (!VisibleWhenHidden) return 0;
        return Math.Clamp(HiddenOpacityOverride ?? globalHiddenOpacity, 0, 100);
    }

    // Built-in widget persisted data
    public string NotesText { get; set; } = string.Empty;
    public int TimerPresetSeconds { get; set; } = 300;

    // Plugin widget persisted data
    public string? PluginWidgetTypeId { get; set; }
    public Dictionary<string, string> PluginWidgetState { get; set; } = new();

    // Window metadata persisted across restarts so boards keep window slots
    public string? LastProcessName { get; set; }
    public string? LastWindowTitleHint { get; set; }

    [JsonIgnore]
    public IntPtr WindowHandle { get; set; } = IntPtr.Zero;

    public bool Occupies(int row, int col)
    {
        return row >= Row && row < Row + RowSpan &&
               col >= Col && col < Col + ColSpan;
    }

    public bool Overlaps(int row, int col, int rowSpan, int colSpan)
    {
        return Row < row + rowSpan && Row + RowSpan > row &&
               Col < col + colSpan && Col + ColSpan > col;
    }

    public TileItem CloneForDuplicate()
    {
        return new TileItem
        {
            Id = Guid.NewGuid().ToString("N"),
            Row = Row,
            Col = Col,
            RowSpan = RowSpan,
            ColSpan = ColSpan,
            Kind = Kind,
            Title = Title,
            CustomWidth = CustomWidth,
            CustomHeight = CustomHeight,
            IsFreePositioned = IsFreePositioned,
            FreeX = FreeX,
            FreeY = FreeY,
            AnchorOverride = AnchorOverride,
            VisibleWhenHidden = VisibleWhenHidden,
            HiddenOpacityOverride = HiddenOpacityOverride,
            NotesText = NotesText,
            TimerPresetSeconds = TimerPresetSeconds,
            PluginWidgetTypeId = PluginWidgetTypeId,
            PluginWidgetState = new Dictionary<string, string>(PluginWidgetState),
            LastProcessName = LastProcessName,
            LastWindowTitleHint = LastWindowTitleHint,
            WindowHandle = IntPtr.Zero
        };
    }
}

public class BoardConfig
{
    public const int MinGridSize = 1;
    public const int MaxGridSize = 10;

    public string Id { get; set; } = Guid.NewGuid().ToString("N");
    public string Name { get; set; } = "Основная";

    public bool IsBoardMode { get; set; } = false;
    public int GridColumns { get; set; } = 6;
    public int GridRows { get; set; } = 2;

    /// <summary>
    /// Default screen anchoring for tiles on this board.
    /// False = windows/stickers can freely extend beyond screen edges unless individually anchored (⚓).
    /// </summary>
    public bool AnchorToScreenByDefault { get; set; } = false;

    public double[] ColumnWeights { get; set; } = [1, 1, 1, 1, 1, 1];
    public double[] RowWeights { get; set; } = [1, 1];

    public List<TileItem> Tiles { get; set; } = new();

    public bool IsTileAnchored(TileItem tile) => tile.AnchorOverride ?? AnchorToScreenByDefault;

    public void ResizeGrid(int newCols, int newRows, Action<TileItem>? onTileRemoved = null)
    {
        newCols = Math.Clamp(newCols, MinGridSize, MaxGridSize);
        newRows = Math.Clamp(newRows, MinGridSize, MaxGridSize);

        var oldColWeights = ColumnWeights ?? Array.Empty<double>();
        var oldRowWeights = RowWeights ?? Array.Empty<double>();

        GridColumns = newCols;
        GridRows = newRows;

        ColumnWeights = new double[newCols];
        for (int c = 0; c < newCols; c++)
            ColumnWeights[c] = c < oldColWeights.Length && oldColWeights[c] >= 0.15 ? oldColWeights[c] : 1.0;

        RowWeights = new double[newRows];
        for (int r = 0; r < newRows; r++)
            RowWeights[r] = r < oldRowWeights.Length && oldRowWeights[r] >= 0.15 ? oldRowWeights[r] : 1.0;

        var toRemove = new List<TileItem>();
        foreach (var tile in Tiles)
        {
            if (tile.IsFreePositioned) continue;

            if (tile.Col >= newCols || tile.Row >= newRows)
            {
                toRemove.Add(tile);
            }
            else
            {
                if (tile.Col + tile.ColSpan > newCols)
                    tile.ColSpan = Math.Max(1, newCols - tile.Col);
                if (tile.Row + tile.RowSpan > newRows)
                    tile.RowSpan = Math.Max(1, newRows - tile.Row);
            }
        }

        foreach (var tile in toRemove)
        {
            Tiles.Remove(tile);
            onTileRemoved?.Invoke(tile);
        }
    }

    public void EnsureValid()
    {
        if (string.IsNullOrWhiteSpace(Id)) Id = Guid.NewGuid().ToString("N");
        if (string.IsNullOrWhiteSpace(Name)) Name = "Доска";

        GridColumns = Math.Clamp(GridColumns, MinGridSize, MaxGridSize);
        GridRows = Math.Clamp(GridRows, MinGridSize, MaxGridSize);

        if (ColumnWeights == null || ColumnWeights.Length != GridColumns)
        {
            var next = new double[GridColumns];
            for (int i = 0; i < GridColumns; i++)
                next[i] = (ColumnWeights != null && i < ColumnWeights.Length && ColumnWeights[i] >= 0.15) ? ColumnWeights[i] : 1.0;
            ColumnWeights = next;
        }
        else
        {
            for (int i = 0; i < GridColumns; i++)
                if (ColumnWeights[i] < 0.15 || double.IsNaN(ColumnWeights[i]))
                    ColumnWeights[i] = 1.0;
        }

        if (RowWeights == null || RowWeights.Length != GridRows)
        {
            var next = new double[GridRows];
            for (int i = 0; i < GridRows; i++)
                next[i] = (RowWeights != null && i < RowWeights.Length && RowWeights[i] >= 0.15) ? RowWeights[i] : 1.0;
            RowWeights = next;
        }
        else
        {
            for (int i = 0; i < GridRows; i++)
                if (RowWeights[i] < 0.15 || double.IsNaN(RowWeights[i]))
                    RowWeights[i] = 1.0;
        }

        Tiles ??= new List<TileItem>();
        foreach (var t in Tiles)
            t.PluginWidgetState ??= new Dictionary<string, string>();

        Tiles.RemoveAll(t =>
            !t.IsFreePositioned && (
                t.Row < 0 || t.Col < 0 ||
                t.Row + t.RowSpan > GridRows ||
                t.Col + t.ColSpan > GridColumns ||
                t.RowSpan < 1 || t.ColSpan < 1));
    }

    public BoardConfig CloneAsNew(string newName)
    {
        var copy = new BoardConfig
        {
            Id = Guid.NewGuid().ToString("N"),
            Name = newName,
            IsBoardMode = IsBoardMode,
            GridColumns = GridColumns,
            GridRows = GridRows,
            AnchorToScreenByDefault = AnchorToScreenByDefault,
            ColumnWeights = (double[])ColumnWeights.Clone(),
            RowWeights = (double[])RowWeights.Clone(),
            Tiles = Tiles.Select(t => t.CloneForDuplicate()).ToList()
        };
        copy.EnsureValid();
        return copy;
    }
}

public enum NotificationDisplayMode
{
    Always,
    OverlayOnly
}

public class PluginSettingsConfig
{
    public List<string> EnabledIds { get; set; } = new();
    public List<string> PriorityOrder { get; set; } = new();
}

public class OverlayConfig
{
    public const int CurrentSchemaVersion = 2;

    public int SchemaVersion { get; set; } = CurrentSchemaVersion;
    public string ActiveBoardId { get; set; } = string.Empty;

    // Default hotkey: Ctrl + Shift + Space
    public uint HotkeyModifiers { get; set; } = Win32.MOD_CONTROL | Win32.MOD_SHIFT;
    public uint HotkeyVirtualKey { get; set; } = 0x20;
    public string HotkeyDisplay { get; set; } = "Ctrl + Shift + Space";

    // Default hotkey to capture the currently focused window into the overlay as a new cell: Ctrl + Shift + G
    public uint CaptureWindowHotkeyModifiers { get; set; } = Win32.MOD_CONTROL | Win32.MOD_SHIFT;
    public uint CaptureWindowHotkeyVirtualKey { get; set; } = 0x47;
    public string CaptureWindowHotkeyDisplay { get; set; } = "Ctrl + Shift + G";

    public int HiddenOpacity { get; set; } = 35;
    public int OpenBackdropOpacity { get; set; } = 75;
    public int MonitorIndex { get; set; } = 0;

    // Dock bar settings (4 edges + auto-hide like Windows Taskbar)
    [JsonConverter(typeof(JsonStringEnumConverter))]
    public DockEdge DockBarEdge { get; set; } = DockEdge.Top;
    public bool DockBarAutoHide { get; set; } = false;

    [JsonConverter(typeof(JsonStringEnumConverter))]
    public NotificationDisplayMode NotificationMode { get; set; } = NotificationDisplayMode.Always;

    /// <summary>
    /// Shows subtle grid dots on the translucent dark overlay backdrop when true; pure dimming when false.
    /// </summary>
    public bool ShowBackdropDots { get; set; } = true;

    public PluginSettingsConfig Plugins { get; set; } = new();
    public List<BoardConfig> Boards { get; set; } = new();

    [JsonIgnore]
    public BoardConfig ActiveBoard
    {
        get
        {
            EnsureValid();
            return Boards.First(b => b.Id == ActiveBoardId);
        }
    }

    public void EnsureValid()
    {
        SchemaVersion = CurrentSchemaVersion;
        HiddenOpacity = Math.Clamp(HiddenOpacity, 0, 100);
        OpenBackdropOpacity = Math.Clamp(OpenBackdropOpacity, 0, 100);
        if (CaptureWindowHotkeyVirtualKey == 0 || string.IsNullOrWhiteSpace(CaptureWindowHotkeyDisplay))
        {
            CaptureWindowHotkeyModifiers = Win32.MOD_CONTROL | Win32.MOD_SHIFT;
            CaptureWindowHotkeyVirtualKey = 0x47;
            CaptureWindowHotkeyDisplay = "Ctrl + Shift + G";
        }
        Plugins ??= new PluginSettingsConfig();
        Plugins.EnabledIds ??= new List<string>();
        Plugins.PriorityOrder ??= new List<string>();

        Boards ??= new List<BoardConfig>();
        if (Boards.Count == 0)
        {
            Boards.Add(new BoardConfig { Name = "Основная" });
        }

        foreach (var b in Boards)
            b.EnsureValid();

        if (string.IsNullOrWhiteSpace(ActiveBoardId) || !Boards.Any(b => b.Id == ActiveBoardId))
            ActiveBoardId = Boards[0].Id;
    }
}
