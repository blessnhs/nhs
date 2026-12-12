using Android.Views;
using Antioch.View;
using FullCameraApp.Droid;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Handlers;

namespace Antioch;

internal sealed class BroadcastView : Microsoft.Maui.Controls.View
{
    public ContentPage Owner { get; }

    public BroadcastView(ContentPage owner) => Owner = owner;
}

internal sealed class BroadcastViewHandler : ViewHandler<BroadcastView, Android.Views.View>
{
    public BroadcastViewHandler() : base(ViewMapper) { }

    protected override Android.Views.View CreatePlatformView()
    {
        var qualityPage = (QualityCam)VirtualView.Owner;
        var broadcast = new QualityCamRenderer(Context);
        broadcast.Initialize(qualityPage);
        return broadcast;
    }
}
