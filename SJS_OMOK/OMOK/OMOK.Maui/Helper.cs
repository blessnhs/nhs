namespace OMOK;

public static class Helper
{
    public static void SET_X_Y_COLOR(sbyte X, sbyte Y, byte COLOR, ref int FLAG)
    {
        FLAG = X & 0xFF;

        int temp = Y & 0xFF;
        temp = temp << 8;
        FLAG = FLAG | temp;

        int _color = FLAG >> 16;
        _color = _color | COLOR;
        _color = _color << 16;
        FLAG = FLAG | _color;
    }

    public static bool Get_X_Y_COLOR(ref sbyte X, ref sbyte Y, ref byte Color, int FLAG)
    {
        X = (sbyte)(FLAG & 0xFF);
        Y = (sbyte)((FLAG >> 8) & 0xFF);
        Color = (byte)((FLAG >> 16) & 0x01);
        return true;
    }

    public static string GetLocaleImageFile(string? locale)
    {
        return locale switch
        {
            "ko" => "ko.png",
            "ja" => "jp.png",
            "zh-TW" => "tw.png",
            "fil" => "ph.png",
            _ => "ko.png"
        };
    }

    public static string LevelConverter(int level)
    {
        int o = 19 - level;
        if (o <= 0)
        {
            int l = Math.Abs(o) + 1;
            if (l >= 9)
                l = 9;

            return User.Locale != "ko" ? $"{l} Dan" : $"{l}단";
        }

        return User.Locale != "ko" ? $"{o} Kyu" : $"{o}급";
    }

    public const int MaxLevel = 27;

    public static int WinsRequiredForLevel(int level)
    {
        if (level <= 0) return 0;
        if (level > MaxLevel) level = MaxLevel;
        if (level <= 10) return level;
        if (level <= 18) return 10 + (level - 10) * 2;
        return 26 + (level - 18) * 3;
    }

    public static int CalcLevelFromWins(int totalWins)
    {
        if (totalWins <= 0) return 0;
        int lv = 0;
        for (int i = 1; i <= MaxLevel; i++)
        {
            if (totalWins >= WinsRequiredForLevel(i))
                lv = i;
            else
                break;
        }
        return lv;
    }

    public static OMOK.Baduk.BadukAiDifficulty GetAiDifficultyForLevel(int userLevel)
    {
        int lv = Math.Clamp(userLevel, 0, MaxLevel);
        if (lv <= 8) return OMOK.Baduk.BadukAiDifficulty.Easy;
        if (lv <= 18) return OMOK.Baduk.BadukAiDifficulty.Normal;
        return OMOK.Baduk.BadukAiDifficulty.Hard;
    }

    public static string GetAiDisplayGrade(int userLevel)
    {
        int lv = Math.Clamp(userLevel, 0, MaxLevel);
        return LevelConverter(lv);
    }
}
