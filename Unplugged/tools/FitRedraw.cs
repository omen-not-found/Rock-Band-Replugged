// Fits redrawn art back onto the game's textures: finds the drawings on a
// sheet (connected areas that differ from its background), scores how well
// each matches an original by outline and colour, and refines the scale and
// position of a match by outline overlap.
using System;
using System.Collections.Generic;

public class Blob { public int Sheet, X0, Y0, X1, Y1, Area; }

public static class FitRedraw {
    static int Dist(int p, int bg) {
        return Math.Abs(((p >> 16) & 255) - ((bg >> 16) & 255)) + Math.Abs(((p >> 8) & 255) - ((bg >> 8) & 255)) + Math.Abs((p & 255) - (bg & 255));
    }

    // Foreground: differs from the background colour by more than `threshold`
    // (sum over R, G, B).
    public static bool[] Foreground(int[] px, int bg, int threshold) {
        var m = new bool[px.Length];
        for (int i = 0; i < px.Length; i++) m[i] = Dist(px[i], bg) > threshold;
        return m;
    }

    // Bounding boxes of the foreground's pieces, after growing it by `grow`
    // pixels so that the parts of one drawing join; pieces under `minArea`
    // pixels are dropped.
    public static List<Blob> Blobs(bool[] fg, int w, int h, int grow, int minArea, int sheet) {
        var g = new bool[w * h];
        // Grow by a square of `grow`: rows then columns.
        var row = new bool[w * h];
        for (int y = 0; y < h; y++) { int last = -100000; for (int x = 0; x < w; x++) { if (fg[y * w + x]) last = x; row[y * w + x] = x - last <= grow; } last = 100000; for (int x = w - 1; x >= 0; x--) { if (fg[y * w + x]) last = x; if (last - x <= grow) row[y * w + x] = true; } }
        for (int x = 0; x < w; x++) { int last = -100000; for (int y = 0; y < h; y++) { if (row[y * w + x]) last = y; g[y * w + x] = y - last <= grow; } last = 100000; for (int y = h - 1; y >= 0; y--) { if (row[y * w + x]) last = y; if (last - y <= grow) g[y * w + x] = true; } }
        var seen = new bool[w * h];
        var list = new List<Blob>();
        var stack = new Stack<int>();
        for (int i = 0; i < w * h; i++) {
            if (!g[i] || seen[i]) continue;
            var b = new Blob { Sheet = sheet, X0 = w, Y0 = h, X1 = -1, Y1 = -1 };
            stack.Push(i); seen[i] = true;
            while (stack.Count > 0) {
                int p = stack.Pop(); int x = p % w, y = p / w;
                if (fg[p]) { b.Area++; b.X0 = Math.Min(b.X0, x); b.Y0 = Math.Min(b.Y0, y); b.X1 = Math.Max(b.X1, x); b.Y1 = Math.Max(b.Y1, y); }
                if (x > 0 && g[p - 1] && !seen[p - 1]) { seen[p - 1] = true; stack.Push(p - 1); }
                if (x < w - 1 && g[p + 1] && !seen[p + 1]) { seen[p + 1] = true; stack.Push(p + 1); }
                if (y > 0 && g[p - w] && !seen[p - w]) { seen[p - w] = true; stack.Push(p - w); }
                if (y < h - 1 && g[p + w] && !seen[p + w]) { seen[p + w] = true; stack.Push(p + w); }
            }
            if (b.Area >= minArea && b.X1 >= b.X0) list.Add(b);
        }
        return list;
    }

    // Score of reading sheet region (sx, sy, sw, sh) as the original's ink
    // box: both brought to an n x m grid; outline overlap (IoU) less a little
    // for colour difference over the shared area. Returns {score, iou}.
    public static double[] Score(int[] sheet, bool[] fg, int sheetW, double sx, double sy, double sw, double sh,
                                 int[] orig, int ow, int ix, int iy, int iw, int ih, int n, int m) {
        int inter = 0, uni = 0; double col = 0; int colN = 0;
        // Brightness of both over the shared area, for their correlation: it
        // follows the picture itself, which the outline of a full square
        // texture cannot.
        var la = new List<double>(); var lb = new List<double>();
        for (int j = 0; j < m; j++) for (int i = 0; i < n; i++) {
            int ox = ix + (int)((i + 0.5) * iw / n), oy = iy + (int)((j + 0.5) * ih / m);
            int op = orig[oy * ow + ox]; bool a = ((op >> 24) & 255) >= 128;
            int qx = (int)(sx + (i + 0.5) * sw / n), qy = (int)(sy + (j + 0.5) * sh / m);
            bool b = false; int qp = 0;
            if (qx >= 0 && qy >= 0 && qx < sheetW && qy * sheetW + qx < fg.Length) { b = fg[qy * sheetW + qx]; qp = sheet[qy * sheetW + qx]; }
            if (a && b) {
                inter++; col += Dist(op, qp); colN++;
                la.Add(((op >> 16) & 255) * 0.3 + ((op >> 8) & 255) * 0.59 + (op & 255) * 0.11);
                lb.Add(((qp >> 16) & 255) * 0.3 + ((qp >> 8) & 255) * 0.59 + (qp & 255) * 0.11);
            }
            if (a || b) uni++;
        }
        double iou = uni == 0 ? 0 : (double)inter / uni;
        double c = colN == 0 ? 1 : col / colN / 765.0;
        double corr = 0;
        if (la.Count > 8) {
            double ma = 0, mb = 0; for (int k = 0; k < la.Count; k++) { ma += la[k]; mb += lb[k]; } ma /= la.Count; mb /= lb.Count;
            double sab = 0, saa = 0, sbb = 0; for (int k = 0; k < la.Count; k++) { double da = la[k] - ma, db = lb[k] - mb; sab += da * db; saa += da * da; sbb += db * db; }
            corr = saa > 1e-6 && sbb > 1e-6 ? sab / Math.Sqrt(saa * sbb) : 0;
        }
        return new[] { 0.5 * iou + 0.5 * corr - c, iou, corr, c };
    }

    // Refines the region by scale and shift around a start, keeping the best
    // outline overlap. Returns {sx, sy, sw, sh, iou}.
    public static double[] Refine(int[] sheet, bool[] fg, int sheetW, double sx, double sy, double sw, double sh,
                                  int[] orig, int ow, int ix, int iy, int iw, int ih) {
        int n = Math.Max(24, Math.Min(96, iw * 2)), m = Math.Max(24, Math.Min(96, ih * 2));
        double[] best = { sx, sy, sw, sh, Score(sheet, fg, sheetW, sx, sy, sw, sh, orig, ow, ix, iy, iw, ih, n, m)[1] };
        double step = 0.04;
        for (int round = 0; round < 4; round++, step /= 2) {
            bool moved = true;
            while (moved) {
                moved = false;
                double[] c = (double[])best.Clone();
                foreach (var d in new[] { new[] { 1.0, 0, 0 }, new[] { -1.0, 0, 0 }, new[] { 0, 1.0, 0 }, new[] { 0, -1.0, 0 }, new[] { 0, 0, 1.0 }, new[] { 0, 0, -1.0 } }) {
                    double ksc = 1 + d[2] * step;
                    double nw = c[2] * ksc, nh = c[3] * ksc;
                    double nx = c[0] + (c[2] - nw) / 2 + d[0] * step * c[2], ny = c[1] + (c[3] - nh) / 2 + d[1] * step * c[3];
                    double iou = Score(sheet, fg, sheetW, nx, ny, nw, nh, orig, ow, ix, iy, iw, ih, n, m)[1];
                    if (iou > best[4] + 1e-4) { best = new[] { nx, ny, nw, nh, iou }; moved = true; }
                }
            }
        }
        return best;
    }

    // The fitted picture with the original's alpha; where it shows its own
    // background inside the outline, the original's colour instead.
    public static void TrimToOriginal(int[] fit, int[] orig, int bg) {
        for (int i = 0; i < fit.Length; i++) {
            int a = (orig[i] >> 24) & 255, p = fit[i];
            // The redraw's own background anywhere inside the outline (its
            // shape differs a little from the original's): the original.
            if (Dist(p, bg) < 60) p = orig[i];
            fit[i] = a << 24 | (p & 0xFFFFFF);
        }
    }

    // Bounding box of alpha >= 128: {x0, y0, x1, y1}.
    public static int[] InkBox(int[] px, int w, int h) {
        int x0 = w, y0 = h, x1 = -1, y1 = -1;
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++)
            if (((px[y * w + x] >> 24) & 255) >= 128) { if (x < x0) x0 = x; if (y < y0) y0 = y; if (x > x1) x1 = x; if (y > y1) y1 = y; }
        return new[] { x0, y0, x1, y1 };
    }

    // Bounding box of foreground inside a box: {x0, y0, x1, y1}.
    public static int[] FgBox(bool[] fg, int w, int bx0, int by0, int bx1, int by1) {
        int x0 = bx1, y0 = by1, x1 = bx0, y1 = by0;
        for (int y = by0; y <= by1; y++) for (int x = bx0; x <= bx1; x++)
            if (fg[y * w + x]) { if (x < x0) x0 = x; if (y < y0) y0 = y; if (x > x1) x1 = x; if (y > y1) y1 = y; }
        return new[] { x0, y0, x1, y1 };
    }

    // Transparency from the redraw itself: its background becomes clear,
    // with a soft edge; the background's colour mixed into edge pixels is
    // taken back out (no light halo), and the edge is pulled in by one
    // pixel so no background-coloured fringe is left.
    public static void OwnAlpha(int[] px, int w, int h, int bg) {
        int br = (bg >> 16) & 255, bgg = (bg >> 8) & 255, bb = bg & 255;
        var a = new double[px.Length];
        for (int i = 0; i < px.Length; i++) {
            double d = Dist(px[i], bg);
            a[i] = Math.Max(0, Math.Min(1, (d - 30) / 120.0));
        }
        // Pull the edge in: each pixel's alpha is the least around it.
        var e = new double[px.Length];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            double m = a[y * w + x];
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                int xx = x + dx, yy = y + dy;
                if (xx >= 0 && yy >= 0 && xx < w && yy < h) m = Math.Min(m, a[yy * w + xx]); else m = 0;
            }
            e[y * w + x] = m;
        }
        for (int i = 0; i < px.Length; i++) {
            double al = e[i];
            int p = px[i];
            int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
            if (al > 0 && al < 1) {
                // Un-mix the background: c = (p - (1 - a) * bg) / a, from
                // the unpulled alpha, which is what the pixel was mixed with.
                double am = Math.Max(a[i], 0.05);
                r = Clamp((r - (1 - am) * br) / am); g = Clamp((g - (1 - am) * bgg) / am); b = Clamp((b - (1 - am) * bb) / am);
            }
            px[i] = Clamp(al * 255) << 24 | r << 16 | g << 8 | b;
        }
    }
    static int Clamp(double v) { return v < 0 ? 0 : v > 255 ? 255 : (int)Math.Round(v); }

    // A sticker look: behind the drawing a white backing (its shape with the
    // small gaps closed, `close` pixels) and around that a black outline
    // `outline` pixels wide; the drawing on top.
    public static void Backing(int[] px, int w, int h, int close, int outline) {
        var a = new bool[px.Length];
        for (int i = 0; i < px.Length; i++) a[i] = ((px[i] >> 24) & 255) >= 96;
        var filled = Erode(Dilate(a, w, h, close), w, h, close);
        for (int i = 0; i < px.Length; i++) filled[i] |= a[i];
        var ring = Dilate(filled, w, h, outline);
        for (int i = 0; i < px.Length; i++) {
            int p = px[i]; double fa = ((p >> 24) & 255) / 255.0;
            int under = filled[i] ? unchecked((int)0xFFF4F1EA) : ring[i] ? unchecked((int)0xFF0A0A0A) : 0;
            if (under == 0) continue;
            int r = (int)(((p >> 16) & 255) * fa + ((under >> 16) & 255) * (1 - fa));
            int g = (int)(((p >> 8) & 255) * fa + ((under >> 8) & 255) * (1 - fa));
            int b = (int)((p & 255) * fa + (under & 255) * (1 - fa));
            px[i] = unchecked((int)0xFF000000) | r << 16 | g << 8 | b;
        }
        // Soften the outline's outer edge by one pixel.
        var outer = Dilate(ring, w, h, 1);
        for (int i = 0; i < px.Length; i++) if (outer[i] && !ring[i] && ((px[i] >> 24) & 255) == 0) px[i] = 0x7F0A0A0A;
    }
    static bool[] Dilate(bool[] m, int w, int h, int r) {
        var o = new bool[m.Length];
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            if (!m[y * w + x]) continue;
            for (int dy = -r; dy <= r; dy++) for (int dx = -r; dx <= r; dx++) {
                if (dx * dx + dy * dy > r * r) continue;
                int xx = x + dx, yy = y + dy;
                if (xx >= 0 && yy >= 0 && xx < w && yy < h) o[yy * w + xx] = true;
            }
        }
        return o;
    }
    static bool[] Erode(bool[] m, int w, int h, int r) {
        var inv = new bool[m.Length]; for (int i = 0; i < m.Length; i++) inv[i] = !m[i];
        var d = Dilate(inv, w, h, r); for (int i = 0; i < m.Length; i++) d[i] = !d[i];
        return d;
    }

    // Removes foreground pieces smaller than `minArea` pixels (stray specks),
    // painting them in the background colour.
    public static void RemoveSpecks(bool[] fg, int[] px, int w, int h, int minArea, int bg) {
        var seen = new bool[fg.Length]; var stack = new Stack<int>(); var piece = new List<int>();
        for (int i = 0; i < fg.Length; i++) {
            if (!fg[i] || seen[i]) continue;
            piece.Clear(); stack.Push(i); seen[i] = true;
            while (stack.Count > 0) {
                int p = stack.Pop(); piece.Add(p); int x = p % w, y = p / w;
                for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) {
                    int xx = x + dx, yy = y + dy; if (xx < 0 || yy < 0 || xx >= w || yy >= h) continue;
                    int q = yy * w + xx; if (fg[q] && !seen[q]) { seen[q] = true; stack.Push(q); }
                }
            }
            if (piece.Count < minArea) foreach (int p in piece) { fg[p] = false; px[p] = bg; }
        }
    }

    // Black outline `outline` pixels wide outside the drawing; white only in
    // holes the drawing fully encloses; nothing else added.
    public static void Outline(int[] px, int w, int h, int outline) {
        var a = new bool[px.Length];
        for (int i = 0; i < px.Length; i++) a[i] = ((px[i] >> 24) & 255) >= 96;
        // Outside: reachable from the border through non-drawing pixels.
        var outside = new bool[px.Length]; var stack = new Stack<int>();
        for (int x = 0; x < w; x++) { stack.Push(x); stack.Push((h - 1) * w + x); }
        for (int y = 0; y < h; y++) { stack.Push(y * w); stack.Push(y * w + w - 1); }
        while (stack.Count > 0) {
            int p = stack.Pop(); if (outside[p] || a[p]) continue; outside[p] = true;
            int x = p % w, y = p / w;
            if (x > 0) stack.Push(p - 1); if (x < w - 1) stack.Push(p + 1); if (y > 0) stack.Push(p - w); if (y < h - 1) stack.Push(p + w);
        }
        var body = new bool[px.Length]; for (int i = 0; i < px.Length; i++) body[i] = !outside[i];
        var ring = Dilate(body, w, h, outline);
        for (int i = 0; i < px.Length; i++) {
            int p = px[i]; double fa = ((p >> 24) & 255) / 255.0;
            int under = body[i] ? unchecked((int)0xFFF4F1EA) : ring[i] ? unchecked((int)0xFF080808) : 0;
            if (under == 0) continue;
            int r = (int)(((p >> 16) & 255) * fa + ((under >> 16) & 255) * (1 - fa));
            int g = (int)(((p >> 8) & 255) * fa + ((under >> 8) & 255) * (1 - fa));
            int b = (int)((p & 255) * fa + (under & 255) * (1 - fa));
            px[i] = unchecked((int)0xFF000000) | r << 16 | g << 8 | b;
        }
        var outer = Dilate(ring, w, h, 1);
        for (int i = 0; i < px.Length; i++) if (outer[i] && !ring[i] && ((px[i] >> 24) & 255) == 0) px[i] = unchecked((int)0x80080808);
    }

    // The fitted picture with the original's outline drawn in red.
    public static int[] EdgeOverlay(int[] fit, int[] orig, int w, int h) {
        var o = (int[])fit.Clone();
        for (int y = 1; y < h - 1; y++) for (int x = 1; x < w - 1; x++) {
            int i = y * w + x; bool a = ((orig[i] >> 24) & 255) >= 128;
            if (a != (((orig[i + 1] >> 24) & 255) >= 128) || a != (((orig[i + w] >> 24) & 255) >= 128)) o[i] = unchecked((int)0xFFFF0000);
        }
        return o;
    }

    // Outline with options: holes filled with `hole` (ARGB), but black within
    // `edge` pixels of the outside so no light fringe shows; a black ring
    // `outline` wide (0: none); with `dropLight`, light pixels outside the
    // largest piece (flecks in a trail) are removed.
    public static void Outline2(int[] px, int w, int h, int outline, int hole, int edge, bool dropLight) {
        var a = new bool[px.Length];
        for (int i = 0; i < px.Length; i++) a[i] = ((px[i] >> 24) & 255) >= 96;
        if (dropLight) {
            // Largest connected piece of the drawing.
            var lab = new int[px.Length]; int best = 0, bestN = 0, cur = 0; var st = new Stack<int>();
            for (int i = 0; i < px.Length; i++) {
                if (!a[i] || lab[i] != 0) continue; cur++; int n = 0; st.Push(i); lab[i] = cur;
                while (st.Count > 0) { int q = st.Pop(); n++; int x = q % w, y = q / w;
                    if (x > 0 && a[q - 1] && lab[q - 1] == 0) { lab[q - 1] = cur; st.Push(q - 1); }
                    if (x < w - 1 && a[q + 1] && lab[q + 1] == 0) { lab[q + 1] = cur; st.Push(q + 1); }
                    if (y > 0 && a[q - w] && lab[q - w] == 0) { lab[q - w] = cur; st.Push(q - w); }
                    if (y < h - 1 && a[q + w] && lab[q + w] == 0) { lab[q + w] = cur; st.Push(q + w); } }
                if (n > bestN) { bestN = n; best = cur; }
            }
            for (int i = 0; i < px.Length; i++) {
                if (!a[i] || lab[i] == best) continue;
                int q = px[i]; double l = ((q >> 16) & 255) * 0.3 + ((q >> 8) & 255) * 0.59 + (q & 255) * 0.11;
                if (l > 120) { px[i] = 0; a[i] = false; }
            }
        }
        var outside = new bool[px.Length]; var stack = new Stack<int>();
        for (int x = 0; x < w; x++) { stack.Push(x); stack.Push((h - 1) * w + x); }
        for (int y = 0; y < h; y++) { stack.Push(y * w); stack.Push(y * w + w - 1); }
        while (stack.Count > 0) {
            int p = stack.Pop(); if (outside[p] || a[p]) continue; outside[p] = true;
            int x = p % w, y = p / w;
            if (x > 0) stack.Push(p - 1); if (x < w - 1) stack.Push(p + 1); if (y > 0) stack.Push(p - w); if (y < h - 1) stack.Push(p + w);
        }
        var body = new bool[px.Length]; for (int i = 0; i < px.Length; i++) body[i] = !outside[i];
        var nearOut = Dilate(outside, w, h, edge);
        var ring = outline > 0 ? Dilate(body, w, h, outline) : body;
        for (int i = 0; i < px.Length; i++) {
            int p = px[i]; double fa = ((p >> 24) & 255) / 255.0;
            int under;
            if (body[i]) under = nearOut[i] ? unchecked((int)0xFF080808) : hole;
            else if (ring[i]) under = unchecked((int)0xFF080808);
            else continue;
            int r = (int)(((p >> 16) & 255) * fa + ((under >> 16) & 255) * (1 - fa));
            int g = (int)(((p >> 8) & 255) * fa + ((under >> 8) & 255) * (1 - fa));
            int b = (int)((p & 255) * fa + (under & 255) * (1 - fa));
            px[i] = unchecked((int)0xFF000000) | r << 16 | g << 8 | b;
        }
        if (outline > 0) { var outer = Dilate(ring, w, h, 1);
            for (int i = 0; i < px.Length; i++) if (outer[i] && !ring[i] && ((px[i] >> 24) & 255) == 0) px[i] = unchecked((int)0x80080808); }
    }

    // Background removal that keeps light parts of the drawing: background-
    // coloured areas become clear only when they touch the border or are
    // larger than `minHole` pixels (a window between limbs); the edge is soft
    // from the colour distance, the background un-mixed from edge pixels, and
    // pulled in by one pixel so no light fringe is left.
    public static void CutBackground(int[] px, int w, int h, int bg, int minHole) {
        int br = (bg >> 16) & 255, bgg = (bg >> 8) & 255, bb = bg & 255;
        var near = new bool[px.Length];
        for (int i = 0; i < px.Length; i++) near[i] = Dist(px[i], bg) < 90;
        var clear = new bool[px.Length]; var seen = new bool[px.Length];
        var st = new Stack<int>(); var piece = new List<int>();
        for (int i = 0; i < px.Length; i++) {
            if (!near[i] || seen[i]) continue;
            piece.Clear(); bool border = false; st.Push(i); seen[i] = true;
            while (st.Count > 0) { int q = st.Pop(); piece.Add(q); int x = q % w, y = q / w;
                if (x == 0 || y == 0 || x == w - 1 || y == h - 1) border = true;
                if (x > 0 && near[q - 1] && !seen[q - 1]) { seen[q - 1] = true; st.Push(q - 1); }
                if (x < w - 1 && near[q + 1] && !seen[q + 1]) { seen[q + 1] = true; st.Push(q + 1); }
                if (y > 0 && near[q - w] && !seen[q - w]) { seen[q - w] = true; st.Push(q - w); }
                if (y < h - 1 && near[q + w] && !seen[q + w]) { seen[q + w] = true; st.Push(q + w); } }
            if (border || piece.Count >= minHole) foreach (int q in piece) clear[q] = true;
        }
        // Edge band: pixels next to a cleared area get alpha from distance.
        var band = Dilate(clear, w, h, 2);
        var a = new double[px.Length];
        for (int i = 0; i < px.Length; i++)
            a[i] = clear[i] ? 0 : band[i] ? Math.Max(0, Math.Min(1, (Dist(px[i], bg) - 30) / 150.0)) : 1;
        var e = (double[])a.Clone();
        for (int y = 0; y < h; y++) for (int x = 0; x < w; x++) {
            int i = y * w + x; if (!band[i]) continue; double m = a[i];
            for (int dy = -1; dy <= 1; dy++) for (int dx = -1; dx <= 1; dx++) { int xx = x + dx, yy = y + dy;
                if (xx >= 0 && yy >= 0 && xx < w && yy < h) m = Math.Min(m, a[yy * w + xx]); }
            e[i] = m;
        }
        for (int i = 0; i < px.Length; i++) {
            int p = px[i], r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255;
            if (e[i] > 0 && e[i] < 1) { double am = Math.Max(a[i], 0.05);
                r = Clamp((r - (1 - am) * br) / am); g = Clamp((g - (1 - am) * bgg) / am); b = Clamp((b - (1 - am) * bb) / am); }
            px[i] = Clamp(e[i] * 255) << 24 | r << 16 | g << 8 | b;
        }
    }

    // The `k` main colours of the opaque pixels (k-means).
    public static int[] Palette(int[] px, int k) {
        var pts = new List<int>(); for (int i = 0; i < px.Length; i++) if (((px[i] >> 24) & 255) >= 200) pts.Add(px[i]);
        var c = new double[k, 3]; var rnd = new Random(7);
        for (int j = 0; j < k; j++) { int p = pts[rnd.Next(pts.Count)]; c[j, 0] = (p >> 16) & 255; c[j, 1] = (p >> 8) & 255; c[j, 2] = p & 255; }
        for (int it = 0; it < 30; it++) {
            var sum = new double[k, 4];
            foreach (int p in pts) { int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255; int best = 0; double bd = 1e18;
                for (int j = 0; j < k; j++) { double d = (r - c[j, 0]) * (r - c[j, 0]) + (g - c[j, 1]) * (g - c[j, 1]) + (b - c[j, 2]) * (b - c[j, 2]); if (d < bd) { bd = d; best = j; } }
                sum[best, 0] += r; sum[best, 1] += g; sum[best, 2] += b; sum[best, 3]++; }
            for (int j = 0; j < k; j++) if (sum[j, 3] > 0) { c[j, 0] = sum[j, 0] / sum[j, 3]; c[j, 1] = sum[j, 1] / sum[j, 3]; c[j, 2] = sum[j, 2] / sum[j, 3]; }
        }
        var o = new int[k]; for (int j = 0; j < k; j++) o[j] = unchecked((int)0xFF000000) | Clamp(c[j, 0]) << 16 | Clamp(c[j, 1]) << 8 | Clamp(c[j, 2]); return o;
    }
    // Each pixel's colour snapped to the nearest palette colour; alpha
    // made crisp (smoothstep around half).
    public static void Snap(int[] px, int[] pal) {
        for (int i = 0; i < px.Length; i++) {
            int p = px[i]; int r = (p >> 16) & 255, g = (p >> 8) & 255, b = p & 255; int best = 0; double bd = 1e18;
            for (int j = 0; j < pal.Length; j++) { int q = pal[j]; double d = Math.Pow(r - ((q >> 16) & 255), 2) + Math.Pow(g - ((q >> 8) & 255), 2) + Math.Pow(b - (q & 255), 2); if (d < bd) { bd = d; best = j; } }
            double a = ((p >> 24) & 255) / 255.0, t = Math.Max(0, Math.Min(1, (a - 0.35) / 0.3)), s = t * t * (3 - 2 * t);
            px[i] = Clamp(s * 255) << 24 | (pal[best] & 0xFFFFFF);
        }
    }
}
