using System.IO;
using System.Text.Json;
using System.Windows;
using System.Windows.Markup;
using System.Windows.Media;
using GridOverlay.PluginSdk;
using MediaColor = System.Windows.Media.Color;
using MediaColorConverter = System.Windows.Media.ColorConverter;

namespace GridOverlay.Plugins;

/// <summary>
/// Manages layered WPF ResourceDictionaries on top of the stock DarkPurpleTheme.
/// Supports both zero-code JSON token themes and full XAML ResourceDictionary overrides
/// with deterministic priority ordering and instant rollback.
/// </summary>
public sealed class HostThemeService
{
    private sealed record ThemeLayer(string PluginId, int Priority, int PluginOrder, ResourceDictionary Dictionary);

    private readonly List<ThemeLayer> _layers = new();
    private readonly Func<string, int> _getPluginOrder;

    public HostThemeService(Func<string, int> getPluginOrder)
    {
        _getPluginOrder = getPluginOrder;
    }

    public IThemeService CreateScopedView(string pluginId) => new ScopedThemeService(this, pluginId);

    public IDisposable PushTokenOverrides(string pluginId, IDictionary<string, string> tokenHexMap, int priority = 100)
    {
        var dict = BuildDictionaryFromTokens(tokenHexMap);
        return PushResourceDictionary(pluginId, dict, priority);
    }

    public IDisposable PushResourceDictionary(string pluginId, ResourceDictionary dictionary, int priority = 100)
    {
        var layer = new ThemeLayer(pluginId, priority, _getPluginOrder(pluginId), dictionary);
        _layers.Add(layer);
        ApplyLayersToApplication();

        return new Unsub(() =>
        {
            if (_layers.Remove(layer))
                ApplyLayersToApplication();
        });
    }

    public IDisposable? LoadThemeFile(string pluginId, string filePath, int priority = 50)
    {
        if (!File.Exists(filePath)) return null;

        if (filePath.EndsWith(".json", StringComparison.OrdinalIgnoreCase))
        {
            var json = File.ReadAllText(filePath);
            var map = JsonSerializer.Deserialize<Dictionary<string, string>>(json);
            if (map == null || map.Count == 0) return null;
            return PushTokenOverrides(pluginId, map, priority);
        }

        if (filePath.EndsWith(".xaml", StringComparison.OrdinalIgnoreCase))
        {
            using var fs = File.OpenRead(filePath);
            if (XamlReader.Load(fs) is ResourceDictionary dict)
                return PushResourceDictionary(pluginId, dict, priority);
        }

        return null;
    }

    public void ReorderAndReapply()
    {
        for (int i = 0; i < _layers.Count; i++)
        {
            var l = _layers[i];
            _layers[i] = l with { PluginOrder = _getPluginOrder(l.PluginId) };
        }
        ApplyLayersToApplication();
    }

    public void ClearAllPluginLayers()
    {
        _layers.Clear();
        ApplyLayersToApplication();
    }

    private void ApplyLayersToApplication()
    {
        var app = System.Windows.Application.Current;
        if (app == null) return;

        app.Dispatcher.Invoke(() =>
        {
            var merged = app.Resources.MergedDictionaries;
            // Keep index 0 (stock DarkPurpleTheme.xaml), replace all plugin layers above it
            while (merged.Count > 1)
                merged.RemoveAt(merged.Count - 1);

            foreach (var layer in _layers.OrderBy(l => l.Priority).ThenBy(l => l.PluginOrder))
            {
                merged.Add(layer.Dictionary);
            }
        });
    }

    private static ResourceDictionary BuildDictionaryFromTokens(IDictionary<string, string> tokenHexMap)
    {
        var dict = new ResourceDictionary();
        foreach (var (key, value) in tokenHexMap)
        {
            if (string.IsNullOrWhiteSpace(key) || string.IsNullOrWhiteSpace(value)) continue;

            try
            {
                if (MediaColorConverter.ConvertFromString(value.Trim()) is MediaColor color)
                {
                    if (key.EndsWith(".Color", StringComparison.Ordinal))
                    {
                        dict[key] = color;
                    }
                    else
                    {
                        var brush = new SolidColorBrush(color);
                        brush.Freeze();
                        dict[key] = brush;

                        // Also set the matching .Color token if it exists in the base theme
                        string colorKey = key.EndsWith(".Brush", StringComparison.Ordinal)
                            ? key[..^6] + ".Color"
                            : key + ".Color";
                        dict[colorKey] = color;
                    }
                }
            }
            catch
            {
                // Ignore malformed token entry
            }
        }
        return dict;
    }

    private sealed class ScopedThemeService(HostThemeService root, string pluginId) : IThemeService
    {
        public IDisposable PushTokenOverrides(IDictionary<string, string> tokenHexMap, int priority = 100)
            => root.PushTokenOverrides(pluginId, tokenHexMap, priority);

        public IDisposable PushResourceDictionary(ResourceDictionary dictionary, int priority = 100)
            => root.PushResourceDictionary(pluginId, dictionary, priority);
    }

    private sealed class Unsub(Action action) : IDisposable
    {
        private Action? _action = action;
        public void Dispose() => Interlocked.Exchange(ref _action, null)?.Invoke();
    }
}
