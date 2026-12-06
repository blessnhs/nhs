using System;
using System.Collections.Generic;
using System.Text;
using Microsoft.Maui.Storage;

namespace CCA
{
   public class RegCam
    {
        public string MachineId;
        public string MachineName;
        public string Ip;
        public Int64 PlayerId;
    }

    public class User
    {
        private const string PrefDbId = "cca_session_dbid";
        private const string PrefToken = "cca_session_token";
        private const string PrefEmail = "cca_session_email";
        private const string PrefName = "cca_session_name";
        private const string PrefUid = "cca_session_uid";
        private const string PrefProfileUrl = "cca_session_profile_url";

        static public void SaveSession()
        {
            if (DBId <= 0 || string.IsNullOrEmpty(Token))
                return;

            Preferences.Default.Set(PrefDbId, DBId);
            Preferences.Default.Set(PrefToken, Token);
            Preferences.Default.Set(PrefEmail, EMail ?? "");
            Preferences.Default.Set(PrefName, Name ?? "");
            Preferences.Default.Set(PrefUid, Uid ?? "");
            Preferences.Default.Set(PrefProfileUrl, ProfileUrl ?? "");
        }

        static public bool TryLoadSavedSession()
        {
            long savedDbId = Preferences.Default.Get(PrefDbId, 0L);
            string savedToken = Preferences.Default.Get(PrefToken, "");
            if (savedDbId <= 0 || string.IsNullOrEmpty(savedToken))
                return false;

            DBId = savedDbId;
            Token = savedToken;
            EMail = Preferences.Default.Get(PrefEmail, "");
            Name = Preferences.Default.Get(PrefName, "");
            Uid = Preferences.Default.Get(PrefUid, "");
            string profile = Preferences.Default.Get(PrefProfileUrl, "");
            ProfileUrl = string.IsNullOrEmpty(profile) ? null : profile;
            return true;
        }

        static public void ClearSavedSession()
        {
            Preferences.Default.Remove(PrefDbId);
            Preferences.Default.Remove(PrefToken);
            Preferences.Default.Remove(PrefEmail);
            Preferences.Default.Remove(PrefName);
            Preferences.Default.Remove(PrefUid);
            Preferences.Default.Remove(PrefProfileUrl);

            DBId = 0;
            Clear();
        }

        static public void Clear()
        {
            LoginSuccess = false;
            RoomIdList.Clear();

            ProfileUrl = null;
            Uid = null;
            Token = null;
            Name = null;
            EMail = null;
        }

        static public bool isSwitching = false;


        static public bool LoginSuccess = false;

        static public HashSet<int> RoomIdList = new HashSet<int>();

        static public int CurrentChatViewNumber;

        static public float Version = 0;

        static public bool OnceVersionNotify = false;
        static public bool OnceUpdate = false;

        static public string ProfileUrl;
        static public string Uid;
        static public string Token;
        static public string Name;
        static public string EMail;
        static public long DBId;

        //내가 등록한 카메라 리스트
        static public Dictionary<string, RegCam> CamDic = new Dictionary<string, RegCam>();


    }
}
