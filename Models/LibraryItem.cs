namespace Rorno.Models;

public sealed class LibraryItem
{
    public string Id { get; set; } = Guid.NewGuid().ToString("N");

    public string PostId { get; set; } = string.Empty;

    public string PostTitle { get; set; } = string.Empty;

    public string FileName { get; set; } = string.Empty;

    public string FilePath { get; set; } = string.Empty;

    public string PreviewPath { get; set; } = string.Empty;

    public MediaKind MediaKind { get; set; } = MediaKind.Image;

    public long FileSizeBytes { get; set; }

    public DateTimeOffset AddedAt { get; set; } = DateTimeOffset.UtcNow;

    public string SourceName { get; set; } = string.Empty;
}