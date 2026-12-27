// Image operations for building the HD texture pack: resizing, blending,
// crisp edges and sharpening, on 32-bit ARGB bitmaps. Compiled by the pack
// scripts with Add-Type; a PowerShell loop over every pixel takes minutes.
using System;
using System.Drawing;
using System.Drawing.Drawing2D;
using System.Drawing.Imaging;
using System.Runtime.InteropServices;

public static class ImageOps {
    public static int[] Pixels(Bitmap b) {
        var rect = new Rectangle(0, 0, b.Width, b.Height);
        var d = b.LockBits(rect, ImageLockMode.ReadOnly, PixelFormat.Format32bppArgb);
        var px = new int[b.Width * b.Height];
        Marshal.Copy(d.Scan0, px, 0, px.Length);
        b.UnlockBits(d);
        return px;
    }

    public static Bitmap FromPixels(int[] px, int w, int h) {
        var b = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        var d = b.LockBits(new Rectangle(0, 0, w, h), ImageLockMode.WriteOnly, PixelFormat.Format32bppArgb);
        Marshal.Copy(px, 0, d.Scan0, px.Length);
        b.UnlockBits(d);
        return b;
    }

    // Bicubic resize that repeats the edge pixels instead of fading to
    // transparent black at the border.
    public static Bitmap Bicubic(Bitmap src, int w, int h) {
        var b = new Bitmap(w, h, PixelFormat.Format32bppArgb);
        using (var g = Graphics.FromImage(b))
        using (var attr = new ImageAttributes()) {
            g.InterpolationMode = InterpolationMode.HighQualityBicubic;
            g.PixelOffsetMode = PixelOffsetMode.HighQuality;
            g.CompositingMode = CompositingMode.SourceCopy;
            attr.SetWrapMode(WrapMode.TileFlipXY);
            g.DrawImage(src, new Rectangle(0, 0, w, h), 0, 0, src.Width, src.Height, GraphicsUnit.Pixel, attr);
        }
        return b;
    }

    // Weighted sum of same-sized images, channel by channel.
    public static int[] Blend(int[][] images, double[] weights) {
        int n = images[0].Length;
        var o = new int[n];
        for (int i = 0; i < n; i++) {
            double a = 0, r = 0, g = 0, b = 0;
            for (int k = 0; k < images.Length; k++) {
                int p = images[k][i]; double w = weights[k];
                a += ((p >> 24) & 255) * w; r += ((p >> 16) & 255) * w; g += ((p >> 8) & 255) * w; b += (p & 255) * w;
            }
            o[i] = Clamp(a) << 24 | Clamp(r) << 16 | Clamp(g) << 8 | Clamp(b);
        }
        return o;
    }

    // Sharp outlines for flat shapes (glyphs, icons, logos): the alpha of a
    // smooth upscale pushed through a narrow smoothstep around half, so edges
    // are about one output pixel wide instead of a blurred ramp.
    public static void CrispAlpha(int[] px, double low, double high) {
        for (int i = 0; i < px.Length; i++) {
            double a = ((px[i] >> 24) & 255) / 255.0;
            double t = Math.Max(0, Math.Min(1, (a - low) / (high - low)));
            double s = t * t * (3 - 2 * t);
            px[i] = Clamp(s * 255) << 24 | (px[i] & 0xFFFFFF);
        }
    }

    // Unsharp mask on colour: adds back `amount` of the difference from a
    // box blur of the given radius. Alpha is left alone.
    public static int[] Unsharp(int[] px, int w, int h, int radius, double amount) {
        var blur = BoxBlur(px, w, h, radius);
        var o = new int[px.Length];
        for (int i = 0; i < px.Length; i++) {
            int p = px[i], q = blur[i];
            int r = Clamp(((p >> 16) & 255) + amount * (((p >> 16) & 255) - ((q >> 16) & 255)));
            int g = Clamp(((p >> 8) & 255) + amount * (((p >> 8) & 255) - ((q >> 8) & 255)));
            int b = Clamp((p & 255) + amount * ((p & 255) - (q & 255)));
            o[i] = (p & unchecked((int)0xFF000000)) | r << 16 | g << 8 | b;
        }
        return o;
    }

    static int[] BoxBlur(int[] px, int w, int h, int radius) {
        var o = new int[px.Length];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            double r = 0, g = 0, b = 0; int n = 0;
            for (int dy = -radius; dy <= radius; dy++) for (int dx = -radius; dx <= radius; dx++) {
                int xx = Math.Max(0, Math.Min(w - 1, x + dx)), yy = Math.Max(0, Math.Min(h - 1, y + dy));
                int p = px[yy * w + xx];
                r += (p >> 16) & 255; g += (p >> 8) & 255; b += p & 255; n++;
            }
            o[y * w + x] = Clamp(r / n) << 16 | Clamp(g / n) << 8 | Clamp(b / n);
        }
        return o;
    }

    static int Clamp(double v) { return v < 0 ? 0 : v > 255 ? 255 : (int)Math.Round(v); }
}
