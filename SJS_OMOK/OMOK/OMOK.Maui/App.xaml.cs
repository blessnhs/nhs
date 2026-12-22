using OMOK.Network;
using OMOK.Views;

namespace OMOK;

public partial class App : Application
{
    private CancellationTokenSource? _networkCts;

    public App()
    {
        InitializeComponent();
        StartNetworkLoop();
    }

    protected override Window CreateWindow(IActivationState? activationState)
    {
        return new Window(new LobbyPage());
    }

    private void StartNetworkLoop()
    {
        _networkCts?.Cancel();
        _networkCts = new CancellationTokenSource();
        var token = _networkCts.Token;

        Task.Run(async () =>
        {
            while (!token.IsCancellationRequested)
            {
                try
                {
                    if (NetProcess.IsActivate)
                    {
                        NetProcess.start();
                        NetProcess.client.PacketRecvSync();
                        NetProcess.Loop();
                    }
                }
                catch (Exception ex)
                {
                    System.Diagnostics.Trace.TraceWarning("Network loop error: {0}", ex.Message);
                }

                await Task.Delay(30, token);
            }
        }, token);
    }

    protected override void OnSleep()
    {
        base.OnSleep();
    }

    protected override void OnResume()
    {
        base.OnResume();
    }
}
