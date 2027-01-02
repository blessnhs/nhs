using Microsoft.Maui.Controls.Shapes;

namespace BibleQuiz;

/// <summary>화면들이 같이 쓰는 색과 부품</summary>
public static class Ui
{
    public static readonly Color Primary = Color.FromArgb("#4A4FB5");
    public static readonly Color PrimarySoft = Color.FromArgb("#E6E7F7");
    public static readonly Color Background = Color.FromArgb("#F5F5FA");
    public static readonly Color Text = Color.FromArgb("#1F2033");
    public static readonly Color SubText = Color.FromArgb("#5D5F75");
    public static readonly Color Right = Color.FromArgb("#1B7F50");
    public static readonly Color RightSoft = Color.FromArgb("#DDF3E7");
    public static readonly Color Wrong = Color.FromArgb("#C23434");
    public static readonly Color WrongSoft = Color.FromArgb("#FBE3E3");

    public static Label Title(string text) => new() { Text = text, FontSize = 26, FontAttributes = FontAttributes.Bold, TextColor = Text };

    public static Label Heading(string text) => new() { Text = text, FontSize = 18, FontAttributes = FontAttributes.Bold, TextColor = Text, LineHeight = 1.2 };

    public static Label Body(string text) => new() { Text = text, FontSize = 16, TextColor = SubText, LineHeight = 1.3 };

    /// <summary>성경 본문</summary>
    public static Label Scripture(string text) => new() { Text = text, FontSize = 19, TextColor = Text, LineHeight = 1.4 };

    public static Border Card(View content, Color? background = null) => new()
    {
        Content = content,
        Padding = 16,
        BackgroundColor = background ?? Colors.White,
        StrokeThickness = 0,
        StrokeShape = new RoundRectangle { CornerRadius = 16 },
    };

    public static Button PrimaryButton(string text, Action action) => Button(text, Primary, Colors.White, action);

    public static Button SubButton(string text, Action action) => Button(text, Colors.White, Primary, action);

    public static Button Button(string text, Color background, Color foreground, Action action)
    {
        var button = new Button
        {
            Text = text,
            FontSize = 17,
            FontAttributes = FontAttributes.Bold,
            CornerRadius = 14,
            MinimumHeightRequest = 52,
            LineBreakMode = LineBreakMode.WordWrap,
        };
        Paint(button, background, foreground);
        button.Clicked += (_, _) => action();
        return button;
    }

    public static void Paint(Button button, Color background, Color foreground)
    {
        button.BackgroundColor = background;
        button.TextColor = foreground;
    }

    /// <summary>하나만 고르는 단추 묶음</summary>
    public static Grid Selector<T>((T Value, string Name)[] items, T selected, int columns, Action<T> changed) where T : notnull
    {
        var grid = new Grid { ColumnSpacing = 10, RowSpacing = 10 };
        for (int i = 0; i < columns; i++)
            grid.ColumnDefinitions.Add(new ColumnDefinition(GridLength.Star));
        var buttons = new List<Button>();
        for (int i = 0; i < items.Length; i++)
        {
            if (i % columns == 0)
                grid.RowDefinitions.Add(new RowDefinition(GridLength.Auto));
            int index = i;
            var button = SubButton(items[i].Name, () => { Show(index); changed(items[index].Value); });
            buttons.Add(button);
            grid.Add(button, i % columns, i / columns);
        }
        Show(Math.Max(0, Array.FindIndex(items, item => item.Value.Equals(selected))));
        return grid;

        void Show(int index)
        {
            for (int i = 0; i < buttons.Count; i++)
            {
                bool on = i == index;
                Paint(buttons[i], on ? PrimarySoft : Colors.White, on ? Primary : SubText);
                buttons[i].BorderColor = Primary;
                buttons[i].BorderWidth = on ? 2 : 0;
                SemanticProperties.SetDescription(buttons[i], on ? $"{items[i].Name}, 선택됨" : items[i].Name);
            }
        }
    }
}
