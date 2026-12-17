namespace Rorno.Models;

public sealed class Post
{
    public string Id { get; set; } = string.Empty;

    public string Title { get; set; } = string.Empty;

    public string Description { get; set; } = string.Empty;

    public string SourceName { get; set; } = string.Empty;

    public DateTimeOffset? CreatedAt { get; set; }

    public List<Media> MediaItems { get; set; } = [];

    public List<string> Tags { get; set; } = [];
}