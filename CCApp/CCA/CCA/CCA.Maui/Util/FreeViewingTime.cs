using System.Collections.Concurrent;

namespace CCA;

public static class FreeViewingTime
{
    private static readonly ConcurrentDictionary<string, TaskCompletionSource<VIEWING_QUOTA_RES>> Pending = new();

    public static async Task<VIEWING_QUOTA_RES?> UpdateAsync(int seconds = 0, bool reward = false)
    {
        string id = Guid.NewGuid().ToString("N");
        var reply = new TaskCompletionSource<VIEWING_QUOTA_RES>(TaskCreationOptions.RunContinuationsAsynchronously);
        Pending.TryAdd(id, reply);
        try
        {
            if (!Packet.Send(new VIEWING_QUOTA_REQ { VarRequestId = id, VarSeconds = seconds, VarReward = reward }))
                return null;
            var result = await reply.Task.WaitAsync(TimeSpan.FromSeconds(5));
            return result.VarCode is ErrorCode.Success or ErrorCode.ViewingTimeExhausted
                ? result
                : null;
        }
        catch (TimeoutException)
        {
            return null;
        }
        finally
        {
            Pending.TryRemove(id, out _);
        }
    }

    internal static void Receive(VIEWING_QUOTA_RES result)
    {
        if (Pending.TryGetValue(result.VarRequestId, out var reply))
            reply.TrySetResult(result);
    }
}
