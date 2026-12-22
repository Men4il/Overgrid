using System.IO;
using System.Net.Http;
using System.Text.Json;
using System.Text.RegularExpressions;
using System.Windows;
using System.Windows.Media.Imaging;
using GridOverlay.PluginSdk;
using GridOverlay.YtMusicPlugin.Models;
using Microsoft.Web.WebView2.Core;

namespace GridOverlay.YtMusicPlugin.Engine;

/// <summary>
/// Singleton YouTube Music playback & playlist engine owned by the plugin lifecycle.
/// Decoupled from individual widget UIElements so audio & queue state never drop
/// when GridOverlay rebuilds the grid or switches boards.
/// </summary>
public sealed class YtMusicEngine : IDisposable
{
    private const string YtMusicHomeUrl = "https://music.youtube.com/";

    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        PropertyNameCaseInsensitive = true
    };

    private static readonly HttpClient ImageHttp = new()
    {
        Timeout = TimeSpan.FromSeconds(10)
    };

    private static readonly List<YtPlaylistItem> BuiltInQuickPlaylists =
    [
        new YtPlaylistItem
        {
            Id = "LM",
            Title = "Понравившиеся треки",
            Subtitle = "Ваша коллекция YouTube Music",
            Url = "https://music.youtube.com/playlist?list=LM",
            IsBuiltIn = true,
            Badge = "❤️"
        },
        new YtPlaylistItem
        {
            Id = "RDCLAK5uy_kmPRjHDECIcuVwnKsx2Ng7fyNgFKWNJFs",
            Title = "Today's Biggest Hits",
            Subtitle = "YouTube Music Official Mix",
            Url = "https://music.youtube.com/playlist?list=RDCLAK5uy_kmPRjHDECIcuVwnKsx2Ng7fyNgFKWNJFs",
            IsBuiltIn = true,
            Badge = "🔥"
        },
        new YtPlaylistItem
        {
            Id = "RDCLAK5uy_n9Fbdw7e6ap-98_A-8JYBmPv64v-Uaq1g",
            Title = "Lo-Fi & Focus Beats",
            Subtitle = "Фоновая музыка для работы",
            Url = "https://music.youtube.com/playlist?list=RDCLAK5uy_n9Fbdw7e6ap-98_A-8JYBmPv64v-Uaq1g",
            IsBuiltIn = true,
            Badge = "🎧"
        },
        new YtPlaylistItem
        {
            Id = "RDCLAK5uy_kb7EBi6y3GrtJri4_ek565kWOebpzXU2A",
            Title = "Electronic / Synth Drive",
            Subtitle = "Энергичный плейлист",
            Url = "https://music.youtube.com/playlist?list=RDCLAK5uy_kb7EBi6y3GrtJri4_ek565kWOebpzXU2A",
            IsBuiltIn = true,
            Badge = "⚡"
        }
    ];

    private readonly IPluginStorage _storage;
    private readonly IPluginLogger _logger;
    private readonly string _pluginAssemblyDir;
    private readonly Dictionary<string, BitmapImage> _artworkCache = new(StringComparer.OrdinalIgnoreCase);

    private YtMusicHostWindow? _hostWindow;
    private CoreWebView2? _coreWebView;
    private bool _initStarted;
    private bool _disposed;
    private string? _lastArtworkUrl;

    public YtPlayerState State { get; } = new();
    public YtPluginSettings Settings { get; }
    public BitmapImage? CurrentArtwork { get; private set; }

    public event Action<YtPlayerState>? StateChanged;
    public event Action<BitmapImage?>? ArtworkChanged;

    public YtMusicEngine(IPluginStorage storage, IPluginLogger logger, string pluginAssemblyDir)
    {
        _storage = storage;
        _logger = logger;
        _pluginAssemblyDir = pluginAssemblyDir;
        Settings = _storage.Load<YtPluginSettings>("ytmusic-settings.json");
        Settings.CustomPlaylists ??= new List<YtPlaylistItem>();
    }

    public IReadOnlyList<YtPlaylistItem> GetAllPlaylists()
    {
        var merged = new List<YtPlaylistItem>();
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        void AddUnique(YtPlaylistItem item)
        {
            string key = !string.IsNullOrWhiteSpace(item.Id) ? item.Id : item.Url;
            if (string.IsNullOrWhiteSpace(key)) key = item.Title;
            if (seen.Add(key))
                merged.Add(item);
        }

        // 1. User's custom pinned playlists first
        foreach (var custom in Settings.CustomPlaylists)
            AddUnique(custom);

        // 2. Scraped playlists from the user's YouTube Music account
        foreach (var scraped in State.ScrapedPlaylists)
            AddUnique(scraped);

        // 3. Built-in quick starters (Liked Music + curated mixes)
        foreach (var builtin in BuiltInQuickPlaylists)
            AddUnique(builtin);

        return merged;
    }

    public void EnsureStarted()
    {
        if (_initStarted || _disposed) return;
        _initStarted = true;

        var app = Application.Current;
        if (app == null) return;

        _ = app.Dispatcher.InvokeAsync(InitializeWebViewAsync);
    }

    private async Task InitializeWebViewAsync()
    {
        try
        {
            State.StatusText = "Запуск WebView2 движка...";
            NotifyStateChanged();

            ConfigureNativeLoaderPath();

            _hostWindow = new YtMusicHostWindow();
            _hostWindow.EnsureBackgroundCreated();

            string userDataFolder = Path.Combine(_storage.PluginDataDirectory, "WebView2Profile");
            Directory.CreateDirectory(userDataFolder);

            var envOptions = new CoreWebView2EnvironmentOptions
            {
                AdditionalBrowserArguments =
                    "--autoplay-policy=no-user-gesture-required " +
                    "--disable-background-timer-throttling " +
                    "--disable-renderer-backgrounding " +
                    "--disable-backgrounding-occluded-windows"
            };

            var env = await CoreWebView2Environment.CreateAsync(
                browserExecutableFolder: null,
                userDataFolder: userDataFolder,
                options: envOptions);

            if (_disposed || _hostWindow == null) return;

            await _hostWindow.WebView.EnsureCoreWebView2Async(env);
            if (_disposed || _hostWindow == null) return;

            _coreWebView = _hostWindow.WebView.CoreWebView2;
            _coreWebView.Settings.IsStatusBarEnabled = false;
            _coreWebView.Settings.AreDefaultContextMenusEnabled = true;
            _coreWebView.Settings.IsZoomControlEnabled = false;

            _coreWebView.WebMessageReceived += OnWebMessageReceived;
            _coreWebView.NavigationCompleted += OnNavigationCompleted;
            _coreWebView.NewWindowRequested += OnNewWindowRequested;

            await _coreWebView.AddScriptToExecuteOnDocumentCreatedAsync(YtMusicBridgeScript.Script);

            State.IsEngineReady = true;
            State.StatusText = "Подключение к YouTube Music...";
            NotifyStateChanged();

            string startUrl = !string.IsNullOrWhiteSpace(Settings.LastPlaylistUrl)
                ? Settings.LastPlaylistUrl
                : YtMusicHomeUrl;

            _coreWebView.Navigate(startUrl);
        }
        catch (Exception ex)
        {
            _logger.Error("Ошибка запуска WebView2 для YouTube Music", ex);
            State.ErrorMessage = ex.Message;
            State.StatusText = $"Ошибка WebView2: {ex.Message}";
            NotifyStateChanged();
        }
    }

    private void ConfigureNativeLoaderPath()
    {
        try
        {
            string archFolder = Environment.Is64BitProcess ? "win-x64" : "win-x86";
            string[] candidates =
            [
                Path.Combine(_pluginAssemblyDir, "runtimes", archFolder, "native"),
                _pluginAssemblyDir
            ];

            foreach (var dir in candidates)
            {
                if (File.Exists(Path.Combine(dir, "WebView2Loader.dll")))
                {
                    CoreWebView2Environment.SetLoaderDllFolderPath(dir);
                    _logger.Info($"WebView2Loader.dll найден в {dir}");
                    return;
                }
            }
        }
        catch (Exception ex)
        {
            _logger.Warn($"Не удалось задать путь WebView2Loader.dll: {ex.Message}");
        }
    }

    private void OnNewWindowRequested(object? sender, CoreWebView2NewWindowRequestedEventArgs e)
    {
        // Keep OAuth popups or external links inside WebView2 or allow Google sign-in popups
        if (e.Uri.Contains("accounts.google.com", StringComparison.OrdinalIgnoreCase))
            return;

        e.Handled = true;
        _coreWebView?.Navigate(e.Uri);
    }

    private async void OnNavigationCompleted(object? sender, CoreWebView2NavigationCompletedEventArgs e)
    {
        if (_disposed || _coreWebView == null) return;

        State.IsPageLoaded = true;
        State.CurrentUrl = _coreWebView.Source ?? string.Empty;
        State.IsSearching = false;

        if (!e.IsSuccess)
        {
            State.StatusText = $"Не удалось загрузить страницу ({e.WebErrorStatus})";
            NotifyStateChanged();
            return;
        }

        if (State.CurrentUrl.Contains("music.youtube.com", StringComparison.OrdinalIgnoreCase))
        {
            State.StatusText = State.IsSignedIn ? "YouTube Music подключён" : "Готово • можно войти в аккаунт (🌐)";
            try
            {
                // Re-inject idempotently in case SPA navigation skipped DocumentCreated
                await _coreWebView.ExecuteScriptAsync(YtMusicBridgeScript.Script);
                await _coreWebView.ExecuteScriptAsync("window.__gridOverlayYtm && window.__gridOverlayYtm.emitNow();");
            }
            catch { }
        }
        else if (State.CurrentUrl.Contains("consent.", StringComparison.OrdinalIgnoreCase) ||
                 State.CurrentUrl.Contains("accounts.google.com", StringComparison.OrdinalIgnoreCase))
        {
            State.StatusText = "Нажмите 🌐 для входа / подтверждения Google";
        }

        NotifyStateChanged();
    }

    private void OnWebMessageReceived(object? sender, CoreWebView2WebMessageReceivedEventArgs e)
    {
        if (_disposed) return;

        try
        {
            string raw = e.TryGetWebMessageAsString();
            if (string.IsNullOrWhiteSpace(raw)) return;

            var msg = JsonSerializer.Deserialize<BridgeMessage>(raw, JsonOptions);
            if (msg == null || !string.Equals(msg.Type, "state", StringComparison.OrdinalIgnoreCase))
                return;

            State.IsPageLoaded = true;
            State.IsSignedIn = msg.IsSignedIn;
            State.IsPlaying = msg.IsPlaying;
            State.CurrentTimeSeconds = msg.CurrentTime;
            State.DurationSeconds = msg.Duration;
            State.Volume = Math.Clamp(msg.Volume, 0, 100);
            State.IsMuted = msg.IsMuted;
            State.LikeStatus = string.IsNullOrWhiteSpace(msg.LikeStatus) ? "INDIFFERENT" : msg.LikeStatus;
            State.RepeatMode = string.IsNullOrWhiteSpace(msg.RepeatMode) ? "NONE" : msg.RepeatMode;
            State.IsShuffle = msg.IsShuffle;
            State.CurrentUrl = msg.CurrentUrl ?? State.CurrentUrl;
            State.CurrentPlaylistId = msg.PlaylistId ?? string.Empty;
            State.CurrentVideoId = msg.VideoId ?? string.Empty;

            if (!string.IsNullOrWhiteSpace(msg.Title))
            {
                State.Title = msg.Title;
                State.Artist = string.IsNullOrWhiteSpace(msg.Artist) ? "YouTube Music" : msg.Artist;
                State.Album = msg.Album ?? string.Empty;
                State.StatusText = State.IsPlaying ? "Воспроизведение" : "На паузе";
            }
            else if (!State.HasActiveTrack)
            {
                State.Title = "YouTube Music";
                State.Artist = State.IsSignedIn
                    ? "Выберите плейлист или выполните поиск"
                    : "Нажмите 🌐 чтобы войти, или выберите плейлист";
            }

            if (msg.Queue != null)
                State.Queue = msg.Queue;

            if (msg.Playlists != null && msg.Playlists.Count > 0)
            {
                // Merge newly discovered playlists with previously scraped ones so sidebar playlists aren't lost on /watch
                var byId = State.ScrapedPlaylists.ToDictionary(
                    p => !string.IsNullOrWhiteSpace(p.Id) ? p.Id : p.Title,
                    StringComparer.OrdinalIgnoreCase);

                foreach (var p in msg.Playlists)
                {
                    string key = !string.IsNullOrWhiteSpace(p.Id) ? p.Id : p.Title;
                    if (!string.IsNullOrWhiteSpace(key))
                        byId[key] = p;
                }
                State.ScrapedPlaylists = byId.Values.ToList();
            }

            if (msg.SearchResults != null && msg.SearchResults.Count > 0)
            {
                State.SearchResults = msg.SearchResults;
                State.IsSearching = false;
            }

            if (!string.IsNullOrWhiteSpace(msg.ArtworkUrl) &&
                !string.Equals(_lastArtworkUrl, msg.ArtworkUrl, StringComparison.Ordinal))
            {
                _lastArtworkUrl = msg.ArtworkUrl;
                State.ArtworkUrl = msg.ArtworkUrl;
                _ = LoadArtworkAsync(msg.ArtworkUrl);
            }

            NotifyStateChanged();
        }
        catch (Exception ex)
        {
            _logger.Warn($"Ошибка разбора сообщения YT Music: {ex.Message}");
        }
    }

    private async Task LoadArtworkAsync(string url)
    {
        if (_artworkCache.TryGetValue(url, out var cached))
        {
            CurrentArtwork = cached;
            ArtworkChanged?.Invoke(cached);
            return;
        }

        try
        {
            byte[] bytes = await ImageHttp.GetByteArrayAsync(url);
            if (_disposed) return;

            var bmp = new BitmapImage();
            using (var ms = new MemoryStream(bytes))
            {
                bmp.BeginInit();
                bmp.CacheOption = BitmapCacheOption.OnLoad;
                bmp.StreamSource = ms;
                bmp.EndInit();
            }
            bmp.Freeze();

            if (_artworkCache.Count > 40)
                _artworkCache.Clear();
            _artworkCache[url] = bmp;

            var app = Application.Current;
            if (app != null)
            {
                app.Dispatcher.Invoke(() =>
                {
                    if (!string.Equals(_lastArtworkUrl, url, StringComparison.Ordinal)) return;
                    CurrentArtwork = bmp;
                    ArtworkChanged?.Invoke(bmp);
                });
            }
        }
        catch
        {
            // Ignore transient cover-art fetch failure
        }
    }

    private async Task ExecAsync(string jsCall)
    {
        EnsureStarted();
        if (_coreWebView == null || _disposed) return;

        try
        {
            await _coreWebView.ExecuteScriptAsync($"window.__gridOverlayYtm && window.__gridOverlayYtm.{jsCall};");
        }
        catch (Exception ex)
        {
            _logger.Warn($"JS вызов не выполнен ({jsCall}): {ex.Message}");
        }
    }

    public Task PlayPauseAsync() => ExecAsync("playPause()");
    public Task NextAsync() => ExecAsync("next()");
    public Task PrevAsync() => ExecAsync("prev()");
    public Task SeekAsync(double seconds) => ExecAsync($"seek({seconds.ToString(System.Globalization.CultureInfo.InvariantCulture)})");
    public Task SetVolumeAsync(int volume)
    {
        Settings.LastVolume = Math.Clamp(volume, 0, 100);
        return ExecAsync($"setVolume({Settings.LastVolume})");
    }
    public Task ToggleMuteAsync() => ExecAsync("toggleMute()");
    public Task ToggleLikeAsync() => ExecAsync("toggleLike()");
    public Task ToggleDislikeAsync() => ExecAsync("toggleDislike()");
    public Task ToggleShuffleAsync() => ExecAsync("toggleShuffle()");
    public Task CycleRepeatAsync() => ExecAsync("cycleRepeat()");

    public Task PlayQueueItemAsync(YtTrackItem item)
    {
        string src = JsonSerializer.Serialize(item.Source ?? "queue");
        return ExecAsync($"playQueueItem({item.Index}, {src})");
    }

    public async Task PlayPlaylistAsync(YtPlaylistItem playlist, bool shuffle = false)
    {
        EnsureStarted();
        if (_coreWebView == null) return;

        State.StatusText = $"Открываю «{playlist.Title}»...";
        NotifyStateChanged();

        if (!string.IsNullOrWhiteSpace(playlist.Url))
        {
            Settings.LastPlaylistUrl = playlist.Url;
            SaveSettings();
            string urlJson = JsonSerializer.Serialize(playlist.Url);
            await ExecAsync($"openAndPlayUrl({urlJson}, {(shuffle ? "true" : "false")})");
        }
        else if (playlist.Id.StartsWith("guide:", StringComparison.OrdinalIgnoreCase))
        {
            string titleJson = JsonSerializer.Serialize(playlist.Title);
            await ExecAsync($"playPlaylistByGuideTitle({titleJson}, {(shuffle ? "true" : "false")})");
        }
    }

    public async Task SearchAsync(string query)
    {
        if (string.IsNullOrWhiteSpace(query)) return;
        EnsureStarted();
        State.LastSearchQuery = query.Trim();
        State.IsSearching = true;
        State.SearchResults.Clear();
        State.StatusText = $"Поиск «{State.LastSearchQuery}»...";
        NotifyStateChanged();

        string qJson = JsonSerializer.Serialize(State.LastSearchQuery);
        await ExecAsync($"search({qJson})");
    }

    public Task PlaySearchResultAsync(YtTrackItem item)
    {
        if (string.Equals(item.BrowseType, "playlist", StringComparison.OrdinalIgnoreCase) &&
            !string.IsNullOrWhiteSpace(item.Href))
        {
            return PlayPlaylistAsync(new YtPlaylistItem
            {
                Id = ExtractListId(item.Href),
                Title = item.Title,
                Url = item.Href
            });
        }
        return ExecAsync($"playSearchResult({item.Index})");
    }

    public Task RefreshLibraryPlaylistsAsync()
    {
        State.StatusText = "Обновление списка плейлистов...";
        NotifyStateChanged();
        return ExecAsync("openLibraryPlaylists()");
    }

    public void OpenInteractiveWindow(bool goToSignIn = false)
    {
        EnsureStarted();
        var app = Application.Current;
        if (app == null) return;

        app.Dispatcher.Invoke(() =>
        {
            _hostWindow?.ShowInteractive();
            if (goToSignIn && _coreWebView != null)
            {
                _coreWebView.Navigate("https://accounts.google.com/ServiceLogin?service=youtube&continue=https%3A%2F%2Fmusic.youtube.com%2F");
            }
        });
    }

    public void HideInteractiveWindow()
    {
        Application.Current?.Dispatcher.Invoke(() => _hostWindow?.HideToBackground());
    }

    public (bool Ok, string Message, YtPlaylistItem? Item) AddCustomPlaylist(string rawUrlOrId, string? customTitle = null)
    {
        string input = (rawUrlOrId ?? string.Empty).Trim();
        if (string.IsNullOrWhiteSpace(input))
            return (false, "Введите ссылку на плейлист или трек YouTube Music.", null);

        string url;
        string id = ExtractListId(input);

        if (!string.IsNullOrWhiteSpace(id))
        {
            url = $"https://music.youtube.com/playlist?list={Uri.EscapeDataString(id)}";
        }
        else if (Uri.TryCreate(input, UriKind.Absolute, out var uri) &&
                 (uri.Host.Contains("youtube.com", StringComparison.OrdinalIgnoreCase) ||
                  uri.Host.Contains("youtu.be", StringComparison.OrdinalIgnoreCase)))
        {
            // Normalize youtube.com -> music.youtube.com
            url = uri.Host.Contains("youtu.be", StringComparison.OrdinalIgnoreCase)
                ? $"https://music.youtube.com/watch?v={uri.AbsolutePath.Trim('/')}"
                : input.Replace("www.youtube.com", "music.youtube.com", StringComparison.OrdinalIgnoreCase);
            id = "url:" + Math.Abs(url.GetHashCode());
        }
        else if (Regex.IsMatch(input, @"^[A-Za-z0-9_-]{10,}$") || string.Equals(input, "LM", StringComparison.OrdinalIgnoreCase))
        {
            id = input;
            url = $"https://music.youtube.com/playlist?list={Uri.EscapeDataString(id)}";
        }
        else
        {
            return (false, "Неверный формат ссылки. Вставьте URL вида https://music.youtube.com/playlist?list=...", null);
        }

        string title = !string.IsNullOrWhiteSpace(customTitle)
            ? customTitle.Trim()
            : $"Плейлист #{Settings.CustomPlaylists.Count + 1}";

        var item = new YtPlaylistItem
        {
            Id = id,
            Title = title,
            Subtitle = "Сохранённый плейлист",
            Url = url,
            IsCustom = true,
            Badge = "⭐"
        };

        Settings.CustomPlaylists.RemoveAll(p => string.Equals(p.Id, item.Id, StringComparison.OrdinalIgnoreCase));
        Settings.CustomPlaylists.Insert(0, item);
        SaveSettings();
        NotifyStateChanged();

        return (true, $"Плейлист «{title}» добавлен", item);
    }

    public void RemoveCustomPlaylist(string playlistId)
    {
        if (Settings.CustomPlaylists.RemoveAll(p => string.Equals(p.Id, playlistId, StringComparison.OrdinalIgnoreCase)) > 0)
        {
            SaveSettings();
            NotifyStateChanged();
        }
    }

    private void SaveSettings() => _storage.Save(Settings, "ytmusic-settings.json");

    private static string ExtractListId(string input)
    {
        var match = Regex.Match(input, @"[?&]list=([A-Za-z0-9_-]+)");
        return match.Success ? match.Groups[1].Value : string.Empty;
    }

    private void NotifyStateChanged()
    {
        var app = Application.Current;
        if (app == null || _disposed) return;

        if (app.Dispatcher.CheckAccess())
            StateChanged?.Invoke(State);
        else
            app.Dispatcher.BeginInvoke(() => StateChanged?.Invoke(State));
    }

    public void Dispose()
    {
        if (_disposed) return;
        _disposed = true;

        try { SaveSettings(); } catch { }

        var host = _hostWindow;
        _hostWindow = null;
        _coreWebView = null;

        if (host != null)
        {
            var app = Application.Current;
            if (app != null && !app.Dispatcher.HasShutdownStarted)
                app.Dispatcher.Invoke(() => host.ForceClose());
            else
                host.ForceClose();
        }
    }

    private sealed class BridgeMessage
    {
        public string Type { get; set; } = string.Empty;
        public string Title { get; set; } = string.Empty;
        public string Artist { get; set; } = string.Empty;
        public string Album { get; set; } = string.Empty;
        public string ArtworkUrl { get; set; } = string.Empty;
        public bool IsPlaying { get; set; }
        public double CurrentTime { get; set; }
        public double Duration { get; set; }
        public int Volume { get; set; }
        public bool IsMuted { get; set; }
        public string LikeStatus { get; set; } = "INDIFFERENT";
        public string RepeatMode { get; set; } = "NONE";
        public bool IsShuffle { get; set; }
        public bool IsSignedIn { get; set; }
        public string? CurrentUrl { get; set; }
        public string? PlaylistId { get; set; }
        public string? VideoId { get; set; }
        public List<YtTrackItem>? Queue { get; set; }
        public List<YtPlaylistItem>? Playlists { get; set; }
        public List<YtTrackItem>? SearchResults { get; set; }
    }
}
