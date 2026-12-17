using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Microsoft.Extensions.Logging;
using Rorno.Api;
using Rorno.Models;
using Rorno.Services;
using System.Collections.ObjectModel;
using System.Drawing.Printing;

namespace Rorno.ViewModels;

public sealed partial class HomeViewModel : ObservableObject, INavigationAware
{
    private readonly IApiClient _apiClient;
    private readonly IDownloadService _downloadService;
    private readonly INavigationService _navigationService;
    private readonly ILogger<HomeViewModel> _logger;

    private CancellationTokenSource? _loadCts;

    public HomeViewModel(
        IApiClient apiClient,
        IDownloadService downloadService,
        INavigationService navigationService,
        ILogger<HomeViewModel> logger)
    {
        _apiClient = apiClient ?? throw new ArgumentNullException(nameof(apiClient));
        _downloadService = downloadService ?? throw new ArgumentNullException(nameof(downloadService));
        _navigationService = navigationService ?? throw new ArgumentNullException(nameof(navigationService));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
    }

    public ObservableCollection<Post> Posts { get; } = [];

    [ObservableProperty]
    private string _searchQuery = string.Empty;

    [ObservableProperty]
    private MediaKind? _selectedMediaKind;

    [ObservableProperty]
    private int _currentPage = 1;

    [ObservableProperty]
    private int _pageSize = 20;

    [ObservableProperty]
    private bool _isLoading;

    [ObservableProperty]
    private string? _errorMessage;

    [ObservableProperty]
    private string? _statusMessage;

    public async Task OnNavigatedToAsync(object? parameter, CancellationToken cancellationToken = default)
    {
        if (Posts.Count == 0)
        {
            await LoadPostsAsync(resetPage: true, cancellationToken).ConfigureAwait(false);
        }
    }

    [RelayCommand]
    private Task RefreshAsync() => LoadPostsAsync(resetPage: false);

    [RelayCommand]
    private Task SearchAsync() => LoadPostsAsync(resetPage: true);

    [RelayCommand]
    private async Task ResetFiltersAsync()
    {
        SearchQuery = string.Empty;
        SelectedMediaKind = null;
        await LoadPostsAsync(resetPage: true).ConfigureAwait(false);
    }

    [RelayCommand]
    private async Task NextPageAsync()
    {
        CurrentPage++;
        await LoadPostsAsync(resetPage: false).ConfigureAwait(false);
    }

    [RelayCommand]
    private async Task PreviousPageAsync()
    {
        if (CurrentPage <= 1)
        {
            return;
        }

        CurrentPage--;
        await LoadPostsAsync(resetPage: false).ConfigureAwait(false);
    }

    [RelayCommand]
    private Task OpenPostAsync(Post? post)
    {
        if (post is null)
        {
            return Task.CompletedTask;
        }

        _logger.LogDebug("Открытие публикации {PostId} в просмотрщике.", post.Id);
        return _navigationService.NavigateToAsync(NavigationSection.Viewer, post);
    }

    [RelayCommand]
    private async Task DownloadPostMediaAsync(Post? post)
    {
        if (post is null)
        {
            return;
        }

        var media = post.MediaItems.FirstOrDefault(m => m.IsDownloadAllowed) ?? post.MediaItems.FirstOrDefault();
        if (media is null)
        {
            StatusMessage = $"Для публикации «{post.Title}» не найдены медиафайлы.";
            return;
        }

        try
        {
            var task = await _downloadService.EnqueueAsync(post, media).ConfigureAwait(false);
            StatusMessage = $"Добавлено в очередь: {task.FileName}";
            _logger.LogInformation("Медиа {MediaId} публикации {PostId} поставлено в очередь скачивания.", media.Id, post.Id);
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка постановки в очередь медиа публикации {PostId}.", post.Id);
            ErrorMessage = $"Не удалось поставить файл в очередь: {ex.Message}";
        }
    }

    private async Task LoadPostsAsync(bool resetPage, CancellationToken externalToken = default)
    {
        if (resetPage)
        {
            CurrentPage = 1;
        }

        _loadCts?.Cancel();
        _loadCts?.Dispose();
        _loadCts = CancellationTokenSource.CreateLinkedTokenSource(externalToken);
        var ct = _loadCts.Token;

        IsLoading = true;
        ErrorMessage = null;

        try
        {
            var response = await _apiClient.GetPostsAsync(
                page: CurrentPage,
                pageSize: PageSize,
                searchQuery: string.IsNullOrWhiteSpace(SearchQuery) ? null : SearchQuery.Trim(),
                mediaKind: SelectedMediaKind,
                cancellationToken: ct).ConfigureAwait(false);

            if (ct.IsCancellationRequested)
            {
                return;
            }

            if (!response.IsSuccess || response.Data is null)
            {
                ErrorMessage = response.ErrorMessage ?? "Не удалось загрузить список публикаций.";
                return;
            }

            Posts.Clear();
            foreach (var post in response.Data)
            {
                Posts.Add(post);
            }

            StatusMessage = $"Источник: {_apiClient.SourceName} · Страница {CurrentPage} · Найдено: {Posts.Count}";
        }
        catch (OperationCanceledException) when (ct.IsCancellationRequested)
        {
            // Запрос отменён при запуске нового поиска
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Непредвиденная ошибка при загрузке публикаций.");
            ErrorMessage = $"Ошибка загрузки: {ex.Message}";
        }
        finally
        {
            if (!ct.IsCancellationRequested)
            {
                IsLoading = false;
            }
        }
    }
}