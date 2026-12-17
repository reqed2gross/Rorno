using Rorno.Models;

namespace Rorno.Services;

public interface ISettingsService
{
    string SettingsFilePath { get; }

    Task<AppSettings> LoadAsync(CancellationToken cancellationToken = default);

    Task SaveAsync(AppSettings settings, CancellationToken cancellationToken = default);

    string? DecryptApiKey(AppSettings settings);

    void SetApiKey(AppSettings settings, string? plainApiKey);

    Task<AppSettings> GetSettingsAsync(CancellationToken cancellationToken = default);

    Task SaveSettingsAsync(AppSettings settings, CancellationToken cancellationToken = default);

    Task<string?> GetApiKeyAsync(CancellationToken cancellationToken = default);

    Task SetApiKeyAsync(string? apiKey, CancellationToken cancellationToken = default);
}