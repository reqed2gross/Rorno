using System.IO;
using Rorno.Models;

namespace Rorno.Helpers;

public static class MediaTypeHelper
{
    private static readonly HashSet<string> ImageExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".jpg", ".jpeg", ".png", ".webp", ".bmp"
    };

    private static readonly HashSet<string> VideoExtensions = new(StringComparer.OrdinalIgnoreCase)
    {
        ".mp4", ".webm", ".mkv", ".avi", ".mov"
    };

    public static MediaKind DetectFromPathOrUrl(string? pathOrUrl)
    {
        if (string.IsNullOrWhiteSpace(pathOrUrl))
        {
            return MediaKind.Image;
        }

        var cleanTarget = pathOrUrl.Split('?', '#')[0];
        var ext = Path.GetExtension(cleanTarget);

        if (string.Equals(ext, ".gif", StringComparison.OrdinalIgnoreCase))
        {
            return MediaKind.Gif;
        }

        if (VideoExtensions.Contains(ext))
        {
            return MediaKind.Video;
        }

        if (ImageExtensions.Contains(ext))
        {
            return MediaKind.Image;
        }

        return MediaKind.Image;
    }
}