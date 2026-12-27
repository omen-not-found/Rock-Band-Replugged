// Sets a line of text in a font file through WPF (which reads OpenType and
// variable fonts) and returns it as ARGB pixels in the given colour, with an
// optional dark outline like the game's menu text.
using System;
using System.Globalization;
using System.IO;
using System.Linq;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

public class TextImage { public int[] Pixels; public int W, H; }

public static class TextWpf {
    public static TextImage Render(string text, string fontFile, double sizePx, uint argb, double outline) {
        var face = new GlyphTypeface(new Uri(fontFile));
        string family = face.FamilyNames.Values.First();
        var dir = new Uri(Path.GetDirectoryName(fontFile) + Path.DirectorySeparatorChar);
        var typeface = new Typeface(new FontFamily(dir, "./#" + family), FontStyles.Normal, FontWeights.Bold, FontStretches.Normal);
        var color = Color.FromArgb((byte)(argb >> 24), (byte)(argb >> 16), (byte)(argb >> 8), (byte)argb);
        var ft = new FormattedText(text, CultureInfo.InvariantCulture, FlowDirection.LeftToRight, typeface, sizePx, new SolidColorBrush(color), 1.0);
        Geometry geo = ft.BuildGeometry(new Point(0, 0));
        Rect b = geo.Bounds;
        int pad = (int)Math.Ceiling(outline) + 2;
        int w = (int)Math.Ceiling(b.Width) + 2 * pad, h = (int)Math.Ceiling(b.Height) + 2 * pad;
        var visual = new DrawingVisual();
        using (var dc = visual.RenderOpen()) {
            dc.PushTransform(new TranslateTransform(pad - b.Left, pad - b.Top));
            if (outline > 0) dc.DrawGeometry(null, new Pen(new SolidColorBrush(Color.FromArgb(220, 0, 0, 0)), outline * 2) { LineJoin = PenLineJoin.Round }, geo);
            dc.DrawGeometry(new SolidColorBrush(color), null, geo);
            dc.Pop();
        }
        var bmp = new RenderTargetBitmap(w, h, 96, 96, PixelFormats.Pbgra32);
        bmp.Render(visual);
        var px = new int[w * h];
        bmp.CopyPixels(px, w * 4, 0);
        // Pbgra32 is premultiplied; undo it for an ordinary ARGB bitmap.
        for (int i = 0; i < px.Length; i++) {
            int a = (px[i] >> 24) & 255; if (a == 0) continue;
            int r = Math.Min(255, ((px[i] >> 16) & 255) * 255 / a), g = Math.Min(255, ((px[i] >> 8) & 255) * 255 / a), bl = Math.Min(255, (px[i] & 255) * 255 / a);
            px[i] = a << 24 | r << 16 | g << 8 | bl;
        }
        return new TextImage { Pixels = px, W = w, H = h };
    }
}
