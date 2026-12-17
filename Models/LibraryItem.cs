namespace Rorno.Models;

public sealed class LibraryItem
{
    public int Id { get; set; }

    public string PostId { get; set; } = string.Empty;

    public string MediaId { get; set; } = string.Empty;

    public string Title { get; set; } = string.Empty;

    public string PostTitle
    {
        get => Title;
        set => Title = value;
    }

    public string FileName { get; set; } = string.Empty;

    public string FilePath { get; set; } = string.Empty;

    public string LocalPath
    {
        get => FilePath;
        set => FilePath = value;
    }

    public string? PreviewPath { get; set; }

    public string SourceName { get; set; } = string.Empty;

    public MediaKind Kind { get; set; } = MediaKind.Image;

    public MediaKind MediaKind
    {
        get => Kind;
        set => Kind = value;
    }

    public long FileSize { get; set; }

    public long FileSizeBytes
    {
        get => FileSize;
        set => FileSize = value;
    }

    public DateTimeOffset AddedAt { get; set; } = DateTimeOffset.UtcNow;
}