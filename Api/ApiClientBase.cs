using System.Net.Http;
using System.Text.Json;
using Microsoft.Extensions.Logging;
using Rorno.Models;

namespace Rorno.Api;

public abstract class ApiClientBase : IApiClient
{
    protected readonly HttpClient HttpClient;
    protected readonly ILogger Logger;
    protected readonly JsonSerializerOptions JsonOptions;

    protected ApiClientBase(HttpClient httpClient, ILogger logger, JsonSerializerOptions? jsonOptions = null)
    {
        HttpClient = httpClient ?? throw new ArgumentNullException(nameof(httpClient));
        Logger = logger ?? throw new ArgumentNullException(nameof(logger));
        JsonOptions = jsonOptions ?? new JsonSerializerOptions
        {
            PropertyNameCaseInsensitive = true
        };
    }

    public abstract string SourceName { get; }

    public abstract Task<ApiResponse<Post>> GetPostByIdAsync(
        string postId,
        CancellationToken cancellationToken = default);

    public abstract Task<ApiResponse<IReadOnlyList<Post>>> GetPostsAsync(
        int page = 1,
        int pageSize = 20,
        string? searchQuery = null,
        MediaKind? mediaKind = null,
        CancellationToken cancellationToken = default);

    public abstract Task<ApiResponse<IReadOnlyList<Media>>> GetMediaByPostIdAsync(
        string postId,
        CancellationToken cancellationToken = default);

    protected async Task<ApiResponse<T>> SendAndDeserializeAsync<T>(
        HttpRequestMessage request,
        CancellationToken cancellationToken)
    {
        try
        {
            using var response = await HttpClient
                .SendAsync(request, HttpCompletionOption.ResponseHeadersRead, cancellationToken)
                .ConfigureAwait(false);

            var statusCode = (int)response.StatusCode;

            if (!response.IsSuccessStatusCode)
            {
                var errorBody = await response.Content.ReadAsStringAsync(cancellationToken).ConfigureAwait(false);
                Logger.LogWarning(
                    "HTTP ошибка при запросе к {SourceName}: статус {StatusCode}, ответ: {ErrorBody}",
                    SourceName,
                    statusCode,
                    errorBody);

                return ApiResponse<T>.Failure(
                    $"Ошибка сервера ({statusCode}): {response.ReasonPhrase}",
                    statusCode,
                    "HTTP_ERROR");
            }

            await using var stream = await response.Content.ReadAsStreamAsync(cancellationToken).ConfigureAwait(false);
            var data = await JsonSerializer.DeserializeAsync<T>(stream, JsonOptions, cancellationToken)
                .ConfigureAwait(false);

            if (data is null)
            {
                Logger.LogWarning("Пустой или некорректный JSON-ответ от {SourceName}.", SourceName);
                return ApiResponse<T>.Failure("Не удалось прочитать данные ответа API.", statusCode, "EMPTY_RESPONSE");
            }

            return ApiResponse<T>.Success(data, statusCode);
        }
        catch (OperationCanceledException) when (cancellationToken.IsCancellationRequested)
        {
            Logger.LogInformation("Запрос к {SourceName} был отменён.", SourceName);
            return ApiResponse<T>.Failure("Запрос отменён.", errorCode: "CANCELED");
        }
        catch (OperationCanceledException ex)
        {
            Logger.LogWarning(ex, "Превышено время ожидания ответа от {SourceName}.", SourceName);
            return ApiResponse<T>.Failure("Превышено время ожидания ответа от сервера.", errorCode: "TIMEOUT");
        }
        catch (HttpRequestException ex)
        {
            Logger.LogError(ex, "Сетевая ошибка при обращении к {SourceName}.", SourceName);
            return ApiResponse<T>.Failure($"Сетевая ошибка: {ex.Message}", errorCode: "NETWORK_ERROR");
        }
        catch (JsonException ex)
        {
            Logger.LogError(ex, "Ошибка десериализации JSON при работе с {SourceName}.", SourceName);
            return ApiResponse<T>.Failure($"Ошибка разбора ответа JSON: {ex.Message}", errorCode: "JSON_ERROR");
        }
        catch (Exception ex)
        {
            Logger.LogError(ex, "Непредвиденная ошибка в клиенте {SourceName}.", SourceName);
            return ApiResponse<T>.Failure("Произошла непредвиденная ошибка при обращении к API.", errorCode: "UNEXPECTED_ERROR");
        }
    }
}