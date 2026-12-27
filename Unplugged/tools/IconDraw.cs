// Clean vector redraws of the game's flat icons (instrument badges, button
// prompts, checkmarks, frames), drawn as shapes through WPF at any scale and
// saved as PNG. The designs are new, simple and generic; each is placed
// where the original's shape sits in its texture, so the game's layout holds.
using System;
using System.Globalization;
using System.IO;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

public static class IconDraw {
    public static string LabelFont;   // a font file for button labels
    static readonly Color White = Color.FromRgb(250, 250, 250);
    static readonly Color Black = Color.FromRgb(8, 8, 10);

    static SolidColorBrush B(Color c) { var b = new SolidColorBrush(c); b.Freeze(); return b; }
    static Pen P(Color c, double w) { var p = new Pen(B(c), w) { LineJoin = PenLineJoin.Round, StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round }; p.Freeze(); return p; }
    static Geometry G(string path) { return Geometry.Parse(path); }

    // Renders `draw` on a w x h texture (in texture pixels) at `scale`.
    static void Save(string file, int w, int h, int scale, Action<DrawingContext> draw) {
        var v = new DrawingVisual();
        using (var dc = v.RenderOpen()) {
            dc.PushTransform(new ScaleTransform(scale, scale));
            draw(dc);
            dc.Pop();
        }
        var bmp = new RenderTargetBitmap(w * scale, h * scale, 96, 96, PixelFormats.Pbgra32);
        bmp.Render(v);
        var enc = new PngBitmapEncoder();
        enc.Frames.Add(BitmapFrame.Create(bmp));
        using (var f = File.Create(file)) enc.Save(f);
    }

    // ---- Instrument badges: white ring, black disc, white symbol. The
    // symbol is drawn in a 64-unit box and scaled to the badge.
    static void Badge(DrawingContext dc, double size, Action<DrawingContext> symbol) {
        double c = size / 2, ring = size * 0.085;
        dc.DrawEllipse(B(White), null, new Point(c, c), c - 0.3, c - 0.3);
        dc.DrawEllipse(B(Black), null, new Point(c, c), c - 0.3 - ring, c - 0.3 - ring);
        // The symbol fills most of the disc, as on the originals: drawn in a
        // 64-unit box, enlarged about its centre.
        // Kept inside the black disc: a neck or a cymbal running into the ring
        // is cut by it, as on a badge.
        dc.PushClip(new EllipseGeometry(new Point(c, c), c - 0.3 - ring, c - 0.3 - ring));
        dc.PushTransform(new ScaleTransform(size / 64.0, size / 64.0));
        dc.PushTransform(new ScaleTransform(1.15, 1.15, 32, 32));
        symbol(dc);
        dc.Pop(); dc.Pop(); dc.Pop();
    }

    // A headstock pointing up and right: neck, head, `pegs` tuning pegs.
    static void Headstock(DrawingContext dc, double cx, double cy, double angle, int pegs, double length) {
        dc.PushTransform(new RotateTransform(angle, cx, cy));
        dc.PushTransform(new TranslateTransform(cx, cy));
        double half = length / 2;
        // Neck from the left, head widening to the right with a rounded tip.
        dc.DrawRectangle(B(White), null, new Rect(-half - 8, -3.8, 16, 7.6));
        var head = G(string.Format(CultureInfo.InvariantCulture,
            "M {0},-5 L {1},-8.5 Q {2},-9 {2},-3.5 L {2},3 Q {2},8 {1},7.5 L {0},5 Z",
            -half + 8, half - 3, half + 2));
        dc.DrawGeometry(B(White), null, head);
        // Pegs along the top edge, posts on the head in black.
        double step = (length - 12) / Math.Max(1, pegs);
        for (int i = 0; i < pegs; i++) {
            double x = -half + 11 + step * (i + 0.5);
            dc.DrawRoundedRectangle(B(White), null, new Rect(x - 2.5, -13.5, 5, 6), 1.8, 1.8);
            dc.DrawEllipse(B(Black), null, new Point(x, -2.2), 1.15, 1.15);
        }
        dc.Pop(); dc.Pop();
    }

    // Orientation of the next headstock: angle (degrees, negative tips the
    // head up) and whether it points left (head on the left, neck right).
    public static double Angle = -32; public static bool Mirror;
    static void Oriented(DrawingContext dc, Action<DrawingContext> d) {
        if (Mirror) dc.PushTransform(new ScaleTransform(-1, 1, 32, 32));
        d(dc);
        if (Mirror) dc.Pop();
    }
    static void Guitar(DrawingContext dc) { Oriented(dc, c => Headstock(c, 31, 34, Angle, 6, 40)); }
    static void Bass(DrawingContext dc) { Oriented(dc, c => Headstock(c, 31, 34, Angle, 4, 42)); }

    static void Drums(DrawingContext dc) {
        // Cymbal on its stand at the top, two toms across, the bass drum's
        // front head below: an open ring.
        dc.DrawLine(P(White, 1.6), new Point(32, 13), new Point(32, 22));
        dc.DrawEllipse(B(White), null, new Point(32, 11), 8.5, 2.6);
        dc.DrawEllipse(B(White), null, new Point(32, 9.5), 1.6, 1.2);
        dc.DrawRoundedRectangle(B(White), null, new Rect(13, 21, 16.5, 9), 1.5, 1.5);
        dc.DrawRoundedRectangle(B(White), null, new Rect(34.5, 21, 16.5, 9), 1.5, 1.5);
        dc.DrawEllipse(null, P(White, 2.6), new Point(32, 41), 14, 14);
        dc.DrawLine(P(White, 1.6), new Point(20, 49), new Point(17, 56));
        dc.DrawLine(P(White, 1.6), new Point(44, 49), new Point(47, 56));
    }

    static void Mic(DrawingContext dc) {
        // Ball grille, a band, the tapering handle and a cable curling away.
        dc.DrawGeometry(null, P(White, 2.4), G("M 32,52 C 32,58 44,58 46,48 C 48,40 52,36 54,34"));
        dc.DrawGeometry(B(White), null, G("M 27,28 L 37,28 L 34.5,52 L 29.5,52 Z"));
        dc.DrawRectangle(B(Black), null, new Rect(27, 30, 10, 1.6));
        dc.DrawEllipse(B(White), null, new Point(32, 18), 8.2, 10);
        for (int i = -1; i <= 1; i++) dc.DrawLine(P(Black, 1.1), new Point(26, 18 + i * 4), new Point(38, 18 + i * 4));
        dc.DrawLine(P(Black, 1.1), new Point(32, 9), new Point(32, 27));
    }

    public static void InstrumentBadge(string file, int size, string what, int scale) {
        Action<DrawingContext> sym = what == "drums" ? (Action<DrawingContext>)Drums : what == "mic" ? Mic : what == "bass" ? (Action<DrawingContext>)Bass : Guitar;
        Save(file, size, size, scale, dc => Badge(dc, size, sym));
    }

    // A bare headstock, white, filling the given ink box of a 32x32 texture.
    public static void BareHeadstock(string file, int pegs, int scale) {
        Save(file, 32, 32, scale, dc => {
            dc.PushTransform(new ScaleTransform(0.5, 0.5));
            Oriented(dc, c => Headstock(c, 31, 36, Angle, pegs, pegs == 4 ? 44 : 42));
            dc.Pop();
        });
    }

    // ---- Simple shapes.
    public static void Disc(string file, int size, double r, Color fill, int scale) {
        Save(file, size, size, scale, dc => dc.DrawEllipse(B(fill), null, new Point(size / 2.0, size / 2.0), r, r));
    }

    public static void RingDisc(string file, int scale) {
        Save(file, 64, 64, scale, dc => {
            dc.DrawEllipse(B(Color.FromRgb(200, 200, 205)), null, new Point(32, 32), 17, 17);
            dc.DrawEllipse(B(Black), null, new Point(32, 32), 15.6, 15.6);
        });
    }

    public static void Outline(string file, int scale) {
        Save(file, 32, 32, scale, dc => dc.DrawRoundedRectangle(null, P(White, 2.6), new Rect(2.3, 2.3, 27.4, 27.4), 5.5, 5.5));
    }

    public static void Frame(string file, int scale) {
        Save(file, 32, 32, scale, dc => {
            dc.DrawRoundedRectangle(null, P(Color.FromRgb(40, 40, 44), 5), new Rect(2.5, 2.5, 26.5, 27), 6, 6);
            dc.DrawRoundedRectangle(null, P(Color.FromRgb(214, 214, 220), 3), new Rect(2.5, 2.5, 26.5, 27), 6, 6);
            dc.DrawRoundedRectangle(null, P(Color.FromRgb(120, 120, 128), 0.8), new Rect(4.6, 4.6, 22.3, 22.8), 4, 4);
        });
    }

    static readonly string CheckPath = "M 3,19 L 9.5,14 L 13.5,20 L 24.5,3.5 Q 28.5,0.5 30.5,4.5 L 15.5,28.5 Q 12.5,31.5 10,28.5 Z";
    public static void Check(string file, bool boxed, int scale) {
        Save(file, 32, 32, scale, dc => {
            if (boxed) dc.DrawRoundedRectangle(B(Color.FromArgb(150, 60, 60, 66)), null, new Rect(0.5, 1.5, 31, 30), 5, 5);
            var fill = boxed ? Color.FromRgb(222, 222, 226) : Color.FromRgb(190, 190, 196);
            dc.DrawGeometry(B(fill), P(Black, 1.6), G(CheckPath));
        });
    }

    public static void Cursor(string file, int scale) {
        Save(file, 32, 32, scale, dc => dc.DrawGeometry(B(White), P(Black, 1.4), G("M 6.5,1 L 25.5,1 L 25.5,5 L 19.5,5 L 19.5,21 L 27,30.5 L 5,30.5 L 12.5,21 L 12.5,5 L 6.5,5 Z")));
    }

    // Four rounded tiles in the 2x2 grid, each in its colour with a darker rim.
    public static void Tiles(string file, Color[] colors, int scale) {
        Save(file, 64, 64, scale, dc => {
            for (int i = 0; i < 4; i++) {
                var c = colors[i]; double x = (i % 2) * 32, y = (i / 2) * 32;
                var rim = Color.FromRgb((byte)(c.R * 0.6), (byte)(c.G * 0.6), (byte)(c.B * 0.6));
                dc.DrawRectangle(B(rim), null, new Rect(x, y, 32, 32));
                dc.DrawRoundedRectangle(B(c), null, new Rect(x + 3, y + 3, 26, 26), 4, 4);
                var hi = Color.FromArgb(70, 255, 255, 255);
                dc.DrawRoundedRectangle(B(hi), null, new Rect(x + 5, y + 5, 22, 9), 3, 3);
            }
        });
    }

    // ---- Button prompts (the 128x64 atlas): each box gets a dark button
    // with a light rim and its symbol or label, in one of three styles.
    static readonly Color Body = Color.FromRgb(58, 60, 68), Rim = Color.FromRgb(190, 192, 200), Mark = Color.FromRgb(236, 236, 240);

    static void Label(DrawingContext dc, string text, Rect box, double size, Color color) {
        var dir = new Uri(Path.GetDirectoryName(LabelFont) + Path.DirectorySeparatorChar);
        var face = new GlyphTypeface(new Uri(LabelFont));
        string family = System.Linq.Enumerable.First(face.FamilyNames.Values);
        var tf = new Typeface(new FontFamily(dir, "./#" + family), FontStyles.Normal, FontWeights.Bold, FontStretches.Normal);
        var ft = new FormattedText(text, CultureInfo.InvariantCulture, FlowDirection.LeftToRight, tf, size, B(color), 1.0);
        var geo = ft.BuildGeometry(new Point(0, 0));
        var b = geo.Bounds;
        double s = Math.Min(1.0, Math.Min(box.Width / b.Width, box.Height / b.Height));
        dc.PushTransform(new TranslateTransform(box.X + (box.Width - b.Width * s) / 2 - b.X * s, box.Y + (box.Height - b.Height * s) / 2 - b.Y * s));
        dc.PushTransform(new ScaleTransform(s, s));
        dc.DrawGeometry(B(color), null, geo);
        dc.Pop(); dc.Pop();
    }

    static void Round(DrawingContext dc, Rect r) {
        var c = new Point(r.X + r.Width / 2, r.Y + r.Height / 2); double rad = Math.Min(r.Width, r.Height) / 2 - 0.3;
        dc.DrawEllipse(B(Body), P(Rim, 0.9), c, rad - 0.45, rad - 0.45);
    }

    // PSP face symbols, drawn as lines in a 16x16 button.
    static void FaceSymbol(DrawingContext dc, Rect r, string which) {
        double cx = r.X + r.Width / 2, cy = r.Y + r.Height / 2, k = Math.Min(r.Width, r.Height) / 16.0;
        var pen = P(Mark, 1.35 * k);
        switch (which) {
            case "cross": dc.DrawLine(pen, new Point(cx - 3.6 * k, cy - 3.6 * k), new Point(cx + 3.6 * k, cy + 3.6 * k)); dc.DrawLine(pen, new Point(cx + 3.6 * k, cy - 3.6 * k), new Point(cx - 3.6 * k, cy + 3.6 * k)); break;
            case "circle": dc.DrawEllipse(null, pen, new Point(cx, cy), 4.1 * k, 4.1 * k); break;
            case "square": dc.DrawRectangle(null, pen, new Rect(cx - 3.6 * k, cy - 3.6 * k, 7.2 * k, 7.2 * k)); break;
            case "triangle": dc.DrawGeometry(null, pen, G(string.Format(CultureInfo.InvariantCulture, "M {0},{1} L {2},{3} L {4},{3} Z", cx, cy - 4.4 * k, cx + 4.6 * k, cy + 3.2 * k, cx - 4.6 * k))); break;
        }
    }

    // A d-pad arm for `dir` (0 up, 1 down, 2 left, 3 right): its point is towards the
    // middle of the d-pad, as on the PSP; the triangle points outwards. The pack's
    // final arms (soft corners, small arrow) come from turn_dpad_arms.py.
    static void Arrow(DrawingContext dc, Rect r, int dir) {
        double cx = r.X + r.Width / 2, cy = r.Y + r.Height / 2;
        bool vertical = dir < 2;
        const double size = 0.9;  // as tall as the round buttons
        double len = size * (vertical ? r.Height : r.Width) / 2 - 0.4, wid = size * (vertical ? r.Width : r.Height) / 2 - 0.4;
        // In "up" orientation: flat end above, point below.
        var g = G(string.Format(CultureInfo.InvariantCulture, "M {0},{1} L {2},{1} L {2},{3} L 0,{4} L {0},{3} Z", -wid, -len, wid, len - wid, len));
        double angle = dir == 0 ? 0 : dir == 1 ? 180 : dir == 2 ? -90 : 90;
        dc.PushTransform(new TranslateTransform(cx, cy));
        dc.PushTransform(new RotateTransform(angle));
        dc.DrawGeometry(B(Body), P(Rim, 0.9), g);
        // A small triangle pointing the same way.
        dc.DrawGeometry(B(Mark), null, G(string.Format(CultureInfo.InvariantCulture, "M 0,{0} L {1},{2} L {3},{2} Z", -len * 0.62, wid * 0.42, -len * 0.05, -wid * 0.42)));
        dc.Pop(); dc.Pop();
    }

    // A shoulder button: a tab with one slanted end (`left`: slant on the left).
    static void Shoulder(DrawingContext dc, Rect r, bool slantLeft, string text) {
        double x0 = r.X + 0.5, x1 = r.Right - 0.5, y0 = r.Y + 0.5, y1 = r.Bottom - 0.5, s = r.Height * 0.55;
        string path = slantLeft
            ? string.Format(CultureInfo.InvariantCulture, "M {0},{3} L {1},{2} L {4},{2} L {4},{3} Z", x0, x0 + s, y0, y1, x1)
            : string.Format(CultureInfo.InvariantCulture, "M {0},{2} L {4},{2} L {1},{3} L {0},{3} Z", x0, x1 - s, y0, y1, x1 - 0.0);
        if (!slantLeft) path = string.Format(CultureInfo.InvariantCulture, "M {0},{1} L {2},{1} L {3},{4} L {0},{4} Z", x0, y0, x1 - s, x1, y1);
        dc.DrawGeometry(B(Body), P(Rim, 0.9), G(path));
        Label(dc, text, new Rect(r.X + r.Width * 0.22, r.Y + 2.2, r.Width * 0.56, r.Height - 4.4), 40, Mark);
    }

    // Boxes in atlas order: START, up, down, cross, circle, square, triangle,
    // left, right, R, L. `style`: psp, xbox or switch. Face buttons follow
    // their place on the pad: bottom, right, left, top.
    // ---- Keyboard keycaps: a light key with a darker front edge and its
    // legend; `legend` "space" draws the space-bar mark, "down"/"right"
    // an arrow.
    static readonly Color KeyTop = Color.FromRgb(238, 238, 242), KeySide = Color.FromRgb(150, 152, 162), KeyInk = Color.FromRgb(30, 32, 38);

    static void Keycap(DrawingContext dc, Rect r, string legend) {
        var outer = new Rect(r.X + 0.4, r.Y + 0.4, r.Width - 0.8, r.Height - 0.8);
        double rad = Math.Min(outer.Width, outer.Height) * 0.2;
        dc.DrawRoundedRectangle(B(KeySide), P(Color.FromRgb(20, 20, 24), 0.7), outer, rad, rad);
        double edge = Math.Max(1.6, outer.Height * 0.14);
        var top = new Rect(outer.X + 0.9, outer.Y + 0.7, outer.Width - 1.8, outer.Height - 0.7 - edge);
        dc.DrawRoundedRectangle(B(KeyTop), null, top, rad * 0.8, rad * 0.8);
        double cx = top.X + top.Width / 2, cy = top.Y + top.Height / 2, k = Math.Min(top.Width, top.Height) / 12.0;
        var pen = new Pen(B(KeyInk), 1.3 * k) { StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round, LineJoin = PenLineJoin.Round };
        switch (legend) {
            case "space":
                dc.DrawGeometry(null, pen, G(string.Format(CultureInfo.InvariantCulture, "M {0},{1} L {0},{2} L {3},{2} L {3},{1}", cx - 4 * k, cy - 0.6 * k, cy + 2 * k, cx + 4 * k)));
                break;
            case "down":
            case "right":
                dc.PushTransform(new TranslateTransform(cx, cy));
                dc.PushTransform(new RotateTransform(legend == "down" ? 90 : 0));
                dc.DrawLine(pen, new Point(-3.6 * k, 0), new Point(3.4 * k, 0));
                dc.DrawGeometry(null, pen, G(string.Format(CultureInfo.InvariantCulture, "M {0},{1} L {2},0 L {0},{3}", 0.6 * k, -2.8 * k, 3.6 * k, 2.8 * k)));
                dc.Pop(); dc.Pop();
                break;
            default:
                double pad = legend.Length > 1 ? 0.14 : 0.24;
                Label(dc, legend, new Rect(top.X + top.Width * pad, top.Y + top.Height * 0.2, top.Width * (1 - 2 * pad), top.Height * 0.6), 40, KeyInk);
                break;
        }
    }

    // ---- Stars: `gold`, a gold disc with a raised gold star (the score
    // star); otherwise a badge, white ring, black disc and white star. Drawn
    // in a `size`-texel square.
    static Geometry StarGeometry(double cx, double cy, double outer, double inner) {
        var sb = new System.Text.StringBuilder();
        for (int i = 0; i < 10; i++) {
            double a = -Math.PI / 2 + i * Math.PI / 5, r = i % 2 == 0 ? outer : inner;
            sb.Append(i == 0 ? "M " : " L ").Append(string.Format(CultureInfo.InvariantCulture, "{0},{1}", cx + r * Math.Cos(a), cy + r * Math.Sin(a)));
        }
        return G(sb.Append(" Z").ToString());
    }

    public static void Star(string file, double size, bool gold, int scale) {
        Save(file, (int)Math.Ceiling(size), (int)Math.Ceiling(size), scale, dc => {
            double c = size / 2, r = size / 2 - 0.4;
            if (gold) {
                var disc = new RadialGradientBrush(Color.FromRgb(255, 214, 90), Color.FromRgb(168, 112, 12)) { GradientOrigin = new Point(0.35, 0.3) };
                dc.DrawEllipse(disc, P(Color.FromRgb(70, 44, 6), size * 0.05), new Point(c, c), r - size * 0.03, r - size * 0.03);
                var star = new LinearGradientBrush(Color.FromRgb(255, 246, 170), Color.FromRgb(236, 170, 20), 90);
                dc.DrawGeometry(star, P(Color.FromRgb(90, 56, 8), size * 0.045), StarGeometry(c, c + size * 0.03, r * 0.8, r * 0.34));
                // A highlight on the upper left of the disc.
                dc.DrawEllipse(new SolidColorBrush(Color.FromArgb(90, 255, 255, 255)), null, new Point(c - r * 0.45, c - r * 0.5), r * 0.22, r * 0.14);
            } else {
                dc.DrawEllipse(B(White), null, new Point(c, c), r, r);
                dc.DrawEllipse(B(Black), null, new Point(c, c), r - size * 0.09, r - size * 0.09);
                dc.DrawGeometry(B(White), null, StarGeometry(c, c + size * 0.025, r * 0.66, r * 0.27));
            }
        });
    }

    // ---- Keycap legends for keycaps.ini: the key's mark alone, dark ink on
    // transparent, cropped to the mark. `text` is the words to write, or one
    // of space, up, down, left, right, mouse_left, mouse_right,
    // mouse_middle, wheel_up, wheel_down for a drawn mark.
    public static void Legend(string file, string text, int scale) {
        Func<string, double, Geometry> stroke = (path, width) => G(path).GetWidenedPathGeometry(new Pen(Brushes.Black, width) { StartLineCap = PenLineCap.Round, EndLineCap = PenLineCap.Round, LineJoin = PenLineJoin.Round });
        Geometry geo;
        switch (text) {
            case "space":
                geo = stroke("M 0,0 L 0,4 L 13,4 L 13,0", 1.7);
                break;
            case "up": case "down": case "left": case "right": {
                geo = stroke("M 0,5 L 10,5 M 5.5,0.5 L 10,5 L 5.5,9.5", 1.7);
                double angle = text == "right" ? 0 : text == "down" ? 90 : text == "left" ? 180 : -90;
                geo.Transform = new RotateTransform(angle, 5, 5);
                geo = Geometry.Combine(geo, Geometry.Empty, GeometryCombineMode.Union, geo.Transform);
                break;
            }
            default:
                if (text.StartsWith("mouse_") || text.StartsWith("wheel_")) {
                    var body = new RectangleGeometry(new Rect(0, 0, 8, 12), 4, 4);
                    var group = new GeometryGroup { FillRule = FillRule.Nonzero };
                    group.Children.Add(body.GetWidenedPathGeometry(new Pen(Brushes.Black, 1.1)));
                    group.Children.Add(stroke("M 0,5 L 8,5 M 4,0 L 4,5", 1.0));
                    if (text == "mouse_left" || text == "mouse_right") {
                        var half = new RectangleGeometry(text == "mouse_left" ? new Rect(0, 0, 4, 5) : new Rect(4, 0, 4, 5));
                        group.Children.Add(Geometry.Combine(body, half, GeometryCombineMode.Intersect, null));
                    }
                    if (text != "mouse_left" && text != "mouse_right") {
                        group.Children.Add(new RectangleGeometry(new Rect(3.1, 1.4, 1.8, 3.2), 0.9, 0.9));
                    }
                    if (text == "wheel_up") group.Children.Add(G("M 10.5,4 L 13,0.5 L 15.5,4 Z"));
                    if (text == "wheel_down") group.Children.Add(G("M 10.5,8 L 13,11.5 L 15.5,8 Z"));
                    geo = group;
                } else {
                    var dir = new Uri(Path.GetDirectoryName(LabelFont) + Path.DirectorySeparatorChar);
                    var face = new GlyphTypeface(new Uri(LabelFont));
                    string family = System.Linq.Enumerable.First(face.FamilyNames.Values);
                    var tf = new Typeface(new FontFamily(dir, "./#" + family), FontStyles.Normal, FontWeights.Bold, FontStretches.Normal);
                    var ft = new FormattedText(text, CultureInfo.InvariantCulture, FlowDirection.LeftToRight, tf, 16, Brushes.Black, 1.0);
                    geo = ft.BuildGeometry(new Point(0, 0));
                }
                break;
        }
        var b = geo.Bounds;
        const double pad = 0.5;
        Save(file, (int)Math.Ceiling(b.Width + 2 * pad), (int)Math.Ceiling(b.Height + 2 * pad), scale, dc => {
            dc.PushTransform(new TranslateTransform(pad - b.X, pad - b.Y));
            dc.DrawGeometry(B(KeyInk), null, geo);
            dc.Pop();
        });
    }

    public static void Buttons(string file, double[] boxes, string style, int scale) {
        Save(file, 128, 64, scale, dc => {
            Func<int, Rect> at = i => new Rect(boxes[i * 4], boxes[i * 4 + 1], boxes[i * 4 + 2], boxes[i * 4 + 3]);
            if (style == "keyboard") {
                // This port's default keys: START Enter, D-pad up F and left D
                // (two of the note lanes), down and right the arrows, cross
                // Space, circle K, square E, triangle J, R Shift, L Q.
                string[] legends = { "ENTER", "F", "down", "space", "K", "E", "J", "D", "right", "SHIFT", "Q" };
                for (int i = 0; i < legends.Length; i++) Keycap(dc, at(i), legends[i]);
                return;
            }
            // START: a pill.
            var st = at(0);
            dc.DrawRoundedRectangle(B(Body), P(Rim, 0.9), new Rect(st.X + 0.5, st.Y + 1, st.Width - 1, st.Height - 2), (st.Height - 2) / 2, (st.Height - 2) / 2);
            Label(dc, style == "switch" ? "+" : style == "xbox" ? "MENU" : "START", new Rect(st.X + 5, st.Y + 4.5, st.Width - 10, st.Height - 9), 40, Mark);
            Arrow(dc, at(1), 0); Arrow(dc, at(2), 1); Arrow(dc, at(7), 2); Arrow(dc, at(8), 3);
            string[] psp = { "cross", "circle", "square", "triangle" };
            int[] boxOf = { 3, 4, 5, 6 };
            string[] xbox = { "A", "B", "X", "Y" };
            Color[] xboxColor = { Color.FromRgb(96, 200, 70), Color.FromRgb(232, 72, 64), Color.FromRgb(64, 140, 236), Color.FromRgb(240, 200, 40) };
            string[] nin = { "B", "A", "Y", "X" };
            for (int i = 0; i < 4; i++) {
                var r = at(boxOf[i]);
                Round(dc, r);
                var inner = new Rect(r.X + r.Width * 0.27, r.Y + r.Height * 0.25, r.Width * 0.46, r.Height * 0.5);
                if (style == "xbox") Label(dc, xbox[i], inner, 40, xboxColor[i]);
                else if (style == "switch") Label(dc, nin[i], inner, 40, Mark);
                else FaceSymbol(dc, r, psp[i]);
            }
            Shoulder(dc, at(9), false, style == "xbox" ? "RB" : "R");
            Shoulder(dc, at(10), true, style == "xbox" ? "LB" : "L");
        });
    }
}
