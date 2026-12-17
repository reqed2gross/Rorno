using CommunityToolkit.Mvvm.ComponentModel;

namespace Rorno.Services;

public enum NavigationSection
{
    Home = 0,
    Downloads = 1,
    Library = 2,
    Viewer = 3,
    Settings = 4
}

public interface INavigationService
{
    ObservableObject? CurrentViewModel { get; }

    NavigationSection CurrentSection { get; }

    event EventHandler<NavigationSection>? SectionChanged;

    Task NavigateToAsync(NavigationSection section, object? parameter = null, CancellationToken cancellationToken = default);
}