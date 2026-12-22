using Google.Protobuf.Collections;

namespace OMOK.Views;

public class RankItemViewModel
{
    public string RankDisplay { get; set; } = "";
    public Color RankColor { get; set; } = Colors.White;
    public ImageSource AvatarSource { get; set; } = "sky.png";
    public string FlagImage { get; set; } = "ko.png";
    public string Name { get; set; } = "";
    public string LevelText { get; set; } = "";
    public string RecordText { get; set; } = "";
}

public partial class RankPage : ContentPage
{
    public RankPage(RepeatedField<global::Rank> list)
    {
        InitializeComponent();
        if (User.Locale != "ko")
        {
            TitleLabel.Text = "🏆 World Ranking TOP 100";
            EmptyLabel.Text = "No rankings available yet.";
        }

        var items = new List<RankItemViewModel>();
        foreach (var r in list)
        {
            string rankStr = r.VarRank switch
            {
                1 => "🥇",
                2 => "🥈",
                3 => "🥉",
                _ => r.VarRank.ToString()
            };
            Color rankColor = r.VarRank switch
            {
                1 => Color.FromArgb("#F59E0B"),
                2 => Color.FromArgb("#CBD5E1"),
                3 => Color.FromArgb("#D97706"),
                _ => Color.FromArgb("#94A3B8")
            };

            items.Add(new RankItemViewModel
            {
                RankDisplay = rankStr,
                RankColor = rankColor,
                AvatarSource = string.IsNullOrWhiteSpace(r.VarPicUri) ? "sky.png" : ImageSource.FromUri(new Uri(r.VarPicUri)),
                FlagImage = Helper.GetLocaleImageFile(r.VarContry),
                Name = string.IsNullOrWhiteSpace(r.VarName) ? "Player" : r.VarName,
                LevelText = Helper.LevelConverter(r.VarLevel),
                RecordText = User.Locale != "ko"
                    ? $"{r.VarWin}W {r.VarLose}L"
                    : $"{r.VarWin}승 {r.VarLose}패"
            });
        }

        RankListView.ItemsSource = items;
    }

    private async void OnBackClicked(object? sender, EventArgs e)
    {
        await Navigation.PopModalAsync();
    }
}
