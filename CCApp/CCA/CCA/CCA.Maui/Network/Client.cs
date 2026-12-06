using DependencyHelper;
using System;
using System.Collections.Concurrent;
using System.Net;
using System.Net.Sockets;
using System.Threading;
using Microsoft.Maui.Controls;


namespace CCA
{
    public class CompletePacket
    {
        public int Protocol { get; set; }
        public byte[] Data { get; set; }
        public int Length { get; set; }
    }

    static public class RecvPacketBuffer
    {
        public static int MTU = 1024 * 1024 * 3;

        // Receive buffer.
        public static byte[] buffer = new byte[MTU];
    }



    public class Client
    {
        public string IPCheck()
        {
            IPHostEntry host = Dns.GetHostEntry(Dns.GetHostName());

            string getIP = string.Empty;
            for (int i = 0; i < host.AddressList.Length; i++)
            {
                if (host.AddressList[i].AddressFamily == AddressFamily.InterNetwork)
                {
                    getIP = host.AddressList[i].ToString();
                    //     break;  //볼일끝나면 바로 순환문을 나가게 해야 최적화에 도움이 되요.
                }
            }
            return getIP;

        }

        /// 서버 접속에 실제로 쓰는 인터페이스의 사설 IP (와이파이/모바일). 다이렉트 연결 주소로 HUB 에 알린다
        public string LocalIp()
        {
            try
            {
                var ep = socket?.LocalEndPoint as IPEndPoint;
                if (ep != null && !IPAddress.IsLoopback(ep.Address) && !ep.Address.Equals(IPAddress.Any))
                    return ep.Address.ToString();
            }
            catch (Exception)
            {
            }
            return IPCheck();
        }

        public void ClearSocket()
        {
            Interlocked.Exchange(ref socket, null)?.Dispose();
        }

        public Socket socket;

        private void DisconnectSocket(Socket connection)
        {
            if (connection != null && Interlocked.CompareExchange(ref socket, null, connection) == connection)
                connection.Dispose();
        }

        public void StartClient(string address, int port)
        {
            // Connect to a remote device.
            try
            {

                IPAddress ip = IPAddress.Parse(address);

                IPEndPoint remoteEP = new IPEndPoint(ip, port);

                if (socket != null)
                // Create a TCP/IP socket.
                {
                    if (socket.Connected == true)
                    {
                        //이미 접속은 했는데 로그인 실패면 다시 한다.
                        if (User.LoginSuccess == true)
                        {
                            return;
                        }
                    }

                    socket.Close();
                    socket.Dispose();

                    socket = null;
                    socket = new Socket(AddressFamily.InterNetwork,
                                SocketType.Stream, ProtocolType.Tcp);

                }
                else
                {
                    socket = new Socket(AddressFamily.InterNetwork,
                         SocketType.Stream, ProtocolType.Tcp);
                }

                socket.BeginConnect(ip, port, ConnectCallback, socket);

            }
            catch (Exception e)
            {
                Console.WriteLine(e.ToString());
            }
        }

        public void StartClient2(string address, int port)
        {
            // Connect to a remote device.
            try
            {

                var ii = IPCheck();

                IPAddress ip = IPAddress.Parse(address);

                IPEndPoint remoteEP = new IPEndPoint(ip, port);

                if (socket != null)
                // Create a TCP/IP socket.
                {
                    if (socket.Connected == true)
                    {
                        //이미 접속은 했는데 로그인 실패면 다시 한다.
                        if (User.LoginSuccess == true)
                        {
                            return;
                        }
                    }

                    socket.Close();
                    socket.Dispose();

                    socket = null;
                    socket = new Socket(AddressFamily.InterNetwork,
                                SocketType.Stream, ProtocolType.Tcp);

                }
                else
                {
                    socket = new Socket(AddressFamily.InterNetwork,
                         SocketType.Stream, ProtocolType.Tcp);
                }


                m_RemainLength = 0;

                var result = socket.BeginConnect(remoteEP, null, null);

                bool success = result.AsyncWaitHandle.WaitOne(1500, true);
                if (success)
                {
                    socket.EndConnect(result);
                }

            }
            catch (Exception e)
            {
                Console.WriteLine(e.ToString());
            }
        }

        public bool StartClient3(string address, int port)
        {
            if (socket?.Connected == true && User.LoginSuccess)
                return false;

            ClearSocket();
            User.LoginSuccess = false;
            m_RemainLength = 0;
            while (PacketQueue.TryDequeue(out _)) { }
            Socket candidate = null;
            try
            {
                candidate = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp)
                {
                    SendTimeout = 2000,
                    NoDelay = true
                };
                candidate.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.KeepAlive, true);
                try
                {
                    candidate.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveTime, 15);
                    candidate.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveInterval, 5);
                    candidate.SetSocketOption(SocketOptionLevel.Tcp, SocketOptionName.TcpKeepAliveRetryCount, 3);
                }
                catch (SocketException ex)
                {
                    System.Diagnostics.Trace.TraceWarning("Front TCP keepalive tuning unavailable: {0}", ex.SocketErrorCode);
                }

                using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(2));
                candidate.ConnectAsync(new IPEndPoint(IPAddress.Parse(address), port), timeout.Token)
                    .AsTask().GetAwaiter().GetResult();
                if (!NetProcess.IsActivate)
                    return false;

                NetProcess.ServerIp = address;
                Interlocked.Exchange(ref socket, candidate)?.Dispose();
                candidate = null;
                if (NetProcess.IsActivate && NetProcess.SendVersion())
                    return true;

                ClearSocket();
            }
            catch (OperationCanceledException)
            {
                // Rotate to the next Front on the scheduled retry.
            }
            catch (SocketException e)
            {
                System.Diagnostics.Trace.TraceWarning("Front connection failed: {0}", e.SocketErrorCode);
            }
            finally
            {
                candidate?.Dispose();
            }

            return false;
        }

        private void ConnectCallback(IAsyncResult IAR)
        {
            try
            {

                Socket tempSocket = (Socket)IAR.AsyncState;

                if (tempSocket == null || tempSocket.Connected == false)
                    return;

                tempSocket.EndConnect(IAR);

              
  				//이미 로그인했다가 풀렸다 이때는 초기화
                if (User.LoginSuccess == true)
                    User.LoginSuccess = false;
                
                if (socket.Connected == true)
                {
                    NetProcess.SendVersion();
                }


                tempSocket.BeginReceive(RecvPacketBuffer.buffer, 0, RecvPacketBuffer.buffer.Length, SocketFlags.None,
                new AsyncCallback(recieveArgs_Completed), socket);
            }
            catch (SocketException se)
            {
                if (se.SocketErrorCode == SocketError.NotConnected)
                {

                }
            }
        }

        private int m_RemainLength = 0;
        private byte[] m_PacketBuffer = new byte[RecvPacketBuffer.MTU];

        public bool GetPacket(ref int protocol, ref byte[] packet, ref int dataLength, ref byte compressflag)
        {
            try
            {
                compressflag = 0;

                if (m_RemainLength <= 4)
                    return false;

                Int32 PacketLength = BitConverter.ToInt32(m_PacketBuffer, 0);

                const int headerSize = sizeof(Int32) + sizeof(Int16) + sizeof(Int16) + sizeof(Int32) + sizeof(Byte) + sizeof(long);
                if (PacketLength > RecvPacketBuffer.MTU || PacketLength < headerSize) // Invalid Packet
                {
                    m_RemainLength = 0;
                    DisconnectSocket(socket);
                    return false;
                }

                if (PacketLength <= m_RemainLength)         //제대로된 패킷이 왔다
                {
                    dataLength = PacketLength - headerSize;
                    packet = new byte[dataLength];

                    protocol = BitConverter.ToInt16(m_PacketBuffer, sizeof(Int32));
                    compressflag = m_PacketBuffer[sizeof(Int32) + sizeof(Int16) + sizeof(Int16) + sizeof(Int32)];

                    Buffer.BlockCopy(m_PacketBuffer, headerSize, packet, 0, dataLength);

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
            catch (Exception e)
            {
                DependencyService.Get<MethodExt>().Notification(e.StackTrace?.ToString() ?? e.Message);
                return false;
            }
        }

        public void PacketRecvSync()
        {
            var s = socket;
            try
            {
                if (s == null || s.Connected == false)
                    return;

                // 데이터가 올 때까지 최대 200ms 대기 (예외 없이). 없으면 바로 돌아가서 재접속/주기 작업 확인
                if (!s.Poll(200 * 1000, SelectMode.SelectRead))
                    return;

                int room = m_PacketBuffer.Length - m_RemainLength;
                if (room <= 0)
                {
                    m_RemainLength = 0;     // 깨진 스트림. 버퍼 넘침 방지
                    return;
                }

                int bytesRead = s.Receive(RecvPacketBuffer.buffer, 0, Math.Min(room, RecvPacketBuffer.buffer.Length), SocketFlags.None);

                if (bytesRead > 0)
                {
                    Buffer.BlockCopy(RecvPacketBuffer.buffer, 0, m_PacketBuffer, m_RemainLength, bytesRead);

                    m_RemainLength += bytesRead;

                    OnRecvPacketProc();
                }
                else
                {
                    // Poll 이 읽기 가능인데 0 바이트 = 서버가 연결을 끊음. 닫아야 Connected=false 가 되어 재접속한다
                    m_RemainLength = 0;
                    DisconnectSocket(s);
                }
            }
            catch (ObjectDisposedException) { }
            catch (SocketException ex)
            {
                if (ex.SocketErrorCode == SocketError.TimedOut || ex.SocketErrorCode == SocketError.WouldBlock)
                    return;
                DisconnectSocket(s);
            }
        }


        public void PacketRecvAsync()
        {
            try
            {
                if (socket == null || socket?.Connected == false)
                    return;

                socket?.BeginReceive(RecvPacketBuffer.buffer, 0, RecvPacketBuffer.buffer.Length, SocketFlags.None,
                new AsyncCallback(recieveArgs_Completed), socket);


            }
            catch (Exception e)
            {
                DependencyService.Get<MethodExt>().Notification(e.StackTrace?.ToString() ?? e.Message);
            }
        }

        void recieveArgs_Completed(IAsyncResult IAR)
        {
            try
            {
                Socket tempSock = (Socket)IAR?.AsyncState;
                int nReadSize = tempSock?.EndReceive(IAR) ?? 0;
                if (nReadSize > 0)
                {
                    Buffer.BlockCopy(RecvPacketBuffer.buffer, 0, m_PacketBuffer, m_RemainLength, nReadSize);

                    m_RemainLength += nReadSize;

                    OnRecvPacketProc();

                    NetProcess.Loop();

                }

            }
            catch (Exception e)
            {
                DependencyService.Get<MethodExt>().Notification(e.StackTrace?.ToString() ?? e.Message);
            }

        }

        public ConcurrentQueue<CompletePacket> PacketQueue = new ConcurrentQueue<CompletePacket>();

        public void OnRecvPacketProc()
        {
            try
            {
                int Protocol = 0;
                int PacketLength = 0;
                byte compressflag = 0;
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
            catch (Exception e)
            {
                DependencyService.Get<MethodExt>().Notification(e.StackTrace?.ToString() ?? e.Message);
            }
        }

        private const int CheckCompressSize = 750;

        static public bool WritePacket(Socket socket, int protocol, byte[] packet, int payloadsize)
        {
            if (socket == null || socket.Connected == false)
                return false;

            byte mCompressFlag = 0;

            if (payloadsize > CheckCompressSize)
            {
                var compress = GZip.Compress(packet);

                Int32 PacketLength = sizeof(Int32) +
                    sizeof(Int16) +
                    sizeof(Int16) +
                    sizeof(Int32) +
                    sizeof(byte) +
                    sizeof(long) +
                    compress.Length;

                mCompressFlag = 1;

                byte[] TempBuffer = new byte[PacketLength];

                byte[] byteslegnth = BitConverter.GetBytes((Int32)PacketLength);
                Buffer.BlockCopy(byteslegnth, 0, TempBuffer, 0, sizeof(Int32));

                byte[] bytesProtocol = BitConverter.GetBytes((Int16)protocol);
                Buffer.BlockCopy(bytesProtocol, 0, TempBuffer, sizeof(Int32), sizeof(Int16));

                TempBuffer[sizeof(Int32) + sizeof(Int16) + sizeof(Int16) + sizeof(Int32)] = (byte)mCompressFlag;

                Buffer.BlockCopy(compress, 0, TempBuffer, sizeof(Int32) + sizeof(Int16) + sizeof(Int16) + sizeof(Int32) + sizeof(byte) + sizeof(long), compress.Length);

                try
                {
                    socket.Send(TempBuffer);
                }
                catch (SocketException e)
                {
                    // 10035 == WSAEWOULDBLOCK
                    if (!e.NativeErrorCode.Equals(10035))
                        Console.Write("Disconnected: error code :" + e.NativeErrorCode + "(" + e.Message + ")");
                }

                TempBuffer = compress = byteslegnth = bytesProtocol = null;
            }
            else
            {
                Int32 PacketLength = sizeof(Int32) +
                    sizeof(Int16) +
                    sizeof(Int16) +
                    sizeof(Int32) +
                    sizeof(byte) +
                    sizeof(long) +
                   payloadsize;

                mCompressFlag = 0;

                byte[] TempBuffer = new byte[PacketLength];

                byte[] byteslegnth = BitConverter.GetBytes((Int32)PacketLength);
                Buffer.BlockCopy(byteslegnth, 0, TempBuffer, 0, sizeof(Int32));

                byte[] bytesProtocol = BitConverter.GetBytes((Int16)protocol);
                Buffer.BlockCopy(bytesProtocol, 0, TempBuffer, sizeof(Int32), sizeof(Int16));

                TempBuffer[sizeof(Int32) + sizeof(Int16) + sizeof(Int16) + sizeof(Int32)] = (byte)mCompressFlag;

                Buffer.BlockCopy(packet, 0, TempBuffer, sizeof(Int32) + sizeof(Int16) + sizeof(Int16) + sizeof(Int32) + sizeof(byte) + sizeof(long), payloadsize);

                try
                {
                    socket.Send(TempBuffer);
                }
                catch (SocketException e)
                {
                    // 10035 == WSAEWOULDBLOCK
                    if (!e.NativeErrorCode.Equals(10035))
                        Console.Write("Disconnected: error code :" + e.NativeErrorCode + "(" + e.Message + ")");
                }

                TempBuffer = null;
            }

            packet = null;

            return true;
        }

        // 영상 송신 스레드와 UI 스레드가 동시에 보내도 패킷이 섞이지 않도록
        readonly object m_SendLock = new object();

        public bool WritePacket(int protocol, byte[] packet, int payloadsize)
        {
            return WritePacket(protocol, packet, payloadsize, true);
        }

        public static byte[] BuildPacketFrame(int protocol, byte[] packet, int payloadsize, bool allowCompress)
        {
            const int compressOffset = sizeof(int) + 2 * sizeof(short) + sizeof(int);
            const int headerSize = compressOffset + sizeof(byte) + sizeof(long);
            bool compressed = allowCompress && payloadsize > CheckCompressSize;
            var payload = compressed ? GZip.Compress(packet) : packet;
            int length = compressed ? payload.Length : payloadsize;
            var frame = new byte[headerSize + length];
            Buffer.BlockCopy(BitConverter.GetBytes(frame.Length), 0, frame, 0, sizeof(int));
            Buffer.BlockCopy(BitConverter.GetBytes((short)protocol), 0, frame, sizeof(int), sizeof(short));
            frame[compressOffset] = compressed ? (byte)1 : (byte)0;
            Buffer.BlockCopy(payload, 0, frame, headerSize, length);
            return frame;
        }

        /// allowCompress = false : H.264/AAC 처럼 이미 압축된 데이터는 gzip 하지 않는다
        public bool WritePacket(int protocol, byte[] packet, int payloadsize, bool allowCompress)
        {
            var connection = socket;
            if (connection?.Connected != true)
                return false;

            var frame = BuildPacketFrame(protocol, packet, payloadsize, allowCompress);

            lock (m_SendLock)
            {
                if (!ReferenceEquals(connection, socket))
                    return false;

                try
                {
                    int sent = 0;
                    while (sent < frame.Length)
                    {
                        int count = connection.Send(frame, sent, frame.Length - sent, SocketFlags.None);
                        if (count == 0)
                        {
                            DisconnectSocket(connection);
                            return false;
                        }
                        sent += count;
                    }
                    return true;
                }
                catch (SocketException ex)
                {
                    System.Diagnostics.Trace.TraceWarning("Front TCP send failed: {0}", ex.SocketErrorCode);
                    DisconnectSocket(connection);
                    return false;
                }
                catch (ObjectDisposedException)
                {
                    DisconnectSocket(connection);
                    return false;
                }
            }
        }
    }
}
