using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>Presentation and language preference local to the Game View demo.</summary>
    internal sealed class DemoPanel
    {
        public const float Width = 360;
        public const float ContentWidth = Width - 32;
        const string LanguageKey = "Castelia.Demo.Language";
        static readonly Color panel = new Color32(23, 28, 36, 255);
        static readonly Color button = new Color32(45, 53, 65, 255);
        static readonly Color hover = new Color32(61, 74, 88, 255);
        static readonly Color accent = new Color32(106, 223, 211, 255);
        static readonly Color muted = new Color32(169, 184, 201, 255);
        static readonly Color bright = new Color32(235, 241, 248, 255);

        readonly GUIStyle title, language, key, selected, caption, hint, value;
        public bool English { get; private set; } = PlayerPrefs.GetString(LanguageKey, "en") == "en";
        public string T(string ja, string en) => English ? en : ja;

        public DemoPanel()
        {
            title = Label(16, bright, true);
            language = Label(11, muted, true, TextAnchor.MiddleCenter);
            key = Label(12, bright, false, TextAnchor.MiddleCenter);
            selected = Label(12, panel, true, TextAnchor.MiddleCenter);
            caption = Label(12, bright, true);
            hint = Label(12, muted);
            hint.wordWrap = true;
            value = Label(12, bright);
        }

        static GUIStyle Label(int size, Color color, bool bold = false, TextAnchor anchor = TextAnchor.MiddleLeft) =>
            new GUIStyle
            {
                font = GUI.skin.label.font, fontSize = size, alignment = anchor,
                fontStyle = bold ? FontStyle.Bold : FontStyle.Normal,
                normal = { textColor = color }, hover = { textColor = color }, active = { textColor = color }
            };

        static void Fill(Rect r, Color color, float radius = 0) =>
            GUI.DrawTexture(r, Texture2D.whiteTexture, ScaleMode.StretchToFill, true, 0, color, 0, radius);

        // The language control stays accessible while the details scroll.
        public void Header(Rect area)
        {
            Fill(area, panel);
            Fill(new Rect(16, 16, 4, 16), accent, 2);
            GUI.Label(new Rect(28, 0, 190, 48), "Castelia Geometry", title);
            if (Language(area.width - 86, "JA", !English)) SetLanguage(false);
            if (Language(area.width - 48, "EN", English)) SetLanguage(true);
            Fill(new Rect(16, 47, area.width - 32, 1), button);
        }

        bool Language(float x, string code, bool active)
        {
            var r = new Rect(x, 11, 34, 26);
            if (active || r.Contains(Event.current.mousePosition)) Fill(r, button, 5);
            return GUI.Button(r, code, language) && !active;
        }

        void SetLanguage(bool english)
        {
            English = english;
            PlayerPrefs.SetString(LanguageKey, english ? "en" : "ja");
            PlayerPrefs.Save();
        }

        public void Section(string ja, string en)
        {
            GUILayout.Space(9);
            GUILayout.Label(T(ja, en), caption, GUILayout.Height(21));
        }

        public void Hint(string text)
        {
            // Reserve all wrapped lines, including explicit line breaks in the statistics.
            float height = hint.CalcHeight(new GUIContent(text), ContentWidth - 4);
            GUILayout.Label(text, hint, GUILayout.Width(ContentWidth - 4), GUILayout.Height(Mathf.Max(19, height + 5)));
        }
        public void Value(string text) => GUILayout.Label(text, value, GUILayout.Height(20));

        public string Describe(CasteliaLod lod)
        {
            if (!English) return lod.ToString();
            if (lod.IsFixed) return $"Fixed {lod.FixedU} × {lod.FixedV}";
            string settings = $"Adaptive  {lod.Pixels:0.##} px";
            if (lod.UsesNormal) settings += $"   Angle {lod.NormalDegrees:0.#}°";
            if (lod.UsesDepth) settings += $"   Depth {lod.Depth:0.#####}";
            return settings;
        }

        public void Legend(CasteliaDisplay display)
        {
            switch (display)
            {
                case CasteliaDisplay.Subdivision:
                    Hint(T("パッチごとの格子数。三角形数はその 2 倍です。", "Cells per patch. Each cell has two triangles."));
                    break;
                case CasteliaDisplay.Normal:
                    Hint(T("RGB は法線の XYZ。黒は未定義、紫は補間です。", "RGB shows normal XYZ. Black means undefined, magenta means fallback."));
                    break;
                case CasteliaDisplay.Zebra:
                    Hint(T("映り込む縞の流れを見比べます。", "Compare how reflected stripes flow across the surface."));
                    break;
                case CasteliaDisplay.PatchId:
                    Hint(T("色は分解後のパッチ ID を表します。", "Each color identifies a Bézier patch."));
                    break;
                case CasteliaDisplay.Influence:
                    Hint(T("点の移動に面がついてくる割合です。", "How far the surface follows the selected point."));
                    break;
            }
            CasteliaLegend.DrawScale(display);
        }

        // The same geometry for both languages, independent of label length.
        public bool Button(string label, bool active = false, float width = 0)
        {
            Rect r = GUILayoutUtility.GetRect(width, 29, GUILayout.ExpandWidth(width == 0));
            r.width -= 4;
            r.height -= 4;
            Fill(r, active ? accent : GUI.enabled && r.Contains(Event.current.mousePosition) ? hover : button, 5);
            return GUI.Button(r, label, active ? selected : key);
        }

        public bool Toggle(string ja, string en, bool on) => Button(T(ja, en), on) ? !on : on;

        public int Pair(int index, string first, string second)
        {
            GUILayout.BeginHorizontal();
            if (Button(first, index == 0)) index = 0;
            if (Button(second, index == 1)) index = 1;
            GUILayout.EndHorizontal();
            return index;
        }
    }
}
