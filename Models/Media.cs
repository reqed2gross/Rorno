namespace Rorno.Models;

public enum MediaKind
{
    Image = 0,
    Gif = 1,
    Video = 2
}

public sealed class Media
{
    public string Id { get; set; } = string.Empty;

    public string PostId { get; set; } = string.Empty;

    public MediaKind Kind { get; set; } = MediaKind.Image;

    public string Url { get; set; } = string.Empty;

    public string PreviewUrl { get; set; } = string.Empty;

    public string FileName { get; set; } = string.Empty;

    public string Quality { get; set; } = "original";

    public long? FileSizeBytes { get; set; }

    public int? Width { get; set; }

    public int? Height { get; set; }

    public TimeSpan? Duration { get; set; }

    public bool IsDownloadAllowed { get; set; } = true;
}