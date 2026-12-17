using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Microsoft.Extensions.Logging;
using Rorno.Services;

namespace Rorno.ViewModels;

public sealed partial class MainViewModel : ObservableObject
{
    private readonly INavigationService _navigationService;
    private readonly ILogger<MainViewModel> _logger;

    public MainViewModel(INavigationService navigationService, ILogger<MainViewModel> logger)
    {
        _navigationService = navigationService ?? throw new ArgumentNullException(nameof(navigationService));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));

        _currentSection = _navigationService.CurrentSection;
        _currentViewModel = _navigationService.CurrentViewModel;

        if (_navigationService is ObservableObject navObservable)
        {
            navObservable.PropertyChanged += (_, args) =>
            {
                if (args.PropertyName == nameof(NavigationService.CurrentViewModel))
                {
                    CurrentViewModel = _navigationService.CurrentViewModel;
                }
                else if (args.PropertyName == nameof(NavigationService.CurrentSection))
                {
                    CurrentSection = _navigationService.CurrentSection;
                }
            };
        }
    }

    [ObservableProperty]
    private ObservableObject? _currentViewModel;

    [ObservableProperty]
    private NavigationSection _currentSection;

    [RelayCommand]
    private Task NavigateAsync(NavigationSection section)
    {
        _logger.LogDebug("Запрошен переход в раздел {Section}.", section);
        return _navigationService.NavigateToAsync(section);
    }

    [RelayCommand]
    private Task OpenHomeAsync() => _navigationService.NavigateToAsync(NavigationSection.Home);

    [RelayCommand]
    private Task OpenDownloadsAsync() => _navigationService.NavigateToAsync(NavigationSection.Downloads);

    [RelayCommand]
    private Task OpenLibraryAsync() => _navigationService.NavigateToAsync(NavigationSection.Library);

    [RelayCommand]
    private Task OpenSettingsAsync() => _navigationService.NavigateToAsync(NavigationSection.Settings);
}