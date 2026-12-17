using System.Collections.ObjectModel;
using System.Diagnostics;
using System.IO;
using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Microsoft.Extensions.Logging;
using Rorno.Models;
using Rorno.Services;

namespace Rorno.ViewModels;

public sealed partial class LibraryViewModel : ObservableObject, INavigationAware
{
    private readonly ILibraryService _libraryService;
    private readonly INavigationService _navigationService;
    private readonly ILogger<LibraryViewModel> _logger;

    public LibraryViewModel(
        ILibraryService libraryService,
        INavigationService navigationService,
        ILogger<LibraryViewModel> logger)
    {
        _libraryService = libraryService ?? throw new ArgumentNullException(nameof(libraryService));
        _navigationService = navigationService ?? throw new ArgumentNullException(nameof(navigationService));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));

        Items = _libraryService.Items;
    }

    public ReadOnlyObservableCollection<LibraryItem> Items { get; }

    [ObservableProperty]
    private LibraryItem? _selectedItem;

    [ObservableProperty]
    private string? _statusMessage;

    [ObservableProperty]
    private string? _errorMessage;

    public async Task OnNavigatedToAsync(object? parameter, CancellationToken cancellationToken = default)
    {
        try
        {
            ErrorMessage = null;
            await _libraryService.LoadAsync(cancellationToken).ConfigureAwait(false);
            StatusMessage = $"Файлов в библиотеке: {Items.Count}";
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка загрузки библиотеки при открытии раздела.");
            ErrorMessage = $"Не удалось загрузить библиотеку: {ex.Message}";
        }
    }

    [RelayCommand]
    private async Task RefreshAsync()
    {
        try
        {
            ErrorMessage = null;
            await _libraryService.LoadAsync().ConfigureAwait(false);
            StatusMessage = $"Обновлено. Файлов: {Items.Count}";
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка обновления библиотеки.");
            ErrorMessage = $"Не удалось обновить библиотеку: {ex.Message}";
        }
    }

    [RelayCommand]
    private Task OpenInViewerAsync(LibraryItem? item)
    {
        if (item is null)
        {
            return Task.CompletedTask;
        }

        return _navigationService.NavigateToAsync(NavigationSection.Viewer, item);
    }

    [RelayCommand]
    private void RevealInExplorer(LibraryItem? item)
    {
        if (item is null || string.IsNullOrWhiteSpace(item.FilePath))
        {
            return;
        }

        try
        {
            if (File.Exists(item.FilePath))
            {
                Process.Start(new ProcessStartInfo
                {
                    FileName = "explorer.exe",
                    Arguments = $"/select,\"{item.FilePath}\"",
                    UseShellExecute = true
                });
            }
            else
            {
                ErrorMessage = $"Файл не найден на диске: {item.FilePath}";
            }
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Не удалось открыть файл в проводнике: {FilePath}", item.FilePath);
            ErrorMessage = $"Не удалось открыть проводник: {ex.Message}";
        }
    }

    [RelayCommand]
    private async Task RemoveFromLibraryAsync(LibraryItem? item)
    {
        if (item is null)
        {
            return;
        }

        try
        {
            ErrorMessage = null;
            await _libraryService.RemoveAsync(item.Id, deletePhysicalFile: false).ConfigureAwait(false);
            StatusMessage = $"Удалено из библиотеки: {item.FileName}";
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка удаления элемента {ItemId} из библиотеки.", item.Id);
            ErrorMessage = $"Не удалось удалить запись: {ex.Message}";
        }
    }

    [RelayCommand]
    private async Task DeleteWithFileAsync(LibraryItem? item)
    {
        if (item is null)
        {
            return;
        }

        try
        {
            ErrorMessage = null;
            await _libraryService.RemoveAsync(item.Id, deletePhysicalFile: true).ConfigureAwait(false);
            StatusMessage = $"Файл и запись удалены: {item.FileName}";
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка удаления файла и записи {ItemId}.", item.Id);
            ErrorMessage = $"Не удалось удалить файл: {ex.Message}";
        }
    }
}