using CCA.Navigation;

namespace CCA.Page;

public partial class CameraPage : PopupPage
{
    public delegate void DoSomeDelegate(string parameter, Action<string> callback);
    public DoSomeDelegate OnControl;

    public CameraPage()
    {
        InitializeComponent();
        DeviceLabel.Text = DeviceInfo.Model;
        PreviewHost.Children.Add(new CCA.Droid.CameraPreviewSurface(this));
    }

    public void ControlCamera(string command)
    {
        OnControl?.Invoke(command, _ => { });
    }

    internal void UpdateStreamStatus(int viewers, int directPeers, int udpPeers, int width, int height,
        int bitrate, bool microphoneEnabled, int quality, int battery)
    {
        BroadcastLabel.Text = viewers == 0 ? "시청자 대기 중" : $"시청 요청 {viewers}명";
        BatteryLabel.Text = battery >= 0 ? $"배터리 {battery}%" : "배터리 확인 중";
        VideoLabel.Text = viewers == 0 ? $"미리보기 {width} × {height}" :
            $"영상 {width} × {height}  ·  설정 비트레이트 {bitrate / 1000:N0} kbps";
        RouteLabel.Text = $"직접 연결 {directPeers}  ·  UDP 연결 {udpPeers}";
        MicButton.Text = microphoneEnabled ? "마이크 켜짐" : "마이크 꺼짐";
        QualityLabel.Text = quality.ToString();
    }

    internal void ShowCameraError()
    {
        BroadcastLabel.Text = "카메라를 시작할 수 없습니다.";
        VideoLabel.Text = "카메라 권한과 다른 앱의 사용 여부를 확인하세요.";
    }

    private void OnCameraControl(object sender, EventArgs e)
    {
        if (sender is Button { CommandParameter: string command })
            ControlCamera(command);
    }

    private async void OnClose(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.RemovePageAsync(this);
    }
}
