using System.IO;
using GridOverlay.PluginSdk;
using GridOverlay.YtMusicPlugin.Engine;
using GridOverlay.YtMusicPlugin.Models;
using GridOverlay.YtMusicPlugin.UI;

namespace GridOverlay.YtMusicPlugin;

/// <summary>
/// GridOverlay plugin entry point implementing IGridOverlayPlugin.
/// Registers 4 visual design variants of the YouTube Music widget, a DockBar mini-player,
/// and system tray quick actions backed by a single persistent WebView2 engine.
/// </summary>
public sealed class YtMusicPlugin : IGridOverlayPlugin
{
    private YtMusicEngine? _engine;

    public void Initialize(IPluginContext ctx)
    {
        string pluginDir = Path.GetDirectoryName(typeof(YtMusicPlugin).Assembly.Location) ?? AppContext.BaseDirectory;
        _engine = new YtMusicEngine(ctx.Storage, ctx.Logger, pluginDir);
        ctx.Scope.Add(_engine);

        // 1. Design Variant #1: Glass Deck (frosted blurred cover art + full drawer)
        ctx.Scope.Add(ctx.UI.RegisterWidget(new WidgetDefinition
        {
            TypeId = "ytmusic-glass",
            DisplayName = "YT Glass",
            Icon = "✨",
            DefaultWidth = 420,
            DefaultHeight = 380,
            CreateView = (state, save) => new YtMusicWidgetView(_engine, state, save, YtPlayerDesignStyle.GlassDeck)
        }));

        // 2. Design Variant #2: Compact Capsule (ultra-sleek HUD bar + inline playlist switcher)
        ctx.Scope.Add(ctx.UI.RegisterWidget(new WidgetDefinition
        {
            TypeId = "ytmusic-compact",
            DisplayName = "YT Mini",
            Icon = "💊",
            DefaultWidth = 440,
            DefaultHeight = 148,
            CreateView = (state, save) => new YtMusicWidgetView(_engine, state, save, YtPlayerDesignStyle.CompactCapsule)
        }));

        // 3. Design Variant #3: Vinyl Studio (spinning turntable + tonearm + hi-fi deck)
        ctx.Scope.Add(ctx.UI.RegisterWidget(new WidgetDefinition
        {
            TypeId = "ytmusic-vinyl",
            DisplayName = "YT Vinyl",
            Icon = "💿",
            DefaultWidth = 370,
            DefaultHeight = 435,
            CreateView = (state, save) => new YtMusicWidgetView(_engine, state, save, YtPlayerDesignStyle.VinylStudio)
        }));

        // 4. Design Variant #4: Neon Split Deck (2-column dashboard + spectrum + always-on switcher)
        ctx.Scope.Add(ctx.UI.RegisterWidget(new WidgetDefinition
        {
            TypeId = "ytmusic-neon",
            DisplayName = "YT Neon",
            Icon = "⚡",
            DefaultWidth = 590,
            DefaultHeight = 345,
            CreateView = (state, save) => new YtMusicWidgetView(_engine, state, save, YtPlayerDesignStyle.NeonSplitDeck)
        }));

        // 5. Design Variant #5: Apple Card (iOS Now Playing glass card with time seek, volume slider & compact collapse)
        ctx.Scope.Add(ctx.UI.RegisterWidget(new WidgetDefinition
        {
            TypeId = "ytmusic-card",
            DisplayName = "YT Card",
            Icon = "🍎",
            DefaultWidth = 340,
            DefaultHeight = 295,
            CreateView = (state, save) => new YtMusicWidgetView(_engine, state, save, YtPlayerDesignStyle.AppleCard)
        }));

        // 6. DockBar live mini-player pill
        ctx.Scope.Add(ctx.UI.AddSlotElement(UiSlot.DockBarEnd, () => new DockBarMiniPlayer(_engine)));

        // 7. System Tray quick playback & sign-in actions
        ctx.Scope.Add(ctx.UI.AddTrayMenuItem("YT Music: Плей / Пауза", () => _ = _engine.PlayPauseAsync()));
        ctx.Scope.Add(ctx.UI.AddTrayMenuItem("YT Music: Следующий трек", () => _ = _engine.NextAsync()));
        ctx.Scope.Add(ctx.UI.AddTrayMenuItem("YT Music: Открыть окно / Войти", () => _engine.OpenInteractiveWindow()));

        ctx.Logger.Info("Плагин YouTube Music Player инициализирован (5 вариантов дизайна).");
    }

    public void Shutdown()
    {
        _engine?.Dispose();
        _engine = null;
    }
}
