using System;
using System.Collections.Generic;
using System.Text;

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

        static public void Clear()
        {
            LoginSuccess = false;
            CacheData = new UserCacheData();
            RoomIdList.Clear();

            ProfileUrl = null;
            Uid = null;
            Token = null;
            Name = null;
            EMail = null;
        }

        static public bool isSwitching = false;

        static public UserCacheData CacheData = new UserCacheData();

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

        // 구글 로그인 없이 쓸 로그인 ID를 준비한다 (LOGIN_REQ2용, 2026-12-01).
        // 기기 고유 ID(Android ID)를 쓰고, 얻을 수 없으면 GUID를 만들어 앱 설정에 저장해 계속 같은 값을 쓴다.
        // 표시 이름이 없으면 기기 모델명을 쓴다.
        static public void EnsureLocalLogin()
        {
            if (string.IsNullOrEmpty(Uid))
            {
                string id = Xamarin.Essentials.Preferences.Get("local_login_id", "");

                if (string.IsNullOrEmpty(id))
                {
                    try
                    {
                        id = Xamarin.Forms.DependencyService.Get<DependencyHelper.MethodExt>()?.MachineId();
                    }
                    catch (Exception)
                    {
                        id = null;
                    }

                    if (string.IsNullOrEmpty(id))
                        id = Guid.NewGuid().ToString("N");

                    Xamarin.Essentials.Preferences.Set("local_login_id", id);
                }

                Uid = id;
            }

            if (string.IsNullOrEmpty(Name))
            {
                try
                {
                    Name = Xamarin.Essentials.DeviceInfo.Model;
                }
                catch (Exception)
                {
                }

                if (string.IsNullOrEmpty(Name))
                    Name = Uid;
            }

            if (Token == null)
                Token = "";
        }

        //내가 등록한 카메라 리스트
        static public Dictionary<string, RegCam> CamDic = new Dictionary<string, RegCam>();


    }
}
