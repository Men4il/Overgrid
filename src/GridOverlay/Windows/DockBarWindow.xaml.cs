using System.Windows;
using System.Windows.Controls;
using System.Windows.Interop;
using GridOverlay.Native;
using WinForms = System.Windows.Forms;

namespace GridOverlay.Windows;

/// <summary>
/// Dedicated always-on-top transparent window hosting the Caelestia configuration hub bar
/// and its expandable section drawer. Lives in a separate HWND_TOPMOST layer ABOVE all
/// board cells and docked external Windows applications so the settings panel is NEVER
/// occluded or blocked by any docked window.
/// </summary>
public partial class DockBarWindow : Window
{
    private readonly OverlayWindow _host;
    private IntPtr _hwnd = IntPtr.Zero;

    public DockBarWindow(OverlayWindow host)
    {
        _host = host;
        InitializeComponent();

        SourceInitialized += (_, _) =>
        {
            _hwnd = new WindowInteropHelper(this).Handle;
            Win32.SetToolWindow(_hwnd);
        };
    }

    public IntPtr Hwnd => _hwnd != IntPtr.Zero ? _hwnd : (_hwnd = new WindowInteropHelper(this).Handle);

    public void PositionOnMonitor(int monitorIndex)
    {
        var screens = WinForms.Screen.AllScreens;
        if (screens.Length == 0) return;

        int idx = Math.Clamp(monitorIndex, 0, screens.Length - 1);
        var bounds = screens[idx].Bounds;

        var source = PresentationSource.FromVisual(this) ?? PresentationSource.FromVisual(_host);
        double dpiX = source?.CompositionTarget?.TransformToDevice.M11 ?? 1.0;
        double dpiY = source?.CompositionTarget?.TransformToDevice.M22 ?? 1.0;

        Left = bounds.Left / dpiX;
        Top = bounds.Top / dpiY;
        Width = bounds.Width / dpiX;
        Height = bounds.Height / dpiY;
    }

    /// <summary>
    /// Re-asserts HWND_TOPMOST without stealing keyboard focus so the configuration panel
    /// and its open drawer always stay above every docked app and floating tile chrome.
    /// </summary>
    public void RaiseAboveAll()
    {
        if (!IsVisible) return;
        var h = Hwnd;
        if (h == IntPtr.Zero) return;

        Win32.SetWindowPos(
            h,
            Win32.HWND_TOPMOST,
            0, 0, 0, 0,
            Win32.SWP_NOMOVE | Win32.SWP_NOSIZE | Win32.SWP_NOACTIVATE);
    }

    /// <summary>
    /// Returns true if the given physical screen coordinate lies inside the visible DockBarContainer.
    /// </summary>
    public bool ContainsScreenPoint(int screenX, int screenY)
    {
        if (!IsVisible || DockBarContainer.Visibility != Visibility.Visible || DockBarContainer.ActualWidth < 4)
            return false;

        try
        {
            var tl = DockBarContainer.PointToScreen(new System.Windows.Point(0, 0));
            var br = DockBarContainer.PointToScreen(new System.Windows.Point(DockBarContainer.ActualWidth, DockBarContainer.ActualHeight));
            return screenX >= tl.X && screenX <= br.X && screenY >= tl.Y && screenY <= br.Y;
        }
        catch
        {
            return false;
        }
    }

    private void Window_PreviewKeyDown(object sender, System.Windows.Input.KeyEventArgs e) => _host.HandleOverlayPreviewKeyDown(e);
    private void TabBtn_Click(object sender, RoutedEventArgs e) => _host.HandleTabBtnClick(sender, e);
    private void BtnAddSticker_Click(object sender, RoutedEventArgs e) => _host.HandleBtnAddStickerClick(sender, e);
    private void BtnPinDockBar_Click(object sender, RoutedEventArgs e) => _host.HandleBtnPinDockBarClick(sender, e);
    private void BtnHide_Click(object sender, RoutedEventArgs e) => _host.HandleBtnHideClick(sender, e);
    private void BtnExit_Click(object sender, RoutedEventArgs e) => _host.HandleBtnExitClick(sender, e);
    private void BtnNewBoard_Click(object sender, RoutedEventArgs e) => _host.HandleBtnNewBoardClick(sender, e);
    private void BtnRenameBoard_Click(object sender, RoutedEventArgs e) => _host.HandleBtnRenameBoardClick(sender, e);
    private void BtnDeleteBoard_Click(object sender, RoutedEventArgs e) => _host.HandleBtnDeleteBoardClick(sender, e);
    private void BtnToggleBoardMode_Click(object sender, RoutedEventArgs e) => _host.HandleBtnToggleBoardModeClick(sender, e);
    private void GridSizeBox_KeyDown(object sender, System.Windows.Input.KeyEventArgs e) => _host.HandleGridSizeBoxKeyDown(sender, e);
    private void BtnApplyGridSize_Click(object sender, RoutedEventArgs e) => _host.HandleBtnApplyGridSizeClick(sender, e);
    private void BtnResetGrid_Click(object sender, RoutedEventArgs e) => _host.HandleBtnResetGridClick(sender, e);
    private void BtnAnchorDefault_Click(object sender, RoutedEventArgs e) => _host.HandleBtnAnchorDefaultClick(sender, e);
    private void BtnBringAllInScreen_Click(object sender, RoutedEventArgs e) => _host.HandleBtnBringAllInScreenClick(sender, e);
    private void HiddenOpacitySlider_ValueChanged(object sender, RoutedPropertyChangedEventArgs<double> e) => _host.HandleHiddenOpacitySliderValueChanged(sender, e);
    private void BtnHotkey_Click(object sender, RoutedEventArgs e) => _host.HandleBtnHotkeyClick(sender, e);
    private void BtnCaptureHotkey_Click(object sender, RoutedEventArgs e) => _host.HandleBtnCaptureHotkeyClick(sender, e);
    private void MonitorCombo_SelectionChanged(object sender, SelectionChangedEventArgs e) => _host.HandleMonitorComboSelectionChanged(sender, e);
    private void DockEdgeCombo_SelectionChanged(object sender, SelectionChangedEventArgs e) => _host.HandleDockEdgeComboSelectionChanged(sender, e);
    private void ChkAutoHideBar_Changed(object sender, RoutedEventArgs e) => _host.HandleChkAutoHideBarChanged(sender, e);
    private void ChkShowBackdropDots_Changed(object sender, RoutedEventArgs e) => _host.HandleChkShowBackdropDotsChanged(sender, e);
    private void BtnNotifyAlways_Click(object sender, RoutedEventArgs e) => _host.HandleBtnNotifyAlwaysClick(sender, e);
    private void BtnNotifyOverlayOnly_Click(object sender, RoutedEventArgs e) => _host.HandleBtnNotifyOverlayOnlyClick(sender, e);
    private void BtnTestNotification_Click(object sender, RoutedEventArgs e) => _host.HandleBtnTestNotificationClick(sender, e);
    private void BtnPlugins_Click(object sender, RoutedEventArgs e) => _host.HandleBtnPluginsClick(sender, e);
    private void BtnQuickResetPlugins_Click(object sender, RoutedEventArgs e) => _host.HandleBtnQuickResetPluginsClick(sender, e);
}
