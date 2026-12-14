using Microsoft.Maui.Controls;
using System.Linq;

namespace Antioch.View.Chat;

public partial class ChatUserList : ContentPage
{
    private readonly MainChatView chat;

    public ChatUserList(MainChatView chat)
    {
        InitializeComponent();
        this.chat = chat;
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        chat.ParticipantsChanged += Refresh;
        Refresh();
    }

    protected override void OnDisappearing()
    {
        chat.ParticipantsChanged -= Refresh;
        base.OnDisappearing();
    }

    private void SearchChanged(object sender, TextChangedEventArgs e)
    {
        if (chat != null)
            Refresh();
    }

    private void Refresh()
    {
        string query = search.Text?.Trim() ?? string.Empty;
        var participants = chat.Participants.OrderBy(person => person.User, StringComparer.CurrentCulture).ToArray();
        title.Text = $"참가자 {participants.Length}명";
        listView.ItemsSource = participants.Where(person =>
            person.User.Contains(query, StringComparison.CurrentCultureIgnoreCase)).ToArray();
        listView.EmptyView = query.Length > 0 ? "검색 결과가 없습니다." : "표시할 참가자가 없습니다.";
    }

    private async void OnClose(object sender, EventArgs e) => await Navigation.PopModalAsync();
}
