using System.Collections.ObjectModel;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Microsoft.Extensions.Logging;
using Rorno.Models;
using Rorno.Services;

namespace Rorno.ViewModels;

public sealed partial class DownloadsViewModel : ObservableObject, INavigationAware, IDisposable
{
    private readonly IDownloadService _downloadService;
    private readonly ILibraryService _libraryService;
    private readonly ILogger<DownloadsViewModel> _logger;

    public DownloadsViewModel(
        IDownloadService downloadService,
        ILibraryService libraryService,
        ILogger<DownloadsViewModel> logger)
    {
        _downloadService = downloadService ?? throw new ArgumentNullException(nameof(downloadService));
        _libraryService = libraryService ?? throw new ArgumentNullException(nameof(libraryService));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));

        Tasks = _downloadService.Tasks;
        _downloadService.TaskCompleted += OnDownloadTaskCompleted;
    }

    public ReadOnlyObservableCollection<DownloadTask> Tasks { get; }

    [ObservableProperty]
    private string? _statusMessage;

    [ObservableProperty]
    private string? _errorMessage;

    public async Task OnNavigatedToAsync(object? parameter, CancellationToken cancellationToken = default)
    {
        try
        {
            await _downloadService.LoadHistoryAsync(cancellationToken).ConfigureAwait(false);
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка загрузки истории скачиваний при открытии раздела.");
            ErrorMessage = $"Не удалось загрузить историю скачиваний: {ex.Message}";
        }
    }

    [RelayCommand]
    private async Task CancelTaskAsync(DownloadTask? task)
    {
        if (task is null)
        {
            return;
        }

        try
        {
            ErrorMessage = null;
            await _downloadService.CancelTaskAsync(task.Id).ConfigureAwait(false);
            StatusMessage = $"Отменено: {task.FileName}";
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка отмены задачи скачивания {TaskId}.", task.Id);
            ErrorMessage = $"Не удалось отменить задачу: {ex.Message}";
        }
    }

    [RelayCommand]
    private async Task RetryTaskAsync(DownloadTask? task)
    {
        if (task is null)
        {
            return;
        }

        try
        {
            ErrorMessage = null;
            await _downloadService.RetryTaskAsync(task.Id).ConfigureAwait(false);
            StatusMessage = $"Повторно поставлено в очередь: {task.FileName}";
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка повторного запуска задачи {TaskId}.", task.Id);
            ErrorMessage = $"Не удалось перезапустить задачу: {ex.Message}";
        }
    }

    [RelayCommand]
    private async Task ClearCompletedAsync()
    {
        try
        {
            ErrorMessage = null;
            await _downloadService.ClearCompletedAsync().ConfigureAwait(false);
            StatusMessage = "Завершённые и отменённые задачи очищены.";
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка очистки завершённых задач.");
            ErrorMessage = $"Не удалось очистить список: {ex.Message}";
        }
    }

    private async void OnDownloadTaskCompleted(object? sender, DownloadTask completedTask)
    {
        try
        {
            await _libraryService.AddOrUpdateAsync(completedTask).ConfigureAwait(false);
            StatusMessage = $"Добавлено в библиотеку: {completedTask.FileName}";
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка добавления завершённого файла {FileName} в библиотеку.", completedTask.FileName);
            ErrorMessage = $"Файл скачан, но не удалось обновить библиотеку: {ex.Message}";
        }
    }

    public void Dispose()
    {
        _downloadService.TaskCompleted -= OnDownloadTaskCompleted;
    }
}