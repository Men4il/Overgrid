using System.Windows;
using System.Windows.Input;

namespace GridOverlay.Windows;

public partial class TileVisibilityWindow : Window
{
    private readonly int _globalOpacity;
    private bool _useCustomOpacity;
    private bool _suppressSlider;

    public bool ResultVisibleWhenHidden { get; private set; }
    public int? ResultOpacityOverride { get; private set; }

    public TileVisibilityWindow(string tileTitle, bool visibleWhenHidden, int? currentOverride, int globalOpacity)
    {
        InitializeComponent();
        _globalOpacity = globalOpacity;
        TitleText.Text = $"Видимость: {tileTitle}";

        _suppressSlider = true;
        ChkVisibleWhenHidden.IsChecked = visibleWhenHidden;
        _useCustomOpacity = currentOverride.HasValue;
        OpacitySlider.Value = currentOverride ?? globalOpacity;
        _suppressSlider = false;

        UpdateUiState();
    }

    private void UpdateUiState()
    {
        bool vis = ChkVisibleWhenHidden.IsChecked == true;
        OpacityCard.IsEnabled = vis;
        OpacityCard.Opacity = vis ? 1.0 : 0.4;
        OpacityValueText.Text = !vis
            ? "Скрыто"
            : _useCustomOpacity
                ? $"{(int)Math.Round(OpacitySlider.Value)}%"
                : $"Общая ({_globalOpacity}%)";
    }

    private void ChkVisibleWhenHidden_Changed(object sender, RoutedEventArgs e)
    {
        if (!IsLoaded) return;
        UpdateUiState();
    }

    private void OpacitySlider_ValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e)
    {
        if (_suppressSlider || !IsLoaded) return;
        _useCustomOpacity = true;
        UpdateUiState();
    }

    private void BtnUseGlobal_Click(object sender, RoutedEventArgs e)
    {
        _suppressSlider = true;
        _useCustomOpacity = false;
        OpacitySlider.Value = _globalOpacity;
        _suppressSlider = false;
        UpdateUiState();
    }

    private void BtnSave_Click(object sender, RoutedEventArgs e)
    {
        ResultVisibleWhenHidden = ChkVisibleWhenHidden.IsChecked == true;
        ResultOpacityOverride = _useCustomOpacity ? (int)Math.Round(OpacitySlider.Value) : null;
        DialogResult = true;
    }

    private void BtnCancel_Click(object sender, RoutedEventArgs e) => DialogResult = false;

    private void Window_KeyDown(object sender, System.Windows.Input.KeyEventArgs e)
    {
        if (e.Key == Key.Escape) DialogResult = false;
        else if (e.Key == Key.Enter) BtnSave_Click(sender, new RoutedEventArgs());
    }
}
