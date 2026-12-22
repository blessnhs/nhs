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
}
