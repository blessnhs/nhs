using Antioch.Network;
using System;
using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Threading;
using Microsoft.Maui.Controls;


namespace Antioch
{
    public class CompletePacket
    {
        public int Protocol { get; set; }
        public byte[] Data { get; set; }
        public int Length { get; set; }
    }

    public class RecvPacketBuffer
    {
        public static int MTU = 1024 * 1024 * 5;

        // Receive buffer.
        public byte[] buffer = new byte[MTU];
    }

    public class Client
    {

        private const int HeaderSize = 21;
        private const int CompressionFlagOffset = 12;

        public Socket socket = null;

        public void StartClient(string address, int port)
        {
            if (socket?.Connected == true || !IPAddress.TryParse(address, out var ip))
                return;

            var candidate = new Socket(ip.AddressFamily, SocketType.Stream, ProtocolType.Tcp)
            {
                ReceiveTimeout = 500,
                SendTimeout = 2000
            };
            try
            {
                using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(2));
                candidate.ConnectAsync(new IPEndPoint(ip, port), timeout.Token).AsTask().GetAwaiter().GetResult();
            }
            catch (Exception ex) when (ex is SocketException or OperationCanceledException)
            {
                candidate.Dispose();
                return;
            }

            lock (this)
            {
                socket?.Dispose();
                socket = candidate;
                m_RemainLength = 0;
                PacketQueue.Clear();
                User.PlayerId = null;
                User.LoginSuccess = false;
            }

            NetProcess.SendVersion();
        }

        internal void Disconnect(Socket current)
        {
            lock (this)
            {
                if (socket != current)
                    return;

                socket = null;
                current.Dispose();
                User.PlayerId = null;
                User.LoginSuccess = false;
#if ANDROID
                RoomCallPage.CloseActiveCall();
#endif
            }
        }

        private int m_RemainLength = 0;
        private byte[] m_PacketBuffer = new byte[RecvPacketBuffer.MTU];

        public bool GetPacket(ref int protocol, ref byte[] packet, ref int dataLength, ref int compressflag)
        {
            compressflag = 0;

            if (m_RemainLength < HeaderSize)
                return false;

            Int32 PacketLength = BitConverter.ToInt32(m_PacketBuffer, 0);

            if (PacketLength > RecvPacketBuffer.MTU || PacketLength < HeaderSize) // Invalid Packet
            {
                m_RemainLength = 0;
                return false;
            }

            if (PacketLength <= m_RemainLength)         //제대로된 패킷이 왔다
            {
                dataLength = PacketLength - HeaderSize;
                packet = new byte[dataLength];

                protocol = BitConverter.ToInt16(m_PacketBuffer, sizeof(Int32));
                compressflag = m_PacketBuffer[CompressionFlagOffset];

                Buffer.BlockCopy(m_PacketBuffer, HeaderSize, packet, 0, dataLength);

                if (m_RemainLength - PacketLength > 0)
                {
                    Buffer.BlockCopy(m_PacketBuffer, PacketLength, m_PacketBuffer,
                        0, m_RemainLength - PacketLength);
                }
                m_RemainLength -= PacketLength;

                if (m_RemainLength <= 0)
                {
                    m_RemainLength = 0;
                    //memset(m_PacketBuffer, 0, sizeof(m_PacketBuffer));
                }
                return true;
            }
            else
                return false;
        }

        public void PacketRecvSync()
        {
            var current = socket;
            if (current?.Connected != true)
            {
                Thread.Sleep(100);
                return;
            }

            try
            {
                int bytesRead = current.Receive(state.buffer, 0, state.buffer.Length - m_RemainLength, SocketFlags.None);
                if (bytesRead == 0)
                {
                    Disconnect(current);
                    return;
                }

                Buffer.BlockCopy(state.buffer, 0, m_PacketBuffer, m_RemainLength, bytesRead);
                m_RemainLength += bytesRead;
                OnRecvPacketProc();
            }
            catch (SocketException ex) when (ex.SocketErrorCode is SocketError.TimedOut or SocketError.WouldBlock)
            {
            }
            catch (SocketException)
            {
                Disconnect(current);
            }
            catch (ObjectDisposedException)
            {
            }
        }

        RecvPacketBuffer state = new RecvPacketBuffer();

        public ConcurrentQueue<CompletePacket> PacketQueue = new ConcurrentQueue<CompletePacket>();

        public void OnRecvPacketProc()
        {
            int Protocol = 0;
            int PacketLength = 0;
            int compressflag = 0;
            byte[] mCompletePacketBuffer = null;

            while (GetPacket(ref Protocol, ref mCompletePacketBuffer, ref PacketLength, ref compressflag))
            {
                if (compressflag == 1)
                {
                    var byteout = GZip.Decompress(mCompletePacketBuffer);

                    CompletePacket complete = new CompletePacket();
                    complete.Protocol = Protocol;
                    complete.Length = byteout.Length;
                    complete.Data = new byte[byteout.Length];

                    Buffer.BlockCopy(byteout, 0, complete.Data, 0, byteout.Length);

                    PacketQueue.Enqueue(complete);
                }
                else
                {
                    CompletePacket complete = new CompletePacket();
                    complete.Protocol = Protocol;
                    complete.Length = PacketLength;
                    complete.Data = new byte[PacketLength];

                    Buffer.BlockCopy(mCompletePacketBuffer, 0, complete.Data, 0, PacketLength);

                    PacketQueue.Enqueue(complete);
                }
            }
        }

        public bool WritePacket(int protocol, byte[] packet, int payloadsize, bool allowCompression = true)
        {
            lock (this)
            {
                var current = socket;
                if (current?.Connected != true)
                    return false;

                bool compressed = allowCompression && payloadsize > 750;
                byte[] payload = compressed ? GZip.Compress(packet) : packet;
                int length = compressed ? payload.Length : payloadsize;
                var frame = new byte[HeaderSize + length];
                var header = frame.AsSpan(0, HeaderSize);
                System.Buffers.Binary.BinaryPrimitives.WriteInt32LittleEndian(header, frame.Length);
                System.Buffers.Binary.BinaryPrimitives.WriteInt16LittleEndian(header.Slice(4), (short)protocol);
                header[CompressionFlagOffset] = compressed ? (byte)1 : (byte)0;
                Buffer.BlockCopy(payload, 0, frame, HeaderSize, length);
                try
                {
                    for (int offset = 0; offset < frame.Length;)
                    {
                        int sent = current.Send(frame.AsSpan(offset), SocketFlags.None);
                        if (sent <= 0)
                        {
                            Disconnect(current);
                            return false;
                        }
                        offset += sent;
                    }
                    return true;
                }
                catch (SocketException)
                {
                    Disconnect(current);
                    return false;
                }
            }
        }
    }
}
