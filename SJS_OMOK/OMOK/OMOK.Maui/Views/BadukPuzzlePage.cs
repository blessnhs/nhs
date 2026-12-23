using System.Text.Json;
using Microsoft.Maui.Graphics;
using OMOK.Baduk;

namespace OMOK.Views;

internal sealed class BadukPuzzlePage : ContentPage
{
    private readonly PuzzleBoard _board = new();
    private readonly Label _title = new() { FontSize = 20, FontAttributes = FontAttributes.Bold };
    private readonly Label _objective = new() { FontSize = 14 };
    private readonly Label _feedback = new() { FontSize = 14, FontAttributes = FontAttributes.Bold };
    private readonly Picker _difficultyPicker = new();
    private readonly Button _previous;
    private readonly Button _next;
    private JsonElement _answers;
    private BadukEngine _engine = new();
    private int _difficulty;
    private int _stage;
    private int _target;
    private int _attempt;
    private bool _waiting;
    private bool _solved;

    private static bool Korean => User.Locale == "ko";

    internal BadukPuzzlePage()
    {
        var close = new Button { Text = Korean ? "닫기" : "Close" };
        close.Clicked += async (_, _) => await Navigation.PopModalAsync();
        _difficultyPicker.ItemsSource = Enumerable.Range(0, 3).Select(i => BadukPuzzleCatalog.DifficultyName(i, Korean)).ToArray();
        _difficultyPicker.SelectedIndex = Math.Clamp(Preferences.Default.Get("BadukLifeDeath.LastDifficulty", 0), 0, 2);
        _difficultyPicker.SelectedIndexChanged += (_, _) => SelectDifficulty(_difficultyPicker.SelectedIndex);

        _previous = new Button { Text = Korean ? "이전 단계" : "Previous stage" };
        var retry = new Button { Text = Korean ? "다시 풀기" : "Retry" };
        _next = new Button { Text = Korean ? "다음 단계" : "Next stage" };
        _previous.Clicked += (_, _) => LoadStage(_stage - 1);
        retry.Clicked += (_, _) => LoadStage(_stage);
        _next.Clicked += (_, _) => LoadStage(_stage + 1);
        _board.MoveSelected += TryMove;

        var header = new Grid { ColumnSpacing = 12, ColumnDefinitions = { new(GridLength.Auto), new(GridLength.Star) } };
        header.Add(close, 0, 0);
        header.Add(_difficultyPicker, 1, 0);

        var navigation = new Grid { ColumnSpacing = 6, ColumnDefinitions = { new(GridLength.Star), new(GridLength.Star), new(GridLength.Star) } };
        navigation.Add(_previous, 0, 0);
        navigation.Add(retry, 1, 0);
        navigation.Add(_next, 2, 0);

        var layout = new Grid
        {
            Padding = 16, RowSpacing = 12,
            RowDefinitions = { new(GridLength.Auto), new(GridLength.Auto), new(GridLength.Auto), new(GridLength.Star), new(GridLength.Auto), new(GridLength.Auto) }
        };
        layout.Add(header, 0, 0);
        layout.Add(_title, 0, 1);
        layout.Add(_objective, 0, 2);
        layout.Add(_board, 0, 3);
        layout.Add(_feedback, 0, 4);
        layout.Add(navigation, 0, 5);
        Content = layout;

        SelectDifficulty(_difficultyPicker.SelectedIndex);
    }

    private void SelectDifficulty(int difficulty)
    {
        if (difficulty is < 0 or > 2)
            return;

        _difficulty = difficulty;
        Preferences.Default.Set("BadukLifeDeath.LastDifficulty", difficulty);
        LoadStage(Math.Min(BadukPuzzleCatalog.StageCount, BadukPuzzleProgress.Completed(difficulty) + 1));
    }

    private void LoadStage(int stage)
    {
        if (stage < 1 || stage > BadukPuzzleCatalog.StageCount || stage > BadukPuzzleProgress.Completed(_difficulty) + 1)
            return;

        _attempt++;
        _waiting = _solved = false;
        _stage = stage;
        var puzzle = BadukPuzzleCatalog.Get(_difficulty, _stage);
        _engine = BadukPuzzleCatalog.CreatePosition(puzzle[0].GetString()!);
        _target = puzzle[1].GetInt32();
        _answers = puzzle[2];
        _title.Text = $"{BadukPuzzleCatalog.DifficultyName(_difficulty, Korean)} · {_stage}/{BadukPuzzleCatalog.StageCount}";
        _objective.Text = Korean
            ? $"흑 차례입니다. 표시된 백돌 무리를 {_difficulty + 1}수 안에 잡으세요."
            : $"Black to play. Capture the marked white group in {_difficulty + 1} black moves.";
        _feedback.Text = Korean ? "빈 교차점을 눌러 착수하세요." : "Tap an empty intersection to play.";
        _previous.IsEnabled = _stage > 1;
        UpdateNext();
        RefreshBoard();
    }

    private async void TryMove(int point)
    {
        if (_waiting || _solved)
            return;

        foreach (var branch in _answers.EnumerateArray())
        {
            if (branch[0].GetInt32() != point)
                continue;

            var (x, y) = BadukPuzzleCatalog.Point(point);
            if (_engine.TryPlace(x, y, eTeam.Black, out _) != BadukPlaceStatus.Ok)
                return;

            int reply = branch[1].GetInt32();
            _answers = branch[2];
            RefreshBoard();
            if (reply == -2)
            {
                _solved = true;
                BadukPuzzleProgress.Complete(_difficulty, _stage);
                _feedback.Text = BadukPuzzleProgress.Completed(_difficulty) == BadukPuzzleCatalog.StageCount
                    ? (Korean ? "정답! 이 난이도 100문제 완료" : "Correct! All 100 stages completed.")
                    : (Korean ? "정답! 다음 단계가 열렸습니다." : "Correct! The next stage is unlocked.");
                UpdateNext();
                return;
            }

            _waiting = true;
            int attempt = _attempt;
            _feedback.Text = Korean ? "백이 응수합니다…" : "White is responding…";
            await Task.Delay(350);
            if (attempt != _attempt)
                return;

            if (reply == -1)
                _engine.Pass(out _);
            else
            {
                var (rx, ry) = BadukPuzzleCatalog.Point(reply);
                if (_engine.TryPlace(rx, ry, eTeam.White, out _) != BadukPlaceStatus.Ok)
                {
                    LoadStage(_stage);
                    return;
                }
            }

            _waiting = false;
            _feedback.Text = Korean ? "흑 차례입니다." : "Black to play.";
            RefreshBoard();
            return;
        }

        _feedback.Text = Korean ? "그 수로는 목표 돌을 잡을 수 없습니다. 다른 곳을 두어 보세요." : "That move does not force a capture. Try another point.";
    }

    private void UpdateNext() =>
        _next.IsEnabled = _stage < BadukPuzzleCatalog.StageCount && _stage <= BadukPuzzleProgress.Completed(_difficulty);

    private void RefreshBoard()
    {
        var (x, y) = BadukPuzzleCatalog.Point(_target);
        _board.Update(_engine, x, y);
    }

    private sealed class PuzzleBoard : GraphicsView, IDrawable
    {
        private const int Span = BadukPuzzleCatalog.InteriorSize + 2;
        private const int Origin = BadukPuzzleCatalog.Offset - 1;
        private BadukEngine? _position;
        private HashSet<(int X, int Y)> _marked = new();
        internal event Action<int>? MoveSelected;

        internal PuzzleBoard()
        {
            Drawable = this;
            var tap = new TapGestureRecognizer();
            tap.Tapped += (_, e) =>
            {
                if (e.GetPosition(this) is not { } p || _position == null)
                    return;
                var (left, top, step) = Geometry((float)Width, (float)Height);
                if (step <= 0)
                    return;
                int x = (int)Math.Round((p.X - left) / step);
                int y = (int)Math.Round((p.Y - top) / step);
                if (x > 0 && x < Span - 1 && y > 0 && y < Span - 1 &&
                    _position.Board[Origin + y, Origin + x] == eTeam.None)
                    MoveSelected?.Invoke((y - 1) * BadukPuzzleCatalog.InteriorSize + x - 1);
            };
            GestureRecognizers.Add(tap);
        }

        internal void Update(BadukEngine game, int targetX, int targetY)
        {
            _position = game;
            _marked = game.Board[targetY, targetX] == eTeam.White
                ? game.CollectGroup(targetX, targetY, eTeam.White).Group.ToHashSet()
                : new();
            Invalidate();
        }

        private static (float Left, float Top, float Step) Geometry(float width, float height)
        {
            float side = Math.Min(width, height);
            float step = side / (Span + 0.4f);
            return ((width - step * (Span - 1)) / 2, (height - step * (Span - 1)) / 2, step);
        }

        public void Draw(ICanvas canvas, RectF dirtyRect)
        {
            if (_position == null)
                return;

            var (left, top, step) = Geometry(dirtyRect.Width, dirtyRect.Height);
            float last = step * (Span - 1);
            canvas.FillColor = Color.FromArgb("#DDB477");
            canvas.FillRoundedRectangle(left - step * 0.67f, top - step * 0.67f, last + step * 1.34f, last + step * 1.34f, 12);
            canvas.StrokeColor = Color.FromArgb("#704922");
            canvas.StrokeSize = 1.2f;
            for (int i = 0; i < Span; i++)
            {
                canvas.DrawLine(left, top + i * step, left + last, top + i * step);
                canvas.DrawLine(left + i * step, top, left + i * step, top + last);
            }

            for (int y = 0; y < Span; y++)
                for (int x = 0; x < Span; x++)
                {
                    var color = _position.Board[Origin + y, Origin + x];
                    if (color == eTeam.None)
                        continue;

                    float cx = left + x * step, cy = top + y * step;
                    bool black = color == eTeam.Black;
                    canvas.FillColor = black ? Color.FromArgb("#1B2030") : Color.FromArgb("#FFFAEB");
                    canvas.FillCircle(cx, cy, step * 0.43f);
                    if (_marked.Contains((Origin + x, Origin + y)))
                    {
                        canvas.StrokeColor = Color.FromArgb("#B31246");
                        canvas.StrokeSize = Math.Max(2f, step * 0.07f);
                        canvas.DrawCircle(cx, cy, step * 0.26f);
                    }
                }
        }
    }
}
