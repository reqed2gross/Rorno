using System.Collections.ObjectModel;
using System.Diagnostics;
using System.IO;
using System.Net.Http;
using Microsoft.EntityFrameworkCore;
using Microsoft.Extensions.Logging;
using Rorno.Data;
using Rorno.Models;

namespace Rorno.Services;

public sealed class DownloadService : IDownloadService, IDisposable
{
    private readonly ObservableCollection<DownloadTask> _tasks = [];
    private readonly RornoDbContext _dbContext;
    private readonly ISettingsService _settingsService;
    private readonly HttpClient _httpClient;
    private readonly ILogger<DownloadService> _logger;
    private readonly SemaphoreSlim _schedulerLock = new(1, 1);

    public ReadOnlyObservableCollection<DownloadTask> Tasks { get; }

    public event Action<DownloadTask>? TaskCompleted;

    public DownloadService(
        RornoDbContext dbContext,
        ISettingsService settingsService,
        HttpClient httpClient,
        ILogger<DownloadService> logger)
    {
        _dbContext = dbContext ?? throw new ArgumentNullException(nameof(dbContext));
        _settingsService = settingsService ?? throw new ArgumentNullException(nameof(settingsService));
        _httpClient = httpClient ?? throw new ArgumentNullException(nameof(httpClient));
        _logger = logger ?? throw new ArgumentNullException(nameof(logger));
        Tasks = new ReadOnlyObservableCollection<DownloadTask>(_tasks);
    }

    public async Task InitializeAsync(CancellationToken cancellationToken = default)
    {
        await _dbContext.DownloadTasks
            .OrderBy(t => t.CreatedAt)
            .LoadAsync<DownloadTask>(cancellationToken);

        _tasks.Clear();
        foreach (var task in _dbContext.DownloadTasks.Local.OrderBy(t => t.CreatedAt))
        {
            if (task.Status == DownloadStatus.Downloading)
            {
                task.Status = DownloadStatus.Queued;
                task.BytesPerSecond = 0;
            }

            _tasks.Add(task);
        }

        await _dbContext.SaveChangesAsync(cancellationToken);
        _ = ProcessQueueAsync(cancellationToken);
    }

    public Task LoadHistoryAsync(CancellationToken cancellationToken = default) =>
        InitializeAsync(cancellationToken);

    public async Task<DownloadTask> EnqueueAsync(Media media, CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(media);

        var settings = await _settingsService.LoadAsync(cancellationToken);
        var fileName = string.IsNullOrWhiteSpace(media.FileName)
            ? $"{(string.IsNullOrWhiteSpace(media.Id) ? Guid.NewGuid().ToString("N") : media.Id)}.bin"
            : media.FileName;

        var targetPath = Path.Combine(settings.DownloadsFolder, fileName);

        var task = new DownloadTask
        {
            PostId = media.PostId,
            MediaId = media.Id,
            FileName = fileName,
            Url = media.Url,
            SourceUrl = media.Url,
            DestinationPath = targetPath,
            TargetFilePath = targetPath,
            Kind = media.Kind,
            MediaKind = media.Kind,
            Status = DownloadStatus.Queued,
            TotalBytes = media.FileSizeBytes > 0 ? media.FileSizeBytes : null,
            CancellationTokenSource = new CancellationTokenSource(),
            CreatedAt = DateTimeOffset.UtcNow
        };

        await _dbContext.DownloadTasks.AddAsync(task, cancellationToken);
        await _dbContext.SaveChangesAsync(cancellationToken);

        _tasks.Add(task);
        _ = ProcessQueueAsync(cancellationToken);

        return task;
    }

    public Task<DownloadTask> EnqueueAsync(Post post, Media media, CancellationToken cancellationToken = default)
    {
        ArgumentNullException.ThrowIfNull(media);

        if (post is not null && string.IsNullOrWhiteSpace(media.PostId))
        {
            media.PostId = post.Id.ToString();
        }

        return EnqueueAsync(media, cancellationToken);
    }

    public async Task CancelTaskAsync(string taskId, CancellationToken cancellationToken = default)
    {
        var task = _tasks.FirstOrDefault(t => t.Id == taskId)
            ?? await _dbContext.DownloadTasks.FirstOrDefaultAsync(t => t.Id == taskId, cancellationToken);

        if (task is null)
        {
            return;
        }

        task.CancellationTokenSource?.Cancel();
        task.Status = DownloadStatus.Canceled;
        task.BytesPerSecond = 0;

        await _dbContext.SaveChangesAsync(cancellationToken);
        _ = ProcessQueueAsync(cancellationToken);
    }

    public async Task RetryTaskAsync(string taskId, CancellationToken cancellationToken = default)
    {
        var task = _tasks.FirstOrDefault(t => t.Id == taskId)
            ?? await _dbContext.DownloadTasks.FirstOrDefaultAsync(t => t.Id == taskId, cancellationToken);

        if (task is null)
        {
            return;
        }

        task.CancellationTokenSource?.Dispose();
        task.CancellationTokenSource = new CancellationTokenSource();
        task.ErrorMessage = null;
        task.DownloadedBytes = 0;
        task.Progress = 0;
        task.ProgressPercent = 0;
        task.BytesPerSecond = 0;
        task.CompletedAt = null;
        task.Status = DownloadStatus.Queued;
        task.CreatedAt = DateTimeOffset.UtcNow;

        await _dbContext.SaveChangesAsync(cancellationToken);
        _ = ProcessQueueAsync(cancellationToken);
    }

    public async Task ClearCompletedAsync(CancellationToken cancellationToken = default)
    {
        var completed = _tasks
            .Where(t => t.Status is DownloadStatus.Completed or DownloadStatus.Canceled or DownloadStatus.Failed)
            .ToList();

        foreach (var task in completed)
        {
            task.CancellationTokenSource?.Dispose();
            _tasks.Remove(task);
        }

        var dbCompleted = await _dbContext.DownloadTasks
            .Where(t => t.Status == DownloadStatus.Completed || t.Status == DownloadStatus.Canceled || t.Status == DownloadStatus.Failed)
            .ToListAsync(cancellationToken);

        if (dbCompleted.Count > 0)
        {
            _dbContext.DownloadTasks.RemoveRange(dbCompleted);
            await _dbContext.SaveChangesAsync(cancellationToken);
        }
    }

    public async Task RefreshFromDatabaseAsync(CancellationToken cancellationToken = default)
    {
        await _dbContext.DownloadTasks
            .OrderBy(t => t.CreatedAt)
            .LoadAsync<DownloadTask>(cancellationToken);

        _tasks.Clear();
        foreach (var task in _dbContext.DownloadTasks.Local.OrderBy(t => t.CreatedAt))
        {
            _tasks.Add(task);
        }
    }

    private async Task ProcessQueueAsync(CancellationToken hostCancellationToken)
    {
        await _schedulerLock.WaitAsync(hostCancellationToken);
        try
        {
            var settings = await _settingsService.LoadAsync(hostCancellationToken);
            var maxConcurrent = Math.Max(1, settings.MaxConcurrentDownloads);

            while (!hostCancellationToken.IsCancellationRequested)
            {
                var activeCount = _tasks.Count(t => t.Status == DownloadStatus.Downloading);
                if (activeCount >= maxConcurrent)
                {
                    break;
                }

                var nextTask = _tasks.FirstOrDefault(t => t.Status == DownloadStatus.Queued);
                if (nextTask is null)
                {
                    break;
                }

                nextTask.CancellationTokenSource ??= new CancellationTokenSource();
                nextTask.Status = DownloadStatus.Downloading;
                nextTask.BytesPerSecond = 0;
                await _dbContext.SaveChangesAsync(hostCancellationToken);

                _ = RunDownloadAsync(nextTask, hostCancellationToken);
            }
        }
        finally
        {
            _schedulerLock.Release();
        }
    }

    private async Task RunDownloadAsync(DownloadTask task, CancellationToken hostCancellationToken)
    {
        using var linkedCts = CancellationTokenSource.CreateLinkedTokenSource(
            hostCancellationToken,
            task.CancellationTokenSource?.Token ?? CancellationToken.None);

        var ct = linkedCts.Token;

        try
        {
            var directory = Path.GetDirectoryName(task.TargetFilePath);
            if (!string.IsNullOrWhiteSpace(directory))
            {
                Directory.CreateDirectory(directory);
            }

            using var response = await _httpClient.GetAsync(
                task.SourceUrl,
                HttpCompletionOption.ResponseHeadersRead,
                ct);

            response.EnsureSuccessStatusCode();

            var contentLength = response.Content.Headers.ContentLength;
            if (contentLength.HasValue)
            {
                task.TotalBytes = contentLength.Value;
            }

            await using var sourceStream = await response.Content.ReadAsStreamAsync(ct);
            await using var fileStream = new FileStream(
                task.TargetFilePath,
                FileMode.Create,
                FileAccess.Write,
                FileShare.None,
                bufferSize: 81920,
                useAsync: true);

            var buffer = new byte[81920];
            var stopwatch = Stopwatch.StartNew();
            long totalRead = 0;
            int bytesRead;

            while ((bytesRead = await sourceStream.ReadAsync(buffer.AsMemory(0, buffer.Length), ct)) > 0)
            {
                await fileStream.WriteAsync(buffer.AsMemory(0, bytesRead), ct);
                totalRead += bytesRead;
                task.DownloadedBytes = totalRead;

                var elapsedSeconds = Math.Max(0.05, stopwatch.Elapsed.TotalSeconds);
                double speedBytesPerSecond = totalRead / elapsedSeconds;
                task.BytesPerSecond = (long)speedBytesPerSecond;

                if (task.TotalBytes.HasValue && task.TotalBytes.Value > 0)
                {
                    var pct = (double)totalRead / task.TotalBytes.Value * 100.0;
                    task.Progress = Math.Clamp(pct, 0, 100);
                    task.ProgressPercent = task.Progress;
                }
            }

            var finalSize = new FileInfo(task.TargetFilePath).Length;
            task.DownloadedBytes = finalSize;
            task.TotalBytes ??= finalSize;
            task.Progress = 100.0;
            task.ProgressPercent = 100.0;
            task.BytesPerSecond = 0;
            task.CompletedAt = DateTimeOffset.UtcNow;
            task.Status = DownloadStatus.Completed;

            await _dbContext.SaveChangesAsync(hostCancellationToken);
            TaskCompleted?.Invoke(task);
        }
        catch (OperationCanceledException)
        {
            task.Status = DownloadStatus.Canceled;
            task.BytesPerSecond = 0;
            await _dbContext.SaveChangesAsync(CancellationToken.None);
        }
        catch (Exception ex)
        {
            _logger.LogWarning(ex, "Ошибка загрузки файла {FileName} из {Url}", task.FileName, task.SourceUrl);
            task.ErrorMessage = ex.Message;
            task.Status = DownloadStatus.Failed;
            task.BytesPerSecond = 0;
            await _dbContext.SaveChangesAsync(CancellationToken.None);
        }
        finally
        {
            task.CancellationTokenSource?.Dispose();
            task.CancellationTokenSource = null;
            _ = ProcessQueueAsync(hostCancellationToken);
        }
    }

    public void Dispose()
    {
        foreach (var task in _tasks)
        {
            task.CancellationTokenSource?.Dispose();
        }

        _schedulerLock.Dispose();
    }
}