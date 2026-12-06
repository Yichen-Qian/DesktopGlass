using System.Drawing.Drawing2D;

namespace DesktopGlass;

internal sealed partial class SettingsForm
{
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
}
