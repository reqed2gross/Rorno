using CommunityToolkit.Mvvm.ComponentModel;

namespace Rorno.Models;

public enum DownloadStatus
{
    Queued = 0,
    Downloading = 1,
    Completed = 2,
    Failed = 3,
    Canceled = 4
}

public partial class DownloadTask : ObservableObject
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N");

    public string PostId { get; set; } = string.Empty;

    public string MediaId { get; set; } = string.Empty;

    public MediaKind MediaKind { get; set; } = MediaKind.Image;

    public string SourceUrl { get; set; } = string.Empty;

    public string FileName { get; set; } = string.Empty;

    public string TargetFilePath { get; set; } = string.Empty;

    public DateTimeOffset CreatedAt { get; set; } = DateTimeOffset.UtcNow;

    public DateTimeOffset? CompletedAt { get; set; }

    [ObservableProperty]
    private DownloadStatus _status = DownloadStatus.Queued;

    [ObservableProperty]
    private long _downloadedBytes;

    [ObservableProperty]
    private long? _totalBytes;

    [ObservableProperty]
    private double _progressPercent;

    [ObservableProperty]
    private double _bytesPerSecond;

    [ObservableProperty]
    private string? _errorMessage;

    public CancellationTokenSource? CancellationTokenSource { get; set; }
}