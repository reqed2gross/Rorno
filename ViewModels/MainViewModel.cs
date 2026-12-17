
using System.ComponentModel;
using System.Runtime.CompilerServices;
using Microsoft.Extensions.DependencyInjection;

namespace Rorno.ViewModels;

public class MainViewModel : INotifyPropertyChanged
{
    private readonly IServiceProvider _services;
    private object? _currentViewModel;

    public event PropertyChangedEventHandler? PropertyChanged;

    public object? CurrentViewModel
    {
        get => _currentViewModel;
        private set
        {
            _currentViewModel = value;
            OnPropertyChanged();
            OnPropertyChanged(nameof(IsHomeSelected));
            OnPropertyChanged(nameof(IsLibrarySelected));
            OnPropertyChanged(nameof(IsDownloadsSelected));
            OnPropertyChanged(nameof(IsViewerSelected));
            OnPropertyChanged(nameof(IsSettingsSelected));
        }
    }

    public bool IsHomeSelected => CurrentViewModel is HomeViewModel;
    public bool IsLibrarySelected => CurrentViewModel is LibraryViewModel;
    public bool IsDownloadsSelected => CurrentViewModel is DownloadsViewModel;
    public bool IsViewerSelected => CurrentViewModel is ViewerViewModel;
    public bool IsSettingsSelected => CurrentViewModel is SettingsViewModel;

    public RelayCommand NavigateHomeCommand { get; }
    public RelayCommand NavigateLibraryCommand { get; }
    public RelayCommand NavigateDownloadsCommand { get; }
    public RelayCommand NavigateViewerCommand { get; }
    public RelayCommand NavigateSettingsCommand { get; }

    public MainViewModel(IServiceProvider services)
    {
        _services = services;

        NavigateHomeCommand = new RelayCommand(
            () => Navigate<HomeViewModel>());

        NavigateLibraryCommand = new RelayCommand(
            () => Navigate<LibraryViewModel>());

        NavigateDownloadsCommand = new RelayCommand(
            () => Navigate<DownloadsViewModel>());

        NavigateViewerCommand = new RelayCommand(
            () => Navigate<ViewerViewModel>());

        NavigateSettingsCommand = new RelayCommand(
            () => Navigate<SettingsViewModel>());

        Navigate<HomeViewModel>();
    }

    private void Navigate<T>() where T : class
    {
        CurrentViewModel = _services.GetRequiredService<T>();
    }

    protected void OnPropertyChanged(
        [CallerMemberName] string? propertyName = null)
    {
        PropertyChanged?.Invoke(
            this,
            new PropertyChangedEventArgs(propertyName));
    }
}
