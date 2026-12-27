// Font atlas tools: find each glyph's box in a texture, and guess which
// character it is by comparing its shape with characters drawn in reference
// fonts. The guesses are checked by eye afterwards (fonts.json).
using System;
using System.Collections.Generic;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Drawing.Text;

public class GlyphBox { public int X, Y, W, H; }

public class Candidate {
    public string Char; public string Font;
    public bool[] Mask; public int W, H;   // ink box at the atlas's scale
}

public static class Glyphs {
    // Ink: alpha at least `threshold`. Glyphs are split by empty rows into
    // bands, then by empty columns into boxes; each box is trimmed to ink.
    public static List<GlyphBox> Segment(int[] px, int w, int h, int threshold) {
        Func<int, int, bool> ink = (x, y) => ((px[y * w + x] >> 24) & 255) >= threshold;
        var boxes = new List<GlyphBox>();
        int y0 = 0;
        while (y0 < h) {
            while (y0 < h && !RowHasInk(ink, w, y0)) y0++;
            if (y0 >= h) break;
            int y1 = y0;
            while (y1 < h && RowHasInk(ink, w, y1)) y1++;
            int x0 = 0;
            while (x0 < w) {
                while (x0 < w && !ColHasInk(ink, x0, y0, y1)) x0++;
                if (x0 >= w) break;
                int x1 = x0;
                while (x1 < w && ColHasInk(ink, x1, y0, y1)) x1++;
                int top = y1, bottom = y0;
                for (int y = y0; y < y1; y++) for (int x = x0; x < x1; x++) if (ink(x, y)) { top = Math.Min(top, y); bottom = Math.Max(bottom, y + 1); }
                boxes.Add(new GlyphBox { X = x0, Y = top, W = x1 - x0, H = bottom - top });
                x0 = x1;
            }
            y0 = y1;
        }
        return boxes;
    }
    static bool RowHasInk(Func<int, int, bool> ink, int w, int y) { for (int x = 0; x < w; x++) if (ink(x, y)) return true; return false; }
    static bool ColHasInk(Func<int, int, bool> ink, int x, int y0, int y1) { for (int y = y0; y < y1; y++) if (ink(x, y)) return true; return false; }

    public static bool[] Mask(int[] px, int w, GlyphBox b, int threshold) {
        var m = new bool[b.W * b.H];
        for (int y = 0; y < b.H; y++) for (int x = 0; x < b.W; x++) m[y * b.W + x] = ((px[(b.Y + y) * w + b.X + x] >> 24) & 255) >= threshold;
        return m;
    }

    // A character drawn in `font` at a size whose cap height (of "H") is
    // `capHeight` pixels, trimmed to its ink.
    public static Candidate Render(string ch, string font, FontStyle style, double capHeight) {
        double em = capHeight / CapRatio(font, style);
        using (var f = new Font(font, (float)em, style, GraphicsUnit.Pixel)) {
            int size = (int)(em * 3) + 8;
            using (var b = new Bitmap(size, size, PixelFormat.Format32bppArgb))
            using (var g = Graphics.FromImage(b)) {
                g.Clear(Color.Transparent);
                g.TextRenderingHint = TextRenderingHint.AntiAliasGridFit;
                g.DrawString(ch, f, Brushes.White, (float)em * 0.5f, (float)em * 0.5f, StringFormat.GenericTypographic);
                var px = ImageOps.Pixels(b);
                int x0 = size, y0 = size, x1 = 0, y1 = 0;
                for (int y = 0; y < size; y++) for (int x = 0; x < size; x++)
                    if (((px[y * size + x] >> 24) & 255) >= 110) { x0 = Math.Min(x0, x); y0 = Math.Min(y0, y); x1 = Math.Max(x1, x + 1); y1 = Math.Max(y1, y + 1); }
                if (x1 <= x0) return null;
                var c = new Candidate { Char = ch, Font = font, W = x1 - x0, H = y1 - y0 };
                c.Mask = new bool[c.W * c.H];
                for (int y = 0; y < c.H; y++) for (int x = 0; x < c.W; x++) c.Mask[y * c.W + x] = ((px[(y0 + y) * size + x0 + x] >> 24) & 255) >= 110;
                return c;
            }
        }
    }
    static readonly Dictionary<string, double> capCache = new Dictionary<string, double>();
    static double CapRatio(string font, FontStyle style) {
        string key = font + style;
        double r;
        if (capCache.TryGetValue(key, out r)) return r;
        using (var f = new Font(font, 200f, style, GraphicsUnit.Pixel))
        using (var b = new Bitmap(400, 400, PixelFormat.Format32bppArgb))
        using (var g = Graphics.FromImage(b)) {
            g.Clear(Color.Transparent);
            g.DrawString("H", f, Brushes.White, 20, 20, StringFormat.GenericTypographic);
            var px = ImageOps.Pixels(b);
            int top = 400, bottom = 0;
            for (int y = 0; y < 400; y++) for (int x = 0; x < 400; x++) if (((px[y * 400 + x] >> 24) & 255) >= 128) { top = Math.Min(top, y); bottom = Math.Max(bottom, y + 1); }
            r = (bottom - top) / 200.0;
        }
        capCache[key] = r;
        return r;
    }

    // Cost of reading glyph `m` (w x h) as candidate `c`: shape mismatch once
    // both are scaled to the glyph's box, plus how far the sizes differ.
    public static double Cost(bool[] m, int w, int h, Candidate c) {
        int diff = 0, union = 0;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            bool a = m[y * w + x];
            bool b = c.Mask[(y * c.H / h) * c.W + x * c.W / w];
            if (a != b) diff++;
            if (a || b) union++;
        }
        double shape = union == 0 ? 1 : (double)diff / union;
        double size = Math.Abs(Math.Log((double)c.H / h)) + 0.5 * Math.Abs(Math.Log((double)c.W / w));
        return shape + 0.8 * size;
    }
}
