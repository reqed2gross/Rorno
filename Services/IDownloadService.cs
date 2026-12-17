using System.Collections.ObjectModel;
using Rorno.Models;

namespace Rorno.Services;

public interface IDownloadService
{
    ReadOnlyObservableCollection<DownloadTask> Tasks { get; }

    event EventHandler<DownloadTask>? TaskCompleted;

    Task<DownloadTask> EnqueueAsync(
        Post post,
        Media media,
        CancellationToken cancellationToken = default);

    Task CancelTaskAsync(string taskId, CancellationToken cancellationToken = default);

    Task RetryTaskAsync(string taskId, CancellationToken cancellationToken = default);

    Task ClearCompletedAsync(CancellationToken cancellationToken = default);

    Task LoadHistoryAsync(CancellationToken cancellationToken = default);
}