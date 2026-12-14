using System.Collections.Concurrent;
using System.Collections.Generic;
using System.Linq;
using Google.Protobuf;
using Microsoft.Maui.Controls;

namespace Antioch;

internal sealed class RoomCallPage : ContentPage
{
    private sealed class Peer
    {
        public readonly ConcurrentQueue<AV_FRAME_RES> Frames = new();
        public DirectViewer Direct { get; }
        public UdpLink Udp { get; }
        public volatile byte[] ReceiveKey;
        public volatile byte[] SendKey;

        public Peer()
        {
            Direct = new DirectViewer(Enqueue);
            Udp = new UdpLink(() => Direct.Active, Enqueue);
        }

        public void Enqueue(AV_FRAME_RES frame)
        {
            while (Frames.Count >= 48 && Frames.TryDequeue(out _)) { }
            Frames.Enqueue(frame);
        }

        public void Close()
        {
            Direct.Close();
            Udp.Dispose();
            Frames.Clear();
        }
    }

    private sealed class ParticipantTile : Grid
    {
        private static readonly Color Idle = Color.FromArgb("#323843");
        private static readonly Color Speaking = Color.FromArgb("#B5F477");
        private long lastVoiceAt = -1000;
        private bool highlighted;

        public ParticipantTile(Microsoft.Maui.Controls.View surface, string name)
        {
            Padding = 2;
            BackgroundColor = Idle;
            var content = new Grid { BackgroundColor = Colors.Black, IsClippedToBounds = true };
            content.Children.Add(surface);
            content.Children.Add(new Label
            {
                Text = string.IsNullOrWhiteSpace(name) ? "참가자" : name,
                TextColor = Colors.White, BackgroundColor = Color.FromArgb("#B3000000"),
                HorizontalOptions = LayoutOptions.Start, VerticalOptions = LayoutOptions.End,
                FontSize = 11, LineBreakMode = LineBreakMode.TailTruncation,
                Padding = new Thickness(5, 3)
            });
            Children.Add(content);
        }

        public void ObservePcm(byte[] pcm, int length)
        {
            // Android microphone and AAC decoder output signed, little-endian PCM16.
            double sumSquares = 0;
            int sampleCount = length / 2;
            for (int i = 0; i < sampleCount * 2; i += 2)
            {
                int sample = unchecked((short)(pcm[i] | (pcm[i + 1] << 8)));
                sumSquares += sample * sample;
            }

            // Roughly -40 dBFS. Keep brief pauses from flashing the outline.
            if (sampleCount > 0 && sumSquares >= sampleCount * 328d * 328d)
                System.Threading.Interlocked.Exchange(ref lastVoiceAt, Environment.TickCount64);
        }

        public void RefreshVoice(bool enabled = true)
        {
            bool speaking = enabled &&
                Environment.TickCount64 - System.Threading.Interlocked.Read(ref lastVoiceAt) < 450;
            if (speaking == highlighted)
                return;

            highlighted = speaking;
            BackgroundColor = speaking ? Speaking : Idle;
        }
    }

    private static volatile RoomCallPage active;
    private readonly ConcurrentDictionary<long, Peer> peers = new();
    private readonly Dictionary<long, ParticipantTile> remoteTiles = new();
    private readonly Dictionary<(long, int), CAMERA_WAKE_UP_RES> pendingLinks = new();
    private readonly int roomId;
    private readonly UdpLink sender;
    private readonly LocalCameraSurface camera;
    private const double TileGap = 6;
    private readonly Grid tileArea = new();
    private readonly Grid tiles = new()
    {
        RowSpacing = TileGap, ColumnSpacing = TileGap,
        HorizontalOptions = LayoutOptions.Center, VerticalOptions = LayoutOptions.Center
    };
    private readonly Microsoft.Maui.Dispatching.IDispatcherTimer voiceTimer;
    private readonly Label status = new() { Text = "통화에 연결하는 중…", TextColor = Colors.White };
    private readonly ParticipantTile localTile;
    private ulong revision;
    private volatile bool joined;
    private volatile bool closed;
    private bool requested;
    private bool closing;
    private System.Threading.CancellationTokenSource callLimit;
    private bool audioOn = true;

    public RoomCallPage(int roomId)
    {
        this.roomId = roomId;
        sender = new UdpLink(() => false, _ => { });
        camera = new LocalCameraSurface(Send, () => peers.Count,
            () => status.Text = "카메라를 열 수 없습니다.", ReportCapture);
        camera.IsVisible = false;
        localTile = new ParticipantTile(camera, "나");
        camera.AudioPcm = localTile.ObservePcm;
        voiceTimer = Dispatcher.CreateTimer();
        voiceTimer.Interval = TimeSpan.FromMilliseconds(100);
        voiceTimer.Tick += (_, _) =>
        {
            localTile.RefreshVoice(audioOn);
            foreach (var tile in remoteTiles.Values)
                tile.RefreshVoice();
        };
        tileArea.Children.Add(tiles);
        tileArea.SizeChanged += (_, _) => FitTiles();
        BackgroundColor = Color.FromArgb("#171A20");

        Title = "영상 통화";
        var mic = new Button { Text = "마이크 끄기", IsEnabled = false };
        mic.Clicked += (_, _) =>
        {
            audioOn = !audioOn;
            camera.Control("MIC");
            localTile.RefreshVoice(audioOn);
            mic.Text = audioOn ? "마이크 끄기" : "마이크 켜기";
        };
        var video = new Button { Text = "카메라 끄기", IsEnabled = false };
        video.Clicked += (_, _) =>
        {
            camera.ToggleVideo();
            if (camera.VideoEnabled)
                camera.RequestKeyFrame();
            video.Text = camera.VideoEnabled ? "카메라 끄기" : "카메라 켜기";
        };
        var flip = new Button { Text = "전환", IsEnabled = false };
        flip.Clicked += (_, _) => camera.Control("switch_camera");
        var leave = new Button { Text = "나가기" };
        leave.Clicked += (_, _) => ExitAfterLimit();

        camera.EnabledChanged += enabled => mic.IsEnabled = video.IsEnabled = flip.IsEnabled = enabled;
        var toolbar = new FlexLayout { Wrap = Microsoft.Maui.Layouts.FlexWrap.Wrap };
        toolbar.Children.Add(mic);
        toolbar.Children.Add(video);
        toolbar.Children.Add(flip);
        var quality = new Button { Text = "화질", IsEnabled = false };
        quality.Clicked += async (_, _) =>
        {
            var choice = await DisplayActionSheetAsync("화질", "취소", null, "높이기", "낮추기");
            if (choice == "높이기")
                camera.Control("quality_up");
            else if (choice == "낮추기")
                camera.Control("quality_down");
        };
        camera.EnabledChanged += enabled => quality.IsEnabled = enabled;
        toolbar.Children.Add(quality);
        toolbar.Children.Add(leave);
        var layout = new Grid { Padding = 12, RowSpacing = 8, RowDefinitions =
        {
            new RowDefinition(GridLength.Auto),
            new RowDefinition(GridLength.Star),
            new RowDefinition(GridLength.Auto)
        }};
        layout.Add(status);
        layout.Add(tileArea, 0, 1);
        layout.Add(toolbar, 0, 2);
        Content = layout;
        LayoutTiles();
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        if (requested)
            return;

        requested = true;
        active = this;
        voiceTimer.Start();
        if (!SendParticipation(true))
            status.Text = "HUB에 연결되어 있지 않습니다.";
        else
            WaitForJoin();
    }

    private async void WaitForJoin()
    {
        await System.Threading.Tasks.Task.Delay(TimeSpan.FromSeconds(10));
        if (!joined && !closed && status.Text == "통화에 연결하는 중…")
            status.Text = "HUB가 통화 참가 요청에 응답하지 않았습니다.";
    }

    protected override void OnDisappearing()
    {
        if (!closed)
        {
            closed = true;
            joined = false;
            if (ReferenceEquals(active, this))
                active = null;
            SendParticipation(false);
            DropMedia();
        }
        base.OnDisappearing();
    }

    internal static void CloseActiveCall()
    {
        var current = active;
        if (current != null)
            MainThread.BeginInvokeOnMainThread(current.ExitAfterLimit);
    }

    private void DropMedia()
    {
        voiceTimer.Stop();
        callLimit?.Cancel();
        camera.Deactivate();
        pendingLinks.Clear();
        tiles.Children.Clear();
        DirectServer.KeyFrameNeeded = null;
        DirectServer.Stop();
        sender.Dispose();
        foreach (var pair in peers)
            if (peers.TryRemove(pair.Key, out var peer))
                peer.Close();
    }

    private bool SendParticipation(bool join) => Write(
        PROTOCOL.IdPktRoomCallReq, new ROOM_CALL_REQ { VarRoomId = roomId, VarJoin = join });

    private static bool Write(PROTOCOL id, IMessage message)
    {
        var bytes = message.ToByteArray();
        return NetProcess.client.WritePacket((int)id, bytes, bytes.Length, allowCompression: false);
    }

    internal static void ReceiveState(ROOM_CALL_STATE state)
    {
        var page = active;
        if (page?.roomId == state.VarRoomId)
            MainThread.BeginInvokeOnMainThread(() => page.ApplyState(state));
    }

    private void ApplyState(ROOM_CALL_STATE state)
    {
        if (closed)
            return;
        if (state.VarCode != ErrorCode.Success)
        {
            status.Text = "통화에 입장할 수 없습니다. 방 참가 상태와 통화 정원(8명)을 확인해 주세요.";
            return;
        }
        if (state.VarRevision < revision)
            return;

        revision = state.VarRevision;
        if (!state.VarParticipants.Any(p => p.VarIndex == state.VarSelfPlayerId))
            return;

        if (!joined)
        {
            joined = true;
            DirectServer.KeyFrameNeeded = camera.RequestKeyFrame;
            sender.KeyFrameNeeded = camera.RequestKeyFrame;
            DirectServer.Start();
            camera.IsVisible = true;
            camera.Activate();
            if (!User.IsPremium)
                StartCallLimit();
        }

        var ids = state.VarParticipants.Where(p => p.VarIndex != state.VarSelfPlayerId)
            .ToDictionary(p => p.VarIndex, p => p.VarName);
        bool changed = false;
        foreach (long removed in remoteTiles.Keys.Except(ids.Keys).ToArray())
        {
            remoteTiles.Remove(removed);
            pendingLinks.Remove((removed, 101));
            pendingLinks.Remove((removed, 102));
            if (peers.TryRemove(removed, out var peer))
                peer.Close();
            DirectServer.Drop(removed);
            sender.DropSender(removed);
            changed = true;
        }
        foreach (var participant in ids)
        {
            if (remoteTiles.ContainsKey(participant.Key))
                continue;
            var peer = peers.GetOrAdd(participant.Key, _ => new Peer());
            var surface = new RemoteCameraSurface(peer.Frames);
            var tile = new ParticipantTile(surface, participant.Value);
            surface.AudioPcm = tile.ObservePcm;
            remoteTiles.Add(participant.Key, tile);
            foreach (int role in new[] { 101, 102 })
                if (pendingLinks.Remove((participant.Key, role), out var link))
                    ApplyLink(link);
            changed = true;
        }

        if (changed)
        {
            LayoutTiles();
            camera.UpdateViewers();
            camera.RequestKeyFrame();
        }
        status.Text = $"참가자 {state.VarParticipants.Count}명";
    }

    private void LayoutTiles()
    {
        var views = new[] { localTile }.Concat(remoteTiles.Values).ToArray();
        // Preserve attached surfaces when the grid changes size.
        foreach (var child in tiles.Children.ToArray())
            if (child is Grid oldTile && !views.Contains(oldTile))
                tiles.Children.Remove(child);
        int columns = views.Length switch { 1 => 1, <= 4 => 2, <= 6 => 3, _ => 4 };
        int rows = (views.Length + columns - 1) / columns;
        while (tiles.ColumnDefinitions.Count < columns) tiles.ColumnDefinitions.Add(new ColumnDefinition(GridLength.Star));
        while (tiles.RowDefinitions.Count < rows) tiles.RowDefinitions.Add(new RowDefinition(GridLength.Star));
        for (int i = 0; i < views.Length; i++)
        {
            Grid.SetColumn(views[i], i % columns);
            Grid.SetRow(views[i], i / columns);
            if (!tiles.Children.Contains(views[i]))
                tiles.Children.Add(views[i]);
        }
        while (tiles.ColumnDefinitions.Count > columns) tiles.ColumnDefinitions.RemoveAt(tiles.ColumnDefinitions.Count - 1);
        while (tiles.RowDefinitions.Count > rows) tiles.RowDefinitions.RemoveAt(tiles.RowDefinitions.Count - 1);
        FitTiles();
    }

    private void FitTiles()
    {
        int columns = tiles.ColumnDefinitions.Count;
        int rows = tiles.RowDefinitions.Count;
        if (columns == 0 || rows == 0)
            return;

        double widthGaps = (columns - 1) * TileGap;
        double heightGaps = (rows - 1) * TileGap;
        double widthPerTile = (tileArea.Width - widthGaps) / columns;
        double heightPerTile = (tileArea.Height - heightGaps) / rows;
        double tileWidth = Math.Min(widthPerTile, heightPerTile * 16 / 9);
        if (tileWidth <= 0)
            return;

        tiles.WidthRequest = columns * tileWidth + widthGaps;
        tiles.HeightRequest = rows * tileWidth * 9 / 16 + heightGaps;
    }

    private async void StartCallLimit()
    {
        using var limit = new System.Threading.CancellationTokenSource();
        callLimit = limit;
        try
        {
            await System.Threading.Tasks.Task.Delay(TimeSpan.FromMinutes(SubscriptionPlan.FreeMaxStreamMinutes), limit.Token);
            ExitAfterLimit();
        }
        catch (OperationCanceledException)
        {
        }
        finally
        {
            callLimit = null;
        }
    }

    private async void ExitAfterLimit()
    {
        if (!closed && !closing && ReferenceEquals(Navigation.ModalStack.LastOrDefault(), this))
        {
            closing = true;
            await Navigation.PopModalAsync();
        }
    }

    private void ReportCapture(int viewers, int width, int height, int bitrate, bool audio)
    {
        if (!joined)
            return;

        int direct = DirectServer.PeerCount;
        int p2p = sender.P2pSendingCount;
        int udpRelay = sender.RelaySendingCount;
        int tcpRelay = Math.Max(0, peers.Values.Count(peer => peer.SendKey != null) - direct - p2p - udpRelay);
        status.Text = $"참가자 {remoteTiles.Count + 1}명 · {width}×{height} · {bitrate / 1000} kbps";
        if (viewers > 0)
            status.Text += $"\nTCP 직통 {direct} · UDP 직통 {p2p} · UDP 중계 {udpRelay} · TCP 중계 {tcpRelay}";
    }

    internal static void ReceiveLink(CAMERA_WAKE_UP_RES link)
    {
        var page = active;
        if (page?.roomId == link.VarRoomNumber)
            MainThread.BeginInvokeOnMainThread(() => page.ApplyLink(link));
    }

    private void ApplyLink(CAMERA_WAKE_UP_RES link)
    {
        if (closed || string.IsNullOrEmpty(link.VarDirectKey) || link.VarType is not (101 or 102))
            return;
        if (!joined || !peers.TryGetValue(link.VarToPlayerId, out var peer))
        {
            if (pendingLinks.Count < 16)
                pendingLinks[(link.VarToPlayerId, link.VarType)] = link;
            return;
        }

        if (link.VarType == 101)
        {
            peer.SendKey = MediaCrypto.DeriveKey(link.VarDirectKey, "ROOM-RELAY");
            DirectServer.AllowKey(link.VarDirectKey, link.VarToPlayerId);
            sender.StartSender(link.VarUdpToken, link.VarToPlayerId, link.VarFrontUdpIp,
                link.VarFrontUdpPort, link.VarDirectKey);
            camera.RequestKeyFrame();
        }
        else if (link.VarType == 102)
        {
            peer.ReceiveKey = MediaCrypto.DeriveKey(link.VarDirectKey, "ROOM-RELAY");
            peer.Direct.Connect(link);
            peer.Udp.StartViewer(link.VarUdpToken, link.VarFrontUdpIp,
                link.VarFrontUdpPort, link.VarDirectKey);
        }
    }

    private void Send(IList<AV_SAMPLE> samples, int width, int height, int rotation)
    {
        if (!joined || closed)
            return;
        byte[] directBytes = null;
        foreach (var (id, peer) in peers)
        {
            byte[] key = peer.SendKey;
            if (key == null)
                continue;

            directBytes ??= CreateFrame(samples, width, height, rotation).ToByteArray();
            if (DirectServer.HasPeer(id) && DirectServer.Send(id, directBytes))
                continue;
            if (sender.CanSend(id) && sender.Send(id, directBytes))
                continue;

            var request = new ROOM_AV_REQ
            {
                VarRoomId = roomId, VarToPlayerId = id,
                VarWidth = width, VarHeight = height, VarRotation = rotation
            };
            foreach (var sample in samples)
            {
                var copy = sample.Clone();
                copy.VarData = ByteString.CopyFrom(MediaCrypto.Encrypt(key, sample.VarData.ToByteArray()));
                request.VarSamples.Add(copy);
            }
            Write(PROTOCOL.IdPktRoomAvReq, request);
        }
    }

    internal static void ReceiveMedia(ROOM_AV_RES packet)
    {
        var page = active;
        if (page?.roomId != packet.VarRoomId || !page.joined ||
            !page.peers.TryGetValue(packet.VarFromPlayerId, out var peer) ||
            peer.Direct.Active || peer.Udp.ViewerActive || peer.ReceiveKey is not byte[] key)
            return;

        foreach (var sample in packet.VarSamples)
        {
            if (!MediaCrypto.TryDecrypt(key, sample.VarData.ToByteArray(), out var plain))
                return;
            sample.VarData = ByteString.CopyFrom(plain);
        }
        peer.Enqueue(CreateFrame(packet.VarSamples, packet.VarWidth, packet.VarHeight, packet.VarRotation));
    }

    private static AV_FRAME_RES CreateFrame(IEnumerable<AV_SAMPLE> samples, int width, int height, int rotation)
    {
        var frame = new AV_FRAME_RES { VarWidth = width, VarHeight = height, VarRotation = rotation };
        frame.VarSamples.Add(samples);
        return frame;
    }
}
