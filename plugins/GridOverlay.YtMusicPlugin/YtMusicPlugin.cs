using System.IO;
using GridOverlay.PluginSdk;
using GridOverlay.YtMusicPlugin.Engine;
using GridOverlay.YtMusicPlugin.Models;
using GridOverlay.YtMusicPlugin.UI;

namespace GridOverlay.YtMusicPlugin;

/// <summary>
/// GridOverlay plugin entry point implementing IGridOverlayPlugin.
/// Registers 2 cohesive, theme-native YouTube Music widgets (Studio and Mini) with automatic
/// cell resizing when switching layout modes, an adaptive DockBar mini-player (38px horizontal
/// capsule / 34x34 vertical rail icon), and a transient overlay YouTube Music panel.
/// </summary>
public sealed class YtMusicPlugin : IGridOverlayPlugin
{
    private YtMusicEngine? _engine;

    public void Initialize(IPluginContext ctx)
    {
        string pluginDir = Path.GetDirectoryName(typeof(YtMusicPlugin).Assembly.Location) ?? AppContext.BaseDirectory;
        _engine = new YtMusicEngine(ctx.Storage, ctx.Logger, pluginDir, ctx.Windows);
        ctx.Scope.Add(_engine);

        // 1. Studio Split Deck (wide 2-column Now Playing + always-visible library panel)
        ctx.Scope.Add(ctx.UI.RegisterWidget(new WidgetDefinition
        {
            TypeId = "ytmusic-glass",
            DisplayName = "YT Music Студия",
            Icon = "▤",
            DefaultWidth = YtMusicWidgetView.StudioWidth,
            DefaultHeight = YtMusicWidgetView.StudioHeight,
            CreateView = (state, save) => new YtMusicWidgetView(_engine, state, save, YtPlayerDesignStyle.Studio)
        }));

        // 2. Compact Mini Bar (sleek horizontal player with zero top-right capsule collision)
        ctx.Scope.Add(ctx.UI.RegisterWidget(new WidgetDefinition
        {
            TypeId = "ytmusic-compact",
            DisplayName = "YT Music Мини",
            Icon = "♪",
            DefaultWidth = YtMusicWidgetView.CompactWidth,
            DefaultHeight = YtMusicWidgetView.CompactHeight,
            CreateView = (state, save) => new YtMusicWidgetView(_engine, state, save, YtPlayerDesignStyle.Compact)
        }));

        // 3. DockBar live now-playing capsule (38px capsule on Top/Bottom, 34x34 compact icon on Left/Right)
        ctx.Scope.Add(ctx.UI.AddSlotElement(UiSlot.DockBarEnd, () => new DockBarMiniPlayer(_engine, ctx.Windows)));

        // 4. System Tray quick playback & sign-in actions
        ctx.Scope.Add(ctx.UI.AddTrayMenuItem("YT Music: Плей / Пауза", () => _ = _engine.PlayPauseAsync()));
        ctx.Scope.Add(ctx.UI.AddTrayMenuItem("YT Music: Следующий трек", () => _ = _engine.NextAsync()));
        ctx.Scope.Add(ctx.UI.AddTrayMenuItem("YT Music: Открыть окно / Войти", () => _engine.OpenInteractiveWindow()));

        ctx.Logger.Info("Плагин YouTube Music Player v2.1 инициализирован (Студия и Мини).");
    }

    public void Shutdown()
    {
        _engine?.Dispose();
        _engine = null;
    }
}
