using PicView.Core.Update;
using PicView.Core.IPlatform;

namespace PicView.Tests.Update;

[Collection("Sequential")]
public class UpdateManagerTests
{
    private class DummyPlatformUpdate : IPlatformSpecificUpdate
    {
        public bool HandlePlatformUpdateCalled { get; private set; }

        public Task HandlePlatformUpdate(UpdateInfo updateInfo, string tempPath)
        {
            HandlePlatformUpdateCalled = true;
            return Task.CompletedTask;
        }
    }

    [Fact]
    public async Task UpdateCurrentVersion_WhenVersionIsCurrent_ReturnsFalse()
    {
#if DEBUG
        UpdateManager.ForceUpdate = false;
#endif

        var dummyPlatformUpdate = new DummyPlatformUpdate();

        // Act
        var result = await UpdateManager.UpdateCurrentVersion(dummyPlatformUpdate);

        // Assert
        Assert.False(result);
        Assert.False(dummyPlatformUpdate.HandlePlatformUpdateCalled);
    }

    // Online updates are permanently disabled in LimeView.
#if DEBUG
    [Fact]
    public async Task UpdateCurrentVersion_WhenVersionIsOld_ReturnsFalseOffline()
    {
        UpdateManager.ForceUpdate = true;

        try
        {
            var dummyPlatformUpdate = new DummyPlatformUpdate();

            var result = await UpdateManager.UpdateCurrentVersion(dummyPlatformUpdate);

            Assert.False(result);
            Assert.False(dummyPlatformUpdate.HandlePlatformUpdateCalled);
        }
        finally
        {
            UpdateManager.ForceUpdate = false;
        }
    }
#endif
}
