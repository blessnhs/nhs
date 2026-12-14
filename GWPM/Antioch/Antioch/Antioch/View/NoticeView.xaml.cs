using Antioch.Util;
using System;
using System.Collections.Generic;
using System.IO;
using System.Linq;
using System.Text;
using System.Threading.Tasks;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace Antioch.View
{
    public class MyPosToBibleRead
    {
        public string begin_bibleName;
        public int begin_chapter;

        public string end_bibleName;
        public int end_chapter;
    }



    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class NoticeView : ContentView
    {
        public NoticeView()
        {
            InitializeComponent();

            RefreshData();
        }

        public DateTime UtcToStandardTime()
        {
            DateTime currentTime = DateTime.UtcNow;

            try
            {
                var ret = TimeZoneInfo.ConvertTimeBySystemTimeZoneId(currentTime, "Asia/Seoul");
                return ret;
            }
            catch(Exception e)
            {
                return currentTime;

            }
        }

        public DateTime WeekDateTime(DateTime dt, DayOfWeek startOfWeek)
        {
            dt = UtcToStandardTime();

            int diff = (7 + (dt.DayOfWeek - startOfWeek)) % 7;
            return dt.AddDays(-1 * diff).Date;
        }

        private static void GetNextPos(string BibleName, int Chapter, out string outbible, out int chapter)
        {
            outbible = "종료";
            chapter = 0;

            int CurrentMaxChapter = BibleInfo.GetChapterSize(BibleName);

            if (Chapter + 1 <= CurrentMaxChapter)
            {
                Chapter += 1;
                outbible = BibleName;
                chapter = Chapter;
            }
            else
            {
                //다음 성경
                string NextBible = BibleName;
                int currentPos = 0;
                foreach (var bible in BibleInfo.List)
                {
                    if (bible.Name == BibleName)
                        break;

                    currentPos++;
                }

                if (BibleInfo.List.Count > currentPos + 1)
                {
                    outbible = BibleInfo.List[currentPos + 1].Name;
                    chapter = 1;
                }
            }
        }

        private MyPosToBibleRead CalculateTodayBibleChapter(int addDay = 0)
        {
            MyPosToBibleRead readpos = new MyPosToBibleRead();

            var data =  LocalDataStore.ReadBibleReadPlan();
            if (data == null)
            {
                return null;
            }

            DateTime BeginTime = data.StartTime;

            DateTime MondayTime = WeekDateTime(DateTime.Now, DayOfWeek.Monday);

            MondayTime = MondayTime.AddDays(addDay);

            if (data.StartTime > MondayTime)
            {
                return null;
            }

            int DiffDay = (MondayTime - BeginTime).Days;

            var search = BibleInfo.List.Find(e => e.Name == data.BibleName);
            if (search == null)
                return null;

            int accChapterSize = 0;
            foreach (var bible in BibleInfo.List)
            {
                if (search.Id > bible.Id)
                    continue;


                int chapter = BibleInfo.GetChapterSize(bible.Name);

                int currChapter = DiffDay * data.Count;
                currChapter += data.BeginChapter;


                accChapterSize += chapter;


                if (currChapter <= accChapterSize)
                {
                    readpos.begin_bibleName = bible.Name;
                    readpos.begin_chapter = Math.Abs((accChapterSize - currChapter) - chapter);

                    string outbible = "";
                    int outchapter = 1;

                    string inbible = readpos.begin_bibleName;
                    int inchapter = readpos.begin_chapter;

                    for (int i = 0; i < data.Count - 1; i++)
                    {
                        GetNextPos(inbible, inchapter, out outbible, out outchapter);

                        inbible = outbible;
                        inchapter = outchapter;
                    }

                    readpos.end_bibleName = outbible;
                    readpos.end_chapter = outchapter;
                    break;
                }

            }

            return readpos;

        }


        private void SetNoticeLabel()
        {
            string Message = "";
            try
            {
                var NoticeFile = Path.Combine(System.Environment.GetFolderPath(System.Environment.SpecialFolder.Personal), "notice.txt");
                using (var reader = new StreamReader(NoticeFile, true))
                {
                    if (reader == null)
                        return;

                    string line;
                    while ((line = reader.ReadLine()) != null)
                    {
                        Message += line;
                        Message += "\n";
                    }
                }
            }
            catch (Exception e)
            {

            }

            notify.Text = Message.Trim();
            NoticeCard.IsVisible = notify.Text.Length > 0;
        }

        private void SetWorshipLabel()
        {
            string Message = "";
            try
            {
                var WorshipFile = Path.Combine(System.Environment.GetFolderPath(System.Environment.SpecialFolder.Personal), "worship.txt");
                using (var reader = new StreamReader(WorshipFile, true))
                {
                    if (reader == null)
                        return;

                    string line;
                    while ((line = reader.ReadLine()) != null)
                    {
                        Message += line;
                        Message += "\n";
                    }
                }
            }
            catch (Exception e)
            {

            }

            worship.Text = Message.Trim();
            WorshipCard.IsVisible = worship.Text.Length > 0;
        }
        private string shareTimeTable;

        private async void ShareSchedule(object sender, EventArgs e)
        {
            if (string.IsNullOrWhiteSpace(shareTimeTable))
                return;

            await Share.RequestAsync(new ShareTextRequest
            {
                Text = shareTimeTable,
                Title = "주간 성경 읽기"
            });
        }

        private void SetWeeklyReadTable()
        {
            Label[] labels = { label_mon, label_tue, label_wed, label_thu, label_fri, label_sat, label_sun };
            Grid[] rows = { day_mon, day_tue, day_wed, day_thu, day_fri, day_sat, day_sun };
            string[] days = { "월", "화", "수", "목", "금", "토", "일" };
            int today = ((int)UtcToStandardTime().DayOfWeek + 6) % 7;
            var schedule = new StringBuilder();

            for (int i = 0; i < labels.Length; i++)
            {
                var reading = CalculateTodayBibleChapter(i);
                string text = "읽기 일정 없음";
                if (!string.IsNullOrWhiteSpace(reading?.begin_bibleName))
                {
                    text = $"{reading.begin_bibleName} {reading.begin_chapter}장";
                    if (!string.IsNullOrWhiteSpace(reading.end_bibleName))
                        text += $" ~ {reading.end_bibleName} {reading.end_chapter}장";
                    schedule.Append(days[i]).Append("요일  ").AppendLine(text);
                }

                labels[i].Text = text;
                rows[i].BackgroundColor = Color.FromArgb(i == today ? "#FFF2CF" : "#F6F8FA");
            }

            shareTimeTable = schedule.ToString();
            ShareButton.IsEnabled = schedule.Length > 0;
            ShareButton.Opacity = ShareButton.IsEnabled ? 1 : 0.55;
        }

        private void AddMarkWord()
        {
            MarkedVerseCards.Children.Clear();
            foreach (var data in LocalDataStore.ReadUnderlining())
            {
#if GLOBAL
                var context = BibleInfo.GetContextText(BibleType.KJV, data.BibleName, data.Chapter, data.Verse);
#else
                var context = BibleInfo.GetContextText(BibleType.KRV, data.BibleName, data.Chapter, data.Verse);
#endif
                if (string.IsNullOrWhiteSpace(context))
                    continue;
                Helper.SpliteVerseText(context, out _, out string line);

                var content = new VerticalStackLayout { Spacing = 4 };
                content.Children.Add(new Label
                {
                    Text = $"{data.BibleName} {data.Chapter}장 {data.Verse}절", TextColor = Color.FromArgb("#14263B"),
                    FontAttributes = FontAttributes.Bold
                });
                content.Children.Add(new Label { Text = line, TextColor = Color.FromArgb("#344A60"), LineBreakMode = LineBreakMode.WordWrap });
                MarkedVerseCards.Children.Add(new Border
                {
                    Style = (Style)Resources["NoticeCard"],
                    Content = content
                });
            }
            MarkedVerses.IsVisible = MarkedVerseCards.Children.Count > 0;
        }

        public void RefreshData()
        {
            SetWeeklyReadTable();
            SetNoticeLabel();
            SetWorshipLabel();
            AddMarkWord();
        }
    }
}
