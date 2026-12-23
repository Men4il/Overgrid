using System.Text.Json.Serialization;

namespace GridOverlay.YtMusicPlugin.Models;

public enum YtPlayerDesignStyle
{
    Studio,
    Compact
}

public sealed class YtTrackItem
{
    [JsonPropertyName("index")]
    public int Index { get; set; }

    [JsonPropertyName("title")]
    public string Title { get; set; } = string.Empty;

    [JsonPropertyName("artist")]
    public string Artist { get; set; } = string.Empty;

    [JsonPropertyName("duration")]
    public string Duration { get; set; } = string.Empty;

    [JsonPropertyName("thumbnailUrl")]
    public string ThumbnailUrl { get; set; } = string.Empty;

    [JsonPropertyName("isSelected")]
    public bool IsSelected { get; set; }

    [JsonPropertyName("source")]
    public string Source { get; set; } = "queue";

    [JsonPropertyName("browseType")]
    public string BrowseType { get; set; } = "song";

    [JsonPropertyName("href")]
    public string Href { get; set; } = string.Empty;
}

public sealed class YtPlaylistItem
{
    [JsonPropertyName("id")]
    public string Id { get; set; } = string.Empty;

    [JsonPropertyName("title")]
    public string Title { get; set; } = string.Empty;

    [JsonPropertyName("subtitle")]
    public string Subtitle { get; set; } = string.Empty;

    [JsonPropertyName("url")]
    public string Url { get; set; } = string.Empty;

    [JsonPropertyName("thumbnailUrl")]
    public string ThumbnailUrl { get; set; } = string.Empty;

    [JsonPropertyName("isCustom")]
    public bool IsCustom { get; set; }

    [JsonPropertyName("isBuiltIn")]
    public bool IsBuiltIn { get; set; }

    [JsonPropertyName("badge")]
    public string Badge { get; set; } = "playlist";
}

public sealed class YtPlayerState
{
    public bool IsEngineReady { get; set; }
    public bool IsPageLoaded { get; set; }
    public bool IsSignedIn { get; set; }
    public string StatusText { get; set; } = "Инициализация YouTube Music...";
    public string? ErrorMessage { get; set; }

    public string Title { get; set; } = "YouTube Music";
    public string Artist { get; set; } = "Выберите плейлист или войдите в аккаунт";
    public string Album { get; set; } = string.Empty;
    public string ArtworkUrl { get; set; } = string.Empty;

    public bool IsPlaying { get; set; }
    public double CurrentTimeSeconds { get; set; }
    public double DurationSeconds { get; set; }
    public int Volume { get; set; } = 80;
    public bool IsMuted { get; set; }

    public string LikeStatus { get; set; } = "INDIFFERENT";
    public string RepeatMode { get; set; } = "NONE";
    public bool IsShuffle { get; set; }

    public string CurrentUrl { get; set; } = string.Empty;
    public string CurrentPlaylistId { get; set; } = string.Empty;
    public string CurrentVideoId { get; set; } = string.Empty;

    public bool IsSearching { get; set; }
    public string LastSearchQuery { get; set; } = string.Empty;

    public List<YtTrackItem> Queue { get; set; } = new();
    public List<YtPlaylistItem> ScrapedPlaylists { get; set; } = new();
    public List<YtTrackItem> SearchResults { get; set; } = new();

    public bool HasActiveTrack =>
        !string.IsNullOrWhiteSpace(Title) &&
        !string.Equals(Title, "YouTube Music", StringComparison.OrdinalIgnoreCase);

    public static string FormatTime(double seconds)
    {
        if (double.IsNaN(seconds) || double.IsInfinity(seconds) || seconds <= 0)
            return "0:00";

        var ts = TimeSpan.FromSeconds(Math.Floor(seconds));
        return ts.TotalHours >= 1
            ? $"{(int)ts.TotalHours}:{ts.Minutes:D2}:{ts.Seconds:D2}"
            : $"{ts.Minutes}:{ts.Seconds:D2}";
    }
}

public sealed class YtPluginSettings
{
    public List<YtPlaylistItem> CustomPlaylists { get; set; } = new();
    public string? LastPlaylistUrl { get; set; }
    public int LastVolume { get; set; } = 80;
    public bool HasSignedInBefore { get; set; }

    // Auth window browser selection & browser extensions support
    public string SelectedBrowserId { get; set; } = "webview2";
    public string? SelectedBrowserExePath { get; set; }
    public bool EnableBrowserExtensions { get; set; }
    public List<string> EnabledExtensionPaths { get; set; } = new();
    public List<string> CustomExtensionFolders { get; set; } = new();
    public Dictionary<string, string> LoadedExtensionIds { get; set; } = new();
}

public sealed class DetectedBrowserInfo
{
    public string Id { get; set; } = string.Empty;
    public string Name { get; set; } = string.Empty;
    public string ShortName { get; set; } = string.Empty;
    public string ExecutablePath { get; set; } = string.Empty;
    public string? UserDataPath { get; set; }
    public bool IsBuiltIn { get; set; }
    public bool IsChromium { get; set; }
    public int ExtensionCount { get; set; }

    public string DisplayLabel =>
        IsBuiltIn
            ? Name
            : ExtensionCount > 0
                ? $"{Name} ({ExtensionCount} расш.)"
                : Name;
}

public sealed class BrowserExtensionInfo
{
    public string Key { get; set; } = string.Empty;
    public string ExtensionId { get; set; } = string.Empty;
    public string Name { get; set; } = string.Empty;
    public string Version { get; set; } = string.Empty;
    public string BrowserId { get; set; } = string.Empty;
    public string BrowserName { get; set; } = string.Empty;
    public string ProfileName { get; set; } = string.Empty;
    public string SourceFolderPath { get; set; } = string.Empty;
    public string? PopupRelativePath { get; set; }
    public string? OptionsRelativePath { get; set; }
    public bool IsCustom { get; set; }
    public bool IsEnabled { get; set; }
    public string? LoadedWebViewId { get; set; }
    public string? LastError { get; set; }

    public string? BestUiPagePath =>
        !string.IsNullOrWhiteSpace(PopupRelativePath)
            ? PopupRelativePath
            : OptionsRelativePath;
}
