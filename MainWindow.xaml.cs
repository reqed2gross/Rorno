
using Rorno.ViewModels;
using System.Windows;

namespace Rorno;

public partial class MainWindow : Window
{
    public MainWindow(MainViewModel viewModel)
    {
        InitializeComponent();
        DataContext = viewModel;
    }
}
