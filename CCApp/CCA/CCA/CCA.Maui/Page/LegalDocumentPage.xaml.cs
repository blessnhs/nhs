using System;
using CCA.Navigation;
using DependencyHelper;

namespace CCA.Page;

public partial class LegalDocumentPage : PopupPage
{
    private readonly LegalDocumentKind kind;

    public LegalDocumentPage(LegalDocumentKind documentKind)
    {
        InitializeComponent();
        kind = documentKind;
        TitleLabel.Text = LegalPolicy.GetTitle(kind);
        ContentLabel.Text = LegalPolicy.GetContent(kind);
    }

    private async void OnOpenWebClicked(object sender, EventArgs e)
    {
        try
        {
            string url = LegalPolicy.GetUrl(kind);
            if (!string.IsNullOrWhiteSpace(url))
                await Browser.Default.OpenAsync(url, BrowserLaunchMode.SystemPreferred);
        }
        catch (Exception ex)
        {
            ErrorReporter.Report("Legal", ex, "OpenWeb");
            DependencyService.Get<MethodExt>()?.ShowToast("웹 브라우저를 열 수 없습니다.");
        }
    }

    private async void OnCloseClicked(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.PopAsync();
    }
}
