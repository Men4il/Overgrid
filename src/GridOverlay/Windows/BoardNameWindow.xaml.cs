using System.Windows;
using System.Windows.Input;
using GridOverlay.Services;

namespace GridOverlay.Windows;

public partial class BoardNameWindow : Window
{
    public string BoardName => NameBox.Text.Trim();

    public BoardNameWindow(string dialogTitle, string defaultName, string confirmButtonText = "Сохранить")
    {
        InitializeComponent();
        TitleText.Text = dialogTitle;
        NameBox.Text = defaultName;
        BtnOk.ToolTip = confirmButtonText;

        Loaded += (_, _) =>
        {
            UiMotion.AnimateDialogEntrance(DialogSurface);
            NameBox.Focus();
            NameBox.SelectAll();
        };
    }

    private void BtnOk_Click(object sender, RoutedEventArgs e)
    {
        if (string.IsNullOrWhiteSpace(NameBox.Text)) return;
        DialogResult = true;
    }

    private void BtnCancel_Click(object sender, RoutedEventArgs e) => DialogResult = false;

    private void Window_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
            DialogResult = false;
        else if (e.Key == Key.Enter)
            BtnOk_Click(sender, new RoutedEventArgs());
    }
}
