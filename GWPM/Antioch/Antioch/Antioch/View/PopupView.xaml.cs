using System;
using System.Collections.Generic;
using System.Linq;
using System.Text;
using System.Threading.Tasks;

using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace Antioch.View
{
	[XamlCompilation(XamlCompilationOptions.Compile)]
	public partial class PopupView : ContentView
	{
		ContentView _prevWindow;
		public PopupView (ContentView prevWindow, string content, string date)
		{
			InitializeComponent ();

			TextEditor.Text = content;
            DateLabel.Text = date;
			_prevWindow = prevWindow;
		}

		private async void OnCloseButtonClicked(object sender, EventArgs e)
		{
			var mainpage = (MainPage)Application.Current.MainPage;
			mainpage.LoadView(_prevWindow);
		}
	}
}
