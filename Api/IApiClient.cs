using Rorno.Models;

namespace Rorno.Api;

public interface IApiClient
{
    string SourceName { get; }

    Task<ApiResponse<Post>> GetPostByIdAsync(string postId, CancellationToken cancellationToken = default);

    Task<ApiResponse<IReadOnlyList<Post>>> GetPostsAsync(
        int page = 1,
        int pageSize = 20,
        string? searchQuery = null,
        MediaKind? mediaKind = null,
        CancellationToken cancellationToken = default);

    Task<ApiResponse<IReadOnlyList<Media>>> GetMediaByPostIdAsync(
        string postId,
        CancellationToken cancellationToken = default);
}