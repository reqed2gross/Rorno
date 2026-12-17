namespace Rorno.Models;

public sealed class AppSettings
{
    public string DownloadsFolder { get; set; } = Path.Combine(
        Environment.GetFolderPath(Environment.SpecialFolder.UserProfile),
        "Downloads",
        "Rorno");

    public int MaxConcurrentDownloads { get; set; } = 3;

    public bool UseMockApi { get; set; } = true;

    public string ApiBaseUrl { get; set; } = "https://api.example.local/";
}