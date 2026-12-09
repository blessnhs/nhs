using Google.Protobuf;
using System;
using System.Collections.Generic;
using System.IO;
using System.Net;
using System.Net.Sockets;
using System.Text;
using System.Threading;
using System.Threading.Tasks;
using DependencyHelper;
using Microsoft.Maui.ApplicationModel;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Devices;
using Microsoft.Maui.Storage;

namespace CCA
{
    // =====================================================================
    // CCA 전역 에러 리포터 (ID_PKT_QNA_REQ 로 서버 전송)
    //
    //  - HUB 의 HUB_PACKET_NOLOGIN(QNA_REQ) 는 비로그인 상태에서도 MongoDB QNS 컬렉션에 저장하며
    //    UTF-8 길이 2048 바이트 초과 메시지는 무시하므로, 안전하게 1900 바이트 이하로 잘라 전송한다.
    //  - 메인 소켓이 연결되어 있으면 즉시 NetProcess.SendQNS 로 전송.
    //  - 오프라인/로그인 전 에러(구글 로그인 실패 등)는 디스크 큐에 저장한 뒤
    //    백그라운드 일회성 TCP 전송을 시도하고, 실패 시 다음 서버 접속/로그인 때 자동 재전송한다.
    //  - 앱 크래시(UnhandledException)는 즉시 디스크에 남기고 다음 실행 시 서버로 전송한다.
    // =====================================================================
    public static class ErrorReporter
    {
        const int MaxUtf8Bytes = 1900;          // HUB 제한(2048B) - "'"→"''" 치환 여유
        const int MaxPendingItems = 20;
        const int DedupSeconds = 60;
        const int MaxReportsPerMinute = 10;

        static readonly object sync = new object();
        static readonly Dictionary<string, long> recentKeys = new Dictionary<string, long>();
        static readonly Queue<long> recentBurst = new Queue<long>();

        static int handlersInstalled;
        static int flushing;
        static int oneShotSending;

        static string PendingFilePath => Path.Combine(FileSystem.AppDataDirectory, "pending_error_reports.txt");

        /// 전역 미처리 예외 훅 등록 (앱 시작 시 1회)
        public static void InstallGlobalHandlers()
        {
            if (Interlocked.Exchange(ref handlersInstalled, 1) != 0)
                return;

            AppDomain.CurrentDomain.UnhandledException += (s, e) =>
            {
                if (e.ExceptionObject is Exception ex)
                    Report("Unhandled", ex, isFatal: true);
                else if (e.ExceptionObject != null)
                    Report("Unhandled", e.ExceptionObject.ToString(), isFatal: true);
            };

            TaskScheduler.UnobservedTaskException += (s, e) =>
            {
                if (e.Exception != null)
                    Report("UnobservedTask", e.Exception);
            };
        }

        public static void Report(string category, Exception ex, string extra = null, bool isFatal = false)
        {
            if (ex == null)
                return;
            try
            {
                var detail = new StringBuilder();
                if (!string.IsNullOrWhiteSpace(extra))
                    detail.Append(extra.Trim()).Append(" | ");

                var baseEx = ex is AggregateException agg && agg.InnerExceptions.Count == 1
                    ? agg.InnerExceptions[0]
                    : ex;

                detail.Append(baseEx.GetType().Name).Append(": ").Append(OneLine(baseEx.Message));
                if (baseEx.InnerException != null)
                {
                    detail.Append(" -> ")
                        .Append(baseEx.InnerException.GetType().Name)
                        .Append(": ")
                        .Append(OneLine(baseEx.InnerException.Message));
                }

                string sig = $"{category}|{baseEx.GetType().Name}|{OneLine(baseEx.Message)}";
                if (!string.IsNullOrWhiteSpace(baseEx.StackTrace))
                    detail.Append('\n').Append(CompactStack(baseEx.StackTrace));

                ReportInternal(category, sig, detail.ToString(), isFatal);
            }
            catch
            {
            }
        }

        public static void Report(string category, string message, bool isFatal = false)
        {
            if (string.IsNullOrWhiteSpace(message))
                return;
            try
            {
                string trimmed = message.Trim();
                string sig = $"{category}|{OneLine(trimmed)}";
                ReportInternal(category, sig, trimmed, isFatal);
            }
            catch
            {
            }
        }

        /// 메인 TCP 연결 / 로그인 성공 시 디스크에 대기 중인(오프라인/이전 크래시) 에러 리포트를 서버로 전송
        public static void FlushPending()
        {
            if (NetProcess.client?.socket?.Connected != true)
                return;
            if (Interlocked.CompareExchange(ref flushing, 1, 0) != 0)
                return;

            Task.Run(() =>
            {
                try
                {
                    var items = DequeueAllPending();
                    if (items.Count == 0)
                        return;

                    var remaining = new List<string>();
                    foreach (var item in items)
                    {
                        if (NetProcess.client?.socket?.Connected == true && NetProcess.SendQNS(item))
                        {
                            Thread.Sleep(120);
                        }
                        else
                        {
                            remaining.Add(item);
                        }
                    }

                    if (remaining.Count > 0)
                        RequeuePending(remaining);
                }
                catch
                {
                }
                finally
                {
                    Interlocked.Exchange(ref flushing, 0);
                }
            });
        }

        static void ReportInternal(string category, string signature, string detail, bool isFatal)
        {
            long now = Environment.TickCount64;
            if (!isFatal && !AllowSend(signature, now))
                return;

            string payload = FormatPayload(category, detail);
            System.Diagnostics.Trace.TraceError(payload);

            // 치명적 크래시는 네트워크 대기 없이 즉시 디스크에 저장 (다음 실행 시 자동 전송)
            if (isFatal)
            {
                AppendPending(payload);
                return;
            }

            if (NetProcess.client?.socket?.Connected == true)
            {
                if (NetProcess.SendQNS(payload))
                    return;
            }

            // 아직 서버 미연결(예: 로그인 전 구글 로그인 에러 등) → 디스크에 보관 + 일회성 비로그인 전송 시도
            AppendPending(payload);
            TryOneShotFlushUnauthenticated();
        }

        static bool AllowSend(string signature, long nowMs)
        {
            lock (sync)
            {
                long dedupWindowMs = DedupSeconds * 1000L;
                if (recentKeys.TryGetValue(signature, out long lastMs) && nowMs - lastMs < dedupWindowMs)
                    return false;

                while (recentBurst.Count > 0 && nowMs - recentBurst.Peek() >= 60_000L)
                    recentBurst.Dequeue();

                if (recentBurst.Count >= MaxReportsPerMinute)
                    return false;

                if (recentKeys.Count > 128)
                {
                    var expired = new List<string>();
                    foreach (var kv in recentKeys)
                        if (nowMs - kv.Value >= dedupWindowMs)
                            expired.Add(kv.Key);
                    foreach (var k in expired)
                        recentKeys.Remove(k);
                }

                recentKeys[signature] = nowMs;
                recentBurst.Enqueue(nowMs);
                return true;
            }
        }

        static string FormatPayload(string category, string detail)
        {
            string model = SafeGet(() => DeviceInfo.Model, "?");
            string os = SafeGet(() => DeviceInfo.VersionString, "?");
            string ver = SafeGet(() => AppInfo.VersionString, "?");
            string user = !string.IsNullOrWhiteSpace(User.EMail)
                ? User.EMail
                : SafeGet(() => DependencyService.Get<MethodExt>()?.MachineId(), "");
            if (string.IsNullOrWhiteSpace(user))
                user = "guest";

            string cat = string.IsNullOrWhiteSpace(category) ? "Error" : category;
            string header = $"[CCA_ERR] {DateTime.Now:yyyy-MM-dd HH:mm:ss} | {model} (Android {os}) | v{ver} | {user} | [{cat}] ";
            string full = header + detail;
            return TruncateForServer(full);
        }

        /// HUB QNA_REQ(최대 2048 UTF-8 바이트, "'" → "''" 치환 포함)에 맞게 안전하게 자른다
        public static string TruncateForServer(string text)
        {
            if (string.IsNullOrEmpty(text))
                return "";

            // 단일 인용부호는 HUB 에서 '' 로 2배 확장되므로 여유를 포함해 계산
            int budget = MaxUtf8Bytes;
            int used = 0;
            int lastSafeIndex = 0;

            for (int i = 0; i < text.Length;)
            {
                int charLen = char.IsHighSurrogate(text[i]) && i + 1 < text.Length && char.IsLowSurrogate(text[i + 1]) ? 2 : 1;
                int bytes = Encoding.UTF8.GetByteCount(text, i, charLen);
                if (charLen == 1 && text[i] == '\'')
                    bytes += 1;

                if (used + bytes > budget)
                    return text.Substring(0, lastSafeIndex) + "...";

                used += bytes;
                i += charLen;
                lastSafeIndex = i;
            }

            return text;
        }

        static string OneLine(string s)
        {
            if (string.IsNullOrEmpty(s))
                return "";
            return s.Replace('\r', ' ').Replace('\n', ' ').Trim();
        }

        static string CompactStack(string stack)
        {
            var lines = stack.Split(new[] { '\r', '\n' }, StringSplitOptions.RemoveEmptyEntries);
            var sb = new StringBuilder();
            int kept = 0;
            foreach (var raw in lines)
            {
                string line = raw.Trim();
                if (line.Length == 0)
                    continue;
                if (kept > 0)
                    sb.Append('\n');
                sb.Append(line);
                if (++kept >= 10)
                    break;
            }
            return sb.ToString();
        }

        static string SafeGet(Func<string> getter, string fallback)
        {
            try
            {
                var v = getter();
                return string.IsNullOrEmpty(v) ? fallback : v;
            }
            catch
            {
                return fallback;
            }
        }

        static void AppendPending(string payload)
        {
            lock (sync)
            {
                try
                {
                    string path = PendingFilePath;
                    var lines = File.Exists(path) ? new List<string>(File.ReadAllLines(path)) : new List<string>();
                    lines.Add(Convert.ToBase64String(Encoding.UTF8.GetBytes(payload)));
                    while (lines.Count > MaxPendingItems)
                        lines.RemoveAt(0);
                    File.WriteAllLines(path, lines);
                }
                catch
                {
                }
            }
        }

        static List<string> DequeueAllPending()
        {
            lock (sync)
            {
                var result = new List<string>();
                try
                {
                    string path = PendingFilePath;
                    if (!File.Exists(path))
                        return result;
                    var lines = File.ReadAllLines(path);
                    File.Delete(path);
                    foreach (var line in lines)
                    {
                        if (string.IsNullOrWhiteSpace(line))
                            continue;
                        try
                        {
                            result.Add(Encoding.UTF8.GetString(Convert.FromBase64String(line.Trim())));
                        }
                        catch
                        {
                        }
                    }
                }
                catch
                {
                }
                return result;
            }
        }

        static void RequeuePending(List<string> items)
        {
            lock (sync)
            {
                try
                {
                    string path = PendingFilePath;
                    var lines = File.Exists(path) ? new List<string>(File.ReadAllLines(path)) : new List<string>();
                    var merged = new List<string>(items.Count + lines.Count);
                    foreach (var item in items)
                        merged.Add(Convert.ToBase64String(Encoding.UTF8.GetBytes(item)));
                    merged.AddRange(lines);
                    while (merged.Count > MaxPendingItems)
                        merged.RemoveAt(0);
                    File.WriteAllLines(path, merged);
                }
                catch
                {
                }
            }
        }

        /// 로그인 전(메인 소켓 미연결) 발생한 에러도 HUB_PACKET_NOLOGIN(QNA_REQ) 로 즉시 전송 시도
        static void TryOneShotFlushUnauthenticated()
        {
            if (Interlocked.CompareExchange(ref oneShotSending, 1, 0) != 0)
                return;

            Task.Run(() =>
            {
                try
                {
                    if (NetProcess.client?.socket?.Connected == true)
                    {
                        FlushPending();
                        return;
                    }

                    var items = DequeueAllPending();
                    if (items.Count == 0)
                        return;

                    var remaining = new List<string>(items);
                    try
                    {
                        var addresses = Dns.GetHostAddresses(NetProcess.ServerHost, AddressFamily.InterNetwork);
                        if (addresses.Length == 0)
                            return;

                        using var sock = new Socket(AddressFamily.InterNetwork, SocketType.Stream, ProtocolType.Tcp)
                        {
                            SendTimeout = 2000,
                            NoDelay = true
                        };
                        using var timeout = new CancellationTokenSource(TimeSpan.FromSeconds(2));
                        sock.ConnectAsync(new IPEndPoint(addresses[0], NetProcess.ServerPort), timeout.Token)
                            .AsTask().GetAwaiter().GetResult();

                        remaining.Clear();
                        bool failed = false;
                        foreach (var item in items)
                        {
                            if (failed)
                            {
                                remaining.Add(item);
                                continue;
                            }
                            try
                            {
                                var msg = new QNA_REQ { VarMessage = TruncateForServer(item) };
                                var bytes = msg.ToByteArray();
                                var frame = Client.BuildPacketFrame((int)PROTOCOL.IdPktQnaReq, bytes, bytes.Length, allowCompress: true);
                                int sent = 0;
                                while (sent < frame.Length)
                                {
                                    int n = sock.Send(frame, sent, frame.Length - sent, SocketFlags.None);
                                    if (n <= 0)
                                        throw new IOException("Socket closed");
                                    sent += n;
                                }
                                Thread.Sleep(80);
                            }
                            catch
                            {
                                failed = true;
                                remaining.Add(item);
                            }
                        }

                        try { sock.Shutdown(SocketShutdown.Send); } catch { }
                    }
                    finally
                    {
                        if (remaining.Count > 0)
                            RequeuePending(remaining);
                    }
                }
                catch
                {
                    // 실패하면 다음 메인 연결 시 FlushPending() 이 재전송하도록 유지
                }
                finally
                {
                    Interlocked.Exchange(ref oneShotSending, 0);
                }
            });
        }
    }
}
