using System;
using System.IO;
using Android.App;
using Android.Media;
using Android.OS;
using Android.Views;
using Android.Widget;
using DependencyHelper.Droid;
using Android.Graphics;
using Android.Content;
using AndroidX.Core.App;
using AndroidApp = Android.App.Application;
using Android.Runtime;
using CCA.Droid;

using CCA;

namespace DependencyHelper.Droid
{
    public class Method_Android : MethodExt
    {
        async public void Flash()
        {
            try
            {
                // Turn On
                await Flashlight.TurnOnAsync();

                // Turn Off
                await Flashlight.TurnOffAsync();
            }
            catch (FeatureNotSupportedException fnsEx)
            {
                // Handle not supported on device exception
            }
            catch (PermissionException pEx)
            {
                // Handle permission exception
            }
            catch (Exception ex)
            {
                // Unable to turn on/off flashlight
            }
        }


        public void ShowToast(string message)
        {
            MainThread.BeginInvokeOnMainThread(() =>
            {
                var toast = Android.Widget.Toast.MakeText(Android.App.Application.Context, message, ToastLength.Short);
                toast.SetGravity(GravityFlags.Center | GravityFlags.Center, 0, 5);
                toast.Show();
            });
        }

        public string MachineId()
        {
            try
            {
                return Android.Provider.Settings.Secure.GetString(Android.App.Application.Context.ContentResolver, Android.Provider.Settings.Secure.AndroidId);
            }
            catch(Exception e)
            {

            }

            return "";
        }
        public string MachineName()
        {
            return "";
        }

        public void Logout()
        {
            MainActivity.activity?.SwitchGoogleAccount();
        }

        public void RestartApp()
        {
            try
            {
                var intent = new Intent(MainActivity.activity, typeof(MainActivity));
                intent.PutExtra("crash", true);
                intent.AddFlags(ActivityFlags.ClearTop | ActivityFlags.ClearTask | ActivityFlags.NewTask);

                //  var pendingIntent = PendingIntent.GetActivity(MainActivity.context, 32514, intent, PendingIntentFlags.OneShot);

                MainActivity.activity.Finish();
                MainActivity.context.StartActivity(intent);

                NetProcess.IsActivate = false;
            }
            catch (Exception ex)
            {
                NotificationException(ex);
            }
        }

        // 로그 파일: 안드로이드 10+ 는 공용 Download 폴더에 직접 쓸 수 없어서(예외 → 알림까지 막힘) 앱 전용 폴더에 쓴다
        //   위치: /Android/data/com.blessnhs.cca/files/<name>  (PC 에 연결해서 볼 수 있음)
        static void AppendLog(string name, string message)
        {
            try
            {
                Android.Util.Log.Warn("CCA", message);
                var dir = AndroidApp.Context.GetExternalFilesDir(null)?.AbsolutePath ?? AndroidApp.Context.FilesDir.AbsolutePath;
                System.IO.File.AppendAllText(System.IO.Path.Combine(dir, name), DateTime.Now + " " + message + "\n");
            }
            catch (Exception)
            {
            }
        }

        // 알림 채널 "DE" (일반) / "CCA_ALERTS" (움직임·소리 감지 고우선순위)
        static bool channelCreated;
        static bool alertChannelCreated;
        static int nextAlertNotifyId = 1000;

        static void EnsureChannel(NotificationManager manager)
        {
            if (channelCreated || Build.VERSION.SdkInt < Android.OS.BuildVersionCodes.O)
                return;
            manager.CreateNotificationChannel(new NotificationChannel("DE", "CCA", NotificationImportance.Default));
            channelCreated = true;
        }

        static void EnsureAlertChannel(NotificationManager manager)
        {
            if (alertChannelCreated || Build.VERSION.SdkInt < Android.OS.BuildVersionCodes.O)
                return;
            var channel = new NotificationChannel("CCA_ALERTS", "CCA 움직임·소리 감지 알림", NotificationImportance.High);
            channel.EnableVibration(true);
            manager.CreateNotificationChannel(channel);
            alertChannelCreated = true;
        }

        public void ShowAlertNotification(string title, string message)
        {
            try
            {
                var manager = (NotificationManager)AndroidApp.Context.GetSystemService(AndroidApp.NotificationService);
                EnsureAlertChannel(manager);

                var intent = new Intent(AndroidApp.Context, typeof(MainActivity));
                intent.AddFlags(ActivityFlags.SingleTop | ActivityFlags.ClearTop);
                var pendingFlags = Build.VERSION.SdkInt >= BuildVersionCodes.M
                    ? PendingIntentFlags.UpdateCurrent | PendingIntentFlags.Immutable
                    : PendingIntentFlags.UpdateCurrent;
                var pendingIntent = PendingIntent.GetActivity(AndroidApp.Context, 0, intent, pendingFlags);

                var builder = Build.VERSION.SdkInt >= BuildVersionCodes.O
                    ? new Notification.Builder(AndroidApp.Context, "CCA_ALERTS")
                    : new Notification.Builder(AndroidApp.Context);

                var notification = builder
                    .SetContentTitle(title)
                    .SetContentText(message)
                    .SetSmallIcon(CCA.Droid.Resource.Drawable.xamagonBlue)
                    .SetLargeIcon(BitmapFactory.DecodeResource(AndroidApp.Context.Resources, CCA.Droid.Resource.Drawable.xamagonBlue))
                    .SetAutoCancel(true)
                    .SetContentIntent(pendingIntent)
                    .Build();

                int notifyId = System.Threading.Interlocked.Increment(ref nextAlertNotifyId);
                manager.Notify(notifyId, notification);
            }
            catch
            {
            }
        }

        public void Notification(string message)
        {
            AppendLog("erro_log.txt", message);

            try
            {
                var manager = (NotificationManager)AndroidApp.Context.GetSystemService(AndroidApp.NotificationService);
                EnsureChannel(manager);

                if (Build.VERSION.SdkInt >= Android.OS.BuildVersionCodes.O)
                {

                    var notification = new Notification.Builder(AndroidApp.Context, "DE")
                        .SetContentTitle(DateTime.Now.ToString() + " Notify!")
                        .SetContentText(message)
                        .SetSmallIcon(CCA.Droid.Resource.Drawable.xamagonBlue)
                        .SetLargeIcon(BitmapFactory.DecodeResource(AndroidApp.Context.Resources, CCA.Droid.Resource.Drawable.xamagonBlue))
                        .SetSmallIcon(CCA.Droid.Resource.Drawable.xamagonBlue)
                        .Build();

                    manager.Notify(1, notification);
                }
                else
                {
                    var notification = new Notification.Builder(Android.App.Application.Context)
                                                 .SetContentTitle(DateTime.Now.ToString() + " Notify!")
                                                 .SetContentText(message)
                                                 .SetSmallIcon(CCA.Droid.Resource.Drawable.xamagonBlue)
                                                 .SetLargeIcon(BitmapFactory.DecodeResource(AndroidApp.Context.Resources, CCA.Droid.Resource.Drawable.xamagonBlue))
                                                 .SetSmallIcon(CCA.Droid.Resource.Drawable.xamagonBlue)
                                                 .Build();

                    manager.Notify(1, notification);
                }
            }
            catch (Exception e)
            {

            }

 
        }


        static long lastReportTicks = -10000;

        static public void NotificationException(Exception ex)
        {
            string message = DateTime.Now.ToString() + " : " + ex.Message + "_" + ex.StackTrace + "_" + ex.Source;

            AppendLog("exception_log.txt", message);

            // 서버(QnA)로도 보내되 10초에 한 번까지만. 카메라 프레임 콜백 같은 곳에서 예외가 반복되면
            // 프레임마다(초당 수십 건) QNA_REQ 가 나가 서버 DB 가 넘쳤다
            long now = System.Environment.TickCount64;   // Android.OS.Environment 과 구분
            if (now - lastReportTicks < 10000)
                return;
            lastReportTicks = now;
            NetProcess.SendQNS(message);

        }
    }
}
