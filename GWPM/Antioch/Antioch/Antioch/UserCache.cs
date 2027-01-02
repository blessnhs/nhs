using System;
using System.Collections.Generic;
using System.Text;



namespace Antioch
{
    internal static class User
    {
        static public UserCacheData CacheData = new UserCacheData();

        static public bool LoginSuccess = false;
        public static long? PlayerId;
        public static string ProfilePictureUri;
        public static bool IsPremium;
        public static bool IsGuest;

        static public HashSet<int> RoomIdList = new HashSet<int>();

        static public int CurrentChatViewNumber;

        static public float Version = 0;

        static public bool OnceVersionNotify = false;
        static public bool OnceUpdate = false;
    }
}
