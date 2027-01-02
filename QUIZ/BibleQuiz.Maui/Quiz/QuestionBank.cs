using System.Buffers.Binary;
using System.Security.Cryptography;
using System.Text;
using System.Text.RegularExpressions;

namespace BibleQuiz.Quiz;

public enum QuizKind { Mixed, Blank, Book, Order, Trivia }

public enum QuizLevel { Easy = 1, Normal, Hard }

/// <param name="Key">오답 노트에 저장하는 이름. 이것으로 같은 문제를 다시 만든다.</param>
/// <param name="Prompt">무엇을 묻는지</param>
/// <param name="Text">같이 보여 줄 구절. 없으면 빈 문자열</param>
/// <param name="Choices">고를 답. 순서 맞추기에서는 섞어 놓은 조각들</param>
/// <param name="Answer">정답. 순서 맞추기에서는 바르게 이은 구절</param>
/// <param name="Reference">근거 구절 (예: 창1:1)</param>
public sealed record Question(string Key, QuizKind Kind, string Prompt, string Text, IReadOnlyList<string> Choices, string Answer, string Reference);

/// <summary>verses.txt, words.txt, trivia.txt 로 문제를 만든다.</summary>
public sealed class QuestionBank
{
    public const string BlankMark = "＿＿＿";

    /// <summary>오늘의 퀴즈의 문제 수. HUB 의 HubPackets_Quiz.cpp 와 같아야 한다.</summary>
    public const int DailyCount = 10;

    private const int ChoiceCount = 4;
    private const int MaxPieces = 6;

    private sealed record BlankWord(string Word, string[] Wrong);
    private sealed record Verse(QuizLevel Level, string Reference, BlankWord[] Blanks, bool AskBook);
    private sealed record Trivia(string Id, QuizLevel Level, string Prompt, string Answer, string[] Wrong, string Reference);

    public Bible Bible { get; }
    private readonly Random _random;
    private readonly Dictionary<string, Verse> _verses = [];
    private readonly Dictionary<string, Trivia> _trivia = [];
    private readonly string[][] _words;   // 비슷한 종류끼리 묶은 낱말들. 빈칸의 오답을 고른다.

    public QuestionBank(Bible bible, TextReader verses, TextReader words, TextReader trivia, Random? random = null)
    {
        Bible = bible;
        _random = random ?? Random.Shared;
        foreach (var f in Rows(verses))
        {
            var blanks = f[2].Split(',', StringSplitOptions.RemoveEmptyEntries).Select(item => item.Split('='))
                .Select(item => new BlankWord(item[0], item.Length > 1 ? item[1].Split('/') : [])).ToArray();
            _verses.Add(f[1], new Verse((QuizLevel)int.Parse(f[0]), f[1], blanks, AskBook: f.Length < 4));
        }
        foreach (var f in Rows(trivia))
            _trivia.Add(f[0], new Trivia(f[0], (QuizLevel)int.Parse(f[1]), f[2], f[3], f[4..7], f[7]));
        _words = [.. Lines(words).Select(line => line.Split(','))];
    }

    private static IEnumerable<string[]> Rows(TextReader reader) => Lines(reader).Select(line => line.Split('|'));

    private static IEnumerable<string> Lines(TextReader reader)
    {
        while (reader.ReadLine() is { } line)
            if (line.Length > 0 && line[0] != '#')
                yield return line;
    }

    /// <summary>낼 수 있는 모든 문제의 이름</summary>
    public IEnumerable<string> Keys(QuizKind kind, QuizLevel level) => kind switch
    {
        QuizKind.Blank => _verses.Values.Where(verse => verse.Level == level)
            .SelectMany(verse => verse.Blanks.Select(blank => $"B|{verse.Reference}|{blank.Word}")),
        QuizKind.Book => _verses.Values.Where(verse => verse.Level == level && verse.AskBook).Select(verse => $"K|{verse.Reference}"),
        QuizKind.Order => _verses.Values.Where(verse => verse.Level == level && Pieces(Bible[verse.Reference]).Length >= 3).Select(verse => $"O|{verse.Reference}"),
        QuizKind.Trivia => _trivia.Values.Where(item => item.Level == level).Select(item => $"T|{item.Id}"),
        _ => throw new ArgumentOutOfRangeException(nameof(kind)),
    };

    /// <summary>한 판에 낼 문제를 고른다. 한 판에 같은 구절은 한 번만 나오고, 최근에 푼 문제는 되도록 피한다.</summary>
    /// <param name="recent">최근에 푼 문제의 이름들. 뒤쪽이 최근이다.</param>
    public List<Question> Pick(QuizKind kind, QuizLevel level, int count, IReadOnlyList<string> recent)
    {
        var age = new Dictionary<string, int>();
        for (int i = 0; i < recent.Count; i++)
            age[recent[i]] = i;
        QuizKind[] kinds = kind == QuizKind.Mixed ? [QuizKind.Blank, QuizKind.Book, QuizKind.Order, QuizKind.Trivia] : [kind];
        _random.Shuffle(kinds);
        // 풀지 않은 문제, 푼 지 오래된 문제 순서로 꺼낸다.
        var queues = kinds.Select(k =>
        {
            var keys = Keys(k, level).ToArray();
            _random.Shuffle(keys);
            return new Queue<string>(keys.OrderBy(key => age.GetValueOrDefault(key, -1)));
        }).ToArray();

        var picked = new List<string>();
        var references = new HashSet<string>();
        for (int turn = 0; picked.Count < count && queues.Any(queue => queue.Count > 0); turn++)
        {
            var queue = queues[turn % queues.Length];
            while (queue.TryDequeue(out var key))
            {
                if (key[0] != 'T' && !references.Add(key.Split('|')[1]))
                    continue;
                picked.Add(key);
                break;
            }
        }
        var order = picked.ToArray();
        _random.Shuffle(order);
        return [.. order.Select(key => Make(key)!)];
    }

    /// <summary>오늘의 퀴즈. 날짜가 같으면 누구에게나 같은 문제와 보기가 나온다. 쉬움 3, 보통 4, 어려움 3문제.</summary>
    /// <param name="date">HUB 가 알려 준 날짜 (예: 20270102)</param>
    public List<Question> PickDaily(int date)
    {
        // 종류와 난이도의 짝은 날마다 바뀐다.
        // 문제마다 날짜와 섞은 값을 매겨 가장 작은 것을 고른다. 앱을 업데이트해 문제가 조금 늘어도, 옛 앱과 거의 같은 문제가 나온다.
        QuizKind[] kinds = [QuizKind.Blank, QuizKind.Book, QuizKind.Order, QuizKind.Trivia];
        QuizLevel[] levels = [QuizLevel.Easy, QuizLevel.Easy, QuizLevel.Easy, QuizLevel.Normal, QuizLevel.Normal,
            QuizLevel.Normal, QuizLevel.Normal, QuizLevel.Hard, QuizLevel.Hard, QuizLevel.Hard];
        var references = new HashSet<string>();
        var questions = new List<Question>();
        for (int i = 0; i < DailyCount; i++)
        {
            string key = Keys(kinds[(i + date) % kinds.Length], levels[i]).Except(questions.Select(question => question.Key))
                .Where(key => key[0] == 'T' || !references.Contains(key.Split('|')[1]))
                .MinBy(key => Hash(date, key))!;
            if (key[0] != 'T')
                references.Add(key.Split('|')[1]);
            questions.Add(Make(key, new Random((int)Hash(date, key)))!);
        }
        return questions;
    }

    private static uint Hash(int date, string key) =>
        BinaryPrimitives.ReadUInt32LittleEndian(SHA256.HashData(Encoding.UTF8.GetBytes($"{date}|{key}")));

    /// <summary>이름으로 문제를 만든다. 오답과 순서는 만들 때마다 다르다.</summary>
    /// <param name="random">같은 문제를 똑같이 만들 때만 넣는다.</param>
    /// <returns>문제 자료에서 빠진 문제면 null</returns>
    public Question? Make(string key, Random? random = null)
    {
        random ??= _random;
        var parts = key.Split('|');
        if (parts.Length < 2)
            return null;
        if (parts[0] == "T")
            return _trivia.TryGetValue(parts[1], out var item)
                ? new Question(key, QuizKind.Trivia, item.Prompt, "", Shuffled([item.Answer, .. item.Wrong], random), item.Answer, item.Reference) : null;
        if (!_verses.TryGetValue(parts[1], out var verse))
            return null;
        return parts[0] switch
        {
            "B" when parts.Length == 3 && verse.Blanks.FirstOrDefault(blank => blank.Word == parts[2]) is { } blank => MakeBlank(key, verse, blank, random),
            "K" when verse.AskBook => MakeBook(key, verse, random),
            "O" => MakeOrder(key, verse, random),
            _ => null,
        };
    }

    private Question MakeBlank(string key, Verse verse, BlankWord blank, Random random)
    {
        string text = Bible[verse.Reference];
        var word = new Regex($"(?<=^| ){Regex.Escape(blank.Word)}");
        string[] wrong = blank.Wrong;
        if (wrong.Length == 0)
        {
            // 뒤에 붙은 조사(을/를, 으로/로 등)만 보고 답을 알 수 없게 받침이 같은 종류인 낱말만 쓴다.
            string tail = text[(word.Match(text).Index + blank.Word.Length)..];
            bool ro = tail.StartsWith("으로") || tail.StartsWith("로");
            string[] Fitting(IEnumerable<string[]> groups)
            {
                var fitting = groups.SelectMany(group => group).Distinct().Where(other => !text.Contains(other)
                    && !other.Contains(blank.Word) && !blank.Word.Contains(other) && Ending(other, ro) == Ending(blank.Word, ro)).ToArray();
                random.Shuffle(fitting);
                return fitting;
            }
            // 비슷한 종류의 낱말을 먼저 쓰고, 모자라면 나머지에서 채운다.
            wrong = [.. Fitting(_words.Where(group => group.Contains(blank.Word))).Concat(Fitting(_words)).Distinct().Take(ChoiceCount - 1)];
        }
        return new Question(key, QuizKind.Blank, $"{Bible.FullName(verse.Reference)}의 빈칸에 들어갈 말은?", word.Replace(text, BlankMark),
            Shuffled([blank.Word, .. wrong], random), blank.Word, verse.Reference);
    }

    // 0 받침 없음, 1 받침 있음, 2 ㄹ 받침 ("로"는 ㄹ 받침 뒤에도 오므로 그때만 나눈다)
    private static int Ending(string word, bool separateRieul)
    {
        int final = (word[^1] - '가') % 28;
        return final == 0 ? 0 : separateRieul && final == 8 ? 2 : 1;
    }

    private Question MakeBook(string key, Verse verse, Random random)
    {
        var answer = Bible.BookOf(verse.Reference);
        var others = Bible.Books.Where(book => book != answer && (verse.Level == QuizLevel.Easy || book.Old == answer.Old)).ToArray();
        random.Shuffle(others);
        if (verse.Level == QuizLevel.Hard)   // 어려움은 성경에서 가까이 있는 책들 중에서
        {
            int at = Index(answer);
            others = [.. others.OrderBy(book => Math.Abs(Index(book) - at)).Take(8)];
            random.Shuffle(others);
        }
        return new Question(key, QuizKind.Book, "어느 책에 나오는 말씀일까요?", Bible[verse.Reference],
            Shuffled([answer.Name, .. others.Take(ChoiceCount - 1).Select(book => book.Name)], random), answer.Name, verse.Reference);
    }

    private static int Index(Book book) => Bible.Books.TakeWhile(other => other != book).Count();

    private Question MakeOrder(string key, Verse verse, Random random)
    {
        string text = Bible[verse.Reference];
        var pieces = Pieces(text);
        string[] mixed;
        do
            mixed = Shuffled(pieces, random);
        while (string.Join(' ', mixed) == text);
        return new Question(key, QuizKind.Order, $"{Bible.FullName(verse.Reference)} 말씀을 순서대로 눌러 완성하세요.", "", mixed, text, verse.Reference);
    }

    // 어절을 최대 여섯 조각으로 고르게 나눈다.
    private static string[] Pieces(string text)
    {
        var words = text.Split(' ');
        int count = Math.Min(MaxPieces, words.Length);
        return [.. Enumerable.Range(0, count).Select(i => string.Join(' ', words[(i * words.Length / count)..((i + 1) * words.Length / count)]))];
    }

    private static string[] Shuffled(string[] items, Random random)
    {
        var copy = items.ToArray();
        random.Shuffle(copy);
        return copy;
    }
}
