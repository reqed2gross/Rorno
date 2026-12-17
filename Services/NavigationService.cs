using CommunityToolkit.Mvvm.ComponentModel;
using Microsoft.Extensions.DependencyInjection;
using Microsoft.Extensions.Logging;

namespace Rorno.Services;

public sealed partial class NavigationService : ObservableObject, INavigationService
{
    private readonly IServiceProvider _serviceProvider;
    private readonly ILogger<NavigationService> _logger;

    public NavigationService(IServiceProvider serviceProvider, ILogger<NavigationService> logger)
    {
        _serviceProvider = serviceProvider ?? throw new ArgumentNullException(nameof(serviceProvider));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
    }

    [ObservableProperty]
    private ObservableObject? _currentViewModel;

    [ObservableProperty]
    private NavigationSection _currentSection = NavigationSection.Home;

    public event EventHandler<NavigationSection>? SectionChanged;

    public Task NavigateToAsync(
        NavigationSection section,
        object? parameter = null,
        CancellationToken cancellationToken = default)
    {
        cancellationToken.ThrowIfCancellationRequested();

        var viewModelType = ResolveViewModelType(section);
        var viewModel = _serviceProvider.GetService(viewModelType) as ObservableObject
            ?? (_serviceProvider.GetRequiredService(viewModelType) as ObservableObject);

        CurrentSection = section;
        CurrentViewModel = viewModel;

        if (viewModel is INavigationAware navigationAware)
        {
            return navigationAware.OnNavigatedToAsync(parameter, cancellationToken);
        }

        SectionChanged?.Invoke(this, section);
        _logger.LogDebug("Выполнен переход в раздел {Section} ({ViewModelType}).", section, viewModelType.Name);

        return Task.CompletedTask;
    }

    private static Type ResolveViewModelType(NavigationSection section) => section switch
    {
        NavigationSection.Home => Type.GetType("Rorno.ViewModels.HomeViewModel, Rorno")
            ?? throw new InvalidOperationException("Не найден тип Rorno.ViewModels.HomeViewModel."),
        NavigationSection.Downloads => Type.GetType("Rorno.ViewModels.DownloadsViewModel, Rorno")
            ?? throw new InvalidOperationException("Не найден тип Rorno.ViewModels.DownloadsViewModel."),
        NavigationSection.Library => Type.GetType("Rorno.ViewModels.LibraryViewModel, Rorno")
            ?? throw new InvalidOperationException("Не найден тип Rorno.ViewModels.LibraryViewModel."),
        NavigationSection.Viewer => Type.GetType("Rorno.ViewModels.ViewerViewModel, Rorno")
            ?? throw new InvalidOperationException("Не найден тип Rorno.ViewModels.ViewerViewModel."),
        NavigationSection.Settings => Type.GetType("Rorno.ViewModels.SettingsViewModel, Rorno")
            ?? throw new InvalidOperationException("Не найден тип Rorno.ViewModels.SettingsViewModel."),
        _ => throw new ArgumentOutOfRangeException(nameof(section), section, "Неизвестный раздел навигации.")
    };
}

public interface INavigationAware
{
    Task OnNavigatedToAsync(object? parameter, CancellationToken cancellationToken = default);
}