using Google.Protobuf;
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Net;
using System.Net.Sockets;
using System.Threading;

namespace CCA
{
    // =====================================================================
    // UDP Front 중계 (2026-12-02)
    //
    //   카메라 ─UDP─▶ Front(서버 TCP 포트+1 = 20001) ─UDP─▶ 시청자          (HUB 를 거치지 않음)
    //
    //   1. CAMERA_WAKE_UP_RES.var_udp_token (HUB 가 Front 에 미리 허용) 으로 양쪽이 Front 에 REG
    //   2. 시청자가 등록되면 CTRL_READY 를 보냄 → 카메라가 UDP 로 보내기 시작 (+키프레임)
    //   3. 시청자는 받는 동안 0.5초마다 CTRL_RECEIVING. 카메라는 3초 동안 못 받으면 HUB 릴레이로 되돌림
    //   4. 큰 프레임은 1100 바이트 조각으로 나누고 프레임 번호로 다시 합친다.
    //   [2단계] 5. 조각/프레임이 빠지면 시청자가 CTRL_NACK 로 그 조각만 다시 요청, 카메라는 최근 2초 조각을 보관했다가 재전송
    //           6. 카메라는 조각을 한꺼번에 쏟지 않고 페이서 스레드로 나눠 보낸다 (키프레임 때 공유기/모바일 버퍼 넘침 방지)
    //           7. 재전송으로도 못 살리면(250ms) 그 프레임을 건너뛰고 키프레임 요청 (그동안 영상은 버리고 음성만 재생)
    //
    //   우선순위: 다이렉트(DirectLink) > UDP 중계(UdpLink) > HUB TCP 릴레이
    //
    //   포트 분산: Front 는 UDP 20001~20003 (TCP 포트+1~+3) 을 연다. 세션(토큰)마다 20001 + 토큰 % 3 으로 시작하고
    //   3초(3번) 안에 등록 확인이 없으면 다음 포트로 바꿔 시도. 등록 후 15초 동안 확인이 끊겨도 다시 돌아가며 시도.
    //   카메라/시청자가 서로 다른 포트여도 Front 가 각자 들어온 포트로 돌려보내므로 상관없다.
    //   → 공유기에서 UDP 20001~20003 세 개 모두 포트포워딩
    //
    //   패킷 = [WORD 전체길이][WORD main][WORD sub=0][DWORD 0] + payload   (Front GSPacketUDP 형식, little-endian)
    //   payload 앞 8바이트는 토큰. Front 는 등록된 주소끼리만 중계한다 (HUB\Front\Server\IUdpProcess.h)
    // =====================================================================
    public static class UdpLink
    {
        const ushort UDP_REG = 100, UDP_REG_ACK = 101, UDP_DATA = 102, UDP_CTRL = 103, UDP_BYE = 105;
        const byte ROLE_CAMERA = 0, ROLE_VIEWER = 1;
        const byte CTRL_KEYFRAME = 1, CTRL_READY = 2, CTRL_RECEIVING = 3, CTRL_NACK = 4;
        const ushort NACK_ALL = 0xFFFF;                 // 프레임 통째로 빠짐 (조각 수를 모름) → 전부 재전송

        const int UdpPortCount = 3;                     // Front GSServer::BeginUDP 가 여는 포트 수 (TCP+1 ~ TCP+3)
        const int RegTriesPerPort = 3;                  // 이 횟수(1초 간격) 안에 확인이 없으면 다음 포트
        static readonly TimeSpan AckLost = TimeSpan.FromSeconds(15);   // 등록 후 이만큼 확인이 없으면 다시 포트 돌며 등록

        const int HeaderSize = 10;
        const int FragmentSize = 1100;                 // IP 조각화(모바일망에서 잘 버려짐)를 피하려고 MTU 아래로
        const int FragHeaderSize = 8 + 4 + 2 + 2;      // token + frameSeq + index + count

        static readonly TimeSpan RegRetry = TimeSpan.FromSeconds(1);        // 등록 확인 전 재시도
        static readonly TimeSpan RegKeepAlive = TimeSpan.FromSeconds(4);    // 등록 후 연결 유지 (공유기 UDP 매핑 + Front 30초 만료)
        static readonly TimeSpan FeedbackInterval = TimeSpan.FromMilliseconds(500);
        static readonly TimeSpan SenderStale = TimeSpan.FromSeconds(3);     // 시청자 수신 확인이 이만큼 없으면 릴레이로
        static readonly TimeSpan SenderRetryAfter = TimeSpan.FromSeconds(5);
        static readonly TimeSpan ViewerActiveWindow = TimeSpan.FromMilliseconds(1500);
        static readonly TimeSpan GapWait = TimeSpan.FromMilliseconds(250);  // 빠진 프레임을 기다리는 최대 시간 (재전송 2~3번 기회)
        static readonly TimeSpan KeyReqInterval = TimeSpan.FromMilliseconds(500);

        // NACK (재전송 요청)
        static readonly TimeSpan NackFirstDelay = TimeSpan.FromMilliseconds(40);   // 조각이 이만큼 안 오면 손실 (페이서 간격 ~2ms, 순서 뒤바뀜 여유)
        static readonly TimeSpan NackRetryInterval = TimeSpan.FromMilliseconds(60);
        const int NackMaxTries = 3;
        const int NackMaxIndexes = 200;
        const int HistoryFrames = 48;                    // 카메라가 재전송용으로 보관하는 프레임 수 (24fps 2초)
        const int ResendBudgetBytesPerSec = 256 * 1024;  // 재전송 폭주 방지

        // 페이서: 조각을 이 속도 이하로 나눠 보낸다 (키프레임 25KB → 약 40ms 에 걸쳐)
        const int PaceBytesPerSec = 5 * 1000 * 1000 / 8;
        const int PaceBurstBytes = 6 * 1024;
        const int PaceMaxQueue = 2000;

        // ---------------- 카메라 쪽 (시청자마다 1개) ----------------
        class Sender
        {
            public ulong Token;
            public long Viewer;
            public DateTime LastReg = DateTime.MinValue;
            public DateTime Acked = DateTime.MinValue;      // 마지막 등록 확인 시각
            public int RegTries;
            public bool Sending;
            public DateTime SendStart;
            public DateTime LastReceiving = DateTime.MinValue;
            public DateTime RetryAfter = DateTime.MinValue;
            public DateTime LastKeyReq = DateTime.MinValue;
            public uint FrameSeq;

            // 재전송용 보관 (프레임 번호 → 조각 payload)
            public readonly Dictionary<uint, byte[][]> History = new Dictionary<uint, byte[][]>();
            public readonly Queue<uint> HistoryOrder = new Queue<uint>();
            public DateTime ResendWindow = DateTime.MinValue;
            public int ResendBytes;
        }

        // ---------------- 시청자 쪽 (한 번에 1개) ----------------
        class Partial
        {
            public byte[][] Parts;
            public int Got;
            public DateTime First;
            public DateTime LastArrival;        // 마지막 조각 도착 시각. 이후 조용하면 나머지는 빠진 것
            public DateTime LastNack = DateTime.MinValue;
            public int NackTries;
        }

        class MissingFrame        // 조각이 하나도 안 온 프레임 (뒤 번호가 도착해서 알게 됨)
        {
            public DateTime Since;
            public DateTime LastNack = DateTime.MinValue;
            public int NackTries;
        }

        class Viewer
        {
            public ulong Token;
            public DateTime LastReg = DateTime.MinValue;
            public DateTime Acked = DateTime.MinValue;      // 마지막 등록 확인 시각
            public int RegTries;
            public DateTime LastFeedback = DateTime.MinValue;
            public DateTime LastData = DateTime.MinValue;
            public DateTime LastKeyReq = DateTime.MinValue;
            public bool HaveNext;
            public uint NextSeq;
            public DateTime GapSince = DateTime.MinValue;
            public bool LossMode;
            public readonly Dictionary<uint, Partial> Partials = new Dictionary<uint, Partial>();
            public readonly SortedDictionary<uint, byte[]> Complete = new SortedDictionary<uint, byte[]>();
            public readonly Dictionary<uint, MissingFrame> Missing = new Dictionary<uint, MissingFrame>();
            public bool HaveMax;
            public uint MaxSeq;                  // 지금까지 조각이 하나라도 온 가장 큰 프레임 번호
        }

        // 페이서 큐 (카메라 DATA 조각)
        static readonly Queue<byte[]> paceQueue = new Queue<byte[]>();
        static readonly object paceLock = new object();

        static readonly object sync = new object();
        static readonly Dictionary<ulong, Sender> senders = new Dictionary<ulong, Sender>();
        static Viewer viewer;
        static Socket sock;
        static bool threadsStarted;

        /// 카메라: 시청자가 UDP 로 붙거나 떨어지거나 키프레임을 요청할 때 → avSender.RequestKeyFrame()
        public static Action KeyFrameNeeded;

        /// 시청자: UDP 로 영상을 받는 중이면 true (HUB 릴레이로 온 프레임은 버린다)
        public static bool ViewerActive
        {
            get
            {
                lock (sync)
                    return viewer != null && DateTime.UtcNow - viewer.LastData < ViewerActiveWindow;
            }
        }

        /// 카메라: UDP 로 보내는 중인 시청자 수 (상태 표시줄 "U1")
        public static int SendingCount
        {
            get
            {
                lock (sync)
                {
                    int n = 0;
                    foreach (var s in senders.Values)
                        if (s.Sending) n++;
                    return n;
                }
            }
        }

        // =================================================================
        // 공개 API
        // =================================================================

        /// 카메라: CAMERA_WAKE_UP_RES 수신 시. 이 시청자용 UDP 세션 등록 시작
        public static void StartSender(ulong token, long viewerPlayerId, string relayIp, uint relayPort)
        {
            var endpoint = token == 0 ? null : ResolveRelayEndpoint(relayIp, relayPort);
            if (endpoint == null)
            {
                DropSender(viewerPlayerId);
                return;
            }
            lock (sync)
            {
                // 같은 시청자의 예전 세션은 정리
                var old = new List<ulong>();
                foreach (var kv in senders)
                    if (kv.Value.Viewer == viewerPlayerId && kv.Key != token)
                        old.Add(kv.Key);
                foreach (var t in old)
                {
                    SendBye(t, ROLE_CAMERA);
                    senders.Remove(t);
                    ForgetPort(t);
                }

                relayEndpoints[token] = endpoint;
                if (!senders.ContainsKey(token))
                    senders[token] = new Sender { Token = token, Viewer = viewerPlayerId };
                EnsureStartedLocked();
            }
        }

        /// 카메라: 이 시청자에게 UDP 로 보내도 되는가 (시청자가 최근에 수신을 확인했는가)
        public static bool CanSend(long viewerPlayerId)
        {
            bool needKey = false;
            bool ok = false;
            lock (sync)
            {
                var s = FindSenderLocked(viewerPlayerId);
                if (s == null || !s.Sending)
                    return false;

                var now = DateTime.UtcNow;
                var last = s.LastReceiving > s.SendStart ? s.LastReceiving : s.SendStart;
                if (now - last > SenderStale)
                {
                    // 시청자가 못 받고 있음 → 릴레이로 (릴레이 쪽은 키프레임부터)
                    s.Sending = false;
                    s.RetryAfter = now + SenderRetryAfter;
                    needKey = true;
                }
                else
                {
                    ok = true;
                }
            }
            if (needKey)
                KeyFrameNeeded?.Invoke();
            return ok;
        }

        /// 카메라: AV_FRAME_RES 직렬화 바이트를 조각내서 보낸다
        public static bool Send(long viewerPlayerId, byte[] avFrameRes)
        {
            ulong token;
            uint seq;
            lock (sync)
            {
                var s = FindSenderLocked(viewerPlayerId);
                if (s == null || !s.Sending)
                    return false;
                token = s.Token;
                seq = s.FrameSeq++;
            }

            int count = (avFrameRes.Length + FragmentSize - 1) / FragmentSize;
            if (count == 0)
                count = 1;
            if (count > ushort.MaxValue)
                return false;

            var parts = new byte[count][];
            for (int i = 0; i < count; i++)
            {
                int off = i * FragmentSize;
                int n = Math.Min(FragmentSize, avFrameRes.Length - off);
                var p = new byte[FragHeaderSize + n];
                Buffer.BlockCopy(BitConverter.GetBytes(token), 0, p, 0, 8);
                Buffer.BlockCopy(BitConverter.GetBytes(seq), 0, p, 8, 4);
                Buffer.BlockCopy(BitConverter.GetBytes((ushort)i), 0, p, 12, 2);
                Buffer.BlockCopy(BitConverter.GetBytes((ushort)count), 0, p, 14, 2);
                Buffer.BlockCopy(avFrameRes, off, p, FragHeaderSize, n);
                parts[i] = p;
            }

            // 재전송용으로 보관 (최근 HistoryFrames 개)
            lock (sync)
            {
                Sender s;
                if (senders.TryGetValue(token, out s))
                {
                    s.History[seq] = parts;
                    s.HistoryOrder.Enqueue(seq);
                    while (s.HistoryOrder.Count > HistoryFrames)
                        s.History.Remove(s.HistoryOrder.Dequeue());
                }
            }

            // 바로 쏟지 않고 페이서로 (큐가 넘칠 만큼 밀렸으면 실패 → 이번 프레임은 릴레이로)
            return EnqueuePaced(parts);
        }

        static bool EnqueuePaced(byte[][] payloads)
        {
            lock (paceLock)
            {
                if (paceQueue.Count + payloads.Length > PaceMaxQueue)
                    return false;
                foreach (var p in payloads)
                    paceQueue.Enqueue(p);
                Monitor.Pulse(paceLock);
            }
            return true;
        }

        // 페이서 스레드: 토큰 버킷으로 PaceBytesPerSec 이하로 나눠 보낸다
        static void PaceLoop()
        {
            var clock = System.Diagnostics.Stopwatch.StartNew();
            double budget = PaceBurstBytes;
            long lastTicks = clock.ElapsedTicks;
            while (true)
            {
                byte[] p;
                lock (paceLock)
                {
                    while (paceQueue.Count == 0)
                        Monitor.Wait(paceLock);
                    p = paceQueue.Peek();
                }

                long nowTicks = clock.ElapsedTicks;
                budget = Math.Min(PaceBurstBytes, budget + (nowTicks - lastTicks) * (double)PaceBytesPerSec / System.Diagnostics.Stopwatch.Frequency);
                lastTicks = nowTicks;
                if (budget < p.Length)
                {
                    Thread.Sleep(1);
                    continue;
                }

                lock (paceLock)
                {
                    if (paceQueue.Count > 0)
                        paceQueue.Dequeue();
                }
                budget -= p.Length;
                try { SendPacket(UDP_DATA, p); } catch (Exception) { }
            }
        }

        // 카메라: 시청자의 재전송 요청 처리
        static void HandleNack(ulong token, byte[] buf, int p, int n)
        {
            // [token][type][u32 seq][u16 cnt][u16 idx * cnt]
            if (n < p + 8 + 1 + 4 + 2)
                return;
            uint seq = BitConverter.ToUInt32(buf, p + 9);
            int cnt = BitConverter.ToUInt16(buf, p + 13);
            if (cnt <= 0 || n < p + 15 + cnt * 2)
                return;

            var resend = new List<byte[]>();
            lock (sync)
            {
                Sender s;
                byte[][] parts;
                if (!senders.TryGetValue(token, out s) || !s.Sending || !s.History.TryGetValue(seq, out parts))
                    return;

                var now = DateTime.UtcNow;
                if (now - s.ResendWindow >= TimeSpan.FromSeconds(1))
                {
                    s.ResendWindow = now;
                    s.ResendBytes = 0;
                }

                for (int i = 0; i < cnt; i++)
                {
                    int idx = BitConverter.ToUInt16(buf, p + 15 + i * 2);
                    if (idx == NACK_ALL)
                    {
                        resend.Clear();
                        resend.AddRange(parts);
                        break;
                    }
                    if (idx < parts.Length)
                        resend.Add(parts[idx]);
                }

                int bytes = 0;
                foreach (var r in resend) bytes += r.Length;
                if (s.ResendBytes + bytes > ResendBudgetBytesPerSec)
                    return;         // 재전송이 너무 많음 → 시청자 쪽이 건너뛰고 키프레임 요청하게 둔다
                s.ResendBytes += bytes;
            }

            if (resend.Count > 0)
                EnqueuePaced(resend.ToArray());
        }

        /// 카메라: 시청자가 떠남 (STOP_STREAM_RES)
        public static void DropSender(long viewerPlayerId)
        {
            lock (sync)
            {
                var s = FindSenderLocked(viewerPlayerId);
                if (s == null)
                    return;
                SendBye(s.Token, ROLE_CAMERA);
                senders.Remove(s.Token);
                ForgetPort(s.Token);
                if (senders.Count == 0)
                    ClearPaceQueue();
            }
        }

        static void ClearPaceQueue()
        {
            lock (paceLock)
                paceQueue.Clear();
        }

        /// 카메라: 카메라 화면 닫힘 / 서버 재로그인
        public static void DropAllSenders()
        {
            lock (sync)
            {
                foreach (var t in senders.Keys)
                {
                    SendBye(t, ROLE_CAMERA);
                    ForgetPort(t);
                }
                senders.Clear();
                ClearPaceQueue();
            }
        }

        /// 시청자: CAMERA_WAKE_UP_RES 수신 시
        public static void StartViewer(ulong token, string relayIp, uint relayPort)
        {
            lock (sync)
            {
                if (viewer != null)
                {
                    SendBye(viewer.Token, ROLE_VIEWER);
                    ForgetPort(viewer.Token);
                }
                var endpoint = token == 0 ? null : ResolveRelayEndpoint(relayIp, relayPort);
                viewer = endpoint == null ? null : new Viewer { Token = token };
                if (viewer != null)
                {
                    relayEndpoints[token] = endpoint;
                    EnsureStartedLocked();
                }
            }
        }

        /// 시청자: 시청 창 닫힘
        public static void CloseViewer()
        {
            lock (sync)
            {
                if (viewer != null)
                {
                    SendBye(viewer.Token, ROLE_VIEWER);
                    ForgetPort(viewer.Token);
                }
                viewer = null;
            }
        }

        // =================================================================
        // 내부
        // =================================================================
        static Sender FindSenderLocked(long viewerPlayerId)
        {
            foreach (var s in senders.Values)
                if (s.Viewer == viewerPlayerId)
                    return s;
            return null;
        }

        static void EnsureStartedLocked()
        {
            if (threadsStarted)
                return;
            threadsStarted = true;
            new Thread(ReceiveLoop) { IsBackground = true, Name = "UdpLink.Recv" }.Start();
            new Thread(TickLoop) { IsBackground = true, Name = "UdpLink.Tick" }.Start();
            new Thread(PaceLoop) { IsBackground = true, Name = "UdpLink.Pace" }.Start();
        }

        static Socket GetSocket()
        {
            var s = Volatile.Read(ref sock);
            if (s != null)
                return s;
            lock (sync)
            {
                if (sock == null)
                {
                    try
                    {
                        var n = new Socket(AddressFamily.InterNetwork, SocketType.Dgram, ProtocolType.Udp);
                        n.Bind(new IPEndPoint(IPAddress.Any, 0));
                        n.ReceiveTimeout = 500;
                        n.ReceiveBufferSize = 1 << 20;     // 키프레임 조각이 한꺼번에 와도 버려지지 않게
                        n.SendBufferSize = 1 << 20;
                        sock = n;
                    }
                    catch (Exception)
                    {
                        sock = null;
                    }
                }
                return sock;
            }
        }

        static void ResetSocket(Socket bad)
        {
            if (Interlocked.CompareExchange(ref sock, null, bad) == bad)
            {
                try { bad.Close(); } catch { }
            }
        }

        // 토큰(세션)별 Front UDP 포트 번호 (0 ~ UdpPortCount-1)
        static readonly ConcurrentDictionary<ulong, IPEndPoint> relayEndpoints = new();
        static readonly ConcurrentDictionary<ulong, int> portIndex = new ConcurrentDictionary<ulong, int>();

        static int PortIndexOf(ulong token)
        {
            return portIndex.GetOrAdd(token, t => (int)(t % (ulong)UdpPortCount));
        }

        static void RotatePort(ulong token)
        {
            portIndex.AddOrUpdate(token, t => (int)((t + 1) % (ulong)UdpPortCount), (t, i) => (i + 1) % UdpPortCount);
        }

        static void ForgetPort(ulong token)
        {
            int dummy;
            portIndex.TryRemove(token, out dummy);
            relayEndpoints.TryRemove(token, out _);
        }

        static bool IsAcked(DateTime acked, DateTime now)
        {
            return acked != DateTime.MinValue && now - acked < AckLost;
        }

        static IPEndPoint FrontEndPoint(ulong token)
        {
            return relayEndpoints.TryGetValue(token, out var endpoint)
                ? new IPEndPoint(endpoint.Address, endpoint.Port + PortIndexOf(token))
                : null;
        }

        static IPEndPoint ResolveRelayEndpoint(string ip, uint port)
        {
            if (string.IsNullOrEmpty(ip) && port == 0)
            {
                ip = NetProcess.ServerIp;
                port = NetProcess.ServerUdpPort;
            }
            if (port == 0 || port > 65535 - UdpPortCount + 1 ||
                !IPAddress.TryParse(ip, out var address) || address.AddressFamily != AddressFamily.InterNetwork)
                return null;

            return new IPEndPoint(address, (int)port);
        }

        // payload 앞 8바이트(토큰)로 이 세션이 쓰는 Front 포트를 고른다
        static bool SendPacket(ushort main, byte[] payload)
        {
            if (payload == null || payload.Length < 8)
                return false;
            var ep = FrontEndPoint(BitConverter.ToUInt64(payload, 0));
            var s = GetSocket();
            if (ep == null || s == null)
                return false;

            int total = HeaderSize + payload.Length;
            if (total > ushort.MaxValue)
                return false;
            var buf = new byte[total];
            Buffer.BlockCopy(BitConverter.GetBytes((ushort)total), 0, buf, 0, 2);
            Buffer.BlockCopy(BitConverter.GetBytes(main), 0, buf, 2, 2);
            // sub(2) = 0, seq(4) = 0
            Buffer.BlockCopy(payload, 0, buf, HeaderSize, payload.Length);
            try
            {
                s.SendTo(buf, ep);
                return true;
            }
            catch (ObjectDisposedException)
            {
                return false;
            }
            catch (SocketException)
            {
                ResetSocket(s);     // 망 전환 등 → 다음에 새 소켓 (새 주소로 다시 REG)
                return false;
            }
        }

        static byte[] TokenRole(ulong token, byte b)
        {
            var p = new byte[9];
            Buffer.BlockCopy(BitConverter.GetBytes(token), 0, p, 0, 8);
            p[8] = b;
            return p;
        }

        static void SendBye(ulong token, byte role) { SendPacket(UDP_BYE, TokenRole(token, role)); }
        static void SendCtrl(ulong token, byte type) { SendPacket(UDP_CTRL, TokenRole(token, type)); }

        // ---------------- 주기 작업: 등록 / 연결 유지 / 시청자 피드백 / 빠진 프레임 처리 ----------------
        static void TickLoop()
        {
            while (true)
            {
                try
                {
                    var now = DateTime.UtcNow;
                    var regs = new List<KeyValuePair<ulong, byte>>();
                    var ctrls = new List<KeyValuePair<ulong, byte>>();
                    List<byte[]> deliver = null;
                    List<byte[]> nacks = null;
                    bool keyReq = false;
                    ulong viewerToken = 0;

                    lock (sync)
                    {
                        foreach (var s in senders.Values)
                        {
                            bool acked = IsAcked(s.Acked, now);
                            var interval = acked ? RegKeepAlive : RegRetry;
                            if (now - s.LastReg >= interval)
                            {
                                s.LastReg = now;
                                if (acked)
                                    s.RegTries = 0;
                                else if (++s.RegTries > RegTriesPerPort)
                                {
                                    RotatePort(s.Token);    // 이 포트는 막힌 듯 → 다음 포트
                                    s.RegTries = 1;
                                }
                                regs.Add(new KeyValuePair<ulong, byte>(s.Token, ROLE_CAMERA));
                            }
                        }

                        var v = viewer;
                        if (v != null)
                        {
                            viewerToken = v.Token;
                            bool acked = IsAcked(v.Acked, now);
                            var interval = acked ? RegKeepAlive : RegRetry;
                            if (now - v.LastReg >= interval)
                            {
                                v.LastReg = now;
                                if (acked)
                                    v.RegTries = 0;
                                else if (++v.RegTries > RegTriesPerPort)
                                {
                                    RotatePort(v.Token);
                                    v.RegTries = 1;
                                }
                                regs.Add(new KeyValuePair<ulong, byte>(v.Token, ROLE_VIEWER));
                            }

                            // 다이렉트로 받는 중이면 UDP 는 등록만 유지 (카메라가 다이렉트를 우선한다)
                            if (acked && !DirectViewer.Active && now - v.LastFeedback >= FeedbackInterval)
                            {
                                v.LastFeedback = now;
                                bool receiving = now - v.LastData < ViewerActiveWindow;
                                ctrls.Add(new KeyValuePair<ulong, byte>(v.Token, receiving ? CTRL_RECEIVING : CTRL_READY));
                            }

                            // 빠진 조각/프레임 재전송 요청
                            nacks = CollectNacksLocked(v, now);

                            // 빠진 프레임 대기 시간 초과 → 건너뛰기
                            deliver = DrainLocked(v, now, out keyReq);

                            // 1초 넘게 완성 안 된 조각 정리
                            var stale = new List<uint>();
                            foreach (var kv in v.Partials)
                                if (now - kv.Value.First > TimeSpan.FromSeconds(1))
                                    stale.Add(kv.Key);
                            foreach (var k in stale)
                                v.Partials.Remove(k);
                        }
                    }

                    foreach (var r in regs)
                        SendPacket(UDP_REG, TokenRole(r.Key, r.Value));
                    foreach (var c in ctrls)
                        SendCtrl(c.Key, c.Value);
                    if (nacks != null)
                        foreach (var nk in nacks)
                            SendPacket(UDP_CTRL, nk);
                    if (keyReq && viewerToken != 0)
                        SendCtrl(viewerToken, CTRL_KEYFRAME);
                    Deliver(deliver);
                }
                catch (Exception)
                {
                }
                Thread.Sleep(50);
            }
        }

        // ---------------- 수신 ----------------
        static void ReceiveLoop()
        {
            var buf = new byte[65536];
            EndPoint from = new IPEndPoint(IPAddress.Any, 0);
            while (true)
            {
                var s = GetSocket();
                if (s == null)
                {
                    Thread.Sleep(500);
                    continue;
                }

                int n;
                try
                {
                    n = s.ReceiveFrom(buf, ref from);
                }
                catch (SocketException e)
                {
                    if (e.SocketErrorCode != SocketError.TimedOut && e.SocketErrorCode != SocketError.ConnectionReset)
                    {
                        ResetSocket(s);
                        Thread.Sleep(200);
                    }
                    continue;
                }
                catch (ObjectDisposedException)
                {
                    continue;
                }
                catch (Exception)
                {
                    Thread.Sleep(100);
                    continue;
                }

                try
                {
                    Handle(buf, n);
                }
                catch (Exception)
                {
                }
            }
        }

        static void Handle(byte[] buf, int n)
        {
            if (n < HeaderSize + 8 || BitConverter.ToUInt16(buf, 0) != n)
                return;
            ushort main = BitConverter.ToUInt16(buf, 2);
            int p = HeaderSize;
            ulong token = BitConverter.ToUInt64(buf, p);
            var now = DateTime.UtcNow;

            switch (main)
            {
                case UDP_REG_ACK:
                {
                    if (n < p + 10)
                        return;
                    byte role = buf[p + 8];
                    bool ok = buf[p + 9] == 1;
                    if (!ok)
                        return;     // Front 가 토큰을 아직 모름 → Tick 이 재시도
                    lock (sync)
                    {
                        if (role == ROLE_CAMERA)
                        {
                            Sender s;
                            if (senders.TryGetValue(token, out s))
                                s.Acked = now;
                        }
                        else if (viewer != null && viewer.Token == token)
                        {
                            viewer.Acked = now;
                        }
                    }
                    break;
                }

                case UDP_CTRL:      // 카메라가 받음
                {
                    if (n < p + 9)
                        return;
                    byte type = buf[p + 8];
                    if (type == CTRL_NACK)
                    {
                        HandleNack(token, buf, p, n);
                        return;
                    }
                    bool needKey = false;
                    lock (sync)
                    {
                        Sender s;
                        if (!senders.TryGetValue(token, out s))
                            return;
                        if (type == CTRL_READY)
                        {
                            if (!s.Sending && now >= s.RetryAfter)
                            {
                                s.Sending = true;
                                s.SendStart = now;
                                needKey = true;     // UDP 첫 화면을 키프레임부터
                            }
                        }
                        else if (type == CTRL_RECEIVING)
                        {
                            s.LastReceiving = now;
                        }
                        else if (type == CTRL_KEYFRAME)
                        {
                            if (now - s.LastKeyReq >= TimeSpan.FromMilliseconds(300))
                            {
                                s.LastKeyReq = now;
                                needKey = true;
                            }
                        }
                    }
                    if (needKey)
                        KeyFrameNeeded?.Invoke();
                    break;
                }

                case UDP_DATA:      // 시청자가 받음
                {
                    if (n < p + FragHeaderSize)
                        return;
                    uint seq = BitConverter.ToUInt32(buf, p + 8);
                    int index = BitConverter.ToUInt16(buf, p + 12);
                    int count = BitConverter.ToUInt16(buf, p + 14);
                    int len = n - (p + FragHeaderSize);
                    if (count == 0 || index >= count || len < 0)
                        return;

                    List<byte[]> deliver;
                    bool keyReq;
                    lock (sync)
                    {
                        var v = viewer;
                        if (v == null || v.Token != token)
                            return;
                        v.LastData = now;

                        if (v.HaveNext && (int)(seq - v.NextSeq) < 0)
                            return;     // 이미 지나간 프레임

                        if (!v.HaveMax || (int)(seq - v.MaxSeq) > 0)
                        {
                            v.HaveMax = true;
                            v.MaxSeq = seq;
                        }
                        v.Missing.Remove(seq);

                        Partial part;
                        if (!v.Partials.TryGetValue(seq, out part))
                        {
                            if (v.Complete.ContainsKey(seq))
                                return;
                            part = new Partial { Parts = new byte[count][], First = now, LastArrival = now };
                            v.Partials[seq] = part;
                        }
                        if (part.Parts.Length != count || part.Parts[index] != null)
                            return;

                        var chunk = new byte[len];
                        Buffer.BlockCopy(buf, p + FragHeaderSize, chunk, 0, len);
                        part.Parts[index] = chunk;
                        part.LastArrival = now;
                        if (++part.Got == count)
                        {
                            v.Partials.Remove(seq);
                            if (v.HaveNext && (int)(seq - v.NextSeq) < 0)
                                return;     // 조각이 늦게 다 모였지만 이미 건너뛴 프레임
                            int total = 0;
                            foreach (var c in part.Parts) total += c.Length;
                            var whole = new byte[total];
                            int o = 0;
                            foreach (var c in part.Parts)
                            {
                                Buffer.BlockCopy(c, 0, whole, o, c.Length);
                                o += c.Length;
                            }
                            v.Complete[seq] = whole;
                            if (!v.HaveNext)
                            {
                                v.HaveNext = true;
                                v.NextSeq = seq;
                            }
                        }
                        deliver = DrainLocked(v, now, out keyReq);
                    }
                    if (keyReq)
                        SendCtrl(token, CTRL_KEYFRAME);
                    Deliver(deliver);
                    break;
                }
            }
        }

        // 재전송 요청 만들기 (TickLoop, 50ms 마다)
        //  - 조각 일부만 온 프레임: 빠진 조각 번호
        //  - 뒤 번호는 왔는데 조각이 하나도 안 온 프레임: NACK_ALL
        static List<byte[]> CollectNacksLocked(Viewer v, DateTime now)
        {
            if (!v.HaveNext)
                return null;
            List<byte[]> list = null;

            foreach (var kv in v.Partials)
            {
                var part = kv.Value;
                if (part.NackTries >= NackMaxTries || now - part.LastArrival < NackFirstDelay || now - part.LastNack < NackRetryInterval)
                    continue;
                var missing = new List<ushort>();
                for (int i = 0; i < part.Parts.Length && missing.Count < NackMaxIndexes; i++)
                    if (part.Parts[i] == null) missing.Add((ushort)i);
                if (missing.Count == 0)
                    continue;
                part.NackTries++;
                part.LastNack = now;
                (list ??= new List<byte[]>()).Add(BuildNack(v.Token, kv.Key, missing));
            }

            if (v.HaveMax)
            {
                // NextSeq ~ MaxSeq 사이에서 아무것도 안 온 번호 (최대 48개까지만 본다)
                int span = (int)(v.MaxSeq - v.NextSeq);
                if (span > 0 && span <= HistoryFrames)
                {
                    for (uint s = v.NextSeq; s != v.MaxSeq; s++)
                    {
                        if (v.Partials.ContainsKey(s) || v.Complete.ContainsKey(s))
                            continue;
                        MissingFrame m;
                        if (!v.Missing.TryGetValue(s, out m))
                        {
                            m = new MissingFrame { Since = now };
                            v.Missing[s] = m;
                        }
                        if (m.NackTries >= NackMaxTries || now - m.Since < NackFirstDelay || now - m.LastNack < NackRetryInterval)
                            continue;
                        m.NackTries++;
                        m.LastNack = now;
                        (list ??= new List<byte[]>()).Add(BuildNack(v.Token, s, new List<ushort> { NACK_ALL }));
                    }
                }
            }
            return list;
        }

        static byte[] BuildNack(ulong token, uint seq, List<ushort> idx)
        {
            var p = new byte[8 + 1 + 4 + 2 + idx.Count * 2];
            Buffer.BlockCopy(BitConverter.GetBytes(token), 0, p, 0, 8);
            p[8] = CTRL_NACK;
            Buffer.BlockCopy(BitConverter.GetBytes(seq), 0, p, 9, 4);
            Buffer.BlockCopy(BitConverter.GetBytes((ushort)idx.Count), 0, p, 13, 2);
            for (int i = 0; i < idx.Count; i++)
                Buffer.BlockCopy(BitConverter.GetBytes(idx[i]), 0, p, 15 + i * 2, 2);
            return p;
        }

        // 순서대로 꺼낸다. 다음 번호가 빠졌으면 잠깐(GapWait) 기다렸다가 건너뛰고 키프레임 요청
        static List<byte[]> DrainLocked(Viewer v, DateTime now, out bool keyReq)
        {
            keyReq = false;
            List<byte[]> outList = null;
            if (!v.HaveNext)
                return null;

            // 이미 지나간 번호는 버린다 (아래 건너뛰기 루프가 뒤로 돌지 않도록)
            List<uint> old = null;
            foreach (var k in v.Complete.Keys)
                if ((int)(k - v.NextSeq) < 0) (old ??= new List<uint>()).Add(k);
            if (old != null)
                foreach (var k in old) v.Complete.Remove(k);
            List<uint> oldMissing = null;
            foreach (var k in v.Missing.Keys)
                if ((int)(k - v.NextSeq) < 0) (oldMissing ??= new List<uint>()).Add(k);
            if (oldMissing != null)
                foreach (var k in oldMissing) v.Missing.Remove(k);

            while (v.Complete.Count > 0)
            {
                byte[] f;
                if (v.Complete.TryGetValue(v.NextSeq, out f))
                {
                    v.Complete.Remove(v.NextSeq);
                    v.NextSeq++;
                    v.GapSince = DateTime.MinValue;
                    (outList ??= new List<byte[]>()).Add(f);
                    continue;
                }

                // 다음 프레임이 아직 없음
                if (v.GapSince == DateTime.MinValue)
                    v.GapSince = now;
                if (now - v.GapSince < GapWait && v.Complete.Count < 8)
                    break;          // 재전송 기다림

                // 손실로 판단 → 가장 빠른 완성 프레임으로 건너뜀
                uint first = 0;
                foreach (var k in v.Complete.Keys) { first = k; break; }
                var skipped = new List<uint>();
                foreach (var k in v.Partials.Keys)
                    if ((int)(k - first) < 0) skipped.Add(k);
                foreach (var k in skipped)
                    v.Partials.Remove(k);
                var skippedMissing = new List<uint>();
                foreach (var k in v.Missing.Keys)
                    if ((int)(k - first) < 0) skippedMissing.Add(k);
                foreach (var k in skippedMissing)
                    v.Missing.Remove(k);
                v.NextSeq = first;
                v.GapSince = DateTime.MinValue;
                v.LossMode = true;
                if (now - v.LastKeyReq >= KeyReqInterval)
                {
                    v.LastKeyReq = now;
                    keyReq = true;
                }
            }
            return outList;
        }

        // 재생 큐로. 손실 뒤에는 키프레임이 올 때까지 영상 프레임은 버리고 음성만 넘긴다 (화면 깨짐 방지)
        static void Deliver(List<byte[]> frames)
        {
            if (frames == null)
                return;
            foreach (var bytes in frames)
            {
                AV_FRAME_RES res;
                try { res = AV_FRAME_RES.Parser.ParseFrom(bytes); }
                catch (Exception) { continue; }

                bool lossMode;
                lock (sync)
                    lossMode = viewer != null && viewer.LossMode;

                if (lossMode)
                {
                    bool hasVideo = false, hasKey = false;
                    foreach (var s in res.VarSamples)
                    {
                        if (s.VarKind != 0) continue;
                        hasVideo = true;
                        if ((s.VarFlags & 1) != 0 || (s.VarFlags & 2) != 0) hasKey = true;
                    }
                    if (hasKey)
                    {
                        lock (sync) { if (viewer != null) viewer.LossMode = false; }
                    }
                    else if (hasVideo)
                    {
                        var audioOnly = new AV_FRAME_RES { VarWidth = res.VarWidth, VarHeight = res.VarHeight, VarRotation = res.VarRotation };
                        foreach (var s in res.VarSamples)
                            if (s.VarKind != 0) audioOnly.VarSamples.Add(s);
                        if (audioOnly.VarSamples.Count == 0)
                            continue;
                        res = audioOnly;
                    }
                }

                // 다이렉트로 바뀌었으면 UDP 로 늦게 온 것은 버림
                if (DirectViewer.Active)
                    continue;
                NetProcess.EnqueueAvFrame(res);
            }
        }
    }
}
