using Android.Content;
using SafeFamily.Network;

namespace SafeFamily.Views;

/// <summary>자녀 폰에만 보이는 SOS 버튼과, 보호자가 확인했는지</summary>
public sealed class SosCard : ContentView
{
    private bool _sending;

    public void Show(SAFE_SOS? sos)
    {
        if (_sending)
            return;     // 보내는 중 표시를 지우지 않는다
        var rows = new VerticalStackLayout { Spacing = 10 };
        if (sos?.VarState == SAFE_SOS_STATE.SafeSosActive)
        {
            rows.Add(State($"SOS를 보냈습니다 · {Ui.Ago(sos.VarRaisedAt)}"));
            rows.Add(Ui.Body("보호자가 확인하면 여기에 표시됩니다. 급하면 바로 전화하세요."));
            rows.Add(Ui.AlarmButton("다시 보내기", SendAsync));
            rows.Add(Ui.SubButton("112에 전화", CallPoliceAsync));
            rows.Add(Ui.SubButton("이제 괜찮아요 (SOS 취소)", CancelAsync));
        }
        else
        {
            if (sos?.VarState == SAFE_SOS_STATE.SafeSosSeen && DateTimeOffset.UtcNow.ToUnixTimeMilliseconds() - sos.VarRaisedAt < TimeSpan.FromDays(1).TotalMilliseconds)
                rows.Add(Ui.Body($"{sos.VarSeenBy} 님이 SOS를 확인했습니다. ({Ui.Ago(sos.VarRaisedAt)}에 보낸 SOS)"));
            rows.Add(Ui.AlarmButton("SOS 보내기", ConfirmAsync));
            rows.Add(Ui.SubButton("112에 전화", CallPoliceAsync));
        }
        Content = Ui.Card(rows);
    }

    private static Label State(string text) => new() { Text = text, FontSize = 18, FontAttributes = FontAttributes.Bold, TextColor = Ui.Danger };

    private async Task ConfirmAsync()
    {
        string place = LocationService.HasPermission(Android.App.Application.Context)
            ? "위치 공유를 꺼 두었어도 지금 위치를 함께 보냅니다."
            : "위치 권한이 없어서 지금 위치는 보내지 못합니다.";
        if (await Ui.ConfirmAsync("SOS", $"모든 보호자의 폰을 크게 울립니다. {place}", "SOS 보내기"))
            await SendAsync();
    }

    private async Task SendAsync()
    {
        _sending = true;
        Content = Ui.Card(State("SOS를 보내는 중…"));
        string? problem = null;
        try
        {
            var result = await App.Current.SendSosAsync();
            if (result != SAFE_RESULT.SafeOk)
                problem = FamilyService.Describe(result);
        }
        catch (IOException)
        {
            problem = "인터넷에 연결되지 않아 SOS를 보내지 못했습니다.";
        }
        finally
        {
            _sending = false;
            App.Current.ShowState();
        }
        if (problem != null && await Ui.ConfirmAsync("SOS를 보내지 못했습니다", $"{problem}\n\n급하면 바로 전화하세요.", "112에 전화"))
            await CallPoliceAsync();
    }

    private static async Task CancelAsync()
    {
        var result = await App.Current.Family.CloseSosAsync(null);
        if (result != SAFE_RESULT.SafeOk)
            await Ui.AlertAsync(FamilyService.Describe(result));
    }

    // 번호가 입력된 전화 화면까지만 연다. 통화는 자녀가 직접 누른다.
    private static async Task CallPoliceAsync()
    {
        try
        {
            var dial = new Intent(Intent.ActionDial, Android.Net.Uri.Parse("tel:112"));
            dial.AddFlags(ActivityFlags.NewTask);
            Android.App.Application.Context.StartActivity(dial);
        }
        catch (ActivityNotFoundException)
        {
            await Ui.AlertAsync("이 기기에서는 전화를 걸 수 없습니다.");
        }
    }
}
