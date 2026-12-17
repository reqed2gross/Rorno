using System.Windows;
using System.Windows.Controls;
using Rorno.ViewModels;

namespace Rorno.Views;

public partial class SettingsView : UserControl
{
    public SettingsView()
    {
        InitializeComponent();
        Loaded += OnLoaded;
    }

    private async void OnLoaded(object sender, RoutedEventArgs e)
    {
        if (DataContext is SettingsViewModel vm)
        {
            await vm.LoadAsync();
        }
    }
}