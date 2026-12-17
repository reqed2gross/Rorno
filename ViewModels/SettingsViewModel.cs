using CommunityToolkit.Mvvm.ComponentModel;
using CommunityToolkit.Mvvm.Input;
using Microsoft.Extensions.Logging;
using Rorno.Models;
using Rorno.Settings;

namespace Rorno.ViewModels;

public sealed partial class SettingsViewModel : ObservableObject
{
    private readonly ISettingsService _settingsService;
    private readonly ILogger<SettingsViewModel> _logger;

    public SettingsViewModel(
        ISettingsService settingsService,
        ILogger<SettingsViewModel> logger)
    {
        _settingsService = settingsService ?? throw new ArgumentNullException(nameof(settingsService));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
    }

    [ObservableProperty]
    private string _downloadsFolder = string.Empty;

    [ObservableProperty]
    private int _maxConcurrentDownloads = 3;

    [ObservableProperty]
    private string _apiBaseUrl = string.Empty;

    [ObservableProperty]
    private string _apiKey = string.Empty;

    [ObservableProperty]
    private bool _useMockApi = true;

    [ObservableProperty]
    private bool _isBusy;

    [ObservableProperty]
    private string? _statusMessage;

    [ObservableProperty]
    private string? _errorMessage;

    public async Task LoadAsync(CancellationToken cancellationToken = default)
    {
        IsBusy = true;
        ErrorMessage = null;

        try
        {
            var settings = await _settingsService.LoadAsync(cancellationToken).ConfigureAwait(false);
            DownloadsFolder = settings.DownloadsFolder;
            MaxConcurrentDownloads = settings.MaxConcurrentDownloads;
            ApiBaseUrl = settings.ApiBaseUrl;
            UseMockApi = settings.UseMockApi;

            var decryptedKey = await _settingsService.GetApiKeyAsync(cancellationToken).ConfigureAwait(false);
            ApiKey = decryptedKey ?? string.Empty;

            StatusMessage = $"Файл настроек: {_settingsService.SettingsFilePath}";
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка загрузки настроек.");
            ErrorMessage = $"Не удалось загрузить настройки: {ex.Message}";
        }
        finally
        {
            IsBusy = false;
        }
    }

    [RelayCommand]
    private async Task SaveAsync()
    {
        IsBusy = true;
        ErrorMessage = null;

        try
        {
            var clampedConcurrency = Math.Clamp(MaxConcurrentDownloads, 1, 16);
            MaxConcurrentDownloads = clampedConcurrency;

            var model = new AppSettings
            {
                DownloadsFolder = DownloadsFolder.Trim(),
                MaxConcurrentDownloads = clampedConcurrency,
                ApiBaseUrl = ApiBaseUrl.Trim(),
                UseMockApi = UseMockApi
            };

            await _settingsService.SaveAsync(model).ConfigureAwait(false);
            await _settingsService.SetApiKeyAsync(string.IsNullOrWhiteSpace(ApiKey) ? null : ApiKey.Trim()).ConfigureAwait(false);

            StatusMessage = "Настройки и защищённый API-ключ успешно сохранены.";
            _logger.LogInformation("Настройки приложения сохранены.");
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка сохранения настроек.");
            ErrorMessage = $"Не удалось сохранить настройки: {ex.Message}";
        }
        finally
        {
            IsBusy = false;
        }
    }

    [RelayCommand]
    private async Task ResetDefaultsAsync()
    {
        IsBusy = true;
        ErrorMessage = null;

        try
        {
            var defaults = new AppSettings();
            DownloadsFolder = defaults.DownloadsFolder;
            MaxConcurrentDownloads = defaults.MaxConcurrentDownloads;
            ApiBaseUrl = defaults.ApiBaseUrl;
            UseMockApi = defaults.UseMockApi;
            ApiKey = string.Empty;

            await _settingsService.SaveAsync(defaults).ConfigureAwait(false);
            await _settingsService.SetApiKeyAsync(null).ConfigureAwait(false);

            StatusMessage = "Параметры сброшены к значениям по умолчанию.";
            _logger.LogInformation("Настройки сброшены к значениям по умолчанию.");
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка сброса настроек.");
            ErrorMessage = $"Не удалось сбросить настройки: {ex.Message}";
        }
        finally
        {
            IsBusy = false;
        }
    }
}