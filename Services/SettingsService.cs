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

    public SettingsService(ILogger<SettingsService> logger)
    {
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
    }

    public async Task<AppSettings> GetSettingsAsync(CancellationToken cancellationToken = default)
    {
        await _gate.WaitAsync(cancellationToken);
        try
        {
            var settingsPath = GetSettingsFilePath();
            if (!File.Exists(settingsPath))
            {
                return new AppSettings();
            }

            var json = await File.ReadAllTextAsync(settingsPath, Encoding.UTF8, cancellationToken);
            return JsonSerializer.Deserialize<AppSettings>(json, JsonOptions) ?? new AppSettings();
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Не удалось загрузить настройки, возвращены значения по умолчанию");
            return new AppSettings();
        }
        finally
        {
            _gate.Release();
        }
    }

    public async Task SaveSettingsAsync(AppSettings settings, CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(settings);

        await _gate.WaitAsync(cancellationToken);
        try
        {
            var settingsPath = GetSettingsFilePath();
            var directory = Path.GetDirectoryName(settingsPath);
            if (!string.IsNullOrWhiteSpace(directory))
            {
                Directory.CreateDirectory(directory);
            }

            var json = JsonSerializer.Serialize(settings, JsonOptions);
            await File.WriteAllTextAsync(settingsPath, json, Encoding.UTF8, cancellationToken);
        }
        finally
        {
            _gate.Release();
        }
    }

    public async Task<string?> GetApiKeyAsync(CancellationToken cancellationToken = default)
    {
        await _gate.WaitAsync(cancellationToken);
        try
        {
            var keyFilePath = GetApiKeyFilePath();
            if (!File.Exists(keyFilePath))
            {
                return null;
            }

            var protectedBytes = await File.ReadAllBytesAsync(keyFilePath, cancellationToken);
            if (protectedBytes.Length == 0)
            {
                return null;
            }

            var plainBytes = ProtectedData.Unprotect(
                protectedBytes,
                optionalEntropy: null,
                scope: DataProtectionScope.CurrentUser);

            return Encoding.UTF8.GetString(plainBytes);
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Не удалось расшифровать API-ключ");
            return null;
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
            var keyFilePath = GetApiKeyFilePath();
            var directory = Path.GetDirectoryName(keyFilePath);
            if (!string.IsNullOrWhiteSpace(directory))
            {
                Directory.CreateDirectory(directory);
            }

            if (string.IsNullOrEmpty(apiKey))
            {
                if (File.Exists(keyFilePath))
                {
                    File.Delete(keyFilePath);
                }

                return;
            }

            var plainBytes = Encoding.UTF8.GetBytes(apiKey);
            var protectedBytes = ProtectedData.Protect(
                plainBytes,
                optionalEntropy: null,
                scope: DataProtectionScope.CurrentUser);

            await File.WriteAllBytesAsync(keyFilePath, protectedBytes, cancellationToken);
        }
        finally
        {
            _gate.Release();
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