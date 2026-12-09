using System;
using CCA.Navigation;
using Microsoft.Maui.Storage;

namespace CCA.Page;

public partial class TutorialPage : PopupPage
{
    private const string PrefHideTutorial = "cca_hide_tutorial_v1";

    public static bool IsHiddenByUser => Preferences.Default.Get(PrefHideTutorial, false);

    public TutorialPage(bool openedManually = false)
    {
        InitializeComponent();
        DontShowAgainCheckBox.IsChecked = openedManually ? IsHiddenByUser : false;
    }

    private void OnToggleDontShowLabel(object sender, TappedEventArgs e)
    {
        DontShowAgainCheckBox.IsChecked = !DontShowAgainCheckBox.IsChecked;
    }

    private async void OnStartClicked(object sender, EventArgs e)
    {
        Preferences.Default.Set(PrefHideTutorial, DontShowAgainCheckBox.IsChecked);
        await PopupNavigation.Instance.PopAsync();
    }
}
