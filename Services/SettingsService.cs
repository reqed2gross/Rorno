using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Microsoft.Extensions.Logging;
using Rorno.Models;

namespace Rorno.Services;

public sealed class SettingsService : ISettingsService
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true
    };

    private readonly ILogger<SettingsService> _logger;
    private readonly SemaphoreSlim _gate = new(1, 1);

    public string SettingsFilePath { get; }

    public SettingsService(ILogger<SettingsService> logger)
    {
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
        SettingsFilePath = GetSettingsFilePath();
    }

    public async Task<AppSettings> LoadAsync(CancellationToken cancellationToken = default)
    {
        await _gate.WaitAsync(cancellationToken);
        try
        {
            if (!File.Exists(SettingsFilePath))
            {
                return new AppSettings();
            }

            var json = await File.ReadAllTextAsync(SettingsFilePath, Encoding.UTF8, cancellationToken);
            var settings = JsonSerializer.Deserialize<AppSettings>(json, JsonOptions) ?? new AppSettings();

            if (settings.RequestTimeoutSeconds <= 0)
            {
                settings.RequestTimeoutSeconds = 30;
            }

            if (settings.MaxConcurrentDownloads <= 0)
            {
                settings.MaxConcurrentDownloads = 3;
            }

            return settings;
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Не удалось загрузить настройки из {Path}, возвращены значения по умолчанию", SettingsFilePath);
            return new AppSettings();
        }
        finally
        {
            _gate.Release();
        }
    }

    public async Task SaveAsync(AppSettings settings, CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(settings);

        await _gate.WaitAsync(cancellationToken);
        try
        {
            var directory = Path.GetDirectoryName(SettingsFilePath);
            if (!string.IsNullOrWhiteSpace(directory))
            {
                Directory.CreateDirectory(directory);
            }

            var json = JsonSerializer.Serialize(settings, JsonOptions);
            await File.WriteAllTextAsync(SettingsFilePath, json, Encoding.UTF8, cancellationToken);
        }
        finally
        {
            _gate.Release();
        }
    }

    public string? DecryptApiKey(AppSettings settings)
    {
        ArgumentNullException.ThrowIfNull(settings);

        if (!string.IsNullOrWhiteSpace(settings.ProtectedApiKey))
        {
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
                _logger.LogWarning(ex, "Не удалось расшифровать ProtectedApiKey через DPAPI");
            }
        }

        var keyFilePath = GetApiKeyFilePath();
        if (!File.Exists(keyFilePath))
        {
            return null;
        }

        try
        {
            var fileProtectedBytes = File.ReadAllBytes(keyFilePath);
            if (fileProtectedBytes.Length == 0)
            {
                return null;
            }

            var plainBytes = ProtectedData.Unprotect(
                fileProtectedBytes,
                optionalEntropy: null,
                scope: DataProtectionScope.CurrentUser);

            return Encoding.UTF8.GetString(plainBytes);
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Не удалось расшифровать API-ключ из {KeyFilePath}", keyFilePath);
            return null;
        }
    }

    public void SetApiKey(AppSettings settings, string? plainApiKey)
    {
        ArgumentNullException.ThrowIfNull(settings);

        if (string.IsNullOrEmpty(plainApiKey))
        {
            settings.ProtectedApiKey = null;
            return;
        }

        var plainBytes = Encoding.UTF8.GetBytes(plainApiKey);
        var protectedBytes = ProtectedData.Protect(
            plainBytes,
            optionalEntropy: null,
            scope: DataProtectionScope.CurrentUser);

        settings.ProtectedApiKey = Convert.ToBase64String(protectedBytes);
    }

    public Task<AppSettings> GetSettingsAsync(CancellationToken cancellationToken = default) =>
        LoadAsync(cancellationToken);

    public Task SaveSettingsAsync(AppSettings settings, CancellationToken cancellationToken = default) =>
        SaveAsync(settings, cancellationToken);

    public async Task<string?> GetApiKeyAsync(CancellationToken cancellationToken = default)
    {
        await _gate.WaitAsync(cancellationToken);
        try
        {
            var settings = await LoadInternalUnlockedAsync(cancellationToken);
            return DecryptApiKey(settings);
        }
        finally
        {
            _gate.Release();
        }
    }

    public async Task SetApiKeyAsync(string? apiKey, CancellationToken cancellationToken = default)
    {
        await _gate.WaitAsync(cancellationToken);
        try
        {
            var settings = await LoadInternalUnlockedAsync(cancellationToken);
            SetApiKey(settings, apiKey);

            var directory = Path.GetDirectoryName(SettingsFilePath);
            if (!string.IsNullOrWhiteSpace(directory))
            {
                Directory.CreateDirectory(directory);
            }

            var json = JsonSerializer.Serialize(settings, JsonOptions);
            await File.WriteAllTextAsync(SettingsFilePath, json, Encoding.UTF8, cancellationToken);

            var keyFilePath = GetApiKeyFilePath();
            if (string.IsNullOrEmpty(apiKey))
            {
                if (File.Exists(keyFilePath))
                {
                    File.Delete(keyFilePath);
                }
            }
            else
            {
                var plainBytes = Encoding.UTF8.GetBytes(apiKey);
                var protectedBytes = ProtectedData.Protect(
                    plainBytes,
                    optionalEntropy: null,
                    scope: DataProtectionScope.CurrentUser);

                await File.WriteAllBytesAsync(keyFilePath, protectedBytes, cancellationToken);
            }
        }
        finally
        {
            _gate.Release();
        }
    }

    private async Task<AppSettings> LoadInternalUnlockedAsync(CancellationToken cancellationToken)
    {
        if (!File.Exists(SettingsFilePath))
        {
            return new AppSettings();
        }

        try
        {
            var json = await File.ReadAllTextAsync(SettingsFilePath, Encoding.UTF8, cancellationToken);
            return JsonSerializer.Deserialize<AppSettings>(json, JsonOptions) ?? new AppSettings();
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Не удалось прочитать настройки при обновлении API-ключа");
            return new AppSettings();
        }
    }

    private static string GetAppDataDirectory()
    {
        var localAppData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        return Path.Combine(localAppData, "Rorno");
    }

    private static string GetSettingsFilePath() =>
        Path.Combine(GetAppDataDirectory(), "settings.json");

    private static string GetApiKeyFilePath() =>
        Path.Combine(GetAppDataDirectory(), "apikey.bin");
}