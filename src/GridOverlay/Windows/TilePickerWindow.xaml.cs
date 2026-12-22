using System.Windows;
using System.Windows.Controls;
using System.Windows.Input;
using GridOverlay.Models;
using GridOverlay.Plugins;
using GridOverlay.Services;

namespace GridOverlay.Windows;

public partial class TilePickerWindow : Window
{
    private readonly HashSet<IntPtr> _excludeHandles;
    private List<WindowInfo> _allWindows = new();

    public TileKind? SelectedKind { get; private set; }
    public WindowInfo? SelectedWindow { get; private set; }
    public RegisteredWidgetEntry? SelectedPluginWidget { get; private set; }

    public TilePickerWindow(
        HashSet<IntPtr> excludeHandles,
        IReadOnlyList<RegisteredWidgetEntry>? pluginWidgets = null,
        bool windowsOnly = false,
        string? initialSearch = null)
    {
        InitializeComponent();
        _excludeHandles = excludeHandles;

        if (windowsOnly)
        {
            HeaderTitle.Text = "Привязать окно Windows";
            WidgetsSection.Visibility = Visibility.Collapsed;
        }
        else if (pluginWidgets != null)
        {
            foreach (var entry in pluginWidgets)
            {
                var btn = new System.Windows.Controls.Button
                {
                    Content = new TextBlock
                    {
                        Text = entry.Definition.Icon,
                        FontSize = 22,
                        HorizontalAlignment = System.Windows.HorizontalAlignment.Center,
                        VerticalAlignment = VerticalAlignment.Center
                    },
                    Width = 64,
                    Height = 56,
                    Margin = new Thickness(0, 0, 10, 8),
                    Style = (Style)FindResource("WidgetActionButtonStyle"),
                    ToolTip = $"{entry.Definition.DisplayName} ({entry.PluginId})"
                };

                btn.Click += (_, _) =>
                {
                    SelectedKind = TileKind.PluginWidget;
                    SelectedPluginWidget = entry;
                    DialogResult = true;
                };
                WidgetsPanel.Children.Add(btn);
            }
        }

        if (!string.IsNullOrWhiteSpace(initialSearch))
            SearchBox.Text = initialSearch;

        RefreshWindows();
        Loaded += (_, _) => UiMotion.AnimateDialogEntrance(DialogSurface);
    }

    private void RefreshWindows()
    {
        _allWindows = WindowEnumerator.GetOpenWindows(_excludeHandles);
        ApplyFilter();
    }

    private void ApplyFilter()
    {
        var q = SearchBox.Text.Trim();
        if (string.IsNullOrEmpty(q))
        {
            WindowsList.ItemsSource = _allWindows;
        }
        else
        {
            WindowsList.ItemsSource = _allWindows
                .Where(w => w.Title.Contains(q, StringComparison.OrdinalIgnoreCase) ||
                            w.ProcessName.Contains(q, StringComparison.OrdinalIgnoreCase))
                .ToList();
        }
    }

    private void SearchBox_TextChanged(object sender, TextChangedEventArgs e) => ApplyFilter();

    private void BtnRefresh_Click(object sender, RoutedEventArgs e) => RefreshWindows();

    private void BtnAddMedia_Click(object sender, RoutedEventArgs e)
    {
        SelectedKind = TileKind.MediaWidget;
        DialogResult = true;
    }

    private void BtnAddNotes_Click(object sender, RoutedEventArgs e)
    {
        SelectedKind = TileKind.NotesWidget;
        DialogResult = true;
    }

    private void BtnAddTimer_Click(object sender, RoutedEventArgs e)
    {
        SelectedKind = TileKind.TimerWidget;
        DialogResult = true;
    }

    private void BtnPickWindow_Click(object sender, RoutedEventArgs e) => ConfirmSelectedWindow();

    private void WindowsList_MouseDoubleClick(object sender, MouseButtonEventArgs e) => ConfirmSelectedWindow();

    private void ConfirmSelectedWindow()
    {
        if (WindowsList.SelectedItem is WindowInfo info)
        {
            SelectedKind = TileKind.Window;
            SelectedWindow = info;
            DialogResult = true;
        }
    }

    private void BtnCancel_Click(object sender, RoutedEventArgs e) => DialogResult = false;

    private void Window_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
            DialogResult = false;
    }
}
