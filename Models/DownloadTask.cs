using System.Threading;

namespace Rorno.Models;

public enum DownloadStatus
{
    Pending = 0,
    Queued = 1,
    Downloading = 2,
    Completed = 3,
    Failed = 4,
    Canceled = 5
}

public sealed class DownloadTask
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N");

    public string PostId { get; set; } = string.Empty;

    public string MediaId { get; set; } = string.Empty;

    public string FileName { get; set; } = string.Empty;

    public string Url { get; set; } = string.Empty;

    public string SourceUrl
    {
        get => Url;
        set => Url = value;
    }

    public string DestinationPath { get; set; } = string.Empty;

    public string TargetFilePath
    {
        get => DestinationPath;
        set => DestinationPath = value;
    }

    public MediaKind Kind { get; set; } = MediaKind.Image;

    public MediaKind MediaKind
    {
        get => Kind;
        set => Kind = value;
    }

    public long? TotalBytes { get; set; }

    public long DownloadedBytes { get; set; }

    public double Progress { get; set; }

    public double ProgressPercent
    {
        get => Progress;
        set => Progress = value;
    }

    public long BytesPerSecond { get; set; }

    public DownloadStatus Status { get; set; } = DownloadStatus.Queued;

    public string? ErrorMessage { get; set; }

    public CancellationTokenSource? CancellationTokenSource { get; set; }

    public DateTimeOffset CreatedAt { get; set; } = DateTimeOffset.UtcNow;

    public DateTimeOffset? CompletedAt { get; set; }
}