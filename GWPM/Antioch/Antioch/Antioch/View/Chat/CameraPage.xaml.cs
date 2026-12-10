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
	public partial class CameraPage : ContentPage
	{
		public CameraPage ()
		{
			InitializeComponent();
#if ANDROID
            Content = new BroadcastView(this);
#endif
		}

		public void DrawLayout()
        {
            var controlGrid = new Grid { RowSpacing = 1, ColumnSpacing = 1 ,BackgroundColor=Colors.Red};

            controlGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(2, GridUnitType.Star) });
            controlGrid.ColumnDefinitions.Add(new ColumnDefinition { Width = new GridLength(2, GridUnitType.Star) });

            for (int i = 0; i < 3; i++)
            {
                controlGrid.RowDefinitions.Add(new RowDefinition { Height = new GridLength(1, GridUnitType.Star) });
            }

            Content = new Label()
            {
                Text = "hllo"
            }  ;
        }



	}
}
