namespace Rorno.Models;

public sealed class Media
{
    public string Id { get; set; } = string.Empty;

    public string PostId { get; set; } = string.Empty;

    public string Title { get; set; } = string.Empty;

    public string FileName { get; set; } = string.Empty;

    public string Url { get; set; } = string.Empty;

    public string? PreviewUrl { get; set; }

    public string? LocalPath { get; set; }

    public MediaKind Kind { get; set; } = MediaKind.Image;

    public string Quality { get; set; } = "original";

    public long FileSize { get; set; }

    public long FileSizeBytes
    {
        get => FileSize;
        set => FileSize = value;
    }

    public int Width { get; set; }

    public int Height { get; set; }

    public TimeSpan? Duration { get; set; }

    public bool IsDownloadAllowed { get; set; } = true;
}