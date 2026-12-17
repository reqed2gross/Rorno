using System.Windows;
using Rorno.ViewModels;

namespace Rorno;

public partial class MainWindow : Window
{
    public MainWindow()
    {
        InitializeComponent();
        DataContext = App.GetService<MainViewModel>();
    }
}