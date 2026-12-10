using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading.Tasks;

using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace Antioch.View.Chat
{
	[XamlCompilation(XamlCompilationOptions.Compile)]
	public partial class ChatUserList : ContentPage
    {
		public ChatUserList (HashSet<string>List)
		{
			InitializeComponent ();


            listView.ItemsSource = List;
        }

        private async void OnClose(object sender, EventArgs e)
        {
            await Navigation.PopModalAsync();
        }


	}
}