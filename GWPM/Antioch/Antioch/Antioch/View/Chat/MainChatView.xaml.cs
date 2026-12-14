using Antioch.View.Chat;
using Microsoft.Maui.Controls;
using System.Text;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Threading.Tasks;
using Microsoft.Maui.Media;

namespace Antioch;

public static class ViewModelLocator
{
    public static MainChatViewModel MainChatViewModel { get; } = new();
}

public partial class MainChatView : ContentView
{
    private bool openingVideo;
    private readonly MainChatViewModel vm = new();
    private readonly Dictionary<long, ChatRoomUser> participants = new();

    public MainChatView()
    {
        InitializeComponent();
        BindingContext = vm;
    }

    private async void OnSendClicked(object sender, EventArgs args)
    {
        string text = entry_message.Text;
        if (string.IsNullOrWhiteSpace(text))
            return;

        if (Encoding.UTF8.GetByteCount(text) > 1024)
        {
            await App.Current.Windows[0].Page.DisplayAlertAsync("메시지", "메시지를 조금 짧게 입력해 주세요.", "확인");
            return;
        }

        if (NetProcess.SendRoomMessage(text))
            entry_message.Text = string.Empty;
    }

    private async void OnPhotoClicked(object sender, EventArgs args)
    {
        var button = (Button)sender;
        var page = App.Current.Windows[0].Page;
        int room = User.CurrentChatViewNumber;
        button.IsEnabled = false;
        try
        {
            string choice = await page.DisplayActionSheetAsync("첨부", "취소", null, "사진 선택", "동영상 선택");
            if (choice == "사진 선택")
                await SendPhotos(room, page);
            else if (choice == "동영상 선택")
                await SendVideo(room, page);
        }
        catch (Exception ex)
        {
            System.Diagnostics.Debug.WriteLine(ex.GetType().Name);
            await page.DisplayAlertAsync("첨부 파일", "선택한 파일을 열거나 전송하지 못했습니다.", "확인");
        }
        finally
        {
            button.IsEnabled = true;
        }
    }

    private async Task SendPhotos(int room, Page page)
    {
        var picked = (await FilePicker.Default.PickMultipleAsync(new PickOptions
        {
            PickerTitle = "원본 사진 선택", FileTypes = FilePickerFileType.Images
        }))?.ToArray();
        if (picked == null || picked.Length == 0)
            return;

        if (picked.Length > RoomChatMedia.MaxPhotos)
        {
            await page.DisplayAlertAsync("사진 보내기", $"한 번에 사진 {RoomChatMedia.MaxPhotos}장까지 보낼 수 있습니다.", "확인");
            return;
        }

        var photos = new List<byte[]>(picked.Length);
        int remaining = RoomChatMedia.MaxPhotoBytes;
        byte[] buffer = new byte[64 * 1024];
        foreach (var photo in picked)
        {
            await using var input = await photo.OpenReadAsync();
            using var original = new MemoryStream();
            int read;
            while ((read = await input.ReadAsync(buffer.AsMemory())) > 0)
            {
                if (read > remaining)
                {
                    await page.DisplayAlertAsync("사진 보내기", "한 메시지에 담을 수 있는 원본 사진의 합계는 2MB입니다.", "확인");
                    return;
                }
                original.Write(buffer, 0, read);
                remaining -= read;
            }

            byte[] bytes = original.ToArray();
            if (RoomChatMedia.PhotoFormat(bytes) == null)
            {
                await page.DisplayAlertAsync("사진 보내기", "JPEG, PNG, WebP 사진을 선택해 주세요.", "확인");
                return;
            }
            photos.Add(bytes);
        }

        if (Parent != null && User.CurrentChatViewNumber == room &&
            !await Task.Run(() => NetProcess.SendRoomMessage("[사진]", photos, room)))
            await page.DisplayAlertAsync("사진 보내기", "사진 전송에 실패했습니다.", "확인");
    }

    private async Task SendVideo(int room, Page page)
    {
        var selected = await MediaPicker.Default.PickVideoAsync(new MediaPickerOptions { Title = "보낼 MP4 동영상 선택" });
        if (selected == null)
            return;

        if (!string.Equals(Path.GetExtension(selected.FileName), ".mp4", StringComparison.OrdinalIgnoreCase))
        {
            await page.DisplayAlertAsync("동영상 보내기", "MP4 형식의 동영상을 선택해 주세요.", "확인");
            return;
        }

        await using var input = await selected.OpenReadAsync();
        using var output = new MemoryStream();
        byte[] buffer = new byte[RoomChatMedia.VideoChunkBytes];
        int count;
        while ((count = await input.ReadAsync(buffer.AsMemory())) > 0)
        {
            if (output.Length + count > RoomChatMedia.MaxVideoBytes)
            {
                await page.DisplayAlertAsync("동영상 보내기", "동영상은 8MB까지 보낼 수 있습니다.", "확인");
                return;
            }
            output.Write(buffer, 0, count);
        }

        byte[] video = output.ToArray();
        if (video.Length < 12 || Encoding.ASCII.GetString(video, 4, 4) != "ftyp")
        {
            await page.DisplayAlertAsync("동영상 보내기", "올바른 MP4 동영상을 선택해 주세요.", "확인");
            return;
        }

        if (Parent != null && User.CurrentChatViewNumber == room &&
            !await Task.Run(() => NetProcess.SendRoomVideo(room, Guid.NewGuid().ToString("N"), video)))
            await page.DisplayAlertAsync("동영상 보내기", "동영상 전송에 실패했습니다.", "확인");
    }

    public void ReceiveMessage(RoomMessage message)
    {
        string name = message.VarName;
        var type = name == User.CacheData.UserName ? Message.type.Outgoing : Message.type.Incoming;
        var photos = new List<byte[]>();
        foreach (var photo in message.PhotosJpeg.Take(RoomChatMedia.MaxPhotos))
        {
            if (photo.Length <= RoomChatMedia.MaxPhotoBytes && RoomChatMedia.PhotoFormat(photo.Span) != null)
                photos.Add(photo.ToByteArray());
        }

        string encoded = message.ImageJpegBase64;
        if (photos.Count == 0 && encoded.Length is > 0 and <= 49152)
        {
            var buffer = new byte[encoded.Length / 4 * 3];
            if (Convert.TryFromBase64String(encoded, buffer, out int length) && RoomChatMedia.PhotoFormat(buffer.AsSpan(0, length)) is { Extension: "jpg" })
                photos.Add(buffer.AsSpan(0, length).ToArray());
        }

        Command playVideo = Guid.TryParseExact(message.VideoId, "N", out _)
            ? new Command(async () => await OpenVideo(message.VideoId))
            : null;
        vm.AddMessage(photos.Count == 0 && playVideo == null ? message.VarMessage : null,
            name, message.VarTime, type, message.PictureUri, photos, playVideo);
    }


    private async Task OpenVideo(string id)
    {
        if (openingVideo)
            return;

        openingVideo = true;
        var page = App.Current.Windows[0].Page;
        try
        {
            string path = await RoomChatMedia.DownloadVideoAsync(User.CurrentChatViewNumber, id);
            if (!await Launcher.Default.OpenAsync(new OpenFileRequest("동영상 재생", new ReadOnlyFile(path, "video/mp4"))))
                await page.DisplayAlertAsync("동영상 재생", "동영상을 열 수 있는 앱이 없습니다.", "확인");
        }
        catch (Exception)
        {
            await page.DisplayAlertAsync("동영상 재생", "동영상을 불러오지 못했습니다.", "확인");
        }
        finally
        {
            openingVideo = false;
        }
    }

    public void ReceiveMessage(string text, string name, Message.type type)
    {
        vm.AddMessage(text, name, type);
        ScrollEnd();
    }

    public void ScrollEnd()
    {
        if (vm.Messages.Count > 0 && Parent != null)
            Dispatcher.Dispatch(() =>
            {
                if (Parent != null)
                    MessagesListView.ScrollTo(vm.Messages[^1], ScrollToPosition.End, false);
            });
    }

    private async void OnMessageTapped(object sender, ItemTappedEventArgs e)
    {
        MessagesListView.SelectedItem = null;
        if (e.Item is Message { HasPhotos: true } message)
            await ChatPhotoGrid.ShowAlbum(message.Photos, 0);
    }



    public void UpdateParticipant(RoomUserInfo participant)
    {
        if (string.IsNullOrWhiteSpace(participant.VarName))
            return;

        participants[participant.VarIndex] = new ChatRoomUser
        {
            Id = participant.VarIndex,
            User = participant.VarName,
            Photo = ChatRoomUser.GooglePhoto(participant.PictureUri)
        };
        if (!string.IsNullOrWhiteSpace(participant.PictureUri))
            foreach (var message in vm.Messages)
                if (message.SenderName == participant.VarName && string.IsNullOrEmpty(message.ProfileUrl))
                    message.ProfileUrl = participant.PictureUri;
        ParticipantsChanged?.Invoke();
    }

    public void RemoveParticipant(long id, string name)
    {
        if (!participants.Remove(id) && id == 0)
        {
            var match = participants.Values.FirstOrDefault(member => member.User == name);
            if (match != null)
                participants.Remove(match.Id);
        }
        ParticipantsChanged?.Invoke();
    }

    internal event Action ParticipantsChanged;
    internal IEnumerable<ChatRoomUser> Participants => participants.Values;

    private async void List_Clicked(object sender, EventArgs e) =>
        await Navigation.PushModalAsync(new ChatUserList(this));

    private async void Cam_Clicked(object sender, EventArgs e)
    {
#if ANDROID
        if (!User.LoginSuccess || User.CurrentChatViewNumber <= 0)
            return;
        if (await Permissions.RequestAsync<Permissions.Camera>() != PermissionStatus.Granted ||
            await Permissions.RequestAsync<Permissions.Microphone>() != PermissionStatus.Granted)
            return;

        await Navigation.PushModalAsync(new RoomCallPage(User.CurrentChatViewNumber));
#else
        await App.Current.Windows[0].Page.DisplayAlertAsync("말씀마루", "Android에서 영상 통화를 이용할 수 있습니다.", "확인");
#endif
    }
}
