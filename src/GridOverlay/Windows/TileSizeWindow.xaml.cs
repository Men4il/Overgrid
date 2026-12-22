using System.Windows;
using System.Windows.Input;

namespace GridOverlay.Windows;

public partial class TileSizeWindow : Window
{
    public double? ResultWidth { get; private set; }
    public double? ResultHeight { get; private set; }
    public bool ResetToAuto { get; private set; }

    public TileSizeWindow(double currentWidth, double currentHeight)
    {
        InitializeComponent();
        WidthBox.Text = Math.Round(currentWidth).ToString();
        HeightBox.Text = Math.Round(currentHeight).ToString();
        Loaded += (_, _) =>
        {
            WidthBox.Focus();
            WidthBox.SelectAll();
        };
    }

    private void BtnApply_Click(object sender, RoutedEventArgs e)
    {
        if (!double.TryParse(WidthBox.Text.Trim(), out double w) || w < 80 || w > 7680)
        {
            HintText.Text = "Введите ширину от 80 до 7680 px";
            return;
        }
        if (!double.TryParse(HeightBox.Text.Trim(), out double h) || h < 70 || h > 4320)
        {
            HintText.Text = "Введите высоту от 70 до 4320 px";
            return;
        }

        ResultWidth = w;
        ResultHeight = h;
        ResetToAuto = false;
        DialogResult = true;
    }

    private void BtnAuto_Click(object sender, RoutedEventArgs e)
    {
        ResetToAuto = true;
        ResultWidth = null;
        ResultHeight = null;
        DialogResult = true;
    }

    private void BtnCancel_Click(object sender, RoutedEventArgs e) => DialogResult = false;

    private void Window_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Escape)
            DialogResult = false;
        else if (e.Key == Key.Enter)
            BtnApply_Click(sender, new RoutedEventArgs());
    }
}
