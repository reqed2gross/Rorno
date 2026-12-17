using System.Net.Http;
using Microsoft.Extensions.Logging;
using Rorno.Models;

namespace Rorno.Api;

public sealed class MockApiClient : ApiClientBase
{
    private static readonly IReadOnlyList<Post> SamplePosts =
    [
        new Post
        {
            Id = "1001",
            Title = "Горный рассвет в долине",
            Description = "Тестовая публикация с изображением высокого разрешения.",
            SourceName = "DemoSource",
            CreatedAt = DateTimeOffset.UtcNow.AddDays(-2),
            Tags = ["nature", "mountains", "sample"],
            MediaItems =
            [
                new Media
                {
                    Id = "m-1001-1",
                    PostId = "1001",
                    Kind = MediaKind.Image,
                    Url = "https://example.invalid/media/1001-full.jpg",
                    PreviewUrl = "https://example.invalid/media/1001-preview.jpg",
                    FileName = "mountain_sunrise_1001.jpg",
                    Quality = "original",
                    FileSizeBytes = 2_450_000,
                    Width = 1920,
                    Height = 1080,
                    IsDownloadAllowed = true
                }
            ]
        },
        new Post
        {
            Id = "1002",
            Title = "Петля анимации интерфейса",
            Description = "Тестовая публикация с GIF-анимацией для проверки просмотра и очереди.",
            SourceName = "DemoSource",
            CreatedAt = DateTimeOffset.UtcNow.AddDays(-1),
            Tags = ["animation", "gif", "sample"],
            MediaItems =
            [
                new Media
                {
                    Id = "m-1002-1",
                    PostId = "1002",
                    Kind = MediaKind.Gif,
                    Url = "https://example.invalid/media/1002-loop.gif",
                    PreviewUrl = "https://example.invalid/media/1002-loop.gif",
                    FileName = "ui_loop_1002.gif",
                    Quality = "original",
                    FileSizeBytes = 4_120_000,
                    Width = 800,
                    Height = 600,
                    IsDownloadAllowed = true
                }
            ]
        },
        new Post
        {
            Id = "1003",
            Title = "Короткий ролик о прибое",
            Description = "Тестовая публикация с видеофайлом для проверки плеера и скачивания.",
            SourceName = "DemoSource",
            CreatedAt = DateTimeOffset.UtcNow.AddHours(-6),
            Tags = ["video", "ocean", "sample"],
            MediaItems =
            [
                new Media
                {
                    Id = "m-1003-1",
                    PostId = "1003",
                    Kind = MediaKind.Video,
                    Url = "https://example.invalid/media/1003-1080p.mp4",
                    PreviewUrl = "https://example.invalid/media/1003-thumb.jpg",
                    FileName = "ocean_surf_1003.mp4",
                    Quality = "1080p",
                    FileSizeBytes = 18_600_000,
                    Width = 1920,
                    Height = 1080,
                    Duration = TimeSpan.FromSeconds(18),
                    IsDownloadAllowed = true
                }
            ]
        }
    ];

    public MockApiClient(HttpClient httpClient, ILogger<MockApiClient> logger)
        : base(httpClient, logger)
    {
    }

    public override string SourceName => "DemoSource (Тестовые данные)";

    public override async Task<ApiResponse<Post>> GetPostByIdAsync(
        string postId,
        CancellationToken cancellationToken = default)
    {
        if (string.IsNullOrWhiteSpace(postId))
        {
            return ApiResponse<Post>.Failure("Не указан ID публикации.", errorCode: "INVALID_ID");
        }

        try
        {
            await Task.Delay(150, cancellationToken).ConfigureAwait(false);

            var post = SamplePosts.FirstOrDefault(p =>
                string.Equals(p.Id, postId.Trim(), StringComparison.OrdinalIgnoreCase));

            if (post is null)
            {
                Logger.LogInformation("Публикация с ID '{PostId}' не найдена в {SourceName}.", postId, SourceName);
                return ApiResponse<Post>.Failure(
                    $"Публикация с ID '{postId}' не найдена.",
                    statusCode: 404,
                    errorCode: "NOT_FOUND");
            }

            return ApiResponse<Post>.Success(post, statusCode: 200);
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            return ApiResponse<Post>.Failure("Запрос отменён.", errorCode: "CANCELED");
        }
        catch (Exception ex)
        {
            Logger.LogError(ex, "Ошибка при получении публикации '{PostId}' из {SourceName}.", postId, SourceName);
            return ApiResponse<Post>.Failure("Ошибка при получении публикации.", errorCode: "MOCK_ERROR");
        }
    }

    public override async Task<ApiResponse<IReadOnlyList<Post>>> GetPostsAsync(
        int page = 1,
        int pageSize = 20,
        string? searchQuery = null,
        MediaKind? mediaKind = null,
        CancellationToken cancellationToken = default)
    {
        if (page < 1)
        {
            page = 1;
        }

        if (pageSize < 1)
        {
            pageSize = 20;
        }

        try
        {
            await Task.Delay(150, cancellationToken).ConfigureAwait(false);

            IEnumerable<Post> query = SamplePosts;

            if (!string.IsNullOrWhiteSpace(searchQuery))
            {
                var term = searchQuery.Trim();
                query = query.Where(p =>
                    p.Id.Contains(term, StringComparison.OrdinalIgnoreCase) ||
                    p.Title.Contains(term, StringComparison.OrdinalIgnoreCase) ||
                    p.Description.Contains(term, StringComparison.OrdinalIgnoreCase) ||
                    p.Tags.Any(t => t.Contains(term, StringComparison.OrdinalIgnoreCase)));
            }

            if (mediaKind.HasValue)
            {
                query = query.Where(p => p.MediaItems.Any(m => m.Kind == mediaKind.Value));
            }

            var items = query
                .Skip((page - 1) * pageSize)
                .Take(pageSize)
                .ToList();

            return ApiResponse<IReadOnlyList<Post>>.Success(items, statusCode: 200);
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            return ApiResponse<IReadOnlyList<Post>>.Failure("Запрос отменён.", errorCode: "CANCELED");
        }
        catch (Exception ex)
        {
            Logger.LogError(ex, "Ошибка при получении списка публикаций из {SourceName}.", SourceName);
            return ApiResponse<IReadOnlyList<Post>>.Failure("Ошибка при загрузке списка публикаций.", errorCode: "MOCK_ERROR");
        }
    }

    public override async Task<ApiResponse<IReadOnlyList<Media>>> GetMediaByPostIdAsync(
        string postId,
        CancellationToken cancellationToken = default)
    {
        var postResponse = await GetPostByIdAsync(postId, cancellationToken).ConfigureAwait(false);
        if (!postResponse.IsSuccess || postResponse.Data is null)
        {
            return ApiResponse<IReadOnlyList<Media>>.Failure(
                postResponse.ErrorMessage ?? "Не удалось получить медиа для публикации.",
                postResponse.StatusCode,
                postResponse.ErrorCode);
        }

        return ApiResponse<IReadOnlyList<Media>>.Success(postResponse.Data.MediaItems, statusCode: 200);
    }
}