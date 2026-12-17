namespace Rorno.Services;

public interface INavigationAware
{
    void OnNavigatedTo(object? parameter = null);

    Task OnNavigatedToAsync(object? parameter = null, CancellationToken cancellationToken = default) =>
        Task.CompletedTask;

    void OnNavigatedFrom()
    {
    }
}