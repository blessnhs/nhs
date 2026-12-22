using Android.Views;
using Android.Widget;
using AndroidApp = Android.App.Application;

namespace OMOK.Droid;

public class Method_Android : IMethodExt
{
    public void ShowToast(string message)
    {
        MainThread.BeginInvokeOnMainThread(() =>
        {
            var toast = Toast.MakeText(AndroidApp.Context, message, ToastLength.Short);
            toast?.SetGravity(GravityFlags.Center, 0, 5);
            toast?.Show();
        });
    }

    public string MachineId()
    {
        try
        {
            return Android.Provider.Settings.Secure.GetString(
                AndroidApp.Context.ContentResolver,
                Android.Provider.Settings.Secure.AndroidId) ?? "";
        }
        catch
        {
            return "";
        }
    }

    public string MachineName() => Android.OS.Build.Model ?? "OMOK";

    public void SwitchGoogleAccount()
    {
        MainActivity.activity?.SwitchGoogleAccount();
    }
}
