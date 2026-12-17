using Rorno.Models;

namespace Rorno.Services;

public interface ISettingsService
{
    Task<AppSettings> GetSettingsAsync(CancellationToken cancellationToken = default);

    Task SaveSettingsAsync(AppSettings settings, CancellationToken cancellationToken = default);

    Task<string?> GetApiKeyAsync(CancellationToken cancellationToken = default);

    Task SetApiKeyAsync(string? apiKey, CancellationToken cancellationToken = default);
}