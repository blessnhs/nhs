using System;
using System.Collections.Generic;
using System.Threading.Tasks;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;
using Antioch.Util;

namespace Antioch
{
    public sealed class BibleScrollView : ScrollView
    {
        internal Action<double> ZoomBy { get; set; }
    }

    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class BibleView : ContentView
    {
        private readonly Dictionary<int, Grid> verseRows = new();
        private readonly List<(Label Label, double Offset)> zoomLabels = new();
        private double readerFontSize;

        public void DrawMainText(StackLayout layout, BibleType type = BibleType.KRV)
        {
            string book = User.CacheData.BibleName;
            int chapter = User.CacheData.Chapter;
            double fontSize = readerFontSize;
            bool showKjv = User.CacheData.EnalbeKJV;
            int verseCount = BibleInfo.GetVerseSize(book, chapter, type);
            if (showKjv)
                verseCount = Math.Max(verseCount, BibleInfo.GetVerseSize(book, chapter, BibleType.KJV));

            var highlights = new Dictionary<int, string>();
            foreach (var item in LocalDataStore.ReadUnderlining())
                if (item.BibleName == book && item.Chapter == chapter)
                    highlights[item.Verse] = item.Color;

            verseRows.Clear();
            zoomLabels.Clear();
            var content = new VerticalStackLayout { Spacing = 0, Padding = new Thickness(14, 4) };
            for (int verse = 1; verse <= verseCount; verse++)
            {
                int verseNumber = verse;
                string primary = WithoutVerseNumber(BibleInfo.GetContextText(type, book, chapter, verse), verse);
                string english = showKjv
                    ? WithoutVerseNumber(BibleInfo.GetContextText(BibleType.KJV, book, chapter, verse), verse)
                    : string.Empty;
                if (primary.Length == 0 && english.Length == 0)
                    continue;

                var row = new Grid
                {
                    ColumnDefinitions = { new ColumnDefinition(new GridLength(30)), new ColumnDefinition(GridLength.Star) },
                    ColumnSpacing = 8,
                    Padding = new Thickness(0, 11)
                };
                row.Add(new Label
                {
                    Text = verse.ToString(), FontSize = 13, FontAttributes = FontAttributes.Bold,
                    TextColor = Color.FromArgb("#795B24"), HorizontalTextAlignment = TextAlignment.End,
                    Margin = new Thickness(0, 4, 0, 0)
                });

                var body = new VerticalStackLayout { Spacing = 7 };
                row.Add(body, 1);
                if (primary.Length > 0)
                {
                    var label = new Label
                    {
                        Text = primary, FontSize = fontSize, LineHeight = 1.26,
                        TextColor = Color.FromArgb("#14263B"), LineBreakMode = LineBreakMode.WordWrap
                    };
                    highlights.TryGetValue(verse, out string color);
                    label.BackgroundColor = HighlightColor(color);
                    var tap = new TapGestureRecognizer();
                    tap.Tapped += async (_, _) => await EditHighlight(label, book, chapter, verseNumber);
                    label.GestureRecognizers.Add(tap);
                    body.Children.Add(label);
                    zoomLabels.Add((label, 0));
                }

                if (english.Length > 0)
                {
                    var translation = new Label
                    {
                        Text = english, FontSize = Math.Max(12, fontSize - 2), LineHeight = 1.22,
                        TextColor = Color.FromArgb("#536679"), LineBreakMode = LineBreakMode.WordWrap
                    };
                    body.Children.Add(translation);
                    zoomLabels.Add((translation, -2));
                }

                if (verseRows.Count > 0)
                    content.Children.Add(new BoxView { HeightRequest = 1, Color = Color.FromArgb("#ECE8DE") });
                verseRows[verse] = row;
                content.Children.Add(row);
            }

            layout.Children.Add(new Border
            {
                Stroke = Color.FromArgb("#E5E0D4"),
                StrokeShape = new Microsoft.Maui.Controls.Shapes.RoundRectangle { CornerRadius = 16 },
                BackgroundColor = Colors.White,
                Content = content
            });
            layout.Children.Add(new Label
            {
                Text = "성경전서 개역한글판의 저작권은\n(재) 대한성서공회에 있습니다.",
                FontSize = 12, TextColor = Color.FromArgb("#536679"),
                HorizontalTextAlignment = TextAlignment.Center, Margin = new Thickness(0, 16, 0, 0)
            });
        }

        private static string WithoutVerseNumber(string text, int verse)
        {
            text = text.Trim();
            string number = verse.ToString();
            return text.StartsWith(number, StringComparison.Ordinal) && text.Length > number.Length &&
                char.IsWhiteSpace(text[number.Length]) ? text[number.Length..].TrimStart() : text;
        }

        private static Color HighlightColor(string color) => color switch
        {
            "빨강" => Color.FromArgb("#FADBD9"),
            "노랑" => Color.FromArgb("#FFF0B3"),
            "녹색" or "파랑" => Color.FromArgb("#DEF0C9"),
            _ => Colors.Transparent
        };

        private static async Task EditHighlight(Label label, string book, int chapter, int verse)
        {
            const string remove = "표시 지우기";
            string action = await App.Current.Windows[0].Page.DisplayActionSheetAsync(
                $"{book} {chapter}:{verse}", "취소", null, "빨강", "노랑", "녹색", remove);
            switch (action)
            {
                case "빨강":
                case "노랑":
                case "녹색":
                    LocalDataStore.InsertUnderlining(book, chapter, verse, action);
                    label.BackgroundColor = HighlightColor(action);
                    break;
                case remove:
                    LocalDataStore.DeleteUnderlining(book, chapter, verse);
                    label.BackgroundColor = Colors.Transparent;
                    break;
            }
        }

        //선택한 절로 이동하기
        private void GotoFocusLabel(ScrollView scrollView,int Verse)
        {
            if (Verse == 1)
                _ = scrollView.ScrollToAsync(0, 0, false);
            else if (verseRows.TryGetValue(Verse, out var row))
                _ = scrollView.ScrollToAsync(row, ScrollToPosition.Start, false);
        }

        //ui 갱신
        public void RefreshData()
        {
#if GLOBAL
            OldT.Text = "OldT";
            NewT.Text = "NewT";

            Title.Text = User.CacheData.BibleName + " " + User.CacheData.Chapter.ToString() + "Chapter";
#else
            OldT.Text = "구약";
            NewT.Text = "신약";
            Title.Text = User.CacheData.BibleName + " " + User.CacheData.Chapter.ToString() + "장";
#endif
            MainLayout.Children.Clear();
            DrawMainText(MainLayout);

            LocalDataStore.Upsert(User.CacheData);

            GotoFocusLabel(scrollView, User.CacheData.Verse);
        }

        public BibleView()
        {
            InitializeComponent();
            readerFontSize = Math.Clamp(User.CacheData.FontSize, 12, 56);
            scrollView.ZoomBy = ZoomText;
#if !ANDROID
            var pinch = new PinchGestureRecognizer();
            pinch.PinchUpdated += (_, e) =>
            {
                if (e.Status == GestureStatus.Running)
                    ZoomText(e.Scale);
            };
            scrollView.GestureRecognizers.Add(pinch);
#endif
            RefreshData();
        }

        private void ZoomText(double scale)
        {
            if (!double.IsFinite(scale) || scale <= 0)
                return;

            double size = Math.Clamp(readerFontSize * scale, 12, 56);
            if (size == readerFontSize)
                return;

            readerFontSize = size;
            foreach (var (label, offset) in zoomLabels)
                label.FontSize = Math.Max(12, size + offset);
        }

        //구약 성경 버튼 클릭
        async void Handle_Clicked_OldTestament(object sender, System.EventArgs e)
        {
            var grid = this.Parent as Grid;

            PageOldTestament bible = new PageOldTestament();
            grid.Children.Clear();
            grid.Children.Add(bible);
        }

        //신약 성경 버튼 클릭
        async void Handle_Clicked_NewTestament(object sender, System.EventArgs e)
        {
            var grid = this.Parent as Grid;

            PageNewTestament bible = new PageNewTestament();
            grid.Children.Clear();
            grid.Children.Add(bible);
        }

        //공유 버튼 클릭
        async void Handle_Clicked_Shared(object sender, System.EventArgs e)
        {
#if GLOBAL
            await ShareText(User.CacheData.BibleName +" " + User.CacheData.Chapter + "Chapter Read.");
#else
            await ShareText(User.CacheData.BibleName + " " + User.CacheData.Chapter + "장 까지 읽었습니다.");
#endif
        }

        //다음 성경 가져오기
        async void Handle_Clicked_Next(object sender, System.EventArgs e)
        {
            int CurrentMaxChapter = BibleInfo.GetChapterSize(User.CacheData.BibleName);

            if(User.CacheData.Chapter + 1 <= CurrentMaxChapter)
            {
                User.CacheData.Chapter += 1;

                User.CacheData.Verse = 1;

                RefreshData();
            }
            else
            {
                //다음 성경
               string NextBible = User.CacheData.BibleName;
               int currentPos = 0;
               foreach( var bible in BibleInfo.List)
               {
                    if (bible.Name == User.CacheData.BibleName)
                        break;

                    currentPos++;
               }

               if(BibleInfo.List.Count > currentPos + 1)
                {
                    User.CacheData.BibleName = BibleInfo.List[currentPos + 1].Name;
                    User.CacheData.Chapter = 1;
                    User.CacheData.Verse = 1;

                    RefreshData();
                }
            }
        }
        //이전 성경 가져오기
        async void Handle_Clicked_Prev(object sender, System.EventArgs e)
        {
            int CurrentMaxChapter = BibleInfo.GetChapterSize(User.CacheData.BibleName);

            //최소 1장보다 커야한다.
            if (User.CacheData.Chapter - 1 < 0)
            {
                User.CacheData.Chapter -= 1;

                RefreshData();
            }
            else
            {
                //다음 성경
                string NextBible = User.CacheData.BibleName;
                int currentPos = 0;
                foreach (var bible in BibleInfo.List)
                {
                    if (bible.Name == User.CacheData.BibleName)
                        break;

                    currentPos++;
                }

                if (0 <= ( currentPos - 1) && User.CacheData.Chapter == 1)
                {
                    User.CacheData.BibleName = BibleInfo.List[currentPos - 1].Name;
                    User.CacheData.Chapter = BibleInfo.GetChapterSize(User.CacheData.BibleName);
                    User.CacheData.Verse = 1;
                }
                else
                {
                    int chapter = User.CacheData.Chapter - 1;
                    if (chapter < 1)
                        chapter = 1;

                    User.CacheData.BibleName = BibleInfo.List[currentPos].Name;
                    User.CacheData.Chapter = chapter;
                    User.CacheData.Verse = 1;
                }

                RefreshData();
            }
        }

        public async Task ShareText(string text)
        {
            await Share.RequestAsync(new ShareTextRequest
            {
                Text = text,
                Title = "Bible Read Share"
            });
        }

        public async Task ShareUri(string uri)
        {
            await Share.RequestAsync(new ShareTextRequest
            {
                Uri = uri,
                Title = "Share Web Link"
            });
        }
    }


}
