using System;
using System.Collections.Generic;
using System.Text;
using System.Threading.Tasks;

namespace DependencyHelper
{
    public interface FlatformPath
    {
        string GetPath();

    }

    public interface MethodExt
    {
        void Flash();
        string MachineId();
        string MachineName();

        void ShowToast(string message);


        void Notification(string message);
        void ShowAlertNotification(string title, string message);

        void Logout();


        void RestartApp();
    }
}