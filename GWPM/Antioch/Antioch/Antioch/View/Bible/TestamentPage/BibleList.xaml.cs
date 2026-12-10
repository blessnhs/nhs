using Antioch.Util;
using System;
using System.Collections.Generic;
using System.Collections.ObjectModel;
using System.IO;
using System.Linq;
using System.Reflection;
using System.Text;
using System.Threading.Tasks;

using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Internals;
using Microsoft.Maui.Controls.Xaml;

namespace Antioch.TestamentPage
{
    public enum BibleSplite
    {
        OldTestament,
        NewTestament
    }


    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class BibleList : ContentView
    {

        void Handle_ItemSelected(object sender, Microsoft.Maui.Controls.SelectedItemChangedEventArgs e)
        {
            //선택된 아이템을 Contact 타입으로 변환
            var contact = e.SelectedItem as BibleTableInfo;

            User.CacheData.BibleName = contact.Name;

            var grid = this.Parent as Grid;

            int MaxChapterSize = BibleInfo.GetChapterSize(contact.Name);

            grid.Add(new Chapter(MaxChapterSize), 1, 0);

            //parentPage.Children[1] = new Chapter(MaxChapterSize);

            //parentPage.CurrentPage = parentPage.Children[1];
        }
        public BibleList(BibleSplite _type)
        {
            InitializeComponent();

            var assembly = IntrospectionExtensions.GetTypeInfo(typeof(BibleList)).Assembly;

            List<BibleTableInfo> LoadInfo = new List<BibleTableInfo>();
            int idInc = 0;
            if (_type == BibleSplite.NewTestament)
            {
                foreach(var data in BibleInfo.ListNewTestament)
                {
                    BibleTableInfo info = new BibleTableInfo();

                    info.Id = idInc++;
                    info.Name = data;
                    info.MaxChapterSize = BibleInfo.GetChapterSize(data);

                    LoadInfo.Add(info);
                }
            }
            else
            {
                foreach (var data in BibleInfo.ListOldTestament)
                {
                    BibleTableInfo info = new BibleTableInfo();

                    info.Id = idInc++;
                    info.Name = data;
                    info.MaxChapterSize = BibleInfo.GetChapterSize(data);

                    LoadInfo.Add(info);
                }
            }

            listView.ItemsSource = LoadInfo;
        }
    }
}
