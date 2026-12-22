using System.IO;
using System.Text.Json;
using GridOverlay.Models;

namespace GridOverlay.Services;

public static class ConfigService
{
    private static readonly string ConfigDir = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData),
        "GridOverlay");

    private static readonly string ConfigPath = Path.Combine(ConfigDir, "config.json");

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true,
        PropertyNameCaseInsensitive = true
    };

    /// <summary>
    /// Legacy v1 config shape for seamless migration into v2 multi-board config.
    /// </summary>
    private sealed class LegacyV1Config
    {
        public int GridColumns { get; set; } = 6;
        public int GridRows { get; set; } = 2;
        public bool IsBoardMode { get; set; }
        public uint HotkeyModifiers { get; set; }
        public uint HotkeyVirtualKey { get; set; }
        public string? HotkeyDisplay { get; set; }
        public int HiddenOpacity { get; set; } = 35;
        public int OpenBackdropOpacity { get; set; } = 75;
        public int MonitorIndex { get; set; }
        public double[]? ColumnWeights { get; set; }
        public double[]? RowWeights { get; set; }
        public List<TileItem>? Tiles { get; set; }
    }

    public static OverlayConfig Load()
    {
        try
        {
            if (File.Exists(ConfigPath))
            {
                var json = File.ReadAllText(ConfigPath);
                using var doc = JsonDocument.Parse(json);
                var root = doc.RootElement;

                // Detect v2 schema (has Boards array)
                if (root.TryGetProperty("Boards", out var boardsProp) && boardsProp.ValueKind == JsonValueKind.Array && boardsProp.GetArrayLength() > 0)
                {
                    var cfg = JsonSerializer.Deserialize<OverlayConfig>(json, JsonOptions);
                    if (cfg != null)
                    {
                        foreach (var board in cfg.Boards)
                        {
                            foreach (var t in board.Tiles)
                                t.WindowHandle = IntPtr.Zero;
                        }
                        cfg.EnsureValid();
                        return cfg;
                    }
                }
                else
                {
                    // Seamless v1 -> v2 migration
                    var legacy = JsonSerializer.Deserialize<LegacyV1Config>(json, JsonOptions);
                    if (legacy != null)
                    {
                        var migratedBoard = new BoardConfig
                        {
                            Name = "Основная",
                            IsBoardMode = legacy.IsBoardMode,
                            GridColumns = legacy.GridColumns,
                            GridRows = legacy.GridRows,
                            ColumnWeights = legacy.ColumnWeights ?? [1, 1, 1, 1, 1, 1],
                            RowWeights = legacy.RowWeights ?? [1, 1],
                            Tiles = legacy.Tiles ?? new List<TileItem>()
                        };
                        migratedBoard.EnsureValid();

                        var cfg = new OverlayConfig
                        {
                            SchemaVersion = OverlayConfig.CurrentSchemaVersion,
                            ActiveBoardId = migratedBoard.Id,
                            HotkeyModifiers = legacy.HotkeyModifiers != 0 ? legacy.HotkeyModifiers : (Native.Win32.MOD_CONTROL | Native.Win32.MOD_SHIFT),
                            HotkeyVirtualKey = legacy.HotkeyVirtualKey != 0 ? legacy.HotkeyVirtualKey : 0x20u,
                            HotkeyDisplay = !string.IsNullOrWhiteSpace(legacy.HotkeyDisplay) ? legacy.HotkeyDisplay : "Ctrl + Shift + Space",
                            HiddenOpacity = legacy.HiddenOpacity,
                            OpenBackdropOpacity = legacy.OpenBackdropOpacity,
                            MonitorIndex = legacy.MonitorIndex,
                            Boards = [migratedBoard]
                        };
                        cfg.EnsureValid();
                        Save(cfg);
                        return cfg;
                    }
                }
            }
        }
        catch
        {
            // Fall back to clean v2 defaults on corrupted file
        }

        var defaultCfg = new OverlayConfig();
        defaultCfg.EnsureValid();
        return defaultCfg;
    }

    public static void Save(OverlayConfig config)
    {
        try
        {
            Directory.CreateDirectory(ConfigDir);
            config.EnsureValid();
            var json = JsonSerializer.Serialize(config, JsonOptions);
            File.WriteAllText(ConfigPath, json);
        }
        catch
        {
            // Ignore write errors
        }
    }
}
