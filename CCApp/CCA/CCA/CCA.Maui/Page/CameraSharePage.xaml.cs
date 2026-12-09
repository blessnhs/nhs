using System;
using System.Collections.Generic;
using System.Linq;
using CCA.Navigation;
using DependencyHelper;

namespace CCA.Page;

public partial class CameraSharePage : PopupPage
{
    public sealed class ShareRow
    {
        public string GuestEmail { get; set; }
        public bool CanControl { get; set; }
        public string PermissionText => CanControl ? "제어 가능 (시청 + 원격 제어)" : "시청 전용";
    }

    private readonly string machineId;
    private readonly List<ShareRow> rows = new();

    public CameraSharePage(string targetMachineId, string cameraName)
    {
        InitializeComponent();
        machineId = targetMachineId;
        CameraNameLabel.Text = $"대상 카메라: {cameraName}";
    }

    protected override void OnAppearing()
    {
        base.OnAppearing();
        NetProcess.ShareListReceived += OnShareListReceived;
        NetProcess.CameraShared += OnCameraShared;
        NetProcess.CameraUnshared += OnCameraUnshared;
        NetProcess.SendShareList(machineId);
    }

    protected override void OnDisappearing()
    {
        NetProcess.ShareListReceived -= OnShareListReceived;
        NetProcess.CameraShared -= OnCameraShared;
        NetProcess.CameraUnshared -= OnCameraUnshared;
        base.OnDisappearing();
    }

    private void OnShareListReceived(SHARE_LIST_RES res)
    {
        if (!string.Equals(res.VarMachineId, machineId, StringComparison.Ordinal))
            return;

        rows.Clear();
        foreach (var s in res.VarShares)
        {
            rows.Add(new ShareRow
            {
                GuestEmail = s.VarGuestEmail,
                CanControl = s.VarCanControl,
            });
        }
        RefreshList();
    }

    private void OnCameraShared(SHARE_CAMERA_RES res)
    {
        if (!string.Equals(res.VarMachineId, machineId, StringComparison.Ordinal))
            return;

        if (res.VarCode == ErrorCode.Success)
        {
            GuestEmailEntry.Text = "";
            DependencyService.Get<MethodExt>()?.ShowToast($"{res.VarGuestEmail} 공유가 저장되었습니다.");
            NetProcess.SendShareList(machineId);
        }
        else if (res.VarCode == ErrorCode.CameraLimitExceeded)
        {
            DependencyService.Get<MethodExt>()?.ShowToast("카메라당 최대 10명까지 공유할 수 있습니다.");
        }
        else
        {
            DependencyService.Get<MethodExt>()?.ShowToast("공유 추가 실패: 올바른 다른 계정의 이메일을 입력해 주세요.");
        }
    }

    private void OnCameraUnshared(UNSHARE_CAMERA_RES res)
    {
        if (!string.Equals(res.VarMachineId, machineId, StringComparison.Ordinal))
            return;

        if (res.VarCode == ErrorCode.Success)
        {
            DependencyService.Get<MethodExt>()?.ShowToast("가족 공유를 해제했습니다.");
            NetProcess.SendShareList(machineId);
        }
    }

    private void RefreshList()
    {
        ShareListView.ItemsSource = null;
        ShareListView.ItemsSource = rows;
        EmptyShareLabel.IsVisible = rows.Count == 0;
    }

    private void OnAddShareClicked(object sender, EventArgs e)
    {
        string email = GuestEmailEntry.Text?.Trim() ?? "";
        if (string.IsNullOrWhiteSpace(email) || !email.Contains('@'))
        {
            DependencyService.Get<MethodExt>()?.ShowToast("공유할 가족의 Google 이메일을 입력하세요.");
            return;
        }
        NetProcess.SendShareCamera(machineId, email, CanControlSwitch.IsToggled);
    }

    private void OnTogglePermissionClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: string email })
            return;
        var row = rows.FirstOrDefault(r => string.Equals(r.GuestEmail, email, StringComparison.OrdinalIgnoreCase));
        if (row == null)
            return;
        NetProcess.SendShareCamera(machineId, email, !row.CanControl);
    }

    private async void OnRemoveShareClicked(object sender, EventArgs e)
    {
        if (sender is not Button { CommandParameter: string email })
            return;
        bool ok = await DisplayAlertAsync("공유 해제", $"{email}의 카메라 접근 권한을 회수할까요?", "해제", "취소");
        if (ok)
            NetProcess.SendUnshareCamera(machineId, email);
    }

    private async void OnCloseClicked(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.PopAsync();
    }
}
