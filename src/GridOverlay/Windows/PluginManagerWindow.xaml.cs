using System.Diagnostics;
using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using System.Windows.Media;
using GridOverlay.Plugins;
using GridOverlay.Services;

namespace GridOverlay.Windows;

public partial class PluginManagerWindow : Window
{
    private readonly PluginManager _pluginManager;

    public PluginManagerWindow(PluginManager pluginManager)
    {
        InitializeComponent();
        _pluginManager = pluginManager;

        if (_pluginManager.IsSafeMode)
            SafeModeBadge.Visibility = Visibility.Visible;

        RebuildList();
        Loaded += (_, _) => UiMotion.AnimateDialogEntrance(DialogSurface);
    }

    private void RebuildList()
    {
        PluginsStack.Children.Clear();
        var list = _pluginManager.Plugins;
        EmptyStateText.Visibility = list.Count == 0 ? Visibility.Visible : Visibility.Collapsed;

        for (int i = 0; i < list.Count; i++)
        {
            PluginsStack.Children.Add(CreatePluginCard(list[i], i, list.Count));
        }
    }

    private Border CreatePluginCard(InstalledPluginRecord rec, int index, int total)
    {
        var card = new Border
        {
            Background = (System.Windows.Media.Brush)FindResource("Overlay.Surface.Header"),
            BorderBrush = (System.Windows.Media.Brush)FindResource(
                rec.Status == PluginStatus.Active ? "Overlay.Border.Accent" : "Overlay.Border.Subtle"),
            BorderThickness = new Thickness(1),
            CornerRadius = new CornerRadius(9),
            Padding = new Thickness(12, 10, 12, 10),
            Margin = new Thickness(0, 0, 0, 8)
        };

        var root = new DockPanel();

        // Right controls: Priority Up/Down + Enable/Disable toggle
        var rightPanel = new StackPanel
        {
            Orientation = System.Windows.Controls.Orientation.Horizontal,
            VerticalAlignment = VerticalAlignment.Center
        };
        DockPanel.SetDock(rightPanel, Dock.Right);

        var btnUp = new System.Windows.Controls.Button
        {
            Content = FindResource("Icon.ArrowUp"),
            Width = 36,
            Height = 36,
            FontSize = 16,
            Margin = new Thickness(0, 0, 6, 0),
            IsEnabled = index > 0,
            Style = (Style)FindResource("WidgetActionButtonStyle"),
            ToolTip = "Повысить приоритет"
        };
        btnUp.Click += (_, _) =>
        {
            _pluginManager.MovePriority(rec.Manifest.Id, -1);
            RebuildList();
        };

        var btnDown = new System.Windows.Controls.Button
        {
            Content = FindResource("Icon.ArrowDown"),
            Width = 36,
            Height = 36,
            FontSize = 16,
            Margin = new Thickness(0, 0, 10, 0),
            IsEnabled = index < total - 1,
            Style = (Style)FindResource("WidgetActionButtonStyle"),
            ToolTip = "Понизить приоритет"
        };
        btnDown.Click += (_, _) =>
        {
            _pluginManager.MovePriority(rec.Manifest.Id, +1);
            RebuildList();
        };

        bool isActive = rec.Status == PluginStatus.Active;
        var btnToggle = new System.Windows.Controls.Button
        {
            Content = FindResource("Icon.Power"),
            Width = 42,
            Height = 36,
            FontSize = 17,
            ToolTip = isActive ? "Отключить плагин" : "Включить плагин",
            Style = (Style)FindResource(isActive ? "PrimaryAccentButtonStyle" : "WidgetActionButtonStyle")
        };
        btnToggle.Click += (_, _) =>
        {
            if (rec.Status == PluginStatus.Active)
            {
                _pluginManager.DisablePlugin(rec.Manifest.Id);
                StatusText.Text = $"Плагин «{rec.Manifest.Name}» отключён";
            }
            else
            {
                bool ok = _pluginManager.EnablePlugin(rec.Manifest.Id);
                StatusText.Text = ok
                    ? $"Плагин «{rec.Manifest.Name}» активирован"
                    : $"Ошибка запуска «{rec.Manifest.Name}»: {rec.ErrorMessage}";
            }
            RebuildList();
        };

        rightPanel.Children.Add(btnUp);
        rightPanel.Children.Add(btnDown);
        rightPanel.Children.Add(btnToggle);
        root.Children.Add(rightPanel);

        // Left metadata
        var infoStack = new StackPanel { Margin = new Thickness(0, 0, 12, 0) };

        var titleRow = new StackPanel { Orientation = System.Windows.Controls.Orientation.Horizontal };
        titleRow.Children.Add(new TextBlock
        {
            Text = rec.Manifest.Name,
            FontSize = 14,
            FontWeight = FontWeights.SemiBold,
            Foreground = (System.Windows.Media.Brush)FindResource("Overlay.Text.Primary"),
            VerticalAlignment = VerticalAlignment.Center
        });

        titleRow.Children.Add(new TextBlock
        {
            Text = $"v{rec.Manifest.Version} • {rec.Manifest.Author}",
            FontSize = 11.5,
            Foreground = (System.Windows.Media.Brush)FindResource("Overlay.Text.Secondary"),
            VerticalAlignment = VerticalAlignment.Center,
            Margin = new Thickness(8, 1, 0, 0)
        });

        // Kind badge
        string kindLabel = (rec.Manifest.Kind ?? "logic").ToLowerInvariant() switch
        {
            "theme" => "Тема",
            "widget" => "Виджет",
            "bundle" => "Комплексный",
            _ => "Логика"
        };
        titleRow.Children.Add(CreatePill(kindLabel, "Overlay.Accent.Soft", "Overlay.Accent.Glow"));

        // Status badge
        if (rec.Status == PluginStatus.Active)
            titleRow.Children.Add(CreatePill("● Активен", "#2434D399", "Overlay.Success.Brush"));
        else if (rec.Status == PluginStatus.Faulted)
            titleRow.Children.Add(CreatePill("⚠ Ошибка", "#35E11D48", "Overlay.Danger.Hover"));
        else
            titleRow.Children.Add(CreatePill("○ Выключен", "#22ABA0C8", "Overlay.Text.Secondary"));

        infoStack.Children.Add(titleRow);

        if (!string.IsNullOrWhiteSpace(rec.Manifest.Description))
        {
            infoStack.Children.Add(new TextBlock
            {
                Text = rec.Manifest.Description,
                FontSize = 12,
                Foreground = (System.Windows.Media.Brush)FindResource("Overlay.Text.Secondary"),
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 4, 0, 0)
            });
        }

        // Capabilities & ID row
        string caps = rec.Manifest.Capabilities.Count > 0
            ? $"ID: {rec.Manifest.Id}   |   Права: {string.Join(", ", rec.Manifest.Capabilities)}"
            : $"ID: {rec.Manifest.Id}";
        infoStack.Children.Add(new TextBlock
        {
            Text = caps,
            FontSize = 10.5,
            Foreground = (System.Windows.Media.Brush)FindResource("Overlay.Text.Muted"),
            Margin = new Thickness(0, 4, 0, 0)
        });

        if (!string.IsNullOrWhiteSpace(rec.ErrorMessage))
        {
            infoStack.Children.Add(new TextBlock
            {
                Text = $"Ошибка: {rec.ErrorMessage}",
                FontSize = 11.5,
                Foreground = (System.Windows.Media.Brush)FindResource("Overlay.Danger.Hover"),
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 4, 0, 0)
            });
        }

        if (rec.ActiveConflicts.Count > 0)
        {
            infoStack.Children.Add(new TextBlock
            {
                Text = $"⚡ Внимание: {string.Join("; ", rec.ActiveConflicts)}",
                FontSize = 11.5,
                Foreground = (System.Windows.Media.Brush)FindResource("Overlay.Warning.Brush"),
                TextWrapping = TextWrapping.Wrap,
                Margin = new Thickness(0, 3, 0, 0)
            });
        }

        root.Children.Add(infoStack);
        card.Child = root;
        return card;
    }

    private Border CreatePill(string text, string bgKeyOrHex, string fgResourceKey)
    {
        System.Windows.Media.Brush bg = bgKeyOrHex.StartsWith('#')
            ? new SolidColorBrush((System.Windows.Media.Color)System.Windows.Media.ColorConverter.ConvertFromString(bgKeyOrHex))
            : (System.Windows.Media.Brush)FindResource(bgKeyOrHex);

        return new Border
        {
            Background = bg,
            CornerRadius = new CornerRadius(5),
            Padding = new Thickness(6, 1.5, 6, 1.5),
            Margin = new Thickness(7, 0, 0, 0),
            VerticalAlignment = VerticalAlignment.Center,
            Child = new TextBlock
            {
                Text = text,
                FontSize = 10.5,
                FontWeight = FontWeights.SemiBold,
                Foreground = (System.Windows.Media.Brush)FindResource(fgResourceKey)
            }
        };
    }

    private void BtnLoadPlugin_Click(object sender, RoutedEventArgs e)
    {
        var dlg = new Microsoft.Win32.OpenFileDialog
        {
            Title = "Выберите плагин (.goplugin, .zip или plugin.json)",
            Filter = "Плагины GridOverlay (*.goplugin;*.zip;plugin.json)|*.goplugin;*.zip;plugin.json|Все файлы (*.*)|*.*",
            Multiselect = true
        };

        if (dlg.ShowDialog(this) != true) return;

        foreach (var file in dlg.FileNames)
        {
            var (_, message, _) = _pluginManager.InstallFromPath(file);
            StatusText.Text = message;
        }
        RebuildList();
        Loaded += (_, _) => UiMotion.AnimateDialogEntrance(DialogSurface);
    }

    private void BtnOpenFolder_Click(object sender, RoutedEventArgs e)
    {
        try
        {
            Process.Start(new ProcessStartInfo
            {
                FileName = PluginManager.PluginsRootDir,
                UseShellExecute = true
            });
        }
        catch { }
    }

    private void BtnRefresh_Click(object sender, RoutedEventArgs e)
    {
        _pluginManager.DiscoverPlugins();
        StatusText.Text = $"Найдено плагинов: {_pluginManager.Plugins.Count}";
        RebuildList();
        Loaded += (_, _) => UiMotion.AnimateDialogEntrance(DialogSurface);
    }

    private void BtnAskReset_Click(object sender, RoutedEventArgs e)
    {
        ChkDeleteFiles.IsChecked = false;
        ResetConfirmPanel.Visibility = Visibility.Visible;
        UiMotion.AnimateSectionReveal(ResetConfirmPanel, 0, -6);
    }

    private void BtnCancelReset_Click(object sender, RoutedEventArgs e)
    {
        UiMotion.AnimateOpacity(ResetConfirmPanel, 0, 160, UiMotion.EaseInOutSmooth, () =>
        {
            ResetConfirmPanel.Visibility = Visibility.Collapsed;
            ResetConfirmPanel.Opacity = 1;
        });
    }

    private void BtnConfirmReset_Click(object sender, RoutedEventArgs e)
    {
        bool deleteFiles = ChkDeleteFiles.IsChecked == true;
        _pluginManager.ResetAllPlugins(deleteFiles);
        ResetConfirmPanel.Visibility = Visibility.Collapsed;
        StatusText.Text = deleteFiles ? "Все плагины отключены и удалены" : "Все плагины сброшены и отключены";
        RebuildList();
        Loaded += (_, _) => UiMotion.AnimateDialogEntrance(DialogSurface);
    }

    private void Window_DragOver(object sender, System.Windows.DragEventArgs e)
    {
        e.Effects = e.Data.GetDataPresent(System.Windows.DataFormats.FileDrop)
            ? System.Windows.DragDropEffects.Copy
            : System.Windows.DragDropEffects.None;
        e.Handled = true;
    }

    private void Window_Drop(object sender, System.Windows.DragEventArgs e)
    {
        if (!e.Data.GetDataPresent(System.Windows.DataFormats.FileDrop)) return;
        if (e.Data.GetData(System.Windows.DataFormats.FileDrop) is string[] files)
        {
            foreach (var f in files)
            {
                var (_, msg, _) = _pluginManager.InstallFromPath(f);
                StatusText.Text = msg;
            }
            RebuildList();
        }
    }

    private void BtnClose_Click(object sender, RoutedEventArgs e) => Close();

    private void Window_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Escape) Close();
    }
}
