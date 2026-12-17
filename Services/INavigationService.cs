using Rorno.Models;

namespace Rorno.Services;

public interface INavigationService
{
    void NavigateToHome();

    void NavigateToLibrary();

    void NavigateToDownloads();

    void NavigateToViewer(LibraryItem? item = null, IEnumerable<LibraryItem>? playlist = null);

    void NavigateToSettings();

    Task NavigateToAsync(
        NavigationSection section,
        object? parameter = null,
        CancellationToken cancellationToken = default);
}