using OMOK.Baduk;
using OMOK.Controls;
using OMOK.Network;

namespace OMOK.Views;

internal sealed class BadukViewerPage : ContentPage
{
    private const int BoardSize = BadukEngine.Size;
    private readonly BadukBoardView _board = new() { InputTransparent = true };
    private readonly Label _status = new() { HorizontalTextAlignment = TextAlignment.Center };
    private readonly int _roomId;
    private readonly IReadOnlyList<BadukReplayMove>? _moves;
    private readonly Button _previous;
    private readonly Button _next;
    private readonly HorizontalStackLayout _controls;
    private IDispatcherTimer? _poll;
    private int _ply;
    private bool _finished;

    internal BadukViewerPage(int roomId, string name) : this(name)
    {
        _roomId = roomId;
        _status.Text = User.Locale == "ko" ? "관전 연결 중…" : "Connecting to the match…";
    }

    internal BadukViewerPage(string name, IReadOnlyList<BadukReplayMove> moves) : this(name)
    {
        _moves = moves;
        _controls.IsVisible = true;
        ShowMove(0);
    }

    private BadukViewerPage(string name)
    {
        bool korean = User.Locale == "ko";
        var close = new Button { Text = korean ? "닫기" : "Close", HorizontalOptions = LayoutOptions.Start };
        close.Clicked += async (_, _) => await Navigation.PopModalAsync();
        var heading = new Label { Text = name, FontSize = 18, FontAttributes = FontAttributes.Bold, VerticalOptions = LayoutOptions.Center };
        var header = new HorizontalStackLayout { Spacing = 12, Children = { close, heading } };
        _previous = new Button { Text = korean ? "이전 수" : "Previous" };
        _next = new Button { Text = korean ? "다음 수" : "Next" };
        var first = new Button { Text = korean ? "처음" : "First" };
        var last = new Button { Text = korean ? "마지막" : "Last" };
        _previous.Clicked += (_, _) => ShowMove(_ply - 1);
        _next.Clicked += (_, _) => ShowMove(_ply + 1);
        first.Clicked += (_, _) => ShowMove(0);
        last.Clicked += (_, _) => ShowMove(_moves?.Count ?? 0);
        _controls = new HorizontalStackLayout
        {
            IsVisible = false,
            HorizontalOptions = LayoutOptions.Center,
            Spacing = 4,
            Children = { first, _previous, _next, last }
        };

        var frame = new Grid { HorizontalOptions = LayoutOptions.Fill, VerticalOptions = LayoutOptions.Fill };
        _board.HorizontalOptions = LayoutOptions.Center;
        _board.VerticalOptions = LayoutOptions.Center;
        frame.Children.Add(_board);
        frame.SizeChanged += (_, _) =>
        {
            double size = Math.Min(frame.Width, frame.Height);
            if (size > 0)
                _board.WidthRequest = _board.HeightRequest = size;
        };

        var layout = new Grid
        {
            Padding = 12,
            RowSpacing = 8,
            RowDefinitions = { new(GridLength.Auto), new(GridLength.Star), new(GridLength.Auto), new(GridLength.Auto) }
        };
        layout.Add(header, 0, 0);
        layout.Add(frame, 0, 1);
        layout.Add(_status, 0, 2);
        layout.Add(_controls, 0, 3);
        Content = layout;
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        if (_roomId <= 0 || _finished || _poll != null)
            return;

        NetProcess.RoomListReceived += OnSpectatorBoard;
        _poll = Dispatcher.CreateTimer();
        _poll.Interval = TimeSpan.FromSeconds(1);
        _poll.Tick += Poll;
        _poll.Start();
        Poll(this, EventArgs.Empty);
    }

    protected override void OnDisappearing()
    {
        StopWatching();
        base.OnDisappearing();
    }

    private void Poll(object? sender, EventArgs args) => NetProcess.RequestBadukSpectatorBoard(_roomId);

    private void StopWatching()
    {
        NetProcess.RoomListReceived -= OnSpectatorBoard;
        if (_poll == null)
            return;
        _poll.Stop();
        _poll.Tick -= Poll;
        _poll = null;
    }

    private void OnSpectatorBoard(ROOM_LIST_RES response)
    {
        if (!response.HasWatchedBadukRoom || response.WatchedBadukRoom != _roomId)
            return;

        bool korean = User.Locale == "ko";
        if (response.VarCode != ErrorCode.Success || response.BadukBoard.Length != BoardSize * BoardSize)
        {
            _status.Text = korean ? "관전할 수 없는 대국입니다." : "This match is unavailable.";
            _finished = true;
            StopWatching();
            return;
        }

        var position = new eTeam[BoardSize, BoardSize];
        for (int y = 0; y < BoardSize; y++)
            for (int x = 0; x < BoardSize; x++)
                position[y, x] = response.BadukBoard[y * BoardSize + x] switch
                {
                    1 => eTeam.Black,
                    2 => eTeam.White,
                    _ => eTeam.None
                };

        _board.SyncFromBoard(position);
        string state = response.BadukEnded ? (korean ? "대국 종료" : "Finished") : (korean ? "관전 중" : "Watching");
        _status.Text = $"{state} · {(korean ? "사석 흑/백" : "Captures B/W")} {response.BadukBlackCaptures}/{response.BadukWhiteCaptures}";
        if (response.BadukEnded)
        {
            _finished = true;
            StopWatching();
        }
    }

    private void ShowMove(int step)
    {
        if (_moves == null || step < 0 || step > _moves.Count)
            return;

        var game = new BadukEngine();
        for (int i = 0; i < step; i++)
        {
            var move = _moves[i];
            if (move.IsPass)
                game.Pass(out _);
            else if (game.TryPlace(move.X, move.Y, game.CurrentTurn, out _) != BadukPlaceStatus.Ok)
            {
                _status.Text = User.Locale == "ko" ? "기보의 수순이 올바르지 않습니다." : "The game record contains an invalid move.";
                return;
            }
        }

        _ply = step;
        _board.SyncFromBoard(game.Board, game.LastX, game.LastY, game.KoX, game.KoY);
        _board.SetMoveNumbers(game.MoveNumbers);
        _board.ShowMoveNumbers = true;
        string pass = step > 0 && _moves[step - 1].IsPass ? (User.Locale == "ko" ? " · 한 수 쉼" : " · Pass") : "";
        _status.Text = $"{step} / {_moves.Count}{pass}";
        _previous.IsEnabled = step > 0;
        _next.IsEnabled = step < _moves.Count;
    }
}
