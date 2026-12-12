using Google.Protobuf;
using System;
using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Net;
using System.Net.Sockets;
using System.Threading;

namespace Antioch
{
    // =====================================================================
    // UDP 홀펀칭 P2P 직통 + Front 중계 (2026-12-02, 홀펀칭 추가 2026-12-06)
    //
    //   전송 우선순위 (시청자마다 독립적으로 결정 — 여러 시청자가 섞여 있어도 동시 지원):
    //     1. 다이렉트 TCP 소켓 리슨 (DirectLink)
    //     2. 홀펀칭 P2P UDP        (카메라 ◀──UDP 직통──▶ 시청자, Front 는 STUN/주소 교환만 담당)
    //     3. Front UDP 중계        (카메라 ─UDP─▶ Front ─UDP─▶ 시청자, 대칭형 NAT 등 홀펀칭 실패 시)
    //     4. HUB TCP 릴레이        (Front → HUB → Front → CCA, UDP 자체가 막힌 망)
    //
    //   1. CAMERA_WAKE_UP_RES.var_udp_token (HUB 가 Front 에 미리 허용) 으로 양쪽이 Front 에 UDP_REG 전송
    //   2. 양쪽 등록이 완료되면 Front 가 UDP_PEER_INFO 로 서로의 공인(+동일 NAT 시 사설) IP:포트를 알려 준다
    //   3. 양쪽은 상대 주소로 UDP_P2P_PING/PONG 을 주고받아 NAT 구멍을 뚫는다 (Cone ↔ Symmetric 도 학습으로 통과)
    //      - 양방향 확인이 되면 해당 시청자(토큰)만 P2pActive=true → DATA/CTRL/NACK 를 상대 IP:포트로 직통 전송
    //      - 홀펀칭이 450ms 안에 안 되거나(대칭형 NAT 등) 도중에 끊기면(2.5초) 그 시청자만 자동으로 Front UDP 중계 사용
    //      - Front UDP 중계마저 3초 이상 응답이 없으면 그 시청자만 HUB TCP 릴레이로 자동 복귀
    //   4. 큰 프레임은 1100 바이트 조각으로 나누고 NACK 재전송 + 페이서 + 키프레임 복구를 P2P/중계 공통으로 사용
    //
    //   패킷 = [WORD 전체길이][WORD main][WORD sub=0][DWORD 0] + payload   (Front GSPacketUDP 형식, little-endian)
    //   payload 앞 8바이트는 항상 토큰(u64). Front 는 등록된 주소끼리만 중계한다 (HUB\Front\Server\IUdpProcess.h)
    // =====================================================================
    public sealed class UdpLink : IDisposable
    {
        private readonly Func<bool> directActive;
        private readonly Action<AV_FRAME_RES> onFrame;
        private volatile bool disposed;

        public UdpLink(Func<bool> directActive, Action<AV_FRAME_RES> onFrame)
        {
            this.directActive = directActive;
            this.onFrame = onFrame;
        }

        public void Dispose()
        {
            CloseViewer();
            DropAllSenders();
            lock (sync)
            {
                disposed = true;
                Interlocked.Exchange(ref sock, null)?.Dispose();
            }
            lock (paceLock)
                Monitor.PulseAll(paceLock);
        }

        const ushort UDP_REG = 100, UDP_REG_ACK = 101, UDP_DATA = 102, UDP_CTRL = 103, UDP_BYE = 105;
        const ushort UDP_PEER_INFO = 106, UDP_P2P_PING = 107, UDP_P2P_PONG = 108;
        const byte ROLE_CAMERA = 0, ROLE_VIEWER = 1;
        const byte CTRL_KEYFRAME = 1, CTRL_READY = 2, CTRL_RECEIVING = 3, CTRL_NACK = 4;
        const byte P2P_FLAG_NONE = 0, P2P_FLAG_VERIFIED = 1, P2P_FLAG_ACK = 2;
        const ushort NACK_ALL = 0xFFFF;                 // 프레임 통째로 빠짐 (조각 수를 모름) → 전부 재전송

        const int UdpPortCount = 3;                     // Front GSServer::BeginUDP 가 여는 포트 수 (TCP+1 ~ TCP+3)
        const int RegTriesPerPort = 3;                  // 이 횟수(1초 간격) 안에 확인이 없으면 다음 포트
        readonly TimeSpan AckLost = TimeSpan.FromSeconds(15);   // 등록 후 이만큼 확인이 없으면 다시 포트 돌며 등록

        const int HeaderSize = 10;
        const int FragmentSize = 1100;                 // IP 조각화(모바일망에서 잘 버려짐)를 피하려고 MTU 아래로
        const int FragHeaderSize = 8 + 4 + 2 + 2;      // token + frameSeq + index + count

        readonly TimeSpan RegRetry = TimeSpan.FromSeconds(1);        // 등록 확인 전 재시도
        readonly TimeSpan RegKeepAlive = TimeSpan.FromSeconds(4);    // 등록 후 연결 유지 (공유기 UDP 매핑 + Front 30초 만료)
        readonly TimeSpan FeedbackInterval = TimeSpan.FromMilliseconds(500);
        readonly TimeSpan SenderStale = TimeSpan.FromSeconds(3);     // 시청자 수신 확인이 이만큼 없으면 릴레이로
        readonly TimeSpan SenderRetryAfter = TimeSpan.FromSeconds(5);
        readonly TimeSpan ViewerActiveWindow = TimeSpan.FromMilliseconds(1500);
        readonly TimeSpan GapWait = TimeSpan.FromMilliseconds(250);  // 빠진 프레임을 기다리는 최대 시간 (재전송 2~3번 기회)
        readonly TimeSpan KeyReqInterval = TimeSpan.FromMilliseconds(500);

        // P2P 홀펀칭 타이밍
        readonly TimeSpan P2pPunchInterval = TimeSpan.FromMilliseconds(200); // 초기 홀펀칭 버스트 간격
        readonly TimeSpan P2pKeepAlive = TimeSpan.FromSeconds(1);            // P2P 활성 중 NAT 핀홀 유지
        readonly TimeSpan P2pRetryInterval = TimeSpan.FromSeconds(5);        // 중계 중 주기적 홀펀칭 재시도
        readonly TimeSpan P2pStale = TimeSpan.FromMilliseconds(2500);        // P2P 끊김 판정 (< SenderStale → Front 중계로 매끄럽게 강등)
        readonly TimeSpan P2pStartGrace = TimeSpan.FromMilliseconds(450);    // 시작 직후 P2P 성립을 잠깐 기다린 뒤 중계 시작
        const int P2pPunchBurstCount = 15;                                          // 200ms × 15 = 3초 집중 펀칭

        // NACK (재전송 요청)
        readonly TimeSpan NackFirstDelay = TimeSpan.FromMilliseconds(40);   // 조각이 이만큼 안 오면 손실 (페이서 간격 ~2ms, 순서 뒤바뀜 여유)
        readonly TimeSpan NackRetryInterval = TimeSpan.FromMilliseconds(60);
        const int NackMaxTries = 3;
        const int NackMaxIndexes = 200;
        const int HistoryFrames = 48;                    // 카메라가 재전송용으로 보관하는 프레임 수 (24fps 2초)
        const int ResendBudgetBytesPerSec = 256 * 1024;  // 재전송 폭주 방지

        // 페이서: 조각을 이 속도 이하로 나눠 보낸다 (시청자 수에 비례해 최대 4배까지 확장)
        const int PaceBytesPerSec = 5 * 1000 * 1000 / 8;
        const int PaceBurstBytes = 6 * 1024;
        const int PaceMaxQueue = 4000;

        // ---------------- 카메라 쪽 (시청자마다 1개) ----------------
        class Sender
        {
            public ulong Token;
            public long Viewer;
            public byte[] CryptoKey;
            public DateTime LastReg = DateTime.MinValue;
            public DateTime Acked = DateTime.MinValue;      // 마지막 등록 확인 시각
            public int RegTries;
            public bool Sending;
            public DateTime SendStart;
            public DateTime LastReceiving = DateTime.MinValue;
            public DateTime RetryAfter = DateTime.MinValue;
            public DateTime LastKeyReq = DateTime.MinValue;
            public uint FrameSeq;

            // P2P 홀펀칭 상태 (이 시청자 전용 — 다른 시청자와 독립)
            public IPEndPoint PeerExtEndpoint;
            public IPEndPoint PeerLocalEndpoint;
            public IPEndPoint PeerActiveEndpoint;
            public bool P2pActive;
            public DateTime LastP2pRx = DateTime.MinValue;
            public DateTime LastPunchSent = DateTime.MinValue;
            public int PunchBurstRemaining;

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
            public byte[] CryptoKey;
            public DateTime CreatedAt = DateTime.UtcNow;
            public DateTime LastReg = DateTime.MinValue;
            public DateTime Acked = DateTime.MinValue;      // 마지막 등록 확인 시각
            public int RegTries;
            public DateTime LastFeedback = DateTime.MinValue;
            public DateTime LastData = DateTime.MinValue;
            public DateTime LastDirectData = DateTime.MinValue;
            public DateTime LastKeyReq = DateTime.MinValue;

            // P2P 홀펀칭 상태
            public IPEndPoint PeerExtEndpoint;
            public IPEndPoint PeerLocalEndpoint;
            public IPEndPoint PeerActiveEndpoint;
            public bool P2pActive;
            public DateTime LastP2pRx = DateTime.MinValue;
            public DateTime LastPunchSent = DateTime.MinValue;
            public int PunchBurstRemaining;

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
        readonly Queue<byte[]> paceQueue = new Queue<byte[]>();
        readonly object paceLock = new object();

        readonly object sync = new object();
        readonly Dictionary<ulong, Sender> senders = new Dictionary<ulong, Sender>();
        readonly ConcurrentDictionary<ulong, IPEndPoint> p2pSenderEndpoints = new ConcurrentDictionary<ulong, IPEndPoint>();
        volatile int activeUdpSenderCount;
        Viewer viewer;
        Socket sock;
        bool threadsStarted;

        /// 카메라: 시청자가 UDP 로 붙거나 떨어지거나 키프레임을 요청할 때 → avSender.RequestKeyFrame()
        public Action KeyFrameNeeded;

        /// 시청자: UDP (P2P 직통 또는 Front 중계) 로 영상을 받는 중이면 true (HUB 릴레이로 온 프레임은 버린다)
        public bool ViewerActive
        {
            get
            {
                lock (sync)
                    return viewer != null && DateTime.UtcNow - viewer.LastData < ViewerActiveWindow;
            }
        }

        /// 시청자: 홀펀칭 P2P UDP 직통으로 영상을 받는 중이면 true (Tier 2)
        public bool ViewerP2pActive
        {
            get
            {
                lock (sync)
                    return viewer != null && viewer.P2pActive && DateTime.UtcNow - viewer.LastDirectData < ViewerActiveWindow;
            }
        }

        /// 카메라: UDP (P2P + 중계 합계) 로 보내는 중인 시청자 수
        public int SendingCount
        {
            get
            {
                lock (sync)
                {
                    int n = 0;
                    foreach (var s in senders.Values)
                        if (s.Sending && !DirectServer.HasPeer(s.Viewer)) n++;
                    return n;
                }
            }
        }

        /// 카메라: 홀펀칭 P2P UDP 직통으로 보내는 중인 시청자 수 (Tier 2)
        public int P2pSendingCount
        {
            get
            {
                lock (sync)
                {
                    int n = 0;
                    foreach (var s in senders.Values)
                        if (s.Sending && s.P2pActive && !DirectServer.HasPeer(s.Viewer)) n++;
                    return n;
                }
            }
        }

        /// 카메라: Front UDP 중계로 보내는 중인 시청자 수 (Tier 3)
        public int RelaySendingCount
        {
            get
            {
                lock (sync)
                {
                    int n = 0;
                    foreach (var s in senders.Values)
                        if (s.Sending && !s.P2pActive && !DirectServer.HasPeer(s.Viewer)) n++;
                    return n;
                }
            }
        }

        // =================================================================
        // 공개 API
        // =================================================================

        /// 카메라: CAMERA_WAKE_UP_RES 수신 시. 이 시청자용 UDP 세션 등록 시작 (sessionKey 로 E2EE 암호화)
        public void StartSender(ulong token, long viewerPlayerId, string relayIp, uint relayPort, string sessionKey = null)
        {
            var endpoint = token == 0 ? null : ResolveRelayEndpoint(relayIp, relayPort);
            if (endpoint == null)
            {
                DropSender(viewerPlayerId);
                return;
            }
            byte[] cryptoKey = MediaCrypto.DeriveKey(sessionKey, "UDP:" + token);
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
                    senders[token] = new Sender { Token = token, Viewer = viewerPlayerId, CryptoKey = cryptoKey };
                else if (cryptoKey != null)
                    senders[token].CryptoKey = cryptoKey;
                UpdateActiveSenderCountLocked();
                EnsureStartedLocked();
            }
        }

        /// 카메라: 이 시청자에게 UDP (P2P 또는 Front 중계) 로 보내도 되는가
        public bool CanSend(long viewerPlayerId)
        {
            bool needKey = false;
            bool ok = false;
            lock (sync)
            {
                var s = FindSenderLocked(viewerPlayerId);
                if (s == null || !s.Sending)
                    return false;

                var now = DateTime.UtcNow;
                if (s.P2pActive && now - s.LastP2pRx > P2pStale)
                {
                    // P2P 직통 끊김 → 이 시청자만 Front UDP 중계(Tier 3)로 즉시 강등
                    s.P2pActive = false;
                    p2pSenderEndpoints.TryRemove(s.Token, out _);
                    s.SendStart = now;
                }

                var last = s.LastReceiving > s.SendStart ? s.LastReceiving : s.SendStart;
                if (now - last > SenderStale)
                {
                    // Front UDP 중계도 응답 없음 → 이 시청자만 HUB TCP 릴레이(Tier 4)로 복귀
                    s.Sending = false;
                    s.P2pActive = false;
                    p2pSenderEndpoints.TryRemove(s.Token, out _);
                    s.RetryAfter = now + SenderRetryAfter;
                    UpdateActiveSenderCountLocked();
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

        /// 카메라: AV_FRAME_RES 직렬화 바이트를 AES-256-GCM 으로 암호화한 뒤 조각내서 보낸다
        public bool Send(long viewerPlayerId, byte[] avFrameRes)
        {
            ulong token;
            uint seq;
            byte[] cryptoKey;
            lock (sync)
            {
                var s = FindSenderLocked(viewerPlayerId);
                if (s == null || !s.Sending)
                    return false;
                token = s.Token;
                seq = s.FrameSeq++;
                cryptoKey = s.CryptoKey;
            }

            byte[] wireBytes = cryptoKey != null ? MediaCrypto.Encrypt(cryptoKey, avFrameRes) : avFrameRes;

            int count = (wireBytes.Length + FragmentSize - 1) / FragmentSize;
            if (count == 0)
                count = 1;
            if (count > ushort.MaxValue)
                return false;

            var parts = new byte[count][];
            for (int i = 0; i < count; i++)
            {
                int off = i * FragmentSize;
                int n = Math.Min(FragmentSize, wireBytes.Length - off);
                var p = new byte[FragHeaderSize + n];
                Buffer.BlockCopy(BitConverter.GetBytes(token), 0, p, 0, 8);
                Buffer.BlockCopy(BitConverter.GetBytes(seq), 0, p, 8, 4);
                Buffer.BlockCopy(BitConverter.GetBytes((ushort)i), 0, p, 12, 2);
                Buffer.BlockCopy(BitConverter.GetBytes((ushort)count), 0, p, 14, 2);
                Buffer.BlockCopy(wireBytes, off, p, FragHeaderSize, n);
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

        bool EnqueuePaced(byte[][] payloads)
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

        // 페이서 스레드: 토큰 버킷으로 나눠 보낸다 (시청자마다 P2P 직통 / Front 중계 자동 분기)
        void PaceLoop()
        {
            var clock = System.Diagnostics.Stopwatch.StartNew();
            double budget = PaceBurstBytes;
            long lastTicks = clock.ElapsedTicks;
            while (!disposed)
            {
                byte[] p;
                lock (paceLock)
                {
                    while (paceQueue.Count == 0 && !disposed)
                        Monitor.Wait(paceLock);
                    if (disposed)
                        return;
                    p = paceQueue.Peek();
                }

                int scale = Math.Max(1, Math.Min(4, activeUdpSenderCount));
                double rate = (double)PaceBytesPerSec * scale;
                double maxBurst = (double)PaceBurstBytes * scale;

                long nowTicks = clock.ElapsedTicks;
                budget = Math.Min(maxBurst, budget + (nowTicks - lastTicks) * rate / System.Diagnostics.Stopwatch.Frequency);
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
                try { SendDataPacket(p); } catch (Exception) { }
            }
        }

        // 카메라: 시청자의 재전송 요청 처리
        void HandleNack(ulong token, byte[] buf, int p, int n, IPEndPoint fromEp)
        {
            // [token][type][u32 seq][u16 cnt][u16 idx * cnt]
            if (n < p + 8 + 1 + 4 + 2)
                return;
            uint seq = BitConverter.ToUInt32(buf, p + 9);
            int cnt = BitConverter.ToUInt16(buf, p + 13);
            if (cnt <= 0 || n < p + 15 + cnt * 2)
                return;

            bool isDirect = fromEp != null && !IsFrontEndPoint(token, fromEp);
            var resend = new List<byte[]>();
            lock (sync)
            {
                Sender s;
                byte[][] parts;
                if (!senders.TryGetValue(token, out s) || !s.Sending || !s.History.TryGetValue(seq, out parts))
                    return;

                var now = DateTime.UtcNow;
                if (isDirect)
                    s.LastP2pRx = now;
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
        public void DropSender(long viewerPlayerId)
        {
            lock (sync)
            {
                var s = FindSenderLocked(viewerPlayerId);
                if (s == null)
                    return;
                SendBye(s.Token, ROLE_CAMERA);
                senders.Remove(s.Token);
                ForgetPort(s.Token);
                UpdateActiveSenderCountLocked();
                if (senders.Count == 0)
                    ClearPaceQueue();
            }
        }

        void ClearPaceQueue()
        {
            lock (paceLock)
                paceQueue.Clear();
        }

        /// 카메라: 카메라 화면 닫힘 / 서버 재로그인
        public void DropAllSenders()
        {
            lock (sync)
            {
                foreach (var t in senders.Keys)
                {
                    SendBye(t, ROLE_CAMERA);
                    ForgetPort(t);
                }
                senders.Clear();
                p2pSenderEndpoints.Clear();
                activeUdpSenderCount = 0;
                ClearPaceQueue();
            }
        }

        /// 시청자: CAMERA_WAKE_UP_RES 수신 시 (sessionKey 로 E2EE 복호화)
        public void StartViewer(ulong token, string relayIp, uint relayPort, string sessionKey = null)
        {
            byte[] cryptoKey = MediaCrypto.DeriveKey(sessionKey, "UDP:" + token);
            lock (sync)
            {
                if (viewer != null)
                {
                    SendBye(viewer.Token, ROLE_VIEWER);
                    ForgetPort(viewer.Token);
                }
                var endpoint = token == 0 ? null : ResolveRelayEndpoint(relayIp, relayPort);
                viewer = endpoint == null ? null : new Viewer { Token = token, CryptoKey = cryptoKey };
                if (viewer != null)
                {
                    relayEndpoints[token] = endpoint;
                    EnsureStartedLocked();
                }
            }
        }

        /// 시청자: 시청 창 닫힘
        public void CloseViewer()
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
        Sender FindSenderLocked(long viewerPlayerId)
        {
            foreach (var s in senders.Values)
                if (s.Viewer == viewerPlayerId)
                    return s;
            return null;
        }

        void UpdateActiveSenderCountLocked()
        {
            int n = 0;
            foreach (var s in senders.Values)
                if (s.Sending) n++;
            activeUdpSenderCount = n;
        }

        void EnsureStartedLocked()
        {
            if (threadsStarted)
                return;
            threadsStarted = true;
            new Thread(ReceiveLoop) { IsBackground = true, Name = "UdpLink.Recv" }.Start();
            new Thread(TickLoop) { IsBackground = true, Name = "UdpLink.Tick" }.Start();
            new Thread(PaceLoop) { IsBackground = true, Name = "UdpLink.Pace" }.Start();
        }

        Socket GetSocket()
        {
            var s = Volatile.Read(ref sock);
            if (s != null)
                return s;
            lock (sync)
            {
                if (disposed)
                    return null;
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

        void ResetSocket(Socket bad)
        {
            if (Interlocked.CompareExchange(ref sock, null, bad) == bad)
            {
                try { bad.Close(); } catch { }
            }
        }

        // 토큰(세션)별 Front UDP 포트 번호 (0 ~ UdpPortCount-1)
        readonly ConcurrentDictionary<ulong, IPEndPoint> relayEndpoints = new();
        readonly ConcurrentDictionary<ulong, int> portIndex = new ConcurrentDictionary<ulong, int>();

        int PortIndexOf(ulong token)
        {
            return portIndex.GetOrAdd(token, t => (int)(t % (ulong)UdpPortCount));
        }

        void RotatePort(ulong token)
        {
            portIndex.AddOrUpdate(token, t => (int)((t + 1) % (ulong)UdpPortCount), (t, i) => (i + 1) % UdpPortCount);
        }

        void ForgetPort(ulong token)
        {
            int dummy;
            portIndex.TryRemove(token, out dummy);
            relayEndpoints.TryRemove(token, out _);
            p2pSenderEndpoints.TryRemove(token, out _);
        }

        bool IsAcked(DateTime acked, DateTime now)
        {
            return acked != DateTime.MinValue && now - acked < AckLost;
        }

        IPEndPoint FrontEndPoint(ulong token)
        {
            return relayEndpoints.TryGetValue(token, out var endpoint)
                ? new IPEndPoint(endpoint.Address, endpoint.Port + PortIndexOf(token))
                : null;
        }

        bool IsFrontEndPoint(ulong token, IPEndPoint ep)
        {
            if (ep == null || !relayEndpoints.TryGetValue(token, out var baseEp))
                return false;
            return ep.Address.Equals(baseEp.Address) && ep.Port >= baseEp.Port && ep.Port < baseEp.Port + UdpPortCount;
        }

        bool EndpointsEqual(IPEndPoint a, IPEndPoint b)
        {
            if (ReferenceEquals(a, b))
                return true;
            if (a == null || b == null)
                return false;
            return a.Port == b.Port && a.Address.Equals(b.Address);
        }

        IPEndPoint ParseEndpoint(byte[] buf, int offset)
        {
            ushort port = BitConverter.ToUInt16(buf, offset + 4);
            if (port == 0)
                return null;
            if (buf[offset] == 0 && buf[offset + 1] == 0 && buf[offset + 2] == 0 && buf[offset + 3] == 0)
                return null;
            var ipBytes = new byte[4];
            Buffer.BlockCopy(buf, offset, ipBytes, 0, 4);
            return new IPEndPoint(new IPAddress(ipBytes), port);
        }

        IPEndPoint ResolveRelayEndpoint(string ip, uint port)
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

        bool SendPacketTo(IPEndPoint ep, ushort main, byte[] payload, bool resetSocketOnError = false)
        {
            if (ep == null || payload == null || payload.Length < 8)
                return false;
            var s = GetSocket();
            if (s == null)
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
            catch (SocketException e)
            {
                // P2P 상대 주소가 도달 불가(ICMP unreachable 등)여도 공용 UDP 소켓을 닫지 않는다 (다른 시청자 보호)
                if (resetSocketOnError &&
                    e.SocketErrorCode != SocketError.HostUnreachable &&
                    e.SocketErrorCode != SocketError.NetworkUnreachable &&
                    e.SocketErrorCode != SocketError.ConnectionReset &&
                    e.SocketErrorCode != SocketError.WouldBlock &&
                    e.SocketErrorCode != SocketError.TimedOut)
                {
                    ResetSocket(s);     // 망 전환 등 → 다음에 새 소켓 (새 주소로 다시 REG)
                }
                return false;
            }
        }

        // 항상 Front UDP 포트로 전송 (UDP_REG / UDP_BYE)
        bool SendPacketToFront(ushort main, byte[] payload)
        {
            if (payload == null || payload.Length < 8)
                return false;
            return SendPacketTo(FrontEndPoint(BitConverter.ToUInt64(payload, 0)), main, payload, resetSocketOnError: true);
        }

        // 카메라 → 시청자 UDP_DATA 전송: 해당 시청자(토큰)가 P2P 직통 활성이면 상대 IP:포트로, 아니면 Front 중계로
        bool SendDataPacket(byte[] payload)
        {
            if (payload == null || payload.Length < 8)
                return false;
            ulong token = BitConverter.ToUInt64(payload, 0);
            IPEndPoint ep;
            bool isP2p = p2pSenderEndpoints.TryGetValue(token, out ep) && ep != null;
            if (!isP2p)
                ep = FrontEndPoint(token);
            return SendPacketTo(ep, UDP_DATA, payload, resetSocketOnError: !isP2p);
        }

        // 시청자 → 카메라 UDP_CTRL 전송: P2P 직통 활성이면 카메라 IP:포트로, 아니면 Front 중계로
        bool SendCtrlPacket(byte[] payload)
        {
            if (payload == null || payload.Length < 8)
                return false;
            ulong token = BitConverter.ToUInt64(payload, 0);
            IPEndPoint ep = null;
            lock (sync)
            {
                if (viewer != null && viewer.Token == token && viewer.P2pActive && viewer.PeerActiveEndpoint != null)
                    ep = viewer.PeerActiveEndpoint;
            }
            bool isP2p = ep != null;
            return SendPacketTo(isP2p ? ep : FrontEndPoint(token), UDP_CTRL, payload, resetSocketOnError: !isP2p);
        }

        byte[] TokenRole(ulong token, byte b)
        {
            var p = new byte[9];
            Buffer.BlockCopy(BitConverter.GetBytes(token), 0, p, 0, 8);
            p[8] = b;
            return p;
        }

        // UDP_REG: [u64 token][u8 role][u32 localIp4][u16 localPort] (15바이트)
        byte[] BuildRegPayload(ulong token, byte role)
        {
            var p = new byte[15];
            Buffer.BlockCopy(BitConverter.GetBytes(token), 0, p, 0, 8);
            p[8] = role;
            try
            {
                var udpSock = GetSocket();
                if (udpSock?.LocalEndPoint is IPEndPoint udpLocal && udpLocal.Port > 0 &&
                    NetProcess.client?.socket?.LocalEndPoint is IPEndPoint tcpLocal &&
                    tcpLocal.AddressFamily == AddressFamily.InterNetwork)
                {
                    var ipBytes = tcpLocal.Address.GetAddressBytes();
                    if (ipBytes.Length == 4)
                    {
                        Buffer.BlockCopy(ipBytes, 0, p, 9, 4);
                        Buffer.BlockCopy(BitConverter.GetBytes((ushort)udpLocal.Port), 0, p, 13, 2);
                    }
                }
            }
            catch (Exception)
            {
            }
            return p;
        }

        byte[] BuildP2pPayload(ulong token, byte role, byte flags)
        {
            var p = new byte[10];
            Buffer.BlockCopy(BitConverter.GetBytes(token), 0, p, 0, 8);
            p[8] = role;
            p[9] = flags;
            return p;
        }

        void AddPunchTargets(List<KeyValuePair<IPEndPoint, byte[]>> list, ulong token, byte role, byte flags,
            IPEndPoint extEp, IPEndPoint localEp, IPEndPoint activeEp)
        {
            var payload = BuildP2pPayload(token, role, flags);
            if (extEp != null)
                list.Add(new KeyValuePair<IPEndPoint, byte[]>(extEp, payload));
            if (localEp != null && !EndpointsEqual(localEp, extEp))
                list.Add(new KeyValuePair<IPEndPoint, byte[]>(localEp, payload));
            if (activeEp != null && !EndpointsEqual(activeEp, extEp) && !EndpointsEqual(activeEp, localEp))
                list.Add(new KeyValuePair<IPEndPoint, byte[]>(activeEp, payload));
        }

        void SendBye(ulong token, byte role) { SendPacketToFront(UDP_BYE, TokenRole(token, role)); }
        void SendCtrl(ulong token, byte type) { SendCtrlPacket(TokenRole(token, type)); }

        // ---------------- 주기 작업: 등록 / P2P 홀펀칭 / 연결 유지 / 시청자 피드백 / 빠진 프레임 처리 ----------------
        void TickLoop()
        {
            while (!disposed)
            {
                try
                {
                    var now = DateTime.UtcNow;
                    var regs = new List<KeyValuePair<ulong, byte>>();
                    var p2pPings = new List<KeyValuePair<IPEndPoint, byte[]>>();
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

                            // 이 시청자가 P2P 직통 중인데 2.5초간 직접 응답이 없으면 Front UDP 중계(Tier 3)로 즉시 강등
                            if (s.P2pActive && now - s.LastP2pRx > P2pStale)
                            {
                                s.P2pActive = false;
                                p2pSenderEndpoints.TryRemove(s.Token, out _);
                                if (s.Sending)
                                    s.SendStart = now;
                            }

                            // Tier 1(다이렉트 TCP)로 이미 연결된 시청자는 UDP 홀펀칭 불필요
                            if (!DirectServer.HasPeer(s.Viewer))
                            {
                                if (s.P2pActive && s.PeerActiveEndpoint != null)
                                {
                                    if (now - s.LastPunchSent >= P2pKeepAlive)
                                    {
                                        s.LastPunchSent = now;
                                        p2pPings.Add(new KeyValuePair<IPEndPoint, byte[]>(
                                            s.PeerActiveEndpoint,
                                            BuildP2pPayload(s.Token, ROLE_CAMERA, P2P_FLAG_VERIFIED)));
                                    }
                                }
                                else if (s.PeerExtEndpoint != null || s.PeerLocalEndpoint != null)
                                {
                                    var punchInterval = s.PunchBurstRemaining > 0 ? P2pPunchInterval : P2pRetryInterval;
                                    if (now - s.LastPunchSent >= punchInterval)
                                    {
                                        s.LastPunchSent = now;
                                        if (s.PunchBurstRemaining > 0)
                                            s.PunchBurstRemaining--;
                                        byte flags = (s.LastP2pRx != DateTime.MinValue && now - s.LastP2pRx < P2pStale)
                                            ? P2P_FLAG_VERIFIED
                                            : P2P_FLAG_NONE;
                                        AddPunchTargets(p2pPings, s.Token, ROLE_CAMERA, flags,
                                            s.PeerExtEndpoint, s.PeerLocalEndpoint, s.PeerActiveEndpoint);
                                    }
                                }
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

                            if (directActive())
                            {
                                // Tier 1 다이렉트 TCP 활성 중 → UDP 는 등록만 유지 (끊길 때 즉시 대비)
                                v.P2pActive = false;
                            }
                            else
                            {
                                if (v.P2pActive && now - v.LastP2pRx > P2pStale)
                                    v.P2pActive = false;

                                if (v.P2pActive && v.PeerActiveEndpoint != null)
                                {
                                    if (now - v.LastPunchSent >= P2pKeepAlive)
                                    {
                                        v.LastPunchSent = now;
                                        p2pPings.Add(new KeyValuePair<IPEndPoint, byte[]>(
                                            v.PeerActiveEndpoint,
                                            BuildP2pPayload(v.Token, ROLE_VIEWER, P2P_FLAG_VERIFIED)));
                                    }
                                }
                                else if (v.PeerExtEndpoint != null || v.PeerLocalEndpoint != null)
                                {
                                    var punchInterval = v.PunchBurstRemaining > 0 ? P2pPunchInterval : P2pRetryInterval;
                                    if (now - v.LastPunchSent >= punchInterval)
                                    {
                                        v.LastPunchSent = now;
                                        if (v.PunchBurstRemaining > 0)
                                            v.PunchBurstRemaining--;
                                        byte flags = (v.LastP2pRx != DateTime.MinValue && now - v.LastP2pRx < P2pStale)
                                            ? P2P_FLAG_VERIFIED
                                            : P2P_FLAG_NONE;
                                        AddPunchTargets(p2pPings, v.Token, ROLE_VIEWER, flags,
                                            v.PeerExtEndpoint, v.PeerLocalEndpoint, v.PeerActiveEndpoint);
                                    }
                                }

                                // P2P 가 성립했거나 초기 유예(450ms)가 지났으면 피드백 전송 (P2P → 직통, 아니면 Front 중계)
                                bool readyToFeedback = v.P2pActive ||
                                    (acked && (v.LastData != DateTime.MinValue || now - v.CreatedAt >= P2pStartGrace));
                                if (readyToFeedback && now - v.LastFeedback >= FeedbackInterval)
                                {
                                    v.LastFeedback = now;
                                    bool receiving = now - v.LastData < ViewerActiveWindow;
                                    ctrls.Add(new KeyValuePair<ulong, byte>(v.Token, receiving ? CTRL_RECEIVING : CTRL_READY));
                                }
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
                        SendPacketToFront(UDP_REG, BuildRegPayload(r.Key, r.Value));
                    foreach (var ping in p2pPings)
                        SendPacketTo(ping.Key, UDP_P2P_PING, ping.Value);
                    foreach (var c in ctrls)
                        SendCtrl(c.Key, c.Value);
                    if (nacks != null)
                        foreach (var nk in nacks)
                            SendCtrlPacket(nk);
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
        void ReceiveLoop()
        {
            var buf = new byte[65536];
            EndPoint from = new IPEndPoint(IPAddress.Any, 0);
            while (!disposed)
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
                    if (e.SocketErrorCode != SocketError.TimedOut &&
                        e.SocketErrorCode != SocketError.ConnectionReset &&
                        e.SocketErrorCode != SocketError.HostUnreachable &&
                        e.SocketErrorCode != SocketError.NetworkUnreachable)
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
                    Handle(buf, n, from as IPEndPoint);
                }
                catch (Exception)
                {
                }
            }
        }

        void Handle(byte[] buf, int n, IPEndPoint fromEp)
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

                case UDP_PEER_INFO:     // Front → 앱: 홀펀칭용 상대 주소 전달
                {
                    if (n < p + 21 || !IsFrontEndPoint(token, fromEp))
                        return;
                    byte peerRole = buf[p + 8];
                    var extEp = ParseEndpoint(buf, p + 9);
                    var localEp = ParseEndpoint(buf, p + 15);
                    if (extEp == null && localEp == null)
                        return;

                    var immediatePings = new List<KeyValuePair<IPEndPoint, byte[]>>();
                    lock (sync)
                    {
                        if (peerRole == ROLE_VIEWER)
                        {
                            if (senders.TryGetValue(token, out var s) && !DirectServer.HasPeer(s.Viewer))
                            {
                                bool changed = !EndpointsEqual(s.PeerExtEndpoint, extEp) || !EndpointsEqual(s.PeerLocalEndpoint, localEp);
                                s.PeerExtEndpoint = extEp;
                                s.PeerLocalEndpoint = localEp;
                                if (changed || !s.P2pActive)
                                {
                                    s.PunchBurstRemaining = Math.Max(s.PunchBurstRemaining, P2pPunchBurstCount);
                                    s.LastPunchSent = now;
                                    byte flags = (s.LastP2pRx != DateTime.MinValue && now - s.LastP2pRx < P2pStale)
                                        ? P2P_FLAG_VERIFIED
                                        : P2P_FLAG_NONE;
                                    AddPunchTargets(immediatePings, token, ROLE_CAMERA, flags, extEp, localEp, s.PeerActiveEndpoint);
                                }
                            }
                        }
                        else if (peerRole == ROLE_CAMERA && viewer != null && viewer.Token == token && !directActive())
                        {
                            bool changed = !EndpointsEqual(viewer.PeerExtEndpoint, extEp) || !EndpointsEqual(viewer.PeerLocalEndpoint, localEp);
                            viewer.PeerExtEndpoint = extEp;
                            viewer.PeerLocalEndpoint = localEp;
                            if (changed || !viewer.P2pActive)
                            {
                                viewer.PunchBurstRemaining = Math.Max(viewer.PunchBurstRemaining, P2pPunchBurstCount);
                                viewer.LastPunchSent = now;
                                byte flags = (viewer.LastP2pRx != DateTime.MinValue && now - viewer.LastP2pRx < P2pStale)
                                    ? P2P_FLAG_VERIFIED
                                    : P2P_FLAG_NONE;
                                AddPunchTargets(immediatePings, token, ROLE_VIEWER, flags, extEp, localEp, viewer.PeerActiveEndpoint);
                            }
                        }
                    }
                    foreach (var ping in immediatePings)
                        SendPacketTo(ping.Key, UDP_P2P_PING, ping.Value);
                    break;
                }

                case UDP_P2P_PING:      // 앱 ↔ 앱 직통 홀펀칭/킵얼라이브 요청
                {
                    if (n < p + 10 || fromEp == null || IsFrontEndPoint(token, fromEp))
                        return;
                    byte senderRole = buf[p + 8];
                    byte flags = buf[p + 9];
                    var peerEp = new IPEndPoint(fromEp.Address, fromEp.Port);

                    byte[] pongPayload = null;
                    bool sendViewerCtrl = false;
                    byte viewerCtrlType = 0;

                    lock (sync)
                    {
                        if (senderRole == ROLE_VIEWER)
                        {
                            if (!senders.TryGetValue(token, out var s) || DirectServer.HasPeer(s.Viewer))
                                return;
                            s.PeerActiveEndpoint = peerEp;
                            s.LastP2pRx = now;
                            if ((flags & P2P_FLAG_VERIFIED) != 0)
                            {
                                s.P2pActive = true;
                                s.PunchBurstRemaining = 0;
                                p2pSenderEndpoints[token] = peerEp;
                            }
                            pongPayload = BuildP2pPayload(token, ROLE_CAMERA, P2P_FLAG_VERIFIED);
                        }
                        else if (senderRole == ROLE_CAMERA)
                        {
                            if (viewer == null || viewer.Token != token || directActive())
                                return;
                            bool wasActive = viewer.P2pActive;
                            viewer.PeerActiveEndpoint = peerEp;
                            viewer.LastP2pRx = now;
                            if ((flags & P2P_FLAG_VERIFIED) != 0)
                            {
                                viewer.P2pActive = true;
                                viewer.PunchBurstRemaining = 0;
                                if (!wasActive)
                                {
                                    viewer.LastFeedback = now;
                                    sendViewerCtrl = true;
                                    viewerCtrlType = now - viewer.LastData < ViewerActiveWindow ? CTRL_RECEIVING : CTRL_READY;
                                }
                            }
                            pongPayload = BuildP2pPayload(token, ROLE_VIEWER, P2P_FLAG_VERIFIED);
                        }
                    }

                    if (pongPayload != null)
                        SendPacketTo(peerEp, UDP_P2P_PONG, pongPayload);
                    if (sendViewerCtrl)
                        SendPacketTo(peerEp, UDP_CTRL, TokenRole(token, viewerCtrlType));
                    break;
                }

                case UDP_P2P_PONG:      // 앱 ↔ 앱 직통 홀펀칭 응답 (양방향 성립 확인)
                {
                    if (n < p + 10 || fromEp == null || IsFrontEndPoint(token, fromEp))
                        return;
                    byte senderRole = buf[p + 8];
                    byte flags = buf[p + 9];
                    var peerEp = new IPEndPoint(fromEp.Address, fromEp.Port);

                    byte[] ackPong = null;
                    bool sendViewerCtrl = false;
                    byte viewerCtrlType = 0;

                    lock (sync)
                    {
                        if (senderRole == ROLE_VIEWER)
                        {
                            if (!senders.TryGetValue(token, out var s) || DirectServer.HasPeer(s.Viewer))
                                return;
                            s.PeerActiveEndpoint = peerEp;
                            s.LastP2pRx = now;
                            s.P2pActive = true;
                            s.PunchBurstRemaining = 0;
                            p2pSenderEndpoints[token] = peerEp;
                            if (flags == P2P_FLAG_VERIFIED)
                                ackPong = BuildP2pPayload(token, ROLE_CAMERA, P2P_FLAG_ACK);
                        }
                        else if (senderRole == ROLE_CAMERA)
                        {
                            if (viewer == null || viewer.Token != token || directActive())
                                return;
                            bool wasActive = viewer.P2pActive;
                            viewer.PeerActiveEndpoint = peerEp;
                            viewer.LastP2pRx = now;
                            viewer.P2pActive = true;
                            viewer.PunchBurstRemaining = 0;
                            if (flags == P2P_FLAG_VERIFIED)
                                ackPong = BuildP2pPayload(token, ROLE_VIEWER, P2P_FLAG_ACK);
                            if (!wasActive)
                            {
                                viewer.LastFeedback = now;
                                sendViewerCtrl = true;
                                viewerCtrlType = now - viewer.LastData < ViewerActiveWindow ? CTRL_RECEIVING : CTRL_READY;
                            }
                        }
                    }

                    if (ackPong != null)
                        SendPacketTo(peerEp, UDP_P2P_PONG, ackPong);
                    if (sendViewerCtrl)
                        SendPacketTo(peerEp, UDP_CTRL, TokenRole(token, viewerCtrlType));
                    break;
                }

                case UDP_CTRL:      // 카메라가 받음 (P2P 직통 또는 Front 중계)
                {
                    if (n < p + 9)
                        return;
                    byte type = buf[p + 8];
                    if (type == CTRL_NACK)
                    {
                        HandleNack(token, buf, p, n, fromEp);
                        return;
                    }
                    bool isDirect = fromEp != null && !IsFrontEndPoint(token, fromEp);
                    bool needKey = false;
                    lock (sync)
                    {
                        Sender s;
                        if (!senders.TryGetValue(token, out s))
                            return;
                        if (isDirect)
                        {
                            var peerEp = new IPEndPoint(fromEp.Address, fromEp.Port);
                            s.LastP2pRx = now;
                            if (s.P2pActive)
                            {
                                s.PeerActiveEndpoint = peerEp;
                                p2pSenderEndpoints[token] = peerEp;
                            }
                        }
                        if (type == CTRL_READY)
                        {
                            if (!s.Sending && now >= s.RetryAfter)
                            {
                                s.Sending = true;
                                s.SendStart = now;
                                UpdateActiveSenderCountLocked();
                                needKey = true;     // UDP 첫 화면을 키프레임부터
                            }
                        }
                        else if (type == CTRL_RECEIVING)
                        {
                            s.LastReceiving = now;
                            if (!s.Sending && now >= s.RetryAfter)
                            {
                                s.Sending = true;
                                s.SendStart = now;
                                UpdateActiveSenderCountLocked();
                                needKey = true;
                            }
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

                case UDP_DATA:      // 시청자가 받음 (P2P 직통 또는 Front 중계)
                {
                    if (n < p + FragHeaderSize)
                        return;
                    uint seq = BitConverter.ToUInt32(buf, p + 8);
                    int index = BitConverter.ToUInt16(buf, p + 12);
                    int count = BitConverter.ToUInt16(buf, p + 14);
                    int len = n - (p + FragHeaderSize);
                    if (count == 0 || index >= count || len < 0)
                        return;

                    bool isDirect = fromEp != null && !IsFrontEndPoint(token, fromEp);
                    List<byte[]> deliver;
                    bool keyReq;
                    lock (sync)
                    {
                        var v = viewer;
                        if (v == null || v.Token != token)
                            return;
                        v.LastData = now;
                        if (isDirect)
                        {
                            v.LastDirectData = now;
                            v.LastP2pRx = now;
                            if (!v.P2pActive && !directActive())
                            {
                                v.PeerActiveEndpoint = new IPEndPoint(fromEp.Address, fromEp.Port);
                                v.P2pActive = true;
                                v.PunchBurstRemaining = 0;
                            }
                        }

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
        List<byte[]> CollectNacksLocked(Viewer v, DateTime now)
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

        byte[] BuildNack(ulong token, uint seq, List<ushort> idx)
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
        List<byte[]> DrainLocked(Viewer v, DateTime now, out bool keyReq)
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
        void Deliver(List<byte[]> frames)
        {
            if (frames == null)
                return;
            byte[] cryptoKey;
            lock (sync)
                cryptoKey = viewer?.CryptoKey;

            foreach (var bytes in frames)
            {
                if (!MediaCrypto.TryDecrypt(cryptoKey, bytes, out byte[] plain))
                    continue;

                AV_FRAME_RES res;
                try { res = AV_FRAME_RES.Parser.ParseFrom(plain); }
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
                if (directActive())
                    continue;
                onFrame(res);
            }
        }
    }
}
