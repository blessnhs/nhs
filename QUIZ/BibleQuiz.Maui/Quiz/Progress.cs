using System.Text.Json;
using System.Text.Json.Serialization;

namespace BibleQuiz.Quiz;

/// <summary>푼 문제 수, 오답 노트, 오늘의 퀴즈. 폰 안의 파일에 저장한다.</summary>
public sealed class Progress
{
    private const int RecentLimit = 300;

    public sealed class Data
    {
        public int Answered { get; set; }
        public int Correct { get; set; }
        /// <summary>틀린 문제의 이름. 뒤쪽이 최근에 틀린 것이다.</summary>
        public List<string> Notes { get; set; } = [];
        /// <summary>최근에 푼 문제의 이름. 같은 문제가 자주 나오지 않게 하는 데 쓴다.</summary>
        public List<string> Recent { get; set; } = [];
        public DailyRun? Daily { get; set; }
    }

    /// <summary>풀고 있거나 마지막으로 푼 오늘의 퀴즈</summary>
    public sealed class DailyRun
    {
        public int Date { get; set; }
        /// <summary>답한 문제마다 맞혔는지</summary>
        public List<bool> Results { get; set; } = [];
        public int TimeMs { get; set; }
        /// <summary>HUB 에 기록을 보냈는지</summary>
        public bool Sent { get; set; }
    }

    private readonly string _path;
    private readonly Data _data;

    public Progress(string path)
    {
        _path = path;
        _data = Load(path);
    }

    public int Answered => _data.Answered;
    public int Correct => _data.Correct;
    public IReadOnlyList<string> Notes => _data.Notes;
    public IReadOnlyList<string> Recent => _data.Recent;
    public DailyRun? Daily => _data.Daily;

    /// <summary>답한 결과를 적는다. 틀리면 오답 노트에 들어가고, 오답 노트에서 다시 풀어 맞히면 빠진다.</summary>
    public void Record(string key, bool correct, bool fromNotes)
    {
        _data.Answered++;
        if (correct)
            _data.Correct++;
        if (!correct || fromNotes)
            _data.Notes.Remove(key);
        if (!correct)
            _data.Notes.Add(key);
        _data.Recent.Remove(key);
        _data.Recent.Add(key);
        if (_data.Recent.Count > RecentLimit)
            _data.Recent.RemoveAt(0);
        Save();
    }

    public void StartDaily(int date)
    {
        _data.Daily = new DailyRun { Date = date };
        Save();
    }

    /// <summary>오늘의 퀴즈 한 문제의 결과와 답을 고르는 데 쓴 시간을 적는다.</summary>
    public void RecordDaily(bool correct, int timeMs)
    {
        _data.Daily!.Results.Add(correct);
        _data.Daily.TimeMs += timeMs;
        Save();
    }

    /// <summary>답하지 않고 나간 문제를 보고 있던 시간도 더한다.</summary>
    public void AddDailyTime(int timeMs)
    {
        _data.Daily!.TimeMs += timeMs;
        Save();
    }

    public void MarkDailySent()
    {
        _data.Daily!.Sent = true;
        Save();
    }

    public void RemoveNote(string key)
    {
        if (_data.Notes.Remove(key))
            Save();
    }

    private static Data Load(string path)
    {
        try
        {
            if (File.Exists(path))
                return JsonSerializer.Deserialize(File.ReadAllText(path), ProgressJson.Default.Data) ?? new Data();
        }
        catch (Exception ex) when (ex is JsonException or IOException)
        {
            // 파일이 깨졌으면 처음부터 다시 기록한다.
        }
        return new Data();
    }

    // 저장하다 앱이 꺼져도 전의 기록이 남게, 다른 파일에 쓴 뒤 바꾼다.
    private void Save()
    {
        string temp = _path + ".tmp";
        File.WriteAllText(temp, JsonSerializer.Serialize(_data, ProgressJson.Default.Data));
        File.Move(temp, _path, overwrite: true);
    }
}

// 릴리스 빌드에서 쓰지 않는 코드를 지울 때도 저장이 되게 미리 만들어 둔다.
[JsonSerializable(typeof(Progress.Data))]
internal sealed partial class ProgressJson : JsonSerializerContext;
