using Rorno.Models;

namespace Rorno.Settings;

public interface ISettingsService
{
    string SettingsFilePath { get; }

    Task<AppSettings> LoadAsync(CancellationToken cancellationToken = default);

    Task SaveAsync(AppSettings settings, CancellationToken cancellationToken = default);

    string? DecryptApiKey(AppSettings settings);

    void SetApiKey(AppSettings settings, string? plainTextApiKey);
}