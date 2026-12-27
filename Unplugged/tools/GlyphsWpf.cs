// Draws one character from a font file (OpenType with CFF outlines included,
// which System.Drawing cannot read) through WPF, at a size where the font's
// capitals are `capHeight` pixels tall. Returns ARGB pixels (white, the
// coverage in alpha), the ink box size, and where the baseline is.
using System;
using System.Windows;
using System.Windows.Media;
using System.Windows.Media.Imaging;

public class WpfGlyph {
    public int[] Pixels; public int W, H;
    public double Baseline;   // pixels from the top of the box to the baseline
    public double Advance;    // how far the pen moves after the letter, in pixels
    public double Bearing;    // from the pen to the ink's left edge (the box's
                              // left edge is one pixel further left), in pixels
}

public static class GlyphsWpf {
    public static WpfGlyph Render(string ch, string fontFile, double capHeight) {
        var face = new GlyphTypeface(new Uri(fontFile));
        int cp = char.ConvertToUtf32(ch, 0);
        ushort index;
        if (!face.CharacterToGlyphMap.TryGetValue(cp, out index)) return null;
        double em = capHeight / face.CapsHeight;
        Geometry outline = face.GetGlyphOutline(index, em, em);
        Rect bounds = outline.Bounds;
        if (bounds.IsEmpty || bounds.Width <= 0 || bounds.Height <= 0) return null;
        int w = (int)Math.Ceiling(bounds.Width) + 2, h = (int)Math.Ceiling(bounds.Height) + 2;
        var visual = new DrawingVisual();
        using (var dc = visual.RenderOpen()) {
            dc.PushTransform(new TranslateTransform(1 - bounds.Left, 1 - bounds.Top));
            dc.DrawGeometry(Brushes.White, null, outline);
            dc.Pop();
        }
        var bmp = new RenderTargetBitmap(w, h, 96, 96, PixelFormats.Pbgra32);
        bmp.Render(visual);
        var px = new int[w * h];
        bmp.CopyPixels(px, w * 4, 0);
        // Premultiplied white: every channel equals the coverage; keep it as
        // alpha over plain white.
        for (int i = 0; i < px.Length; i++) { int a = (px[i] >> 24) & 255; px[i] = a << 24 | 0xFFFFFF; }
        return new WpfGlyph { Pixels = px, W = w, H = h, Baseline = 1 - bounds.Top,
                              Advance = face.AdvanceWidths[index] * em, Bearing = bounds.Left };
    }
}
