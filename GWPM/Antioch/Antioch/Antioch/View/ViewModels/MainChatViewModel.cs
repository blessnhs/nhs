using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.ComponentModel;
using System.Linq;
using System.Runtime.CompilerServices;
using System.Text;
using System.Threading.Tasks;
using System.Windows.Input;
using MvvmHelpers;
using Microsoft.Maui.Controls;
using System.Globalization;
using Antioch.View;

namespace Antioch
{
    public class MainChatViewModel : BaseViewModel
    {

        public ObservableRangeCollection<Message> Messages { get; }

        public ObservableRangeCollection<ChatRoomUser> RoomUser { get; }


        string outgoingText = string.Empty;

        public string OutGoingText
        {
            get { return outgoingText; }
            set { SetProperty(ref outgoingText, value); }
        }

        public ICommand SendCommand { get; set; }

        public ICommand ExitCommand { get; set; }
        public ICommand LocationCommand { get; set; }

        public void AddMessage(string text, string name, Message.type type) =>
            AddMessage(text, name, null, type);

        public void AddMessage(string text, string name, string timestring, Message.type type,
            string pictureUri = null, IReadOnlyList<byte[]> photos = null, ICommand videoCommand = null)
        {
            Messages.Add(new Message
            {
                Text = text,
                SenderName = name,
                ProfileUrl = pictureUri,
                Photos = photos,
                VideoCommand = videoCommand,
                MessageType = type,
                MessageDateTime = DateTime.TryParse(timestring, out var time) ? time : DateTime.Now
            });
        }

        public void AddChatUserMessage(string name)
        {
            ChatRoomUser usr = new ChatRoomUser();
            usr.User = name;

            RoomUser.Add(usr);
        }


        public MainChatViewModel()
        {
            // Initialize with default values
            Messages = new ObservableRangeCollection<Message>();
            RoomUser = new ObservableRangeCollection<ChatRoomUser>();


            SendCommand = new Command(() =>
            {

            });

            ExitCommand = new Command(() =>
            {

                var mainpage = (MainPage)Application.Current.MainPage;

                NetProcess.SendLeaveRoom(User.CurrentChatViewNumber);
            });

            LocationCommand = new Command(async () =>
            {
                try
                {
                    var local = await Geolocation.Default.GetLocationAsync(new GeolocationRequest(GeolocationAccuracy.Medium));
                    if (local == null)
                        return;

                    var map = $"https://maps.googleapis.com/maps/api/staticmap?center={local.Latitude.ToString(CultureInfo.InvariantCulture)},{local.Longitude.ToString(CultureInfo.InvariantCulture)}&zoom=17&size=400x400&maptype=street&markers=color:red%7Clabel:%7C{local.Latitude.ToString(CultureInfo.InvariantCulture)},{local.Longitude.ToString(CultureInfo.InvariantCulture)}&key=";

                    var message = new Message
                    {
                        Text = "I am here",
                        AttachementUrl = map,
                        MessageType = Message.type.Outgoing,
                        MessageDateTime = DateTime.Now
                    };

                    Messages.Add(message);

                }
                catch (Exception ex)
                {

                }
            });
        }

    }

}
