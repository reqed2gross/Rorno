using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Microsoft.Extensions.Logging;
using Rorno.Models;

namespace Rorno.Settings;

public sealed class JsonSettingsService : ISettingsService
{
    private static readonly JsonSerializerOptions SerializerOptions = new()
    {
        WriteIndented = true,
        PropertyNameCaseInsensitive = true
    };

    private readonly ILogger<JsonSettingsService> _logger;

    public JsonSettingsService(ILogger<JsonSettingsService> logger)
    {
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));

        var appDataDir = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData),
            "Rorno");

        SettingsFilePath = Path.Combine(appDataDir, "settings.json");
    }

    public string SettingsFilePath { get; }

    public async Task<AppSettings> LoadAsync(CancellationToken cancellationToken = default)
    {
        var defaultDownloads = Path.Combine(
            Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
            "Downloads",
            "Rorno");

        if (!File.Exists(SettingsFilePath))
        {
            var initial = new AppSettings
            {
                DownloadsFolder = defaultDownloads
            };

            return initial;
        }

        try
        {
            await using var stream = new FileStream(
                SettingsFilePath,
                FileMode.Open,
                FileAccess.Read,
                FileShare.Read,
                bufferSize: 4096,
                useAsync: true);

            var loaded = await JsonSerializer.DeserializeAsync<AppSettings>(stream, SerializerOptions, cancellationToken)
                .ConfigureAwait(false) ?? new AppSettings();

            if (string.IsNullOrWhiteSpace(loaded.DownloadsFolder))
            {
                loaded.DownloadsFolder = defaultDownloads;
            }

            if (loaded.MaxConcurrentDownloads < 1)
            {
                loaded.MaxConcurrentDownloads = 1;
            }
            else if (loaded.MaxConcurrentDownloads > 16)
            {
                loaded.MaxConcurrentDownloads = 16;
            }

            if (loaded.RequestTimeoutSeconds < 5)
            {
                loaded.RequestTimeoutSeconds = 30;
            }

            return loaded;
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка загрузки настроек из '{SettingsFilePath}'. Используются значения по умолчанию.", SettingsFilePath);
            return new AppSettings
            {
                DownloadsFolder = defaultDownloads
            };
        }
    }

    public async Task SaveAsync(AppSettings settings, CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(settings);

        try
        {
            var directory = Path.GetDirectoryName(SettingsFilePath);
            if (!string.IsNullOrWhiteSpace(directory))
            {
                Directory.CreateDirectory(directory);
            }

            await using var stream = new FileStream(
                SettingsFilePath,
                FileMode.Create,
                FileAccess.Write,
                FileShare.None,
                bufferSize: 4096,
                useAsync: true);

            await JsonSerializer.SerializeAsync(stream, settings, SerializerOptions, cancellationToken)
                .ConfigureAwait(false);

            _logger.LogInformation("Настройки сохранены в '{SettingsFilePath}'.", SettingsFilePath);
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            throw;
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Ошибка сохранения настроек в '{SettingsFilePath}'.", SettingsFilePath);
            throw;
        }
    }

    public void SetApiKey(AppSettings settings, string? plainTextApiKey)
    {
        ArgumentNullException.ThrowIfNull(settings);

        if (string.IsNullOrEmpty(plainTextApiKey))
        {
            settings.ProtectedApiKey = string.Empty;
            return;
        }

        try
        {
            var plainBytes = Encoding.UTF8.GetBytes(plainTextApiKey);
            var protectedBytes = ProtectedData.Protect(
                plainBytes,
                optionalEntropy: null,
                scope: DataProtectionScope.CurrentUser);

            settings.ProtectedApiKey = Convert.ToBase64String(protectedBytes);
        }
        catch (Exception ex)
        {
            _logger.LogError(ex, "Не удалось зашифровать ключ API через DPAPI.");
            throw;
        }
    }

    public string? DecryptApiKey(AppSettings settings)
    {
        ArgumentNullException.ThrowIfNull(settings);

        if (string.IsNullOrWhiteSpace(settings.ProtectedApiKey))
        {
            return null;
        }

        try
        {
            var protectedBytes = Convert.FromBase64String(settings.ProtectedApiKey);
            var plainBytes = ProtectedData.Unprotect(
                protectedBytes,
                optionalEntropy: null,
                scope: DataProtectionScope.CurrentUser);

            return Encoding.UTF8.GetString(plainBytes);
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Не удалось расшифровать ключ API через DPAPI.");
            return null;
        }
    }
}