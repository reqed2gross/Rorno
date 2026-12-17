using System.Collections.ObjectModel;
using Rorno.Models;

namespace Rorno.Services;

public interface ILibraryService
{
    ReadOnlyObservableCollection<LibraryItem> Items { get; }

    Task LoadAsync(CancellationToken cancellationToken = default);

    Task<LibraryItem> AddOrUpdateAsync(
        DownloadTask completedTask,
        Post? post = null,
        CancellationToken cancellationToken = default);

    Task RemoveAsync(string itemId, bool deletePhysicalFile = false, CancellationToken cancellationToken = default);
}