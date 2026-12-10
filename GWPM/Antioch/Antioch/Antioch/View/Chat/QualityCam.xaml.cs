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
    public partial class QualityCam : ContentPage
    {
        public QualityCam()
        {
            InitializeComponent();
#if ANDROID
            Content = new BroadcastView(this);
#endif
        }
    }
}
