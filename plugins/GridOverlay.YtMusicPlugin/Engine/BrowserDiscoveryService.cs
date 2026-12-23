using System.Diagnostics;
using System.IO;
using System.Text.Json;
using System.Text.RegularExpressions;
using GridOverlay.YtMusicPlugin.Models;
using Microsoft.Win32;

namespace GridOverlay.YtMusicPlugin.Engine;

/// <summary>
/// Discovers web browsers installed on the user's Windows PC, scans Chromium browser profiles
/// for installed extensions (resolving localized manifest names & popups), stages extensions
/// cleanly for WebView2 (excluding Chromium-reserved _metadata directories), and launches URLs
/// in any user-selected external browser.
/// </summary>
public static class BrowserDiscoveryService
{
    public const string BuiltInBrowserId = "webview2";

    private sealed record KnownBrowserSpec(
        string Id,
        string Name,
        string ShortName,
        string ExeName,
        bool IsChromium,
        string[] CandidateExePaths,
        string? UserDataRelativeLocalAppData,
        string? UserDataRelativeRoamingAppData = null);

    private static KnownBrowserSpec[] BuildKnownSpecs()
    {
        string pf = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFiles);
        string pf86 = Environment.GetFolderPath(Environment.SpecialFolder.ProgramFilesX86);
        string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        string roaming = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);

        return
        [
            new KnownBrowserSpec(
                "chrome", "Google Chrome", "Chrome", "chrome.exe", true,
                [
                    Path.Combine(pf, "Google", "Chrome", "Application", "chrome.exe"),
                    Path.Combine(pf86, "Google", "Chrome", "Application", "chrome.exe"),
                    Path.Combine(local, "Google", "Chrome", "Application", "chrome.exe")
                ],
                Path.Combine(local, "Google", "Chrome", "User Data")),

            new KnownBrowserSpec(
                "edge", "Microsoft Edge", "Edge", "msedge.exe", true,
                [
                    Path.Combine(pf86, "Microsoft", "Edge", "Application", "msedge.exe"),
                    Path.Combine(pf, "Microsoft", "Edge", "Application", "msedge.exe"),
                    Path.Combine(local, "Microsoft", "Edge", "Application", "msedge.exe")
                ],
                Path.Combine(local, "Microsoft", "Edge", "User Data")),

            new KnownBrowserSpec(
                "yandex", "Yandex Browser", "Yandex", "browser.exe", true,
                [
                    Path.Combine(local, "Yandex", "YandexBrowser", "Application", "browser.exe"),
                    Path.Combine(pf86, "Yandex", "YandexBrowser", "Application", "browser.exe"),
                    Path.Combine(pf, "Yandex", "YandexBrowser", "Application", "browser.exe")
                ],
                Path.Combine(local, "Yandex", "YandexBrowser", "User Data")),

            new KnownBrowserSpec(
                "brave", "Brave Browser", "Brave", "brave.exe", true,
                [
                    Path.Combine(pf, "BraveSoftware", "Brave-Browser", "Application", "brave.exe"),
                    Path.Combine(pf86, "BraveSoftware", "Brave-Browser", "Application", "brave.exe"),
                    Path.Combine(local, "BraveSoftware", "Brave-Browser", "Application", "brave.exe")
                ],
                Path.Combine(local, "BraveSoftware", "Brave-Browser", "User Data")),

            new KnownBrowserSpec(
                "opera-gx", "Opera GX", "Opera GX", "opera.exe", true,
                [
                    Path.Combine(local, "Programs", "Opera GX", "opera.exe"),
                    Path.Combine(pf, "Opera GX", "opera.exe")
                ],
                null,
                Path.Combine(roaming, "Opera Software", "Opera GX Stable")),

            new KnownBrowserSpec(
                "opera", "Opera", "Opera", "opera.exe", true,
                [
                    Path.Combine(local, "Programs", "Opera", "opera.exe"),
                    Path.Combine(pf, "Opera", "opera.exe")
                ],
                null,
                Path.Combine(roaming, "Opera Software", "Opera Stable")),

            new KnownBrowserSpec(
                "vivaldi", "Vivaldi", "Vivaldi", "vivaldi.exe", true,
                [
                    Path.Combine(local, "Vivaldi", "Application", "vivaldi.exe"),
                    Path.Combine(pf, "Vivaldi", "Application", "vivaldi.exe")
                ],
                Path.Combine(local, "Vivaldi", "User Data")),

            new KnownBrowserSpec(
                "chromium", "Chromium", "Chromium", "chrome.exe", true,
                [
                    Path.Combine(local, "Chromium", "Application", "chrome.exe"),
                    Path.Combine(pf, "Chromium", "Application", "chrome.exe")
                ],
                Path.Combine(local, "Chromium", "User Data")),

            new KnownBrowserSpec(
                "firefox", "Mozilla Firefox", "Firefox", "firefox.exe", false,
                [
                    Path.Combine(pf, "Mozilla Firefox", "firefox.exe"),
                    Path.Combine(pf86, "Mozilla Firefox", "firefox.exe")
                ],
                null),

            new KnownBrowserSpec(
                "zen", "Zen Browser", "Zen", "zen.exe", false,
                [
                    Path.Combine(pf, "Zen Browser", "zen.exe"),
                    Path.Combine(local, "Programs", "Zen Browser", "zen.exe")
                ],
                null),

            new KnownBrowserSpec(
                "librewolf", "LibreWolf", "LibreWolf", "librewolf.exe", false,
                [
                    Path.Combine(pf, "LibreWolf", "librewolf.exe")
                ],
                null),

            new KnownBrowserSpec(
                "waterfox", "Waterfox", "Waterfox", "waterfox.exe", false,
                [
                    Path.Combine(pf, "Waterfox", "waterfox.exe")
                ],
                null)
        ];
    }

    public static List<DetectedBrowserInfo> DetectInstalledBrowsers()
    {
        var specs = BuildKnownSpecs();
        var result = new List<DetectedBrowserInfo>
        {
            new()
            {
                Id = BuiltInBrowserId,
                Name = "Встроенный (WebView2)",
                ShortName = "WebView2",
                ExecutablePath = string.Empty,
                IsBuiltIn = true,
                IsChromium = true
            }
        };

        var seenExePaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        void TryAddBrowser(string? regName, string exePath, KnownBrowserSpec? matchedSpec)
        {
            if (string.IsNullOrWhiteSpace(exePath)) return;
            string fullPath;
            try
            {
                fullPath = Path.GetFullPath(exePath.Trim().Trim('"'));
            }
            catch
            {
                return;
            }

            if (!File.Exists(fullPath)) return;

            string fileName = Path.GetFileName(fullPath);
            if (fileName.Equals("iexplore.exe", StringComparison.OrdinalIgnoreCase))
                return;

            if (!seenExePaths.Add(fullPath))
                return;

            matchedSpec ??= MatchSpec(fullPath, regName, specs);

            string displayName = matchedSpec?.Name
                ?? (!string.IsNullOrWhiteSpace(regName) ? regName.Trim() : Path.GetFileNameWithoutExtension(fullPath));
            string shortName = matchedSpec?.ShortName ?? MakeShortName(displayName);
            string id = matchedSpec?.Id ?? ("ext:" + SanitizeKey(displayName + "_" + fileName));

            string? userData = matchedSpec?.UserDataRelativeLocalAppData ?? matchedSpec?.UserDataRelativeRoamingAppData;
            if (string.IsNullOrWhiteSpace(userData) || !Directory.Exists(userData))
                userData = InferChromiumUserDataPath(fullPath, displayName);

            bool isChromium = matchedSpec?.IsChromium ?? (!string.IsNullOrWhiteSpace(userData));

            var info = new DetectedBrowserInfo
            {
                Id = id,
                Name = displayName,
                ShortName = shortName,
                ExecutablePath = fullPath,
                UserDataPath = userData,
                IsBuiltIn = false,
                IsChromium = isChromium
            };

            if (isChromium && !string.IsNullOrWhiteSpace(userData) && Directory.Exists(userData))
                info.ExtensionCount = CountExtensionsQuick(userData);

            result.Add(info);
        }

        // 1. Scan Windows StartMenuInternet registry (HKCU & HKLM, native + WOW6432Node)
        ScanStartMenuInternet(Registry.CurrentUser, @"SOFTWARE\Clients\StartMenuInternet", specs, TryAddBrowser);
        ScanStartMenuInternet(Registry.LocalMachine, @"SOFTWARE\Clients\StartMenuInternet", specs, TryAddBrowser);
        ScanStartMenuInternet(Registry.LocalMachine, @"SOFTWARE\WOW6432Node\Clients\StartMenuInternet", specs, TryAddBrowser);

        // 2. Scan known install paths for browsers that may not register under StartMenuInternet (e.g., Yandex, Opera GX)
        foreach (var spec in specs)
        {
            foreach (var candidate in spec.CandidateExePaths)
            {
                if (File.Exists(candidate))
                {
                    TryAddBrowser(spec.Name, candidate, spec);
                    break;
                }
            }
        }

        // Sort detected external browsers: Chromium with extensions first, then alphabetical
        var builtIn = result[0];
        var externals = result.Skip(1)
            .OrderByDescending(b => b.ExtensionCount > 0)
            .ThenByDescending(b => b.IsChromium)
            .ThenBy(b => b.Name, StringComparer.OrdinalIgnoreCase)
            .ToList();

        var ordered = new List<DetectedBrowserInfo> { builtIn };
        ordered.AddRange(externals);
        return ordered;
    }

    private static void ScanStartMenuInternet(
        RegistryKey root,
        string subKeyPath,
        KnownBrowserSpec[] specs,
        Action<string?, string, KnownBrowserSpec?> addCallback)
    {
        try
        {
            using var clientsKey = root.OpenSubKey(subKeyPath);
            if (clientsKey == null) return;

            foreach (string keyName in clientsKey.GetSubKeyNames())
            {
                try
                {
                    using var browserKey = clientsKey.OpenSubKey(keyName);
                    if (browserKey == null) continue;

                    string? displayName = browserKey.GetValue(null) as string;
                    using var cmdKey = browserKey.OpenSubKey(@"shell\open\command");
                    string? rawCmd = cmdKey?.GetValue(null) as string;
                    string? exe = ExtractExecutableFromCommand(rawCmd);
                    if (string.IsNullOrWhiteSpace(exe)) continue;

                    var spec = MatchSpec(exe, displayName ?? keyName, specs);
                    addCallback(displayName ?? keyName, exe, spec);
                }
                catch { }
            }
        }
        catch { }
    }

    private static string? ExtractExecutableFromCommand(string? raw)
    {
        if (string.IsNullOrWhiteSpace(raw)) return null;
        string s = raw.Trim();
        if (s.StartsWith('"'))
        {
            int endQuote = s.IndexOf('"', 1);
            if (endQuote > 1)
                return s.Substring(1, endQuote - 1);
        }

        int exeIdx = s.IndexOf(".exe", StringComparison.OrdinalIgnoreCase);
        if (exeIdx > 0)
            return s.Substring(0, exeIdx + 4).Trim('"');

        return s.Split(' ', StringSplitOptions.RemoveEmptyEntries).FirstOrDefault();
    }

    private static KnownBrowserSpec? MatchSpec(string exePath, string? name, KnownBrowserSpec[] specs)
    {
        string lowerPath = exePath.ToLowerInvariant();
        string lowerName = (name ?? string.Empty).ToLowerInvariant();

        if (lowerPath.Contains("opera gx") || lowerName.Contains("opera gx"))
            return specs.FirstOrDefault(s => s.Id == "opera-gx");
        if (lowerPath.Contains("yandex") || lowerName.Contains("yandex") || lowerName.Contains("яндекс"))
            return specs.FirstOrDefault(s => s.Id == "yandex");
        if (lowerPath.Contains("chromium"))
            return specs.FirstOrDefault(s => s.Id == "chromium");

        string fileName = Path.GetFileName(exePath);
        foreach (var spec in specs)
        {
            if (fileName.Equals(spec.ExeName, StringComparison.OrdinalIgnoreCase))
                return spec;
        }
        return null;
    }

    private static string? InferChromiumUserDataPath(string exePath, string displayName)
    {
        string local = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        string roaming = Environment.GetFolderPath(Environment.SpecialFolder.ApplicationData);
        string lower = (exePath + " " + displayName).ToLowerInvariant();

        if (lower.Contains("chrome")) return ExistingDir(Path.Combine(local, "Google", "Chrome", "User Data"));
        if (lower.Contains("edge")) return ExistingDir(Path.Combine(local, "Microsoft", "Edge", "User Data"));
        if (lower.Contains("yandex") || lower.Contains("яндекс")) return ExistingDir(Path.Combine(local, "Yandex", "YandexBrowser", "User Data"));
        if (lower.Contains("brave")) return ExistingDir(Path.Combine(local, "BraveSoftware", "Brave-Browser", "User Data"));
        if (lower.Contains("vivaldi")) return ExistingDir(Path.Combine(local, "Vivaldi", "User Data"));
        if (lower.Contains("opera gx")) return ExistingDir(Path.Combine(roaming, "Opera Software", "Opera GX Stable"));
        if (lower.Contains("opera")) return ExistingDir(Path.Combine(roaming, "Opera Software", "Opera Stable"));
        return null;
    }

    private static string? ExistingDir(string path) => Directory.Exists(path) ? path : null;

    private static int CountExtensionsQuick(string userDataPath)
    {
        int count = 0;
        var seen = new HashSet<string>(StringComparer.OrdinalIgnoreCase);
        foreach (var (_, extRoot) in EnumerateExtensionRoots(userDataPath))
        {
            try
            {
                foreach (var extDir in Directory.EnumerateDirectories(extRoot))
                {
                    string extId = Path.GetFileName(extDir);
                    if (string.IsNullOrWhiteSpace(extId) || extId.Equals("Temp", StringComparison.OrdinalIgnoreCase))
                        continue;
                    var verDir = FindLatestVersionFolder(extDir);
                    if (verDir != null && File.Exists(Path.Combine(verDir, "manifest.json")))
                    {
                        if (seen.Add(extId))
                            count++;
                    }
                }
            }
            catch { }
        }
        return count;
    }

    public static List<BrowserExtensionInfo> DiscoverExtensions(
        DetectedBrowserInfo? browser,
        IEnumerable<string>? customFolders = null)
    {
        var results = new List<BrowserExtensionInfo>();
        var seenPaths = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

        // 1. Custom manually added folders first
        if (customFolders != null)
        {
            foreach (string rawFolder in customFolders)
            {
                if (string.IsNullOrWhiteSpace(rawFolder) || !Directory.Exists(rawFolder)) continue;
                string folder = ResolveManifestFolder(rawFolder) ?? rawFolder;
                if (!File.Exists(Path.Combine(folder, "manifest.json"))) continue;

                string norm = NormalizePath(folder);
                if (!seenPaths.Add(norm)) continue;

                var info = ParseExtensionFolder(folder, "custom", "Своя папка", "Custom", Path.GetFileName(folder), isCustom: true);
                if (info != null)
                    results.Add(info);
            }
        }

        // 2. Extensions from the specified Chromium browser's profiles
        if (browser != null && browser.IsChromium && !string.IsNullOrWhiteSpace(browser.UserDataPath) && Directory.Exists(browser.UserDataPath))
        {
            var seenExtIds = new HashSet<string>(StringComparer.OrdinalIgnoreCase);

            foreach (var (profileName, extRoot) in EnumerateExtensionRoots(browser.UserDataPath))
            {
                try
                {
                    foreach (var extDir in Directory.EnumerateDirectories(extRoot))
                    {
                        string extId = Path.GetFileName(extDir);
                        if (string.IsNullOrWhiteSpace(extId) || extId.Equals("Temp", StringComparison.OrdinalIgnoreCase))
                            continue;

                        string? verDir = FindLatestVersionFolder(extDir);
                        if (verDir == null) continue;

                        string norm = NormalizePath(verDir);
                        if (!seenPaths.Add(norm)) continue;
                        if (!seenExtIds.Add(extId)) continue;

                        var info = ParseExtensionFolder(verDir, browser.Id, browser.ShortName, profileName, extId, isCustom: false);
                        if (info != null)
                            results.Add(info);
                    }
                }
                catch { }
            }
        }

        return results
            .OrderByDescending(e => e.IsCustom)
            .ThenBy(e => e.Name, StringComparer.OrdinalIgnoreCase)
            .ToList();
    }

    public static string? ResolveManifestFolder(string folderPath)
    {
        if (File.Exists(Path.Combine(folderPath, "manifest.json")))
            return folderPath;

        return FindLatestVersionFolder(folderPath);
    }

    private static IEnumerable<(string ProfileName, string ExtensionsRoot)> EnumerateExtensionRoots(string userDataPath)
    {
        // Opera / Opera GX puts Extensions directly inside UserDataPath
        string directExt = Path.Combine(userDataPath, "Extensions");
        if (Directory.Exists(directExt))
            yield return ("Default", directExt);

        // Standard Chromium profiles: Default, Profile 1, Profile 2, ...
        string defaultExt = Path.Combine(userDataPath, "Default", "Extensions");
        if (Directory.Exists(defaultExt))
            yield return ("Default", defaultExt);

        string[] subDirs;
        try
        {
            subDirs = Directory.GetDirectories(userDataPath, "Profile *");
        }
        catch
        {
            yield break;
        }

        foreach (var profileDir in subDirs.OrderBy(d => d, StringComparer.OrdinalIgnoreCase))
        {
            string extDir = Path.Combine(profileDir, "Extensions");
            if (Directory.Exists(extDir))
                yield return (Path.GetFileName(profileDir), extDir);
        }
    }

    private static string? FindLatestVersionFolder(string extIdFolder)
    {
        try
        {
            var candidates = Directory.GetDirectories(extIdFolder)
                .Where(d => File.Exists(Path.Combine(d, "manifest.json")))
                .OrderByDescending(d => ParseVersionTuple(Path.GetFileName(d)))
                .ThenByDescending(d => Path.GetFileName(d), StringComparer.OrdinalIgnoreCase)
                .ToList();
            return candidates.FirstOrDefault();
        }
        catch
        {
            return null;
        }
    }

    private static (int A, int B, int C, int D) ParseVersionTuple(string folderName)
    {
        var nums = Regex.Matches(folderName, @"\d+")
            .Select(m => int.TryParse(m.Value, out int n) ? n : 0)
            .Take(4)
            .ToArray();
        return (
            nums.Length > 0 ? nums[0] : 0,
            nums.Length > 1 ? nums[1] : 0,
            nums.Length > 2 ? nums[2] : 0,
            nums.Length > 3 ? nums[3] : 0);
    }

    private static BrowserExtensionInfo? ParseExtensionFolder(
        string versionFolder,
        string browserId,
        string browserName,
        string profileName,
        string extId,
        bool isCustom)
    {
        try
        {
            string manifestPath = Path.Combine(versionFolder, "manifest.json");
            if (!File.Exists(manifestPath)) return null;

            string json = File.ReadAllText(manifestPath);
            using var doc = JsonDocument.Parse(json, new JsonDocumentOptions
            {
                AllowTrailingCommas = true,
                CommentHandling = JsonCommentHandling.Skip
            });

            var root = doc.RootElement;

            // Skip browser visual themes (not functional extensions)
            if (root.TryGetProperty("theme", out _))
                return null;

            string rawName = GetString(root, "name") ?? extId;
            string version = GetString(root, "version") ?? string.Empty;
            string? defaultLocale = GetString(root, "default_locale");

            string resolvedName = ResolveLocalizedMessage(rawName, versionFolder, defaultLocale);
            if (string.IsNullOrWhiteSpace(resolvedName))
                resolvedName = extId;

            string? popup = null;
            if (root.TryGetProperty("action", out var actionEl) && actionEl.ValueKind == JsonValueKind.Object)
                popup = GetString(actionEl, "default_popup");
            if (string.IsNullOrWhiteSpace(popup) &&
                root.TryGetProperty("browser_action", out var browserActionEl) &&
                browserActionEl.ValueKind == JsonValueKind.Object)
                popup = GetString(browserActionEl, "default_popup");

            string? options = GetString(root, "options_page");
            if (string.IsNullOrWhiteSpace(options) &&
                root.TryGetProperty("options_ui", out var optionsUiEl) &&
                optionsUiEl.ValueKind == JsonValueKind.Object)
                options = GetString(optionsUiEl, "page");

            return new BrowserExtensionInfo
            {
                Key = NormalizePath(versionFolder),
                ExtensionId = extId,
                Name = resolvedName.Trim(),
                Version = version,
                BrowserId = browserId,
                BrowserName = browserName,
                ProfileName = profileName,
                SourceFolderPath = versionFolder,
                PopupRelativePath = popup?.TrimStart('/'),
                OptionsRelativePath = options?.TrimStart('/'),
                IsCustom = isCustom
            };
        }
        catch
        {
            return null;
        }
    }

    private static string ResolveLocalizedMessage(string raw, string extensionFolder, string? defaultLocale)
    {
        if (string.IsNullOrWhiteSpace(raw) || !raw.Contains("__MSG_", StringComparison.Ordinal))
            return raw;

        var match = Regex.Match(raw, @"__MSG_([A-Za-z0-9_@\-]+)__");
        if (!match.Success) return raw;

        string msgKey = match.Groups[1].Value;
        string localesDir = Path.Combine(extensionFolder, "_locales");
        if (!Directory.Exists(localesDir)) return raw;

        var preferredLocales = new List<string>();
        preferredLocales.Add("ru");
        if (!string.IsNullOrWhiteSpace(defaultLocale))
            preferredLocales.Add(defaultLocale);
        preferredLocales.Add("en");
        preferredLocales.Add("en_US");
        preferredLocales.Add("en_GB");

        try
        {
            foreach (var dir in Directory.GetDirectories(localesDir))
                preferredLocales.Add(Path.GetFileName(dir));
        }
        catch { }

        foreach (string locale in preferredLocales.Distinct(StringComparer.OrdinalIgnoreCase))
        {
            string msgPath = Path.Combine(localesDir, locale, "messages.json");
            if (!File.Exists(msgPath)) continue;

            try
            {
                using var doc = JsonDocument.Parse(File.ReadAllText(msgPath), new JsonDocumentOptions
                {
                    AllowTrailingCommas = true,
                    CommentHandling = JsonCommentHandling.Skip
                });

                foreach (var prop in doc.RootElement.EnumerateObject())
                {
                    if (prop.Name.Equals(msgKey, StringComparison.OrdinalIgnoreCase) &&
                        prop.Value.ValueKind == JsonValueKind.Object)
                    {
                        string? message = GetString(prop.Value, "message");
                        if (!string.IsNullOrWhiteSpace(message))
                            return raw.Replace(match.Value, message, StringComparison.Ordinal);
                    }
                }
            }
            catch { }
        }

        return raw;
    }

    /// <summary>
    /// Stages an unpacked Chromium extension into a clean directory under plugin data,
    /// omitting reserved directories like _metadata that cause WebView2 AddBrowserExtensionAsync to reject Store extensions.
    /// </summary>
    public static string StageExtensionForWebView2(string sourceFolder, string stagingRoot)
    {
        Directory.CreateDirectory(stagingRoot);
        string safeName = SanitizeKey(Path.GetFileName(Path.GetDirectoryName(sourceFolder) ?? "ext") + "_" + Path.GetFileName(sourceFolder));
        if (safeName.Length > 64) safeName = safeName.Substring(0, 64);

        string targetDir = Path.Combine(stagingRoot, safeName);
        string markerFile = Path.Combine(targetDir, ".gridoverlay_source");
        string normalizedSource = NormalizePath(sourceFolder);

        if (Directory.Exists(targetDir) &&
            File.Exists(Path.Combine(targetDir, "manifest.json")) &&
            File.Exists(markerFile) &&
            string.Equals(File.ReadAllText(markerFile).Trim(), normalizedSource, StringComparison.OrdinalIgnoreCase))
        {
            return targetDir;
        }

        if (Directory.Exists(targetDir))
        {
            try { Directory.Delete(targetDir, recursive: true); } catch { }
        }

        CopyExtensionDirectoryClean(sourceFolder, targetDir, isRoot: true);
        File.WriteAllText(markerFile, normalizedSource);
        return targetDir;
    }

    private static void CopyExtensionDirectoryClean(string sourceDir, string targetDir, bool isRoot)
    {
        Directory.CreateDirectory(targetDir);

        foreach (string file in Directory.GetFiles(sourceDir))
        {
            string fileName = Path.GetFileName(file);
            if (isRoot && fileName.StartsWith("_", StringComparison.Ordinal))
                continue;

            File.Copy(file, Path.Combine(targetDir, fileName), overwrite: true);
        }

        foreach (string subDir in Directory.GetDirectories(sourceDir))
        {
            string dirName = Path.GetFileName(subDir);
            // Chromium forbids top-level directories starting with '_' except '_locales'
            if (isRoot && dirName.StartsWith("_", StringComparison.Ordinal) &&
                !dirName.Equals("_locales", StringComparison.OrdinalIgnoreCase))
            {
                continue;
            }

            CopyExtensionDirectoryClean(subDir, Path.Combine(targetDir, dirName), isRoot: false);
        }
    }

    public static (bool Ok, string Message) LaunchUrlInBrowser(DetectedBrowserInfo browser, string url)
    {
        if (browser.IsBuiltIn)
            return (true, "Открыто во встроенном окне WebView2.");

        if (string.IsNullOrWhiteSpace(browser.ExecutablePath) || !File.Exists(browser.ExecutablePath))
            return (false, $"Браузер «{browser.Name}» не найден по пути: {browser.ExecutablePath}");

        try
        {
            string safeUrl = string.IsNullOrWhiteSpace(url) ? "https://music.youtube.com/" : url;
            string args = browser.IsChromium
                ? $"--new-window \"{safeUrl}\""
                : $"-new-window \"{safeUrl}\"";

            Process.Start(new ProcessStartInfo
            {
                FileName = browser.ExecutablePath,
                Arguments = args,
                UseShellExecute = false
            });

            return (true, $"Окно открыто в {browser.Name}.");
        }
        catch (Exception ex)
        {
            return (false, $"Не удалось запустить {browser.Name}: {ex.Message}");
        }
    }

    public static string NormalizePath(string path)
    {
        try
        {
            return Path.GetFullPath(path).TrimEnd(Path.DirectorySeparatorChar, Path.AltDirectorySeparatorChar);
        }
        catch
        {
            return path.Trim();
        }
    }

    private static string? GetString(JsonElement obj, string propName)
    {
        if (obj.TryGetProperty(propName, out var el) && el.ValueKind == JsonValueKind.String)
            return el.GetString();
        return null;
    }

    private static string MakeShortName(string fullName)
    {
        var parts = fullName.Split(' ', StringSplitOptions.RemoveEmptyEntries);
        if (parts.Length >= 2 && (parts[0].Equals("Google", StringComparison.OrdinalIgnoreCase) ||
                                  parts[0].Equals("Microsoft", StringComparison.OrdinalIgnoreCase) ||
                                  parts[0].Equals("Mozilla", StringComparison.OrdinalIgnoreCase)))
        {
            return parts[1];
        }
        return parts.FirstOrDefault() ?? fullName;
    }

    private static string SanitizeKey(string raw) =>
        Regex.Replace(raw, @"[^A-Za-z0-9_\-]+", "_").Trim('_');
}
