using System;
using MvvmHelpers;
using Humanizer;
using Microsoft.Maui.Controls;

namespace Antioch
{
    public class Message : ObservableObject
    {
        public enum type
        {
            Incoming,
            Outgoing,
            Info,
        };

        string text;

        public string Text
        {
            get { return text; }
            set { SetProperty(ref text, value); }
        }

        DateTime messageDateTime;

        public DateTime MessageDateTime
        {
            get { return messageDateTime; }
            set { SetProperty(ref messageDateTime, value); }
        }

        public string MessageTimeDisplay => MessageDateTime.Humanize();

        type messageType;

        public type MessageType
        {
            get { return messageType; }
            set { SetProperty(ref messageType, value); }
        }

        public bool HasAttachement => !string.IsNullOrEmpty(attachementUrl);

        string attachementUrl;

        public string AttachementUrl
        {
            get { return attachementUrl; }
            set { SetProperty(ref attachementUrl, value); }
        }

        public string SenderName { get; init; }
        public string Initial => string.IsNullOrWhiteSpace(SenderName) ? "?" : SenderName[..1];
        public ImageSource Photo => ChatRoomUser.GooglePhoto(ProfileUrl);
        public System.Collections.Generic.IReadOnlyList<byte[]> Photos { get; init; }
        public bool HasPhotos => Photos?.Count > 0;
        public System.Windows.Input.ICommand VideoCommand { get; init; }
        public bool HasVideo => VideoCommand != null;
        public bool HasText => !string.IsNullOrEmpty(Text);

        string profileUrl;

        public string ProfileUrl
        {
            get { return profileUrl; }
            set
            {
                if (SetProperty(ref profileUrl, value))
                    OnPropertyChanged(nameof(Photo));
            }
        }
    }


    public class ChatRoomUser : ObservableObject
    {
        public long Id { get; init; }
        public string Initial => string.IsNullOrWhiteSpace(User) ? "?" : User[..1];
        public ImageSource Photo { get; init; }

        internal static ImageSource GooglePhoto(string value)
        {
            if (!Uri.TryCreate(value, UriKind.Absolute, out var uri) || uri.Scheme != Uri.UriSchemeHttps ||
                !(uri.Host == "googleusercontent.com" || uri.Host.EndsWith(".googleusercontent.com", StringComparison.OrdinalIgnoreCase)))
                return null;
            return new UriImageSource { Uri = uri, CacheValidity = TimeSpan.FromDays(7) };
        }

        string user;

        public string User
        {
            get { return user; }
            set { SetProperty(ref user, value); }
        }
    }
}

