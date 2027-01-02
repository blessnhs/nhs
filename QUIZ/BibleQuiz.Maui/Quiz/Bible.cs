using System.Text.RegularExpressions;

namespace BibleQuiz.Quiz;

public sealed record Book(string Short, string Name, bool Old);

/// <summary>개역한글 본문. "창1:1" 모양의 이름으로 구절을 찾는다.</summary>
public sealed partial class Bible
{
    // KRV.txt 의 약자, 성경 순서
    public static readonly IReadOnlyList<Book> Books =
    [
        .. Parse("창 창세기,출 출애굽기,레 레위기,민 민수기,신 신명기,수 여호수아,삿 사사기,룻 룻기,삼상 사무엘상,삼하 사무엘하," +
            "왕상 열왕기상,왕하 열왕기하,대상 역대상,대하 역대하,스 에스라,느 느헤미야,에 에스더,욥 욥기,시 시편,잠 잠언,전 전도서,아 아가," +
            "사 이사야,렘 예레미야,애 예레미야애가,겔 에스겔,단 다니엘,호 호세아,욜 요엘,암 아모스,옵 오바댜,욘 요나,미 미가,나 나훔," +
            "합 하박국,습 스바냐,학 학개,슥 스가랴,말 말라기", old: true),
        .. Parse("마 마태복음,막 마가복음,눅 누가복음,요 요한복음,행 사도행전,롬 로마서,고전 고린도전서,고후 고린도후서,갈 갈라디아서," +
            "엡 에베소서,빌 빌립보서,골 골로새서,살전 데살로니가전서,살후 데살로니가후서,딤전 디모데전서,딤후 디모데후서,딛 디도서," +
            "몬 빌레몬서,히 히브리서,약 야고보서,벧전 베드로전서,벧후 베드로후서,요일 요한일서,요이 요한이서,요삼 요한삼서," +
            "유 유다서,계 요한계시록", old: false),
    ];

    private readonly Dictionary<string, string> _verses = [];

    private static IEnumerable<Book> Parse(string list, bool old) =>
        list.Split(',').Select(item => item.Split(' ')).Select(item => new Book(item[0], item[1], old));

    public static Bible Load(TextReader reader)
    {
        var bible = new Bible();
        while (reader.ReadLine() is { } line)
        {
            int space = line.IndexOf(' ');
            if (space > 0)
                bible._verses[line[..space]] = line[(space + 1)..];
        }
        return bible;
    }

    public int Count => _verses.Count;

    /// <summary>구절 본문. 시편 앞에 붙은 "{다윗의 시}" 같은 머리말은 뺀다.</summary>
    /// <exception cref="InvalidDataException">없는 구절</exception>
    public string this[string reference] =>
        _verses.TryGetValue(reference, out var text) ? Heading().Replace(text, "") :
            throw new InvalidDataException($"성경에 없는 구절입니다: {reference}");

    /// <summary>"마14:17-19"처럼 이어진 구절의 본문을 한 줄에 한 절씩 돌려준다.</summary>
    public string Passage(string reference)
    {
        var (book, chapter, first, last) = Split(reference);
        return first == last ? this[reference] :
            string.Join('\n', Enumerable.Range(first, last - first + 1).Select(verse => $"{verse} {this[$"{book.Short}{chapter}:{verse}"]}"));
    }

    public static Book BookOf(string reference) => Split(reference).Book;

    /// <summary>"마14:17-19" → "마태복음 14장 17~19절"</summary>
    public static string FullName(string reference)
    {
        var (book, chapter, first, last) = Split(reference);
        return $"{book.Name} {chapter}{(book.Short == "시" ? "편" : "장")} {first}{(first == last ? "" : $"~{last}")}절";
    }

    private static (Book Book, int Chapter, int First, int Last) Split(string reference)
    {
        var match = Reference().Match(reference);
        if (!match.Success || Books.FirstOrDefault(book => book.Short == match.Groups[1].Value) is not { } book)
            throw new InvalidDataException($"구절 이름이 잘못되었습니다: {reference}");
        int first = int.Parse(match.Groups[3].Value);
        return (book, int.Parse(match.Groups[2].Value), first, match.Groups[4].Success ? int.Parse(match.Groups[4].Value) : first);
    }

    [GeneratedRegex(@"^(\D+)(\d+):(\d+)(?:-(\d+))?$")]
    private static partial Regex Reference();

    [GeneratedRegex(@"^\{.*?\} ")]
    private static partial Regex Heading();
}
