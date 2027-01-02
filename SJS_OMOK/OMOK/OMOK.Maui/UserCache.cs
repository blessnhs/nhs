using Microsoft.Maui.Storage;

namespace OMOK;

public enum PlayerState
{
    None,
    Lobby,
    Room,
}

public class PlayerInfo
{
    public string NickName { get; set; } = "";
    public string PhotoPath { get; set; } = "";

    public int rank;
    public int win;
    public int lose;
    public int draw;
    public int score;
    public int level;

    public int ai_rule = 1;
    public int ai_mode = 2;
    public bool ai_reset_flag = false;
}

public static class User
{
    private const string PrefDbId = "omok_session_dbid";
    private const string PrefToken = "omok_session_token";
    private const string PrefEmail = "omok_session_email";
    private const string PrefName = "omok_session_name";
    private const string PrefUid = "omok_session_uid";
    private const string PrefProfileUrl = "omok_session_profile_url";
    private const string PrefLocale = "omok_session_locale";

    public static eTeam Color;
    public static bool IsMyTurn = false;
    public static DateTime MytrunStartTime = DateTime.Now;

    public static PlayerInfo myInfo = new PlayerInfo();
    public static PlayerInfo OppInfo = new PlayerInfo();

    public static long DBId = -1;
    public static long Id;
    public static string Uid = "";
    public static string Token = "";
    public static string EMail = "";
    public static string Locale = "ko";
    public static float Version;

    public static volatile bool LoginSuccess = false;
    public static volatile bool isSwitching = false;
    public static bool IsGuest => Uid == GuestDevice.Uid;
    public static bool OnceVersionNotify = false;

    public static PlayerState state = PlayerState.None;
    public static bool IsLogin = false;
    public static bool Auto = false;
    public static bool IsEnableScreenChat = false;
    public static int CurrentRoomId = 0;

    public static event Action? SessionUpdated;
    public static void NotifySessionUpdated() => SessionUpdated?.Invoke();

    public static void SaveSession()
    {
        if (DBId < 0 || string.IsNullOrEmpty(Token))
            return;

        Preferences.Default.Set(PrefDbId, DBId);
        Preferences.Default.Set(PrefToken, Token);
        Preferences.Default.Set(PrefEmail, EMail ?? "");
        Preferences.Default.Set(PrefName, myInfo.NickName ?? "");
        Preferences.Default.Set(PrefUid, Uid ?? "");
        Preferences.Default.Set(PrefProfileUrl, myInfo.PhotoPath ?? "");
        Preferences.Default.Set(PrefLocale, Locale ?? "ko");
    }

    public static bool TryLoadSavedSession()
    {
        long savedDbId = Preferences.Default.Get(PrefDbId, -1L);
        string savedToken = Preferences.Default.Get(PrefToken, "");
        if (savedDbId < 0 || string.IsNullOrEmpty(savedToken))
            return false;

        DBId = savedDbId;
        Token = savedToken;
        EMail = Preferences.Default.Get(PrefEmail, "");
        myInfo.NickName = Preferences.Default.Get(PrefName, "");
        Uid = Preferences.Default.Get(PrefUid, "");
        myInfo.PhotoPath = Preferences.Default.Get(PrefProfileUrl, "");
        Locale = Preferences.Default.Get(PrefLocale, "ko");
        return true;
    }

    public static void ClearSavedSession()
    {
        Preferences.Default.Remove(PrefDbId);
        Preferences.Default.Remove(PrefToken);
        Preferences.Default.Remove(PrefEmail);
        Preferences.Default.Remove(PrefName);
        Preferences.Default.Remove(PrefUid);
        Preferences.Default.Remove(PrefProfileUrl);
        Preferences.Default.Remove(PrefLocale);

        DBId = -1;
        Id = 0;
        Uid = "";
        Token = "";
        EMail = "";
        IsLogin = false;
        LoginSuccess = false;
        CurrentRoomId = 0;
        state = PlayerState.None;
        myInfo = new PlayerInfo();
        OppInfo = new PlayerInfo();
    }
}
