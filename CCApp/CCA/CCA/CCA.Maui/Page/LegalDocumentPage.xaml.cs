using System;
using CCA.Navigation;

namespace CCA.Page;

public partial class LegalDocumentPage : PopupPage
{
    public LegalDocumentPage(LegalDocumentKind documentKind)
    {
        InitializeComponent();
        TitleLabel.Text = LegalPolicy.GetTitle(documentKind);
        ContentLabel.Text = LegalPolicy.GetContent(documentKind);
    }

    private async void OnCloseClicked(object sender, EventArgs e)
    {
        await PopupNavigation.Instance.PopAsync();
    }
}
