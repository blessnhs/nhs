using BibleQuiz.Quiz;

namespace BibleQuiz.Network;

/// <summary>오늘의 퀴즈 기록, 랭킹, 별명 요청. 실패하면 모두 <see cref="QuizServerException"/>이 난다.</summary>
public static class DailyService
{
    private static QuizServer Server => App.Current.Server;

    /// <summary>다 풀고 아직 보내지 않은 기록이 있으면 먼저 보내고, 오늘의 상태를 가져온다.</summary>
    /// <returns>오늘의 상태와, 사용자에게 알려 줄 말 (없으면 null)</returns>
    public static async Task<(QUIZ_DAILY_INFO Info, string? Notice)> RefreshAsync()
    {
        var progress = App.Current.Progress;
        if (progress.Daily is not { Sent: false, Results.Count: QuestionBank.DailyCount } run)
        {
            var daily = await Server.CallAsync((int)QUIZ_PROTOCOL.IdPktQuizDailyReq, new QUIZ_DAILY_REQ(),
                (int)QUIZ_PROTOCOL.IdPktQuizDailyRes, QUIZ_DAILY_RES.Parser);
            Check(daily.VarResult);
            return (daily.VarInfo, null);
        }

        var submit = await Server.CallAsync((int)QUIZ_PROTOCOL.IdPktQuizSubmitReq,
            new QUIZ_SUBMIT_REQ { VarDate = run.Date, VarCorrect = run.Results.Count(correct => correct), VarTimeMs = run.TimeMs },
            (int)QUIZ_PROTOCOL.IdPktQuizSubmitRes, QUIZ_SUBMIT_RES.Parser);
        bool expired = submit.VarResult == QUIZ_RESULT.QuizExpired;
        if (!expired)
            Check(submit.VarResult);
        progress.MarkDailySent();
        string date = $"{run.Date / 100 % 100}월 {run.Date % 100}일";
        return (submit.VarInfo, expired ? $"{date} 기록은 보낼 수 있는 날이 지나 랭킹에 넣지 못했습니다." :
            run.Date != submit.VarInfo.VarDate ? $"{date} 기록을 랭킹에 넣었습니다." : null);
    }

    public static async Task<QUIZ_RANKING_RES> RankingAsync(QUIZ_PERIOD period)
    {
        var reply = await Server.CallAsync((int)QUIZ_PROTOCOL.IdPktQuizRankingReq, new QUIZ_RANKING_REQ { VarPeriod = period },
            (int)QUIZ_PROTOCOL.IdPktQuizRankingRes, QUIZ_RANKING_RES.Parser);
        Check(reply.VarResult);
        return reply;
    }

    public static async Task SetNameAsync(string name)
    {
        var reply = await Server.CallAsync((int)QUIZ_PROTOCOL.IdPktQuizNameReq, new QUIZ_NAME_REQ { VarName = name },
            (int)QUIZ_PROTOCOL.IdPktQuizNameRes, QUIZ_NAME_RES.Parser);
        if (reply.VarResult == QUIZ_RESULT.QuizBadName)
            throw new QuizServerException("별명은 2~10글자로 정해 주세요. 앞뒤 빈칸과 보이지 않는 글자는 쓸 수 없습니다.");
        Check(reply.VarResult);
    }

    /// <summary>서버에 있는 게스트 계정과 기록, 별명을 모두 지운다.</summary>
    public static async Task DeleteAccountAsync()
    {
        var reply = await Server.CallAsync((int)PROTOCOL.IdPktDeleteAccountReq, new DELETE_ACCOUNT_REQ(),
            (int)PROTOCOL.IdPktDeleteAccountRes, DELETE_ACCOUNT_RES.Parser);
        if (reply.VarCode != ErrorCode.Success)
            Check(QUIZ_RESULT.QuizDbError);
    }

    private static void Check(QUIZ_RESULT result)
    {
        if (result != QUIZ_RESULT.QuizOk)
            throw new QuizServerException("서버에서 처리하지 못했습니다. 잠시 뒤에 다시 시도해 주세요.");
    }
}
