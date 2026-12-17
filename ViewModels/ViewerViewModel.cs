using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Microsoft.Extensions.Logging;
using Rorno.Models;
using Rorno.Services;

namespace Rorno.ViewModels;

public sealed partial class ViewerViewModel : ObservableObject, INavigationAware
{
    private readonly IDownloadService _downloadService;
    private readonly INavigationService _navigationService;
    private readonly ILogger<ViewerViewModel> _logger;

    public ViewerViewModel(
        IDownloadService downloadService,
        INavigationService navigationService,
        ILogger<ViewerViewModel> logger)
    {
        _downloadService = downloadService ?? throw new ArgumentNullException(nameof(downloadService));
        _navigationService = navigationService ?? throw new ArgumentNullException(nameof(navigationService));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
    }

    public ObservableCollection<Media> MediaItems { get; } = [];

    [ObservableProperty]
    private Post? _currentPost;

    [ObservableProperty]
    private LibraryItem? _currentLibraryItem;

    [ObservableProperty]
    private Media? _selectedMedia;

    [ObservableProperty]
    private string _title = string.Empty;

    [ObservableProperty]
    private string? _mediaSourcePath;

    [ObservableProperty]
    private MediaKind _activeMediaKind = MediaKind.Image;

    [ObservableProperty]
    private bool _isLocalFile;

    [ObservableProperty]
    private string? _statusMessage;

    [ObservableProperty]
    private string? _errorMessage;

    public Task OnNavigatedToAsync(object? parameter, CancellationToken cancellationToken = default)
    {
        ErrorMessage = null;
        StatusMessage = null;
        MediaItems.Clear();
        CurrentPost = null;
        CurrentLibraryItem = null;
        SelectedMedia = null;
        MediaSourcePath = null;
        IsLocalFile = false;

        switch (parameter)
        {
            case Post post:
                LoadFromPost(post);
                break;

            case LibraryItem libraryItem:
                LoadFromLibraryItem(libraryItem);
                break;

            default:
                Title = "Просмотрщик";
                StatusMessage = "Выберите публикацию в ленте или элемент в библиотеке.";
                break;
        }

        return Task.CompletedTask;
    }

    partial void OnSelectedMediaChanged(Media? value)
    {
        if (value is null)
        {
            return;
        }

        ActiveMediaKind = value.Kind;
        MediaSourcePath = !string.IsNullOrWhiteSpace(value.LocalPath) ? value.LocalPath : value.Url;
        IsLocalFile = !string.IsNullOrWhiteSpace(value.LocalPath);
    }

    [RelayCommand]
    private void SelectMedia(Media? media)
    {
        if (media is not null)
        {
            SelectedMedia = media;
        }
    }

    [RelayCommand]
    private void NextMedia()
    {
        if (MediaItems.Count == 0 || SelectedMedia is null)
        {
            return;
        }

        var index = MediaItems.IndexOf(SelectedMedia);
        var nextIndex = (index + 1) % MediaItems.Count;
        SelectedMedia = MediaItems[nextIndex];
    }

    [RelayCommand]
    private void PreviousMedia()
    {
        if (MediaItems.Count == 0 || SelectedMedia is null)
        {
            return;
        }

        var index = MediaItems.IndexOf(SelectedMedia);
        var prevIndex = (index - 1 + MediaItems.Count) % MediaItems.Count;
        SelectedMedia = MediaItems[prevIndex];
    }

    [RelayCommand]
    private async Task DownloadSelectedMediaAsync()
    {
        if (SelectedMedia is null)
        {
            ErrorMessage = "Нет выбранного медиафайла для скачивания.";
            return;
        }

        var postContext = CurrentPost ?? new Post
        {
            Id = CurrentLibraryItem?.PostId ?? string.Empty,
            Title = Title,
            SourceName = CurrentLibraryItem?.SourceName ?? string.Empty
        };

        try
        {
            var task = await _downloadService.EnqueueAsync(postContext, SelectedMedia).ConfigureAwait(false);
            StatusMessage = $"Добавлено в очередь: {task.FileName}";
            _logger.LogInformation("Медиа {MediaId} отправлено в очередь скачивания из просмотрщика.", SelectedMedia.Id);
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка постановки медиа {MediaId} в очередь из просмотрщика.", SelectedMedia.Id);
            ErrorMessage = $"Не удалось поставить файл в очередь: {ex.Message}";
        }
    }

    [RelayCommand]
    private Task BackAsync()
    {
        var targetSection = IsLocalFile ? NavigationSection.Library : NavigationSection.Home;
        return _navigationService.NavigateToAsync(targetSection);
    }

    private void LoadFromPost(Post post)
    {
        CurrentPost = post;
        Title = string.IsNullOrWhiteSpace(post.Title) ? $"Публикация {post.Id}" : post.Title;
        IsLocalFile = false;

        foreach (var media in post.MediaItems)
        {
            MediaItems.Add(media);
        }

        SelectedMedia = MediaItems.FirstOrDefault();
        if (SelectedMedia is null)
        {
            StatusMessage = "В публикации отсутствуют медиафайлы.";
        }
    }

    private void LoadFromLibraryItem(LibraryItem item)
    {
        CurrentLibraryItem = item;
        Title = string.IsNullOrWhiteSpace(item.PostTitle) ? item.FileName : item.PostTitle;
        IsLocalFile = true;
        ActiveMediaKind = item.MediaKind;
        MediaSourcePath = item.FilePath;

        var syntheticMedia = new Media
        {
            Id = item.Id,
            Kind = item.MediaKind,
            FileName = item.FileName,
            LocalPath = item.FilePath,
            PreviewUrl = item.PreviewPath,
            FileSizeBytes = item.FileSizeBytes,
            IsDownloadAllowed = false
        };

        MediaItems.Add(syntheticMedia);
        SelectedMedia = syntheticMedia;
        StatusMessage = $"Локальный файл: {item.FileName}";
    }
}