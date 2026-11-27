using System.Drawing.Drawing2D;
using System.Runtime.InteropServices;
namespace DesktopGlass;

internal sealed class SettingsForm : Form
{
    private static readonly Color paper = Color.FromArgb(241, 244, 249);
    private static readonly Color ink = Color.FromArgb(23, 31, 46);
    private static readonly Color selection = Color.FromArgb(221, 232, 249);
    private static readonly Color accent = Color.FromArgb(40, 83, 145);
    private static readonly Color line = Color.FromArgb(217, 226, 238);
    private static readonly string[] surfaceNames = ["任务栏", "开始菜单", "开始菜单展开文件夹", "隐藏托盘"];
    private readonly Label surfaceTitle, sharedSurfaces;
    private readonly ComboBox configurations;
    private readonly Button saveConfiguration, applyConfiguration;
    private readonly Action<Surface, int, Appearance> writeConfiguration;
    private static readonly (string Label, int? Color)[] palette =
    [
        ("随环境取色", null), ("冰蓝", unchecked((int)0xFFDCE8F7)), ("雾白", unchecked((int)0xFFEFF1F3)),
        ("暖砂", unchecked((int)0xFFEAD9CC)), ("深灰蓝", unchecked((int)0xFF263348))
    ];

    private readonly Func<Preferences> read;
    private readonly Action<Surface, Appearance> write;
    private readonly Button[] surfaces = new Button[4];
    private static readonly Material[] presetMaterials = [Material.Clear, Material.Frost, Material.Contrast, Material.Glass];
    private readonly Button[] materials = new Button[presetMaterials.Length];
    private readonly Button[] colors = new Button[palette.Length];
    private readonly Button[] textOptions = new Button[3];
    private readonly FlowLayoutPanel textSettings;
    private readonly Button customColor;
    private readonly (FlowLayoutPanel Row, Slider Slider, ValueField Number) transparency, blur, refraction, bodyOpacity;
    private readonly CheckBox startup;
    private readonly Func<bool> readStartup;
    private Surface surface;
    private bool refreshing;

    public SettingsForm(Func<Preferences> read, Action<Surface, Appearance> write,
        Func<bool> readStartup, Action<bool> writeStartup,
        Action<Surface, int, Appearance> writeConfiguration)
    {
        this.read = read;
        this.write = write;
        this.readStartup = readStartup;
        this.writeConfiguration = writeConfiguration;
        Text = "桌面外观";
        StartPosition = FormStartPosition.CenterScreen;
        FormBorderStyle = FormBorderStyle.None;
        AutoScaleMode = AutoScaleMode.Dpi;
        ClientSize = new(1010, 548);
        MaximizeBox = false;
        BackColor = paper;
        ForeColor = ink;
        Font = new("Microsoft YaHei UI", 10);

        var page = new TableLayoutPanel { Dock = DockStyle.Fill, Padding = new(18, 12, 20, 20), ColumnCount = 2, RowCount = 2 };
        page.ColumnStyles.Add(new(SizeType.Absolute, 202));
        page.ColumnStyles.Add(new(SizeType.Percent, 100));
        page.RowStyles.Add(new(SizeType.Absolute, 52));
        page.RowStyles.Add(new(SizeType.Percent, 100));
        Controls.Add(page);
        var header = new Panel { Dock = DockStyle.Fill, Margin = Padding.Empty };
        var heading = new Label { Text = "桌面外观", AutoSize = true, Font = new(Font.FontFamily, 13, FontStyle.Bold), Location = new(44, 8) };
        header.Controls.Add(heading);
        var logo = new Logo { Size = new(34, 34), Location = new(0, 2) };
        header.Controls.Add(logo);
        var close = Button("×", Close);
        close.AccessibleName = "关闭设置";
        close.Dock = DockStyle.Right;
        close.Width = 37;
        close.Margin = Padding.Empty;
        close.BackColor = paper;
        close.FlatAppearance.BorderSize = 0;
        close.Font = new("Segoe UI", 16);
        header.Controls.Add(close);
        startup = new StartupSwitch { Text = "开机启动", Dock = DockStyle.Bottom, Height = 40,
            ForeColor = ink, BackColor = paper };
        startup.CheckedChanged += (_, _) =>
        {
            if (!refreshing) writeStartup(startup.Checked);
        };
        foreach (var control in new Control[] { header, heading, logo })
            control.MouseDown += (_, args) => { if (args.Button == MouseButtons.Left) DragWindow(); };
        page.Controls.Add(header, 0, 0);
        page.SetColumnSpan(header, 2);

        var navigation = new Panel { Dock = DockStyle.Fill, Padding = new(0, 5, 14, 0), Margin = Padding.Empty };
        page.Controls.Add(navigation, 0, 1);
        navigation.Controls.Add(startup);
        var tabs = new TableLayoutPanel
        {
            Dock = DockStyle.Top, Height = 200, ColumnCount = 1, RowCount = surfaces.Length, Margin = Padding.Empty
        };
        tabs.ColumnStyles.Add(new(SizeType.Percent, 100));
        navigation.Controls.Add(tabs);
        for (var i = 0; i < surfaces.Length; i++)
        {
            var target = (Surface)i;
            tabs.RowStyles.Add(new(SizeType.Percent, 100f / surfaces.Length));
            surfaces[i] = Button(surfaceNames[i], () => { surface = target; RefreshValues(); });
            surfaces[i].Dock = DockStyle.Fill;
            surfaces[i].Margin = new(0, 1, 0, 5);
            surfaces[i].Font = new(Font.FontFamily, 10, FontStyle.Bold);
            surfaces[i].TextAlign = ContentAlignment.MiddleLeft;
            surfaces[i].Padding = new(7, 0, 0, 0);
            surfaces[i].FlatAppearance.BorderSize = 0;
            ((SoftButton)surfaces[i]).Navigation = true;
            tabs.Controls.Add(surfaces[i], 0, i);
        }
        var content = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 3, Margin = new(8, 0, 0, 0) };
        content.ColumnStyles.Add(new(SizeType.Percent, 100));
        content.RowStyles.Add(new(SizeType.Absolute, 86));
        content.RowStyles.Add(new(SizeType.Percent, 100));
        content.RowStyles.Add(new(SizeType.Absolute, 54));
        page.Controls.Add(content, 1, 1);
        var surfaceHeading = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 1, RowCount = 2, Margin = new(6, 0, 0, 4) };
        surfaceHeading.ColumnStyles.Add(new(SizeType.Percent, 100));
        surfaceHeading.RowStyles.Add(new(SizeType.Absolute, 52));
        surfaceHeading.RowStyles.Add(new(SizeType.Percent, 100));
        surfaceTitle = new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft,
            Font = new(Font.FontFamily, 23, FontStyle.Bold), Margin = Padding.Empty };
        sharedSurfaces = new Label { Dock = DockStyle.Fill, TextAlign = ContentAlignment.MiddleLeft,
            ForeColor = Color.FromArgb(73, 91, 113), Margin = Padding.Empty, AccessibleName = "共用设置的系统面板" };
        surfaceHeading.Controls.Add(surfaceTitle, 0, 0);
        surfaceHeading.Controls.Add(sharedSurfaces, 0, 1);
        content.Controls.Add(surfaceHeading, 0, 0);
        var cards = Columns();
        content.Controls.Add(cards, 0, 1);
        var left = Section();
        var right = Section();
        right.Margin = new(6, 0, 0, 0);
        cards.Controls.Add(left, 0, 0);
        cards.Controls.Add(right, 1, 0);
        left.Controls.Add(Label("玻璃材质"));
        var presets = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Margin = new(0, 5, 0, 8) };
        left.Controls.Add(presets);
        var names = new[] { "清透", "柔雾", "高对比", "玻璃" };
        for (var i = 0; i < materials.Length; i++)
        {
            var material = presetMaterials[i];
            materials[i] = Button(names[i], () => Change(value => Appearance.Preset(surface, material)
                with { TextTone = value.TextTone }));
            materials[i].Size = new(102, 38);
            presets.Controls.Add(materials[i]);
        }
        right.Controls.Add(Label("颜色与模糊"));
        var swatches = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Margin = new(0, 5, 0, 8) };
        right.Controls.Add(swatches);
        for (var i = 0; i < palette.Length; i++)
        {
            var (label, color) = palette[i];
            var button = color is null ? Button("自动", () => Change(value => value with { Tint = color }))
                : Button("", () => Change(value => value with { Tint = color }));
            button.AccessibleName = label;
            button.Size = new(color is null ? 58 : 34, 38);
            if (color is not null) ((SoftButton)button).Swatch = true;
            colors[i] = button;
            swatches.Controls.Add(button);
        }
        customColor = Button("自选", () => SelectCustomColor());
        customColor.Size = new(58, 38);
        swatches.Controls.Add(customColor);

        transparency = AddMeasure(left, "边缘透明度", "%", 100, (p, v) => p with { Transparency = v });
        refraction = AddMeasure(left, "边缘折射", "%", 100, (p, v) => p with { Refraction = v });
        blur = AddMeasure(right, "模糊", "px", 30, (p, v) => p with { Blur = v });
        textSettings = new FlowLayoutPanel { AutoSize = true, FlowDirection = FlowDirection.TopDown,
            WrapContents = false, Margin = Padding.Empty };
        textSettings.Controls.Add(Label("字体颜色"));
        var tones = new FlowLayoutPanel { AutoSize = true, WrapContents = false, Margin = new(0, 3, 0, 0) };
        var toneNames = new[] { "自动", "浅色", "深色" };
        for (var i = 0; i < textOptions.Length; i++)
        {
            var tone = (TextTone)i;
            var button = Button(toneNames[i], () => Change(value => value with { TextTone = tone }));
            button.AccessibleName = "字体颜色" + toneNames[i];
            button.Size = new(78, 32);
            tones.Controls.Add(button);
            textOptions[i] = button;
        }
        textSettings.Controls.Add(tones);
        right.Controls.Add(textSettings);
        bodyOpacity = AddMeasure(left, "底色不透明度", "%", 100, (p, v) => p with { BodyOpacity = v });
        var reset = Button("恢复默认", () => Change(_ => Preferences.Default.For(surface)));
        reset.Size = new(110, 38);
        reset.Margin = new(0, 8, 0, 0);
        right.Controls.Add(reset);
        var saved = new SettingsCard { Dock = DockStyle.Fill, AutoSize = false, WrapContents = false,
            BackColor = Color.White, Padding = new(12, 7, 8, 0), Margin = new(0, 8, 0, 0) };
        content.Controls.Add(saved, 0, 2);
        configurations = new ComboBox
        {
            Width = 155, DropDownStyle = ComboBoxStyle.DropDownList, FlatStyle = FlatStyle.Flat,
            AccessibleName = "已保存的配置", Margin = new(1, 5, 10, 0)
        };
        saved.Controls.Add(configurations);
        saveConfiguration = Button("保存配置", SaveCurrentConfiguration);
        saveConfiguration.Size = new(115, 30);
        saved.Controls.Add(saveConfiguration);
        applyConfiguration = Button("应用配置", () =>
        {
            if (read().Saved(surface, configurations.SelectedIndex) is { } value) Change(_ => value);
        });
        applyConfiguration.Size = new(100, 30);
        saved.Controls.Add(applyConfiguration);
        configurations.SelectedIndexChanged += (_, _) => { if (!refreshing) UpdateConfigurationActions(); };
        FormClosing += (_, args) =>
        {
            if (args.CloseReason != CloseReason.UserClosing) return;
            args.Cancel = true;
            Hide();
        };
        RefreshValues();
    }

    private static TableLayoutPanel Columns()
    {
        var layout = new TableLayoutPanel { Dock = DockStyle.Fill, ColumnCount = 2, RowCount = 1, Margin = Padding.Empty };
        layout.ColumnStyles.Add(new(SizeType.Percent, 50));
        layout.ColumnStyles.Add(new(SizeType.Percent, 50));
        return layout;
    }

    private static FlowLayoutPanel Section() => new SettingsCard
    {
        FlowDirection = FlowDirection.TopDown, WrapContents = false, Dock = DockStyle.Fill,
        BackColor = Color.White, Padding = new(13, 15, 10, 12),
        Margin = new(0, 0, 6, 0)
    };

    private static Label Label(string text) => new() { Text = text, AutoSize = true, Margin = new(0, 2, 0, 2) };

    private static Button Button(string text, Action click)
    {
        var button = new SoftButton
        {
            Text = text, FlatStyle = FlatStyle.Flat, BackColor = Color.White, ForeColor = accent,
            Margin = new(1, 2, 5, 2), UseVisualStyleBackColor = false
        };
        button.FlatAppearance.BorderColor = line;
        button.Click += (_, _) => click();
        return button;
    }

    private (FlowLayoutPanel Row, Slider Slider, ValueField Number) AddMeasure(FlowLayoutPanel section, string name, string unit,
        int maximum, Func<Appearance, int, Appearance> apply)
    {
        var row = new FlowLayoutPanel { Height = 31, Width = 322, WrapContents = false, Margin = new(0, 3, 0, 0) };
        var label = Label(name);
        label.AutoSize = false;
        label.Size = new(239, 26);
        row.Controls.Add(label);
        var number = new ValueField { Maximum = maximum, AccessibleName = name + "数值", TextAlign = HorizontalAlignment.Center };
        var capsule = new NumberCapsule { Size = new(51, 27), Margin = new(3, 0, 3, 0) };
        number.Anchor = AnchorStyles.Left | AnchorStyles.Right | AnchorStyles.Top;
        capsule.Controls.Add(number);
        capsule.Layout += (_, _) =>
        {
            var content = capsule.DisplayRectangle;
            number.SetBounds(content.X, (capsule.ClientSize.Height-number.PreferredHeight)/2,
                content.Width, number.PreferredHeight);
        };
        row.Controls.Add(capsule);
        row.Controls.Add(Label(unit));
        section.Controls.Add(row);
        var slider = new Slider
        {
            Maximum = maximum, Size = new(319, 25),
            Margin = new(0, 0, 0, 4), AccessibleName = name
        };
        section.Controls.Add(slider);
        slider.ValueChanged += (_, _) => Edit(slider.Value);
        number.ValueChanged += (_, _) => Edit(number.Value);
        return (row, slider, number);

        void Edit(int value)
        {
            if (refreshing) return;
            var current = read().For(surface);
            var updated = apply(current, value);
            if (updated != current)
                write(surface, updated with
                    { Material = current.Material == Material.Glass ? Material.Glass : Material.Custom });
            RefreshValues();
        }
    }

    private void SelectCustomColor()
    {
        using var dialog = new ColorDialog { FullOpen = true };
        var current = read().For(surface);
        if (current.Tint is int color) dialog.Color = Color.FromArgb(color);
        if (dialog.ShowDialog(this) == DialogResult.OK)
            Change(value => value with { Tint = dialog.Color.ToArgb() });
    }

    private void Change(Func<Appearance, Appearance> update)
    {
        write(surface, update(read().For(surface)));
        RefreshValues();
    }

    private int FirstEmptyConfiguration(Preferences preferences) =>
        Enumerable.Range(0, Preferences.ConfigurationLimit).FirstOrDefault(i => preferences.Saved(surface, i) is null, -1);

    private void SaveCurrentConfiguration()
    {
        var preferences = read();
        var index = FirstEmptyConfiguration(preferences);
        if (index < 0) index = configurations.SelectedIndex;
        if (index < 0) return;
        writeConfiguration(surface, index, preferences.For(surface));
        RefreshValues();
        configurations.SelectedIndex = index;
    }

    private void UpdateConfigurationActions()
    {
        var index = configurations.SelectedIndex;
        var preferences = read();
        applyConfiguration.Enabled = preferences.Saved(surface, index) is not null;
        saveConfiguration.Text = FirstEmptyConfiguration(preferences) >= 0 ? "保存配置" : $"覆盖配置 {index + 1}";
        saveConfiguration.Enabled = index >= 0;
    }

    public void RefreshValues()
    {
        refreshing = true;
        try
        {
            startup.Checked = readStartup();
            var value = read().For(surface);
            surfaceTitle.Text = surfaceNames[(int)surface];
            sharedSurfaces.Text = surface switch
            {
                Surface.Start => "共用设置 · 小组件、快速设置、媒体控件、通知、日历、搜索",
                Surface.Tray => "共用设置 · 电源菜单、任务栏应用及空白处右键菜单",
                _ => ""
            };
            for (var i = 0; i < surfaces.Length; i++)
            {
                surfaces[i].BackColor = i == (int)surface ? selection : paper;
                surfaces[i].ForeColor = i == (int)surface ? accent : ink;
                surfaces[i].Invalidate();
            }
            for (var i = 0; i < materials.Length; i++)
            {
                materials[i].Width = 77;
                materials[i].BackColor = presetMaterials[i] == value.Material ? selection : Color.White;
            }
            for (var i = 0; i < colors.Length; i++)
            {
                colors[i].BackColor = palette[i].Color is int color ? Color.FromArgb(color) : paper;
                colors[i].FlatAppearance.BorderSize = palette[i].Color == value.Tint ? 2 : 1;
            }
            customColor.FlatAppearance.BorderSize = palette.Any(entry => entry.Color == value.Tint) ? 1 : 2;
            textSettings.Visible = surface == Surface.Start;
            var showBody = surface is Surface.Folder or Surface.Tray;
            bodyOpacity.Slider.Visible = showBody;
            bodyOpacity.Row.Visible = showBody;
            foreach (var tone in Enum.GetValues<TextTone>())
                textOptions[(int)tone].BackColor = tone == value.TextTone ? selection : Color.White;
            Set(transparency, value.Transparency);
            Set(blur, value.Blur);
            Set(refraction, value.Refraction);
            Set(bodyOpacity, value.BodyOpacity);
            var selected = Math.Max(0, configurations.SelectedIndex);
            configurations.BeginUpdate();
            configurations.Items.Clear();
            var preferences = read();
            for (var i = 0; i < Preferences.ConfigurationLimit; i++)
                configurations.Items.Add(preferences.Saved(surface, i) is null ? $"配置 {i + 1} · 空" : $"配置 {i + 1}");
            configurations.SelectedIndex = selected;
            configurations.EndUpdate();
            UpdateConfigurationActions();
        }
        finally { refreshing = false; }
    }

    private static void Set((FlowLayoutPanel Row, Slider Slider, ValueField Number) controls, int value)
    {
        controls.Slider.Value = value;
        controls.Number.Value = value;
    }

    protected override void OnHandleCreated(EventArgs e)
    {
        base.OnHandleCreated(e);
        var rounded = 2;
        DwmSetWindowAttribute(Handle, 33, ref rounded, sizeof(int));
    }

    protected override bool ProcessCmdKey(ref Message message, Keys keyData)
    {
        if (keyData != Keys.Escape) return base.ProcessCmdKey(ref message, keyData);
        Close();
        return true;
    }

    private void DragWindow()
    {
        ReleaseCapture();
        SendMessage(Handle, 0xA1, new IntPtr(2), IntPtr.Zero);
    }

    private static GraphicsPath Round(RectangleF box, float radius)
    {
        var path = new GraphicsPath();
        var span = radius * 2;
        path.AddArc(box.Left, box.Top, span, span, 180, 90);
        path.AddArc(box.Right - span, box.Top, span, span, 270, 90);
        path.AddArc(box.Right - span, box.Bottom - span, span, span, 0, 90);
        path.AddArc(box.Left, box.Bottom - span, span, span, 90, 90);
        path.CloseFigure();
        return path;
    }

    private sealed class SoftButton : Button
    {
        private bool hover;
        public bool Swatch { get; set; }
        public bool Navigation { get; set; }
        protected override void OnMouseEnter(EventArgs e) { base.OnMouseEnter(e); hover = true; Invalidate(); }
        protected override void OnMouseLeave(EventArgs e) { base.OnMouseLeave(e); hover = false; Invalidate(); }
        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.Clear(Parent?.BackColor ?? paper);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var area = new RectangleF(1.5f, 1.5f, Width - 3, Height - 3);
            using var path = Swatch ? new GraphicsPath() : Round(area, 8);
            if (Swatch)
            {
                var size = Math.Min(area.Width, area.Height) - 2;
                path.AddEllipse((Width - size) / 2, (Height - size) / 2, size, size);
            }
            using var fill = new SolidBrush(hover && !Swatch && Enabled ? Color.FromArgb(226, 236, 248) : BackColor);
            using var border = new Pen(Focused || FlatAppearance.BorderSize == 2 ? accent : line,
                Focused || FlatAppearance.BorderSize == 2 ? 1.7f : 1);
            g.FillPath(fill, path);
            if (FlatAppearance.BorderSize != 0 || Focused) g.DrawPath(border, path);
            if (Navigation && BackColor == selection)
            {
                using var mark = Round(new(5, Height * .27f, 3, Height * .46f), 1.5f);
                using var markFill = new SolidBrush(accent);
                g.FillPath(markFill, mark);
            }
            var text = Rectangle.Inflate(ClientRectangle, -4, 0);
            if (TextAlign == ContentAlignment.MiddleLeft) text.X += 12;
            TextRenderer.DrawText(g, Text, Font, text, Enabled ? ForeColor : Color.FromArgb(117, 127, 141),
                TextFormatFlags.SingleLine | TextFormatFlags.VerticalCenter | TextFormatFlags.NoPadding |
                (TextAlign == ContentAlignment.MiddleLeft ? TextFormatFlags.Left : TextFormatFlags.HorizontalCenter));
        }
    }

    private sealed class SettingsCard : FlowLayoutPanel
    {
        public SettingsCard() => DoubleBuffered = true;

        protected override void OnPaintBackground(PaintEventArgs e)
        {
            var graphics = e.Graphics;
            graphics.Clear(Parent?.BackColor ?? paper);
            graphics.SmoothingMode = SmoothingMode.AntiAlias;
            using var path = Round(new(.5f, .5f, Width - 1, Height - 1), 12);
            using var fill = new SolidBrush(BackColor);
            using var border = new Pen(line);
            graphics.FillPath(fill, path);
            graphics.DrawPath(border, path);
        }
    }

    private sealed class StartupSwitch : CheckBox
    {
        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.Clear(BackColor);
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var scale = DeviceDpi / 96f;
            var rect = new RectangleF(Width - 43 * scale, (Height - 18 * scale) / 2, 36 * scale, 18 * scale);
            using var track = Round(rect, 9 * scale);
            using var fill = new SolidBrush(Checked ? accent : Color.FromArgb(205, 215, 229));
            g.FillPath(fill, track);
            using var thumb = new SolidBrush(Color.White);
            var x = Checked ? rect.Right - 15 * scale : rect.X + 3 * scale;
            g.FillEllipse(thumb, x, rect.Y + 3 * scale, 12 * scale, 12 * scale);
            TextRenderer.DrawText(g, Text, Font, new Rectangle(6, 0, (int)rect.X - 10, Height), ForeColor,
                TextFormatFlags.VerticalCenter | TextFormatFlags.SingleLine);
            if (Focused) ControlPaint.DrawFocusRectangle(g, Rectangle.Inflate(ClientRectangle, -3, -3));
        }
    }

    private sealed class Logo : Control
    {
        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            using var tile = Round(new(0, 0, Width, Height), Width * .27f);
            using var fill = new SolidBrush(accent);
            g.FillPath(fill, tile);
            using var stroke = new Pen(Color.White, 1.4f);
            var x = Width / 2f;
            var y = Height / 2f;
            g.DrawPolygon(stroke, [new PointF(x, y - 9), new(x + 8, y - 4), new(x, y + 1), new(x - 8, y - 4)]);
            g.DrawLines(stroke, [new PointF(x - 8, y), new(x, y + 5), new(x + 8, y)]);
            g.DrawLines(stroke, [new PointF(x - 8, y + 4), new(x, y + 9), new(x + 8, y + 4)]);
        }
    }

    private sealed class NumberCapsule : Panel
    {
        public NumberCapsule()
        {
            SetStyle(ControlStyles.OptimizedDoubleBuffer | ControlStyles.AllPaintingInWmPaint |
                ControlStyles.ResizeRedraw, true);
            BackColor = Color.White;
            Padding = new(7, 2, 7, 1);
        }
        protected override void OnPaint(PaintEventArgs e)
        {
            e.Graphics.SmoothingMode = SmoothingMode.AntiAlias;
            using var shape = Round(new(.5f, .5f, Width - 1, Height - 1), 6);
            using var b = new SolidBrush(Color.White);
            using var p = new Pen(line);
            e.Graphics.FillPath(b, shape);
            e.Graphics.DrawPath(p, shape);
        }
    }

    internal sealed class ValueField : TextBox
    {
        private int value;
        public int Maximum { get; init; }
        public event EventHandler? ValueChanged;
        public int Value
        {
            get => value;
            set
            {
                var next = Math.Clamp(value, 0, Maximum);
                var changed = next != this.value;
                this.value = next;
                var display = next.ToString();
                if (Text != display) Text = display;
                if (changed) ValueChanged?.Invoke(this, EventArgs.Empty);
            }
        }

        public ValueField()
        {
            BorderStyle = BorderStyle.None;
            BackColor = Color.White;
            MaxLength = 3;
        }

        protected override void OnLostFocus(EventArgs e)
        {
            base.OnLostFocus(e);
            Commit();
        }

        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            if (e.KeyCode == Keys.Enter) Commit();
            else if (e.KeyCode == Keys.Up) Value++;
            else if (e.KeyCode == Keys.Down) Value--;
            else return;
            SelectAll();
            e.SuppressKeyPress = true;
        }

        private void Commit() => Value = int.TryParse(Text, out var entered) ? entered : Value;
    }

    private sealed class Slider : Control
    {
        private int value;
        public Slider()
        {
            SetStyle(ControlStyles.Selectable | ControlStyles.OptimizedDoubleBuffer | ControlStyles.UserPaint, true);
            AccessibleRole = AccessibleRole.Slider;
            TabStop = true;
            Cursor = Cursors.Hand;
        }
        public int Maximum { get; init; } = 100;
        public event EventHandler? ValueChanged;
        public int Value
        {
            get => value;
            set
            {
                var next = Math.Clamp(value, 0, Maximum);
                if (next == this.value) return;
                this.value = next;
                Invalidate();
                ValueChanged?.Invoke(this, EventArgs.Empty);
            }
        }
        private int PaddingX => Math.Max(8, DeviceDpi / 12);
        protected override void OnPaint(PaintEventArgs e)
        {
            var g = e.Graphics;
            g.SmoothingMode = SmoothingMode.AntiAlias;
            var left = PaddingX;
            var right = Width - PaddingX;
            var y = Height / 2f;
            var x = left + (right - left) * (float)Value / Maximum;
            var scale = DeviceDpi / 96f;
            using var lane = new Pen(Color.FromArgb(204, 217, 232), 4 * scale) { StartCap = LineCap.Round, EndCap = LineCap.Round };
            using var progress = new Pen(accent, 4 * scale) { StartCap = LineCap.Round, EndCap = LineCap.Round };
            using var thumb = new SolidBrush(accent);
            g.DrawLine(lane, left, y, right, y);
            if (Value > 0) g.DrawLine(progress, left, y, x, y);
            var radius = (Focused ? 7.5f : 6.5f) * scale;
            g.FillEllipse(thumb, x - radius, y - radius, radius * 2, radius * 2);
        }
        protected override void OnGotFocus(EventArgs e) { base.OnGotFocus(e); Invalidate(); }
        protected override void OnLostFocus(EventArgs e) { base.OnLostFocus(e); Invalidate(); }
        private void At(int x) => Value = (int)Math.Round(Maximum * (x - PaddingX) / (double)Math.Max(1, Width - 2 * PaddingX));
        protected override void OnMouseDown(MouseEventArgs e)
        {
            base.OnMouseDown(e);
            if (e.Button == MouseButtons.Left) { Focus(); Capture = true; At(e.X); }
        }
        protected override void OnMouseMove(MouseEventArgs e) { base.OnMouseMove(e); if (Capture) At(e.X); }
        protected override void OnMouseUp(MouseEventArgs e) { base.OnMouseUp(e); Capture = false; }
        protected override bool IsInputKey(Keys keyData) =>
            keyData is Keys.Left or Keys.Right or Keys.Up or Keys.Down or Keys.Home or Keys.End || base.IsInputKey(keyData);
        protected override void OnKeyDown(KeyEventArgs e)
        {
            base.OnKeyDown(e);
            switch (e.KeyCode)
            {
                case Keys.Left: case Keys.Down: Value--; break;
                case Keys.Right: case Keys.Up: Value++; break;
                case Keys.Home: Value = 0; break;
                case Keys.End: Value = Maximum; break;
                default: return;
            }
            e.Handled = true;
        }
    }

    [DllImport("user32.dll")] private static extern bool ReleaseCapture();
    [DllImport("user32.dll")] private static extern IntPtr SendMessage(IntPtr handle, int message, IntPtr value, IntPtr data);
    [DllImport("dwmapi.dll")] private static extern int DwmSetWindowAttribute(IntPtr handle, int attribute, ref int value, int size);
}
