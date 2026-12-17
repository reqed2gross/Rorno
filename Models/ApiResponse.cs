namespace Rorno.Models;

public sealed class ApiResponse<T>
{
    public bool IsSuccess { get; init; }

    public T? Data { get; init; }

    public string? ErrorMessage { get; init; }

    public int? StatusCode { get; init; }

    public string? ErrorCode { get; init; }

    public static ApiResponse<T> Success(T data, int? statusCode = 200) => new()
    {
        IsSuccess = true,
        Data = data,
        StatusCode = statusCode
    };

    public static ApiResponse<T> Failure(string errorMessage, int? statusCode = null, string? errorCode = null) => new()
    {
        IsSuccess = false,
        ErrorMessage = errorMessage,
        StatusCode = statusCode,
        ErrorCode = errorCode
    };
}