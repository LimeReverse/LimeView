namespace PicView.Core.Http;

/// <summary>
///     Offline stub — LimeView makes zero outbound HTTP connections.
/// </summary>
public sealed class HttpClientDownloadWithProgress : IDisposable
{
    public delegate void ProgressChangedHandler(long? fileSize, long? bytesDownloaded, double? progressPercentage);

    public HttpClientDownloadWithProgress(string downloadUrl, string destinationFilePath, HttpClient? client = null)
    {
        ArgumentNullException.ThrowIfNull(downloadUrl);
        ArgumentNullException.ThrowIfNull(destinationFilePath);
    }

    public event ProgressChangedHandler? ProgressChanged
    {
        add { }
        remove { }
    }

    public Task StartDownloadAsync(CancellationToken ct = default) =>
        Task.FromException(new NotSupportedException("Network downloads are disabled in LimeView."));

    public void Dispose()
    {
    }
}
