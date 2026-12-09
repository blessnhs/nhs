using DependencyHelper;
using Google.Protobuf.Collections;
using CCA.Navigation;
using System;
using System.Collections.Generic;
using System.Linq;
using Microsoft.Maui.Controls;
using Microsoft.Maui.Controls.Xaml;

namespace CCA.Page
{
    [XamlCompilation(XamlCompilationOptions.Compile)]
    public partial class CameraListPage : PopupPage
    {
        public class Contact
        {
            public string Name { get; set; }
            public string Subtitle { get; set; }
            public string Status { get; set; }
            public string MachineId { get; set; }
            public bool IsShared { get; set; }
            public bool CanControl { get; set; }
        }

        private readonly List<Contact> items = new();
        private readonly bool subscriptionExpired;
        private readonly int totalCameraCount;

        public CameraListPage(RepeatedField<global::CameraInfo> recvCamList, bool subscriptionExpired = false, int totalCameraCount = 0)
        {
            InitializeComponent();
            this.subscriptionExpired = subscriptionExpired;
            this.totalCameraCount = Math.Max(totalCameraCount, recvCamList.Count);

            if (subscriptionExpired)
            {
                ExpiryNoticeBanner.IsVisible = true;
                ExpiryNoticeDetail.Text = this.totalCameraCount > 1
                    ? $"결제 만료로 전체 {this.totalCameraCount}대 중 1대만 표시됩니다. 구독을 갱신해 주세요."
                    : "결제 만료로 카메라 1대까지 표시됩니다. 프리미엄 구독을 갱신해 주세요.";
            }

            User.CamDic.Clear();
            foreach (var cam in recvCamList)
            {
                if (subscriptionExpired && User.CamDic.Count >= 1)
                    break;
                var reg = new RegCam
                {
                    Ip = cam.VarIp,
                    MachineId = cam.VarMachineId,
                    MachineName = cam.VarMachineName,
                    PlayerId = cam.VarPlayerId,
                    Battery = cam.HasVarBattery ? cam.VarBattery : -1,
                    IsShared = cam.VarIsShared,
                    CanControl = !cam.HasVarCanControl || cam.VarCanControl,
                    OwnerEmail = cam.VarOwnerEmail ?? "",
                };
                User.CamDic[cam.VarMachineId] = reg;
            }

            RebuildList();

            listView.ItemSelected += (object sender, SelectedItemChangedEventArgs e) =>
            {
                if (listView.SelectedItem == null)
                    return;

                Contact item = (Contact)e.SelectedItem;
                listView.SelectedItem = null;

                if (User.CamDic.TryGetValue(item.MachineId, out var camera))
                {
                    if (camera.PlayerId == 0)
                    {
                        DependencyService.Get<MethodExt>()?.ShowToast("현재 오프라인 상태인 카메라입니다.");
                        return;
                    }
                    NetProcess.SendWakeUpCamera(camera.PlayerId, item.MachineId);
                }
            };
        }

        protected override void OnAppearing()
        {
            base.OnAppearing();
            NetProcess.CameraRenamed += OnCameraRenamed;
            NetProcess.CameraUnshared += OnCameraUnshared;
        }

        protected override void OnDisappearing()
        {
            NetProcess.CameraRenamed -= OnCameraRenamed;
            NetProcess.CameraUnshared -= OnCameraUnshared;
            base.OnDisappearing();
        }

        private void OnCameraRenamed(RENAME_CAMERA_RES res)
        {
            if (res.VarCode == ErrorCode.Success)
            {
                RebuildList();
                DependencyService.Get<MethodExt>()?.ShowToast($"카메라 이름이 '{res.VarCamName}'(으)로 변경되었습니다.");
            }
            else
            {
                DependencyService.Get<MethodExt>()?.ShowToast("카메라 이름 변경에 실패했습니다.");
            }
        }

        private void OnCameraUnshared(UNSHARE_CAMERA_RES res)
        {
            if (res.VarCode == ErrorCode.Success && string.IsNullOrEmpty(res.VarGuestEmail))
            {
                User.CamDic.Remove(res.VarMachineId);
                RebuildList();
                DependencyService.Get<MethodExt>()?.ShowToast("공유 카메라를 목록에서 제거했습니다.");
            }
        }

        private void RebuildList()
        {
            items.Clear();
            foreach (var cam in User.CamDic.Values)
            {
                string onlineText = cam.PlayerId == 0
                    ? "오프라인"
                    : (cam.Battery >= 0 ? $"온라인 · {cam.Battery}%" : "온라인");
                string subtitle = cam.IsShared
                    ? $"공유({(cam.CanControl ? "제어가능" : "시청전용")}) · {cam.OwnerEmail}"
                    : cam.MachineId;

                items.Add(new Contact
                {
                    Name = string.IsNullOrWhiteSpace(cam.MachineName) ? cam.MachineId : cam.MachineName,
                    Subtitle = subtitle,
                    Status = onlineText,
                    MachineId = cam.MachineId,
                    IsShared = cam.IsShared,
                    CanControl = cam.CanControl,
                });
            }

            items.Sort((a, b) =>
            {
                int sharedCmp = a.IsShared.CompareTo(b.IsShared);
                return sharedCmp != 0 ? sharedCmp : string.Compare(a.Name, b.Name, StringComparison.CurrentCulture);
            });

            listView.ItemsSource = null;
            listView.ItemsSource = items;
            EmptyMessage.IsVisible = items.Count == 0;
        }

        private async void OnManageClicked(object sender, EventArgs e)
        {
            if (sender is not Button { CommandParameter: string machineId })
                return;
            if (!User.CamDic.TryGetValue(machineId, out var cam))
                return;

            if (cam.IsShared)
            {
                bool remove = await DisplayAlertAsync(
                    "공유 해제",
                    $"'{cam.MachineName}' 공유 카메라를 내 목록에서 제거할까요?",
                    "제거",
                    "취소");
                if (remove)
                    NetProcess.SendUnshareCamera(machineId, "");
                return;
            }

            string choice = await DisplayActionSheetAsync(
                cam.MachineName,
                "취소",
                "카메라 삭제",
                "이름 변경",
                "가족 공유 관리");

            switch (choice)
            {
                case "이름 변경":
                {
                    string newName = await DisplayPromptAsync(
                        "카메라 이름 변경",
                        "새 이름(예: 거실, 현관, 반려견방)을 입력하세요.",
                        accept: "저장",
                        cancel: "취소",
                        initialValue: cam.MachineName,
                        maxLength: 30);
                    if (!string.IsNullOrWhiteSpace(newName) && newName.Trim() != cam.MachineName)
                        NetProcess.SendRenameCamera(machineId, newName.Trim());
                    break;
                }
                case "가족 공유 관리":
                    await PopupNavigation.Instance.PushAsync(new CameraSharePage(machineId, cam.MachineName));
                    break;
                case "카메라 삭제":
                {
                    bool del = await DisplayAlertAsync(
                        "카메라 삭제",
                        $"'{cam.MachineName}' 카메라와 연결된 가족 공유를 모두 삭제할까요?",
                        "삭제",
                        "취소");
                    if (del)
                    {
                        NetProcess.SendDelCamera(machineId);
                        User.CamDic.Remove(machineId);
                        RebuildList();
                    }
                    break;
                }
            }
        }

        private async void OnRenewSubscriptionClicked(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PushAsync(new PremiumPage());
        }

        private void OnRefresh(object sender, EventArgs e)
        {
            NetProcess.SendReqCameraList();
        }

        private async void OnClose(object sender, EventArgs e)
        {
            await PopupNavigation.Instance.PopAsync();
        }
    }
}
