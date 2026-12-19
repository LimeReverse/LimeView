using Avalonia.Controls;
using Avalonia.Controls.Chrome;
using Avalonia.Input;
using PicView.Avalonia.CustomControls;

namespace PicView.Avalonia.Views.Menu;

public partial class CustomTitleBar : MainTitleBar
{
    public CustomTitleBar()
    {
        InitializeComponent();
        SharedDropDownMenuButton = DropDownMenuButton;
        SharedSearchButton = SearchButton;
        SharedEditableTitlebar = EditableTitlebar;

        if (OperatingSystem.IsWindows() && OperatingSystem.IsWindowsVersionAtLeast(10, 0, 22000))
        {
            // Setting this allows hovering over the button on Win11 to show Snap Layouts
            WindowDecorationProperties.SetElementRole(FullscreenButton, WindowDecorationsElementRole.MaximizeButton);
        }
    }
}
