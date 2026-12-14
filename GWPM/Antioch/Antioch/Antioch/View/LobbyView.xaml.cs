using DependencyHelper;
using System;
using System.Collections.Generic;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Threading.Tasks;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace Antioch.View
{
    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class LobbyView : ContentView
    {
        public RoomsPageView roompage = new RoomsPageView();
        public Dictionary<int,MainChatView> chatpage = new Dictionary<int, MainChatView>();



        public MainChatView GetCurrentChatView()
        {
            if (chatpage.Count() == 0)
                return null;

            return chatpage[User.CurrentChatViewNumber];
        }

        public void LoadRoomPageView()
        {
            LoadView(roompage);
        }

        public LobbyView()
        {
            InitializeComponent();
            banner_image.Source = ImageSource.FromResource("Antioch.Resource.Image.banner.png", Assembly.GetExecutingAssembly());

#if GLOBAL

#else
            Noti.Text = "공지";
            LChat.Text = "채팅";
            LBible.Text = "성경";

            LPlan.Text = "계획";

            LQnA.Text = "질문";

#endif

        }


        void OnTapped(object sender, EventArgs e)
        {
            try
            {
                var sndObject = (Frame)sender;

                switch (sndObject.StyleId)
                {
                    case "Notice":
                        LoadView(new NoticeView());
                        break;
                    case "Chat":
                        {
                            if (User.LoginSuccess == false)
                            {
#if GLOBAL
                                if (Device.RuntimePlatform == Device.Android)
                                    DependencyService.Get<Toast>()?.Show("need to log in");
#else
                                DependencyService.Get<Toast>()?.Show("로그인해야 합니다");
#endif
                                var mainpage = (MainPage)Application.Current.MainPage;

                                mainpage.LoadSetting();
                            }
                            else
                            {
                                NetProcess.SendRoomList();
                                LoadView(roompage);
                            }
                            //if(GetCurrentChatView() == null)
                            //    LoadView(roompage);
                            //else
                            //    LoadView(GetCurrentChatView());
                        }
                        break;

                    case "Plan":
                        LoadView(new BibleReadPlan());
                        break;
                    case "QnA":

                        LoadView(new QnAView());
                        break;
                    case "Bible":
                        LoadView(new BibleView());
                        break;
                }
            }
            catch(Exception)
            {

            }
        }


        public void LoadView(ContentView view)
        {
            if (this.Parent == null)
            {
                var mainpage = (MainPage)Application.Current.MainPage;
                mainpage.LoadView(view);
            }
            else
            {
                var grid = this.Parent as Grid;
                grid.Children.Clear();
                grid.Children.Add(view);
            }
        }
    }
}