using UnityEngine;

namespace Castelia
{
    /// <summary>IMGUI legend of the display modes. Used by the demo and by the Inspector.</summary>
    public static class CasteliaLegend
    {
        // Same colors as subdivision_color in surface.hlsl.
        static readonly Color[] ramp =
        {
            new Color(0.10f, 0.20f, 0.60f), new Color(0.05f, 0.60f, 0.75f), new Color(0.25f, 0.75f, 0.25f),
            new Color(0.95f, 0.80f, 0.15f), new Color(0.85f, 0.15f, 0.10f)
        };

        public static readonly string[] DisplayNames = { "通常", "線画", "塗り＋線画", "分割数", "法線（色）", "パッチ ID", "影響範囲", "ゼブラ" };
        public static readonly string[] NormalsNames = { "頂点で計算して補間（比較用）", "ピクセルごとに曲面から計算（既定）" };

        /// <summary>Whether a display shows normals at all, and thereby the choice of CasteliaNormals.</summary>
        public static bool ShowsNormals(CasteliaDisplay display) =>
            display is CasteliaDisplay.Shaded or CasteliaDisplay.ShadedWireframe or CasteliaDisplay.Normal or CasteliaDisplay.Zebra;

        /// <summary>Color for 2^level cells per piece, level 0 to 12.</summary>
        public static Color Ramp(int level)
        {
            float t = level / 3f;
            int k = Mathf.Min((int)t, 3);
            return Color.Lerp(ramp[k], ramp[k + 1], t - k);
        }

        /// <summary>Same colors as influence_color in surface.hlsl.</summary>
        public static Color Influence(float value)
        {
            float t = 2 * Mathf.Sqrt(Mathf.Clamp01(value));
            var middle = new Color(0.90f, 0.35f, 0.10f);
            return t < 1 ? Color.Lerp(new Color(0.16f, 0.20f, 0.30f), middle, t) : Color.Lerp(middle, new Color(1.00f, 0.95f, 0.55f), t - 1);
        }

        static void Swatch(Rect rect, Color color)
        {
            var previous = GUI.color;
            GUI.color = color;
            GUI.DrawTexture(rect, Texture2D.whiteTexture);
            GUI.color = previous;
        }

        public static void Draw(CasteliaDisplay display)
        {
            switch (display)
            {
                case CasteliaDisplay.Subdivision:
                    GUILayout.Label("色 = Bézier 1 片あたりの格子数 nu × nv（三角形はその 2 倍）");
                    DrawScale(display);
                    break;
                case CasteliaDisplay.Normal:
                    GUILayout.Label("RGB = ワールド法線の XYZ（-1〜1 を 0〜1 に変換）\n黒 = 法線なし、マゼンタ = ピクセルで計算できず補間で代用");
                    break;
                case CasteliaDisplay.Zebra:
                    GUILayout.Label("縞 = 空間に固定した明暗の帯の映り込み\n流れを見比べる表示で、合否の判定ではありません");
                    break;
                case CasteliaDisplay.PatchId:
                    GUILayout.Label("色 = 形状内の Bézier 片の番号（NURBS は分解後）");
                    break;
                case CasteliaDisplay.Influence:
                    GUILayout.Label("色 = 選択点を動かしたとき、面がついてくる割合");
                    DrawScale(display);
                    break;
            }
        }

        internal static void DrawScale(CasteliaDisplay display)
        {
            switch (display)
            {
                case CasteliaDisplay.Subdivision:
                    var row = GUILayoutUtility.GetRect(260, 30);
                    float width = row.width / 13;
                    for (int level = 0; level <= 12; ++level)
                    {
                        var cell = new Rect(row.x + level * width, row.y, width + 1, 12);
                        Swatch(cell, Ramp(level));
                        if (level % 3 == 0)
                            GUI.Label(new Rect(Mathf.Min(cell.x, row.xMax - 34), row.y + 11, 34, 20), (1 << level).ToString());
                    }
                    break;
                case CasteliaDisplay.Influence:
                    var bar = GUILayoutUtility.GetRect(260, 30);
                    for (int i = 0; i < 40; ++i)
                        Swatch(new Rect(bar.x + i * bar.width / 40, bar.y, bar.width / 40 + 1, 12), Influence(i / 39f * (i / 39f)));
                    foreach (int percent in new[] { 0, 5, 20, 50 })
                        GUI.Label(new Rect(bar.x + bar.width * Mathf.Sqrt(percent / 100f), bar.y + 11, 60, 20), percent + "%");
                    GUI.Label(new Rect(bar.xMax - 36, bar.y + 11, 60, 20), "100%");
                    break;
            }
        }
    }
}
