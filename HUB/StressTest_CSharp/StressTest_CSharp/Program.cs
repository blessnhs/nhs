using System;
using System.Diagnostics;
using System.Net.Sockets;
using System.Threading;
using System.Threading.Tasks;

namespace TcpStressTester
{
    internal class Program
    {
        // =====================================================================
        // [테스트 설정 영역] 서버 환경에 맞게 수정하세요.
        // =====================================================================
        private const string ServerIp = "127.0.0.1";
        private const int ServerPort = 20000;

        private const int ConcurrentWorkers = 50;      // 동시 접속/재접속을 반복할 워커 수
        private const int TestDurationSeconds = 60 * 2;    // 총 테스트 진행 시간 (초)
        private const int PacketsPerSession = 200;       // 1회 접속당 보낼 패킷 수 (1이면 전송 즉시 종료 후 재접속)

        // 패킷 크기 설정 (10 ~ 700 byte 범위)
        // true : 전체 패킷 크기(헤더 21B 포함)를 21 ~ 700 byte로 생성 (헤더 손상 방지)
        // false: 전체 패킷 크기를 정확히 10 ~ 700 byte로 생성 (21B 미만일 경우 잘린 헤더 전송 테스트용)
        private const bool EnsureFullHeader = true;
        private const int MinPacketSize = 10;
        private const int MaxPacketSize = 700;

        // 테스트용 프로토콜 번호
        private const ushort TestMainProtocol = 1;
        private const ushort TestSubProtocol = 100;

        // =====================================================================
        // [통계 카운터]
        // =====================================================================
        private static long _totalConnectSuccess = 0;
        private static long _totalConnectFail = 0;
        private static long _totalPacketsSent = 0;
        private static long _totalBytesSent = 0;
        private static long _totalSendErrors = 0;

        private const int TcpPacketHeaderSize = 21; // 4 + 2 + 2 + 4 + 1 + 8

        static async Task Main(string[] args)
        {
            Console.WriteLine($"=== TCP 접속/전송/종료 반복 스트레스 테스트 시작 ===");
            Console.WriteLine($"대상 서버: {ServerIp}:{ServerPort} | 동시 워커: {ConcurrentWorkers}개 | 시간: {TestDurationSeconds}초");
            Console.WriteLine($"패킷 크기 범위: {(EnsureFullHeader ? Math.Max(MinPacketSize, TcpPacketHeaderSize) : MinPacketSize)} ~ {MaxPacketSize} Bytes\n");

            using var cts = new CancellationTokenSource(TimeSpan.FromSeconds(TestDurationSeconds));

            // 1. 실시간 통계 출력 태스크 시작
            Task monitorTask = MonitorLoopAsync(cts.Token);

            // 2. 다중 워커 태스크 실행
            Task[] workers = new Task[ConcurrentWorkers];
            for (int i = 0; i < ConcurrentWorkers; i++)
            {
                int workerId = i;
                workers[i] = Task.Run(() => WorkerLoopAsync(workerId, cts.Token));
            }

            await Task.WhenAll(workers);
            await monitorTask;

            Console.WriteLine("\n=== 최종 테스트 결과 ===");
            Console.WriteLine($"접속 성공: {_totalConnectSuccess:N0} 회 | 접속 실패: {_totalConnectFail:N0} 회");
            Console.WriteLine($"전송 패킷: {_totalPacketsSent:N0} 개 | 전송 바이트: {_totalBytesSent:N0} Bytes");
            Console.WriteLine($"전송 에러: {_totalSendErrors:N0} 회");
        }

        private static async Task WorkerLoopAsync(int workerId, CancellationToken token)
        {
            // 스레드 안전하고 빠른 Random.Shared 사용 (.NET 6+)
            Random rng = Random.Shared;
            uint sequence = 0;

            // 재사용 가능한 최대 버퍼 할당 (GC 부하 최소화)
            byte[] sendBuffer = new byte[MaxPacketSize];
            byte[] dummyPayload = new byte[MaxPacketSize];
            rng.NextBytes(dummyPayload); // 더미 페이로드 1회 채움

            int effectiveMinSize = EnsureFullHeader ? Math.Max(MinPacketSize, TcpPacketHeaderSize) : MinPacketSize;

            while (!token.IsCancellationRequested)
            {
                Socket? socket = null;
                try
                {
                    // 1. 소켓 생성 및 TCP 옵션 설정
                    socket = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp);
                    socket.NoDelay = true; // Nagle 알고리즘 비활성화 (즉시 전송)

                    // TIME_WAIT 고갈 방지를 위해 Linger(0) 설정 시 RST로 즉시 소켓 정리 가능
                    // (서버의 정상 FIN 종료 처리 테스트가 목적이라면 아래 줄을 주석 처리하세요)
                    socket.LingerState = new LingerOption(true, 0);

                    // 2. 서버 접속
                    await socket.ConnectAsync(ServerIp, ServerPort, token);
                    Interlocked.Increment(ref _totalConnectSuccess);

                    // 3. 랜덤 크기 패킷 조립 및 전송
                    for (int p = 0; p < PacketsPerSession; p++)
                    {
                        int targetTotalSize = rng.Next(effectiveMinSize, MaxPacketSize + 1);
                        int payloadSize = Math.Max(0, targetTotalSize - TcpPacketHeaderSize);

                        sequence++;
                        int packetLength = BuildTcpPacketInPlace(
                            sendBuffer,
                            mainProtocol: TestMainProtocol,
                            subProtocol: TestSubProtocol,
                            sequence: sequence,
                            compressFlag: 0,
                            payload: dummyPayload,
                            payloadSize: (uint)payloadSize,
                            reserve2: DateTimeOffset.UtcNow.ToUnixTimeMilliseconds()
                        );

                        // 만약 EnsureFullHeader == false이고 targetTotalSize < 21인 경우 그 길이만큼만 자름
                        int bytesToSend = Math.Min(targetTotalSize, packetLength);

                        // 부분 전송(Partial Send) 없이 요청한 바이트가 모두 나갈 때까지 전송
                        int totalSent = 0;
                        while (totalSent < bytesToSend)
                        {
                            int sent = await socket.SendAsync(
                                new ArraySegment<byte>(sendBuffer, totalSent, bytesToSend - totalSent),
                                SocketFlags.None,
                                token
                            );

                            if (sent <= 0)
                                throw new SocketException((int)SocketError.ConnectionReset);

                            totalSent += sent;
                        }

                        Interlocked.Increment(ref _totalPacketsSent);
                        Interlocked.Add(ref _totalBytesSent, bytesToSend);
                    }

                    // 4. 정상 종료 시퀀스 (LingerState 미사용 시 FIN 패킷 전송)
                    try { socket.Shutdown(SocketShutdown.Both); } catch { }
                }
                catch (OperationCanceledException)
                {
                    break;
                }
                catch (SocketException)
                {
                    // Connect 실패 또는 Send 중 서버 측 강제 종료
                    Interlocked.Increment(ref _totalConnectFail);
                    // 서버가 과부하일 때 CPU 100% 스핀 방지를 위한 짧은 백오프
                    try { await Task.Delay(5, token); } catch { break; }
                }
                catch (Exception)
                {
                    Interlocked.Increment(ref _totalSendErrors);
                }
                finally
                {
                    // 5. 소켓 닫기 (루프 처음으로 돌아가 즉시 재접속 반복)
                    socket?.Close();
                    socket?.Dispose();
                }
            }
        }

        /// <summary>
        /// C++ BuildTcpPacket과 동일한 21바이트 헤더 구조로 패킷을 조립합니다.
        /// </summary>
        private static int BuildTcpPacketInPlace(
            byte[] destBuffer,
            ushort mainProtocol,
            ushort subProtocol,
            uint sequence,
            byte compressFlag,
            byte[] payload,
            uint payloadSize,
            long reserve2)
        {
            uint packetLength = (uint)(TcpPacketHeaderSize + payloadSize);
            int offset = 0;

            // 1. PacketLength (DWORD - 4 bytes)
            BitConverter.TryWriteBytes(destBuffer.AsSpan(offset, 4), packetLength);
            offset += 4;

            // 2. MainProtocol (WORD - 2 bytes)
            BitConverter.TryWriteBytes(destBuffer.AsSpan(offset, 2), mainProtocol);
            offset += 2;

            // 3. SubProtocol (WORD - 2 bytes)
            BitConverter.TryWriteBytes(destBuffer.AsSpan(offset, 2), subProtocol);
            offset += 2;

            // 4. Sequence (DWORD - 4 bytes)
            BitConverter.TryWriteBytes(destBuffer.AsSpan(offset, 4), sequence);
            offset += 4;

            // 5. CompressFlag (BYTE - 1 byte)
            destBuffer[offset] = compressFlag;
            offset += 1;

            // 6. Reserve2 (long long - 8 bytes)
            BitConverter.TryWriteBytes(destBuffer.AsSpan(offset, 8), reserve2);
            offset += 8;

            // 7. Payload 복사
            if (payloadSize > 0)
            {
                Buffer.BlockCopy(payload, 0, destBuffer, offset, (int)payloadSize);
                offset += (int)payloadSize;
            }

            return offset;
        }

        private static async Task MonitorLoopAsync(CancellationToken token)
        {
            long prevConnects = 0;
            long prevPackets = 0;
            var sw = Stopwatch.StartNew();

            while (!token.IsCancellationRequested)
            {
                try
                {
                    await Task.Delay(1000, token);
                }
                catch (OperationCanceledException)
                {
                    break;
                }

                long currConnects = Interlocked.Read(ref _totalConnectSuccess);
                long currPackets = Interlocked.Read(ref _totalPacketsSent);
                long currFails = Interlocked.Read(ref _totalConnectFail);

                long cps = currConnects - prevConnects; // 초당 접속/종료 사이클 수
                long pps = currPackets - prevPackets;   // 초당 패킷 전송 수

                prevConnects = currConnects;
                prevPackets = currPackets;

                Console.WriteLine($"[{sw.Elapsed.TotalSeconds,5:F1}s] CPS(접속/초): {cps,6:N0} | PPS(전송/초): {pps,6:N0} | 누적성공: {currConnects,8:N0} | 실패: {currFails,5:N0}");
            }
        }
    }
}