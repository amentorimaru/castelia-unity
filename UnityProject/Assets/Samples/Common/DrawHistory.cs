using System;
using System.Collections.Generic;
using System.Text;
using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>The last ten seconds of submitted draws, sampled by CasteliaStatistics.</summary>
    internal sealed class DrawHistory
    {
        public const int Height = 106;
        const double Seconds = 10;
        const int Width = 156, PlotHeight = 32;
        static readonly Color mint = new Color32(106, 223, 211, 255);
        static readonly Color gold = new Color32(251, 189, 105, 255);
        static readonly Color grid = new Color32(53, 64, 79, 255);
        readonly Queue<CasteliaMeasurement> samples = new Queue<CasteliaMeasurement>(72);
        CasteliaShape target;
        int last;
        double end;
        GUIStyle title, number, note;

        public void Clear()
        {
            samples.Clear();
            last = 0;
            target = null;
        }

        public void Update(CasteliaShape shape, CasteliaMeasurement next)
        {
            if (target != shape)
            {
                Clear();
                target = shape;
            }
            if (next == null || next.Shape != shape || next.Request == last) return;
            last = next.Request;
            end = next.SubmittedAt;
            while (samples.Count > 0 && samples.Peek().SubmittedAt <= end - Seconds) samples.Dequeue();
            samples.Enqueue(next);
        }

        public string Csv()
        {
            var lines = new StringBuilder("seconds,frame,triangles,draw_gpu_ms,patches,width,height,display,normals,wire,lod,fixed_u,fixed_v,pixels,angle_deg,depth\n");
            foreach (var s in samples)
            {
                var l = s.Lod;
                lines.AppendLine(FormattableString.Invariant(
                    $"{s.SubmittedAt:F4},{s.Frame},{s.Triangles},{s.DrawGpuMs:F6},{s.Patches},{s.Width},{s.Height},{s.Display},{s.Normals},{s.Wireframe},{(l.IsFixed ? "Fixed" : "Adaptive")},{l.FixedU},{l.FixedV},{l.Pixels},{(l.UsesNormal ? l.NormalDegrees : (float?)null)},{(l.UsesDepth ? l.Depth : (float?)null)}"));
            }
            return lines.ToString();
        }

        static void Fill(Rect r, Color color) =>
            GUI.DrawTexture(r, Texture2D.whiteTexture, ScaleMode.StretchToFill, true, 0, color, 0, 0);

        public void Draw(DemoPanel ui, CasteliaMeasurement current, float y)
        {
            title ??= new GUIStyle(GUI.skin.label) { fontSize = 12, padding = new RectOffset(), normal = { textColor = new Color32(187, 200, 217, 255) } };
            number ??= new GUIStyle(title) { fontSize = 16, fontStyle = FontStyle.Bold };
            note ??= new GUIStyle(title) { fontSize = 11, alignment = TextAnchor.UpperRight };
            Fill(new Rect(16, y, DemoPanel.ContentWidth, 1), grid);
            int triangles = 0;
            float gpu = 0;
            foreach (var s in samples)
            {
                triangles = Mathf.Max(triangles, s.Triangles);
                gpu = Mathf.Max(gpu, s.DrawGpuMs ?? 0);
            }
            string empty = current == null ? ui.T("計測中…", "Sampling…") : ui.T("視野外", "Out of view");
            bool visible = current != null && current.Patches > 0;
            Column(16, y, ui.T("三角形", "Triangles"), visible ? current.Triangles.ToString("N0") : empty, mint, triangles, false);
            Column(188, y, ui.T("GPU 描画", "GPU draw"), current?.DrawGpuMs is float ms ? $"{ms:F3} ms" : "—", gold, gpu, true);
            GUI.Label(new Rect(16, y + 84, 328, 18), ui.T("直近 10 秒   ·   自動目盛", "Last 10 s   ·   Auto scale"), title);
        }

        void Column(float x, float y, string name, string value, Color color, float peak, bool timing)
        {
            GUI.Label(new Rect(x, y + 6, Width, 17), name, title);
            number.normal.textColor = color;
            GUI.Label(new Rect(x, y + 23, Width, 22), value, number);
            float bottom = y + 79;
            Fill(new Rect(x, bottom, Width, 1), grid);
            if (peak <= 0) return;
            string scale = timing ? $"{peak:F3}" : peak.ToString("N0");
            GUI.Label(new Rect(x, y + 7, Width, 16), "↑ " + scale, note);
            foreach (var s in samples)
            {
                // A missing timing is a gap, never a zero or a frame-time estimate.
                float v = timing ? s.DrawGpuMs ?? 0 : s.Triangles;
                if (v <= 0) continue;
                float dx = (float)((end - s.SubmittedAt) / Seconds) * (Width - 2);
                float h = Mathf.Max(1, Mathf.Round(v / peak * PlotHeight));
                Fill(new Rect(x + Width - 2 - Mathf.Round(dx), bottom - h, 2, h), color);
            }
        }
    }
}
