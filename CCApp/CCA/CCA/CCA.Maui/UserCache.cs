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
        public int Battery = -1;
        public bool IsShared;
        public bool CanControl = true;
        public string OwnerEmail;
    }

    public class User
    {
        private const string PrefDbId = "cca_session_dbid";
        private const string PrefToken = "cca_session_token";
        private const string PrefEmail = "cca_session_email";
        private const string PrefName = "cca_session_name";
        private const string PrefUid = "cca_session_uid";
        private const string PrefProfileUrl = "cca_session_profile_url";
        private const string PrefIsPremium = "cca_plan_is_premium";
        private const string PrefMaxCameras = "cca_plan_max_cameras";
        private const string PrefMaxStreamMinutes = "cca_plan_max_stream_minutes";

        public static event Action PlanChanged;

        static public void ApplyPlan(bool isPremium, int maxCameras, int maxStreamMinutes)
        {
            bool effectivePremium = SubscriptionPlan.ForceUnlockPremiumForTest || isPremium;
            IsPremium = effectivePremium;
            MaxCameras = effectivePremium
                ? Math.Max(maxCameras, SubscriptionPlan.PremiumMaxCameras)
                : (maxCameras > 0 ? maxCameras : SubscriptionPlan.FreeMaxCameras);
            MaxStreamMinutes = effectivePremium
                ? SubscriptionPlan.PremiumMaxStreamMinutes
                : (maxStreamMinutes > 0 ? maxStreamMinutes : SubscriptionPlan.FreeMaxStreamMinutes);

            Preferences.Default.Set(PrefIsPremium, IsPremium);
            Preferences.Default.Set(PrefMaxCameras, MaxCameras);
            Preferences.Default.Set(PrefMaxStreamMinutes, MaxStreamMinutes);

            PlanChanged?.Invoke();
        }

        static public void ResetPlan()
        {
            IsPremium = SubscriptionPlan.ForceUnlockPremiumForTest;
            MaxCameras = IsPremium ? SubscriptionPlan.PremiumMaxCameras : SubscriptionPlan.FreeMaxCameras;
            MaxStreamMinutes = IsPremium ? SubscriptionPlan.PremiumMaxStreamMinutes : SubscriptionPlan.FreeMaxStreamMinutes;
            Preferences.Default.Remove(PrefIsPremium);
            Preferences.Default.Remove(PrefMaxCameras);
            Preferences.Default.Remove(PrefMaxStreamMinutes);
            PlanChanged?.Invoke();
        }

        static public void SaveSession()
        {
            if (DBId < 0 || string.IsNullOrEmpty(Token))
                return;

            Preferences.Default.Set(PrefDbId, DBId);
            Preferences.Default.Set(PrefToken, Token);
            Preferences.Default.Set(PrefEmail, EMail ?? "");
            Preferences.Default.Set(PrefName, Name ?? "");
            Preferences.Default.Set(PrefUid, Uid ?? "");
            Preferences.Default.Set(PrefProfileUrl, ProfileUrl ?? "");
            Preferences.Default.Set(PrefIsPremium, IsPremium);
            Preferences.Default.Set(PrefMaxCameras, MaxCameras);
            Preferences.Default.Set(PrefMaxStreamMinutes, MaxStreamMinutes);
        }

        static public bool TryLoadSavedSession()
        {
            long savedDbId = Preferences.Default.Get(PrefDbId, -1L);
            string savedToken = Preferences.Default.Get(PrefToken, "");
            if (savedDbId < 0 || string.IsNullOrEmpty(savedToken))
                return false;

            DBId = savedDbId;
            Token = savedToken;
            EMail = Preferences.Default.Get(PrefEmail, "");
            Name = Preferences.Default.Get(PrefName, "");
            Uid = Preferences.Default.Get(PrefUid, "");
            string profile = Preferences.Default.Get(PrefProfileUrl, "");
            ProfileUrl = string.IsNullOrEmpty(profile) ? null : profile;
            IsPremium = SubscriptionPlan.ForceUnlockPremiumForTest || Preferences.Default.Get(PrefIsPremium, false);
            MaxCameras = IsPremium
                ? SubscriptionPlan.PremiumMaxCameras
                : Preferences.Default.Get(PrefMaxCameras, SubscriptionPlan.FreeMaxCameras);
            MaxStreamMinutes = IsPremium
                ? SubscriptionPlan.PremiumMaxStreamMinutes
                : Preferences.Default.Get(PrefMaxStreamMinutes, SubscriptionPlan.FreeMaxStreamMinutes);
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
            Preferences.Default.Remove("cca_fcm_token");

            DBId = -1;
            FcmToken = null;
            CamDic.Clear();
            ResetPlan();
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

        static public bool IsGuest => Uid == GuestDevice.Uid;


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
        static public long DBId = -1;

        static public bool IsPremium = SubscriptionPlan.ForceUnlockPremiumForTest;
        static public int MaxCameras = SubscriptionPlan.ForceUnlockPremiumForTest
            ? SubscriptionPlan.PremiumMaxCameras
            : SubscriptionPlan.FreeMaxCameras;
        static public int MaxStreamMinutes = SubscriptionPlan.ForceUnlockPremiumForTest
            ? SubscriptionPlan.PremiumMaxStreamMinutes
            : SubscriptionPlan.FreeMaxStreamMinutes;
        static public string FcmToken;

        private const string PrefAutoStartCamera = "cca_auto_start_camera_mode";
        private const string PrefCameraGuard = "cca_camera_guard_enabled";

        static public bool AutoStartCameraMode
        {
            get => Preferences.Default.Get(PrefAutoStartCamera, false);
            set => Preferences.Default.Set(PrefAutoStartCamera, value);
        }

        static public bool GetCameraGuardEnabled(bool defaultValue)
        {
            return Preferences.Default.ContainsKey(PrefCameraGuard)
                ? Preferences.Default.Get(PrefCameraGuard, defaultValue)
                : defaultValue;
        }

        static public void SetCameraGuardEnabled(bool enabled)
        {
            Preferences.Default.Set(PrefCameraGuard, enabled);
        }

        static public void SetFcmToken(string token)
        {
            if (string.IsNullOrWhiteSpace(token))
                return;
            FcmToken = token;
            Preferences.Default.Set("cca_fcm_token", token);
            if (LoginSuccess)
                NetProcess.SendRegisterPushToken(token);
        }

        static public string GetSavedFcmToken()
        {
            if (!string.IsNullOrWhiteSpace(FcmToken))
                return FcmToken;
            string saved = Preferences.Default.Get("cca_fcm_token", "");
            if (!string.IsNullOrWhiteSpace(saved))
                FcmToken = saved;
            return FcmToken;
        }

        //내가 등록한 카메라 리스트
        static public Dictionary<string, RegCam> CamDic = new Dictionary<string, RegCam>();


    }
}
