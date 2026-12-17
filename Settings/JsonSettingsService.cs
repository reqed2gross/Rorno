using System.IO;
using System.Security.Cryptography;
using System.Text;
using System.Text.Json;
using Microsoft.Extensions.Logging;
using Rorno.Models;
using Rorno.Services;

namespace Rorno.Settings;

public sealed class JsonSettingsService : ISettingsService
{
    private static readonly JsonSerializerOptions JsonOptions = new()
    {
        WriteIndented = true
    };

    private readonly ILogger<JsonSettingsService> _logger;
    private readonly SemaphoreSlim _gate = new(1, 1);

    public string SettingsFilePath { get; }

    public JsonSettingsService(ILogger<JsonSettingsService> logger)
    {
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
        var appData = Environment.GetFolderPath(Environment.SpecialFolder.LocalApplicationData);
        SettingsFilePath = Path.Combine(appData, "Rorno", "settings.json");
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
            _logger.LogWarning(ex, "Не удалось загрузить настройки из {Path}", SettingsFilePath);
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
            _logger.LogWarning(ex, "Не удалось расшифровать API-ключ через DPAPI");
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

    public async Task<string?> GetApiKeyAsync(CancellationToken cancellationToken = default)
    {
        var settings = await LoadAsync(cancellationToken);
        return DecryptApiKey(settings);
    }

    public async Task SetApiKeyAsync(string? apiKey, CancellationToken cancellationToken = default)
    {
        var settings = await LoadAsync(cancellationToken);
        SetApiKey(settings, apiKey);
        await SaveAsync(settings, cancellationToken);
    }
}