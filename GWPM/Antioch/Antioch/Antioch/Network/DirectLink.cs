using Google.Protobuf;
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Net;
using System.Net.Sockets;
using System.Threading;
using System.Threading.Tasks;

namespace Antioch
{
    // =====================================================================
    // 카메라 ↔ 시청자 다이렉트 연결 (2026-12-02)
    //
    //  1. 시청자가 CAMERA_WAKE_UP_REQ → HUB 가 일회용 키를 만들어
    //       카메라에게: 키 + 시청자 id      → DirectServer.AllowKey
    //       시청자에게: 카메라 사설 IP / 공인 IP / 포트 + 키 → DirectViewer.Connect
    //  2. 시청자는 사설 IP → 공인 IP 순으로 TCP 접속 + DIRECT_HELLO_REQ(키)
    //  3. 성공하면 카메라는 그 시청자에게 AV_FRAME_RES 를 다이렉트로 보내고 HUB 릴레이는 보내지 않는다.
    //     실패하거나 도중에 끊기면 지금처럼 HUB 릴레이 (AV_FRAME_REQ). 접속 시도 중에도 릴레이 영상은 계속 나온다.
    //
    //  프레임: [int32 payload 길이][int16 protocol][payload]  — 앱 ↔ 앱 전용 (서버 패킷 포맷과 무관)
    //  공인 IP 접속은 카메라 쪽 공유기에 포트포워딩(TCP Port)이 있을 때만 된다. 모바일망은 대부분 실패 → 릴레이.
    // =====================================================================
    static class DirectFrame
    {
        public const int MaxPayload = 8 * 1024 * 1024;
        const int HeaderSize = 6;

        public static bool Write(Socket s, object sendLock, int protocol, byte[] payload)
        {
            if (s == null)
                return false;

            byte[] buf = new byte[HeaderSize + payload.Length];
            Buffer.BlockCopy(BitConverter.GetBytes(payload.Length), 0, buf, 0, 4);
            Buffer.BlockCopy(BitConverter.GetBytes((short)protocol), 0, buf, 4, 2);
            Buffer.BlockCopy(payload, 0, buf, HeaderSize, payload.Length);

            try
            {
                lock (sendLock)
                {
                    int sent = 0;
                    while (sent < buf.Length)
                    {
                        int n = s.Send(buf, sent, buf.Length - sent, SocketFlags.None);
                        if (n <= 0)
                            return false;
                        sent += n;
                    }
                }
                return true;
            }
            catch (Exception)
            {
                return false;
            }
        }

        static bool ReadExact(Socket s, byte[] buf, int count)
        {
            int got = 0;
            while (got < count)
            {
                int n = s.Receive(buf, got, count - got, SocketFlags.None);
                if (n <= 0)
                    return false;
                got += n;
            }
            return true;
        }

        public static bool Read(Socket s, int maxPayload, out int protocol, out byte[] payload)
        {
            protocol = 0;
            payload = null;
            try
            {
                byte[] head = new byte[HeaderSize];
                if (!ReadExact(s, head, HeaderSize))
                    return false;

                int len = BitConverter.ToInt32(head, 0);
                if (len < 0 || len > maxPayload)
                    return false;

                protocol = BitConverter.ToInt16(head, 4);
                payload = new byte[len];
                return len == 0 || ReadExact(s, payload, len);
            }
            catch (Exception)
            {
                return false;
            }
        }

        public static void Close(Socket s)
        {
            if (s == null)
                return;
            try { s.Shutdown(SocketShutdown.Both); } catch { }
            try { s.Close(); } catch { }
        }
    }

    /// 카메라 쪽: 다이렉트 접속 대기. 카메라 화면(CameraPage)이 열려 있는 동안만 켠다.
    public static class DirectServer
    {
        public const int Port = 1801;

        const int KeyLifeSeconds = 30;      // WAKE_UP 후 이 시간 안에 접속해야 한다 (키는 한 번만 사용)
        const int MaxPendingHandshake = 8;

        class Peer
        {
            public long PlayerId;
            public Socket Sock;
            public byte[] CryptoKey;
            public readonly object SendLock = new object();
        }

        static readonly object sync = new object();
        static Socket listener;
        static readonly Dictionary<string, KeyValuePair<long, DateTime>> keys = new Dictionary<string, KeyValuePair<long, DateTime>>();
        static readonly ConcurrentDictionary<long, Peer> peers = new ConcurrentDictionary<long, Peer>();
        static int pendingHandshake;

        /// 시청자가 다이렉트로 붙거나 떨어질 때 (경로가 바뀌므로 키프레임부터 다시 보내야 한다)
        public static Action KeyFrameNeeded;

        public static int PeerCount => peers.Count;

        public static void Start()
        {
            lock (sync)
            {
                if (listener != null)
                    return;
                try
                {
                    var l = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp);
                    l.SetSocketOption(SocketOptionLevel.Socket, SocketOptionName.ReuseAddress, true);
                    l.Bind(new IPEndPoint(IPAddress.Any, Port));
                    l.Listen(8);
                    listener = l;

                    var t = new Thread(() => AcceptLoop(l));
                    t.IsBackground = true;
                    t.Name = "DirectServer";
                    t.Start();
                }
                catch (Exception)
                {
                    listener = null;        // 포트 사용 중 등 → 다이렉트 불가, 릴레이만
                }
            }
        }

        public static void Stop()
        {
            lock (sync)
            {
                DirectFrame.Close(listener);
                listener = null;
                keys.Clear();
            }
            DropAll();
        }

        public static void AllowKey(string key, long viewerPlayerId)
        {
            if (string.IsNullOrEmpty(key))
                return;

            lock (sync)
            {
                var now = DateTime.UtcNow;
                var expired = new List<string>();
                foreach (var kv in keys)
                    if (kv.Value.Value < now)
                        expired.Add(kv.Key);
                foreach (var k in expired)
                    keys.Remove(k);

                keys[key] = new KeyValuePair<long, DateTime>(viewerPlayerId, now.AddSeconds(KeyLifeSeconds));
            }
        }

        public static bool HasPeer(long playerId)
        {
            return peers.ContainsKey(playerId);
        }

        public static void Drop(long playerId)
        {
            Peer p;
            if (peers.TryRemove(playerId, out p))
                DirectFrame.Close(p.Sock);
        }

        public static void DropAll()
        {
            foreach (var pid in peers.Keys)
                Drop(pid);
        }

        /// AV_FRAME_RES 를 다이렉트로 보낸다 (AES-256-GCM 암호화). 실패하면 연결을 끊고 false (→ 호출 측이 릴레이로 보냄)
        public static bool Send(long playerId, byte[] avFrameRes)
        {
            Peer p;
            if (!peers.TryGetValue(playerId, out p))
                return false;

            byte[] wirePayload = p.CryptoKey != null ? MediaCrypto.Encrypt(p.CryptoKey, avFrameRes) : avFrameRes;
            if (DirectFrame.Write(p.Sock, p.SendLock, (int)PROTOCOL.IdPktAvFrameRes, wirePayload))
                return true;

            RemovePeer(p);
            return false;
        }

        static void RemovePeer(Peer p)
        {
            if (((ICollection<KeyValuePair<long, Peer>>)peers).Remove(new KeyValuePair<long, Peer>(p.PlayerId, p)))
            {
                DirectFrame.Close(p.Sock);
                KeyFrameNeeded?.Invoke();       // 릴레이로 넘어간 시청자를 위해
            }
        }

        static void AcceptLoop(Socket l)
        {
            while (true)
            {
                Socket s;
                try
                {
                    s = l.Accept();
                }
                catch (Exception)
                {
                    return;     // Stop()
                }

                if (Interlocked.Increment(ref pendingHandshake) > MaxPendingHandshake)
                {
                    Interlocked.Decrement(ref pendingHandshake);
                    DirectFrame.Close(s);
                    continue;
                }

                var t = new Thread(() => Serve(s));
                t.IsBackground = true;
                t.Start();
            }
        }

        static void Serve(Socket s)
        {
            Peer peer = null;
            try
            {
                bool ok = false;
                long viewer = 0;
                string sessionKey = null;
                try
                {
                    s.NoDelay = true;
                    s.ReceiveTimeout = 3000;
                    s.SendTimeout = 3000;

                    int protocol;
                    byte[] payload;
                    if (DirectFrame.Read(s, 1024, out protocol, out payload) && protocol == (int)PROTOCOL.IdPktDirectHelloReq)
                    {
                        var hello = DIRECT_HELLO_REQ.Parser.ParseFrom(payload);
                        lock (sync)
                        {
                            KeyValuePair<long, DateTime> entry;
                            if (listener != null && !string.IsNullOrEmpty(hello.VarKey) && keys.TryGetValue(hello.VarKey, out entry))
                            {
                                keys.Remove(hello.VarKey);      // 일회용
                                if (entry.Value >= DateTime.UtcNow)
                                {
                                    ok = true;
                                    viewer = entry.Key;
                                    sessionKey = hello.VarKey;
                                }
                            }
                        }
                    }

                    var res = new DIRECT_HELLO_RES { VarCode = ok ? ErrorCode.Success : ErrorCode.LoginFailed };
                    peer = new Peer
                    {
                        PlayerId = viewer,
                        Sock = s,
                        CryptoKey = ok ? MediaCrypto.DeriveKey(sessionKey, "DIRECT") : null,
                    };
                    if (!DirectFrame.Write(s, peer.SendLock, (int)PROTOCOL.IdPktDirectHelloRes, res.ToByteArray()))
                        ok = false;
                }
                finally
                {
                    Interlocked.Decrement(ref pendingHandshake);
                }

                if (!ok)
                {
                    peer = null;
                    return;
                }

                // 느린 시청자 때문에 인코더 스레드가 오래 막히지 않게. 시간 초과면 Send 실패 → 릴레이로
                s.SendTimeout = 2000;
                s.ReceiveTimeout = 0;

                Peer old;
                if (peers.TryRemove(viewer, out old))
                    DirectFrame.Close(old.Sock);
                peers[viewer] = peer;
                KeyFrameNeeded?.Invoke();

                // 시청자는 아무것도 보내지 않는다. 끊김 감지용으로만 읽는다
                var buf = new byte[256];
                while (s.Receive(buf) > 0) { }
            }
            catch (Exception)
            {
            }
            finally
            {
                if (peer != null)
                    RemovePeer(peer);
                DirectFrame.Close(s);
            }
        }
    }

    /// 시청자 쪽: 카메라에 다이렉트로 접속해서 영상을 받는다. 실패하면 아무것도 하지 않음 (HUB 릴레이 그대로)
    public sealed class DirectViewer
    {
        private readonly Action<AV_FRAME_RES> onFrame;
        public DirectViewer(Action<AV_FRAME_RES> onFrame) => this.onFrame = onFrame;

        const int ConnectTimeoutMs = 1500;
        const int TryForSeconds = 6;            // 카메라가 대기를 막 시작했을 수 있어 잠깐 재시도
        const int NoDataTimeoutMs = 10000;      // 카메라는 계속 보낸다. 이 시간 동안 아무것도 없으면 끊긴 것으로 본다

        Socket current;
        int generation;

        /// 다이렉트로 받는 중이면 true. 이때 HUB 릴레이로 온 AV_FRAME_RES 는 버린다 (중복/순서 뒤섞임 방지)
        public volatile bool Active;

        public void Connect(CAMERA_WAKE_UP_RES res)
        {
            Close();

            if (res == null || res.VarDirectPort <= 0 || string.IsNullOrEmpty(res.VarDirectKey))
                return;

            // HUB 가 아는 카메라 "공인" IP 는 Front 가 본 주소다. 카메라가 서버와 같은 공유기(집 와이파이)에 있으면
            // 사설 IP(192.168.x 등)로 보이므로, 이때는 서버의 공인 IP 가 곧 카메라 공유기의 공인 IP 다.
            string publicIp = res.VarDirectPublicIp;
            if (IsPrivate(publicIp))
                publicIp = NetProcess.ServerIp;

            var candidates = new List<string>();
            foreach (var ip in new[] { res.VarDirectLocalIp, res.VarDirectPublicIp, publicIp })
            {
                IPAddress addr;
                if (!string.IsNullOrEmpty(ip) && IPAddress.TryParse(ip, out addr) && !candidates.Contains(ip))
                    candidates.Add(ip);
            }
            if (candidates.Count == 0)
                return;

            int gen = Interlocked.Increment(ref generation);
            int port = res.VarDirectPort;
            string key = res.VarDirectKey;

            var t = new Thread(() => Run(gen, candidates, port, key));
            t.IsBackground = true;
            t.Name = "DirectViewer";
            t.Start();
        }

        public void Close()
        {
            Interlocked.Increment(ref generation);
            Active = false;
            DirectFrame.Close(Interlocked.Exchange(ref current, null));
        }

        bool Alive(int gen) { return gen == Volatile.Read(ref generation); }

        // 사설/루프백/CGNAT 주소면 true (빈 값도 true)
        bool IsPrivate(string ip)
        {
            IPAddress a;
            if (string.IsNullOrEmpty(ip) || !IPAddress.TryParse(ip, out a) || a.AddressFamily != AddressFamily.InterNetwork)
                return true;
            byte[] b = a.GetAddressBytes();
            return b[0] == 10 || b[0] == 127 ||
                   (b[0] == 172 && b[1] >= 16 && b[1] <= 31) ||
                   (b[0] == 192 && b[1] == 168) ||
                   (b[0] == 169 && b[1] == 254) ||
                   (b[0] == 100 && b[1] >= 64 && b[1] <= 127);
        }

        void Run(int gen, List<string> candidates, int port, string key)
        {
            Socket s = null;
            try
            {
                var until = DateTime.UtcNow.AddSeconds(TryForSeconds);
                while (s == null && Alive(gen) && DateTime.UtcNow < until)
                {
                    foreach (var ip in candidates)
                    {
                        if (!Alive(gen))
                            return;
                        s = TryConnect(ip, port, key);
                        if (s != null)
                            break;
                    }
                    if (s == null)
                        Thread.Sleep(500);
                }

                if (s == null || !Alive(gen))
                    return;     // 릴레이 유지

                Interlocked.Exchange(ref current, s);
                if (!Alive(gen))
                    return;
                Active = true;

                byte[] cryptoKey = MediaCrypto.DeriveKey(key, "DIRECT");
                s.ReceiveTimeout = NoDataTimeoutMs;
                while (Alive(gen))
                {
                    int protocol;
                    byte[] payload;
                    if (!DirectFrame.Read(s, DirectFrame.MaxPayload, out protocol, out payload))
                        break;
                    if (protocol != (int)PROTOCOL.IdPktAvFrameRes)
                        continue;

                    if (!MediaCrypto.TryDecrypt(cryptoKey, payload, out byte[] plain))
                        continue;
                    onFrame(AV_FRAME_RES.Parser.ParseFrom(plain));
                }
            }
            catch (Exception)
            {
            }
            finally
            {
                // 끊기면 릴레이로 자동 복귀 (카메라도 소켓 끊김을 보고 이 시청자에게 릴레이로 보낸다)
                if (Alive(gen))
                    Active = false;
                Interlocked.CompareExchange(ref current, null, s);
                DirectFrame.Close(s);
            }
        }

        Socket TryConnect(string ip, int port, string key)
        {
            var s = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp);
            try
            {
                var ar = s.BeginConnect(IPAddress.Parse(ip), port, null, null);
                if (!ar.AsyncWaitHandle.WaitOne(ConnectTimeoutMs))
                {
                    DirectFrame.Close(s);
                    return null;
                }
                s.EndConnect(ar);

                s.NoDelay = true;
                s.ReceiveTimeout = 3000;
                s.SendTimeout = 3000;

                var hello = new DIRECT_HELLO_REQ { VarKey = key };
                if (!DirectFrame.Write(s, s, (int)PROTOCOL.IdPktDirectHelloReq, hello.ToByteArray()))
                {
                    DirectFrame.Close(s);
                    return null;
                }

                int protocol;
                byte[] payload;
                if (!DirectFrame.Read(s, 1024, out protocol, out payload) || protocol != (int)PROTOCOL.IdPktDirectHelloRes ||
                    DIRECT_HELLO_RES.Parser.ParseFrom(payload).VarCode != ErrorCode.Success)
                {
                    DirectFrame.Close(s);
                    return null;
                }
                return s;
            }
            catch (Exception)
            {
                DirectFrame.Close(s);
                return null;
            }
        }
    }
}
