using System.Linq;
using Microsoft.Maui.Controls;

namespace Antioch;

public partial class RoomsPageView : ContentView
{
    private const int RoomsPerPage = 10;
    private const int VisiblePageNumbers = 5;
    private RoomInfo[] rooms = Array.Empty<RoomInfo>();
    private int currentPage = 1;

    public RoomsPageView()
    {
        InitializeComponent();
    }

    private void OnRoomEnterClicked(object sender, EventArgs args)
    {
        if (sender is Button { CommandParameter: int id })
            NetProcess.SendEnterRoom(id);
    }

    public void LoadRoomList(ROOM_LIST_RES res)
    {
        if (roomCount.Text != null && rooms.Length == res.VarRoomList.Count &&
            rooms.Zip(res.VarRoomList, (old, next) =>
                old.Id == next.VarId && old.Name == next.VarName && old.Count == next.VarCurrentCount).All(equal => equal))
            return;

        rooms = res.VarRoomList.Select(room => new RoomInfo
        {
            Id = room.VarId,
            Name = room.VarName,
            Count = room.VarCurrentCount
        }).ToArray();

        roomCount.Text = $"전체 {rooms.Length}개";
        emptyMessage.Text = "열린 채팅방이 없습니다.";
        ShowPage(currentPage);
    }

    private void ShowPage(int page)
    {
        int pageCount = Math.Max(1, (rooms.Length + RoomsPerPage - 1) / RoomsPerPage);
        int previousPage = currentPage;
        currentPage = Math.Clamp(page, 1, pageCount);
        var visibleRooms = rooms.Skip((currentPage - 1) * RoomsPerPage).Take(RoomsPerPage).ToArray();
        listView.ItemsSource = visibleRooms;
        if (previousPage != currentPage && visibleRooms.Length > 0)
            listView.ScrollTo(0, position: ScrollToPosition.Start, animate: false);

        pageButtons.Children.Clear();
        pageButtons.IsVisible = pageCount > 1;
        if (pageCount <= 1)
            return;

        AddPageButton("‹", "이전 페이지", currentPage - 1, currentPage > 1);
        int firstPage = Math.Max(1, Math.Min(currentPage - VisiblePageNumbers / 2, pageCount - VisiblePageNumbers + 1));
        int lastPage = Math.Min(pageCount, firstPage + VisiblePageNumbers - 1);
        for (int number = firstPage; number <= lastPage; number++)
            AddPageButton(number.ToString(), $"{number} 페이지", number, true, number == currentPage);
        AddPageButton("›", "다음 페이지", currentPage + 1, currentPage < pageCount);
    }

    private void AddPageButton(string text, string description, int targetPage, bool enabled, bool selected = false)
    {
        var button = new Button
        {
            Text = text,
            FontSize = 13,
            FontAttributes = selected ? FontAttributes.Bold : FontAttributes.None,
            TextColor = selected ? Color.FromArgb("#FFDC86") : Color.FromArgb("#14263B"),
            BackgroundColor = selected ? Color.FromArgb("#14263B") : Color.FromArgb("#EDF2F7"),
            CornerRadius = 8,
            Padding = new Thickness(4, 0),
            MinimumWidthRequest = 36,
            MinimumHeightRequest = 44,
            IsEnabled = enabled,
            Opacity = enabled ? 1 : 0.45
        };
        SemanticProperties.SetDescription(button, selected ? $"{description}, 현재 페이지" : description);
        button.Clicked += (_, _) =>
        {
            if (targetPage != currentPage)
                ShowPage(targetPage);
        };
        pageButtons.Children.Add(button);
    }

    private async void Clicked_Create(object sender, EventArgs e)
    {
        string name = await App.Current.MainPage.DisplayPromptAsync(
            "방 만들기", "채팅방 이름을 입력하세요.", accept: "만들기", cancel: "취소");

        if (name == null)
            return;

        if (name.Length > 1024)
        {
            await App.Current.MainPage.DisplayAlert("방 이름", "방 이름은 1024자까지 입력할 수 있습니다.", "확인");
            return;
        }

        NetProcess.SendMakeRoom(User.CacheData.UserName + "_" + name);
    }

    private void Clicked_Exit(object sender, EventArgs e)
    {
        var mainpage = (MainPage)Application.Current.MainPage;
        mainpage.LoadLobby();
    }
}
