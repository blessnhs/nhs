using System.Buffers.Binary;
using System.IO.Compression;
using System.Net.Sockets;
using Google.Protobuf;

namespace SafeFamily.Network;

/// <summary>HUB/Front 의 패킷 형식: 21바이트 헤더(0: 전체 길이, 4: 패킷 번호, 12: gzip 여부) + 본문</summary>
public sealed class PacketStream(Stream stream) : IDisposable
{
    private const int HeaderSize = 21;
    private const int CompressedOffset = 12;
    private const int MaxPacketSize = 5 * 1024 * 1024;

    private readonly SemaphoreSlim _writeLock = new(1, 1);

    public static async Task<PacketStream> ConnectAsync(string host, int port, CancellationToken token)
    {
        var tcp = new TcpClient(AddressFamily.InterNetwork) { NoDelay = true };
        try
        {
            await tcp.ConnectAsync(host, port, token);
            return new PacketStream(tcp.GetStream());  // NetworkStream 을 닫으면 소켓도 닫힌다
        }
        catch
        {
            tcp.Dispose();
            throw;
        }
    }

    public async Task WriteAsync(int id, IMessage message, CancellationToken token)
    {
        var body = message.ToByteArray();
        var frame = new byte[HeaderSize + body.Length];
        BinaryPrimitives.WriteInt32LittleEndian(frame, frame.Length);
        BinaryPrimitives.WriteInt16LittleEndian(frame.AsSpan(4), checked((short)id));
        body.CopyTo(frame, HeaderSize);

        await _writeLock.WaitAsync(token);
        try
        {
            await stream.WriteAsync(frame, token);
        }
        finally
        {
            _writeLock.Release();
        }
    }

    public async Task<(int Id, byte[] Body)> ReadAsync(CancellationToken token)
    {
        var header = new byte[HeaderSize];
        await stream.ReadExactlyAsync(header, token);
        int length = BinaryPrimitives.ReadInt32LittleEndian(header);
        if (length is < HeaderSize or > MaxPacketSize)
            throw new InvalidDataException("Invalid packet length.");

        var body = new byte[length - HeaderSize];
        await stream.ReadExactlyAsync(body, token);
        if (header[CompressedOffset] == 1)
        {
            using var gzip = new GZipStream(new MemoryStream(body), CompressionMode.Decompress);
            using var plain = new MemoryStream();
            gzip.CopyTo(plain);
            body = plain.ToArray();
        }
        return (BinaryPrimitives.ReadInt16LittleEndian(header.AsSpan(4)), body);
    }

    public void Dispose() => stream.Dispose();
}
