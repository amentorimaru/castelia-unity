using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>
    /// Game view UI: choose a sample, shape it by hand, look at the subdivision. Uses IMGUI only, no input package.
    /// Changing the page or the display never touches the camera, the edits or the playback.
    /// </summary>
    [RequireComponent(typeof(Camera))]
    public sealed class CasteliaDemo : MonoBehaviour
    {
        const float InitialYaw = -30, InitialPitch = 30, Far = 40, PanelWidth = 360;
        static readonly string[] pages = { "つくる", "技術を見る" };
        static readonly string[] counts = { "1", "2", "4", "8", "16", "32", "64" };
        static readonly CasteliaDisplay[] displays =
            { CasteliaDisplay.Shaded, CasteliaDisplay.Subdivision, CasteliaDisplay.PatchId, CasteliaDisplay.Normal, CasteliaDisplay.Zebra, CasteliaDisplay.Wireframe };

        [SerializeField] CasteliaSample[] samples;
        [SerializeField] Transform occluder;
        readonly CasteliaPointEditor editor = new CasteliaPointEditor();
        Camera view;
        int current, page;
        bool showPoints = true, showInfluence, showOccluder, measure = true, showDetails, showPieces;
        float yaw = InitialYaw, pitch = InitialPitch, distance = 5, targetDistance = 5;
        float? fixedView, appliedView;  // z of a comparison view: chosen, and seen by the camera
        int orbit;         // IMGUI control that turns the camera, or 0
        int fixedU = 8, fixedV = 8;
        Vector2 scroll;
        CasteliaDisplay display = CasteliaDisplay.Shaded;
        (CasteliaDisplay display, CasteliaNormals normals, bool nets, bool wire, CasteliaLod lod) editorSettings;
        CasteliaMeasurement measured;  // the same for the layout and the drawing of one frame
        GUIStyle text, heading, background;

        CasteliaSample Sample => samples[current];
        // The one answer to what is drawn, for the renderer, the buttons and the legend.
        CasteliaDisplay Shown => showInfluence && Sample.Editable ? CasteliaDisplay.Influence : display;

        public void Define(CasteliaSample[] samples, Transform occluder)
        {
            this.samples = samples;
            this.occluder = occluder;
            transform.rotation = Quaternion.Euler(pitch, yaw, 0);
            transform.position = samples[0].transform.position - distance * transform.forward;
        }

        void OnEnable()
        {
            view = GetComponent<Camera>();
            editorSettings = (CasteliaRendering.Display, CasteliaRendering.Normals, CasteliaRendering.ShowControlNets, CasteliaRendering.ShowWireframe, CasteliaRendering.Lod);
            // The other samples stand next to this one in the scene and would show up beside it.
            CasteliaRendering.Filter = (shape, camera) => camera != view || shape == Sample.Shape;
            CasteliaRendering.ShowControlNets = true;
            CasteliaRendering.Normals = CasteliaNormals.Interpolated;  // the comparison starts with the usual method
            distance = targetDistance = Fit();
        }

        // The Scene view goes on with the settings from before.
        void OnDisable()
        {
            editor.Dispose();
            CasteliaRendering.Filter = null;
            (CasteliaRendering.Display, CasteliaRendering.Normals, CasteliaRendering.ShowControlNets, CasteliaRendering.ShowWireframe, CasteliaRendering.Lod) = editorSettings;
            CasteliaStatistics.SetTarget(null, null);
        }

        void OnApplicationFocus(bool focus)
        {
            if (focus) return;
            editor.Release();
            orbit = 0;
        }

        /// <summary>Distance at which the whole sample fits beside the panel.</summary>
        float Fit()
        {
            float half = Mathf.Tan(0.5f * view.fieldOfView * Mathf.Deg2Rad) * Mathf.Clamp((Screen.width - PanelWidth) / (float)Screen.height, 0.3f, 1);
            return 1.45f / Mathf.Sin(Mathf.Atan(half));
        }

        void LateUpdate()
        {
            editor.Attach(Sample);
            var center = Sample.transform;
            distance = Mathf.Lerp(distance, targetDistance, 1 - Mathf.Exp(-6 * Time.deltaTime));
            if (fixedView is { } z)
            {
                // Exactly the pose of the SDK measurements: no interpolation, no room for the panel.
                transform.SetPositionAndRotation(center.TransformPoint(0, 0, z), Quaternion.LookRotation(-center.forward, center.up));
            }
            else
            {
                transform.rotation = Quaternion.Euler(pitch, yaw, 0);
                float aside = PanelWidth / Screen.height * Mathf.Tan(0.5f * view.fieldOfView * Mathf.Deg2Rad) * distance;
                transform.position = center.position - distance * transform.forward - aside * transform.right;
            }
            if (fixedView != appliedView)
            {
                // Results from before the jump must not pass for results of the new view.
                appliedView = fixedView;
                CasteliaStatistics.Invalidate();
            }
            // An ordinary URP cube passes through the surface: both hide each other through the common depth buffer.
            if (occluder)
            {
                occluder.gameObject.SetActive(showOccluder && fixedView == null);
                occluder.position = center.position + 1.3f * Mathf.Sin(0.8f * Time.time) * new Vector3(0.5f, 0, 0.87f);
            }
            CasteliaRendering.Display = Shown;
            Sample.Shape.Highlight = Shown == CasteliaDisplay.Influence ? editor.Selected : -1;
            CasteliaStatistics.SetTarget(measure && page == 1 ? Sample.Shape : null, view);
        }

        void OnGUI()
        {
            if (text == null)
            {
                text = new GUIStyle(GUI.skin.label) { wordWrap = true };
                heading = new GUIStyle(text) { fontStyle = FontStyle.Bold };
                background = new GUIStyle { normal = { background = Texture2D.whiteTexture } };
            }
            editor.Attach(Sample);
            var panel = new Rect(0, 0, PanelWidth, Screen.height);
            bool blocked = panel.Contains(Event.current.mousePosition);
            editor.OnGUI(view, showPoints, blocked);
            Navigate(blocked);

            GUI.backgroundColor = new Color(0.10f, 0.11f, 0.13f, 1);  // opaque: nothing shines through the text
            GUILayout.BeginArea(panel, background);
            GUI.backgroundColor = Color.white;
            scroll = GUILayout.BeginScrollView(scroll, false, false, GUIStyle.none, GUI.skin.verticalScrollbar);
            GUILayout.BeginVertical(GUILayout.Width(PanelWidth - 24));
            Panel();
            GUILayout.EndVertical();
            GUILayout.EndScrollView();
            GUILayout.EndArea();
        }

        // Dragging the background turns the camera. A drag that began on a point or in the panel never does.
        void Navigate(bool blocked)
        {
            int id = GUIUtility.GetControlID("CasteliaOrbit".GetHashCode(), FocusType.Passive);
            var e = Event.current;
            if (orbit != 0 && GUIUtility.hotControl != orbit) orbit = 0;
            switch (e.GetTypeForControl(id))
            {
                case EventType.MouseDown when !blocked && GUIUtility.hotControl == 0:
                    orbit = GUIUtility.hotControl = id;
                    e.Use();
                    break;
                case EventType.MouseDrag when orbit == id:
                    fixedView = null;
                    yaw += 0.3f * e.delta.x;
                    pitch = Mathf.Clamp(pitch + 0.3f * e.delta.y, -89, 89);
                    e.Use();
                    break;
                case EventType.MouseUp when orbit == id:
                    orbit = GUIUtility.hotControl = 0;
                    e.Use();
                    break;
                case EventType.ScrollWheel when !blocked && !editor.Dragging:
                    Approach(Mathf.Clamp(targetDistance * Mathf.Exp(0.05f * e.delta.y), 0.3f, 200));
                    e.Use();
                    break;
            }
        }

        void Approach(float distance)
        {
            fixedView = null;
            targetDistance = distance;
        }

        void Panel()
        {
            GUILayout.Space(4);
            if (CasteliaRendering.Problem is { } problem) GUILayout.Label(problem, text);
            int chosen = GUILayout.SelectionGrid(current, System.Array.ConvertAll(samples, s => s.Title), 1);
            if (chosen != current)
            {
                current = chosen;
                fixedView = null;
                measured = null;
                editor.Attach(Sample);
            }
            page = GUILayout.Toolbar(page, pages, GUILayout.Height(28));
            if (Sample.Shape.Error != null) GUILayout.Label("描画できません: " + Sample.Shape.Error, text);
            if (page == 0) Make();
            else Inspect();
        }

        void CameraControls()
        {
            GUILayout.Space(8);
            GUILayout.Label("カメラ：背景をドラッグで回転、ホイールで距離", heading);
            GUILayout.BeginHorizontal();
            if (GUILayout.Button("近景")) Approach(0.75f * Fit());
            if (GUILayout.Button("遠景")) Approach(Far);
            if (GUILayout.Button("カメラを戻す"))
            {
                (yaw, pitch) = (InitialYaw, InitialPitch);
                Approach(Fit());
            }
            GUILayout.EndHorizontal();
        }

        void Make()
        {
            GUILayout.Label(Sample.Hint, text);
            GUILayout.Space(4);
            editor.Controls();
            Sample.Controls();

            GUILayout.BeginHorizontal();
            GUI.enabled = editor.CanUndo;
            if (GUILayout.Button("ひとつ戻す")) editor.Undo();
            GUI.enabled = true;
            if (GUILayout.Button("初期形状に戻す")) editor.Restart();
            GUILayout.EndHorizontal();
            Playback();

            GUILayout.Space(8);
            GUILayout.Label("表示", heading);
            GUI.enabled = Sample.Editable;
            showInfluence = GUILayout.Toggle(showInfluence, "選んだ点の影響範囲を色で見る");
            GUI.enabled = true;
            if (Shown == CasteliaDisplay.Influence) CasteliaLegend.Draw(Shown);
            Overlays();
            Wireframe();
            Occluder();
            CameraControls();
        }

        void Playback()
        {
            if (Sample.Playing)
            {
                if (GUILayout.Button("動きを止める")) Sample.SetPlaying(false);
                return;
            }
            if (GUILayout.Button("動かす")) Sample.SetPlaying(true);
            if (Sample.Edited)
                GUILayout.Label(Sample.OverwrittenByPlaying is { } lost ? $"動かすと{lost}は上書きされます。位置の変更は残ります。" : "動かすと、いまの形を中心に動きます。", text);
        }

        void Overlays()
        {
            GUI.enabled = Sample.Shape.EditablePoints != null;
            showPoints = GUILayout.Toggle(showPoints, "制御点（青い丸。線画の頂点とは別のもの）");
            CasteliaRendering.ShowControlNets = GUILayout.Toggle(CasteliaRendering.ShowControlNets, "制御網（点を結ぶ橙の線）");
            GUI.enabled = true;
        }

        static void Wireframe() => CasteliaRendering.ShowWireframe = GUILayout.Toggle(CasteliaRendering.ShowWireframe, "線画（描画に使う分割）");
        void Occluder() => showOccluder = GUILayout.Toggle(showOccluder, "通常の立方体を通して前後関係を見る");

        void Inspect()
        {
            GUILayout.Label("法線の求め方（形と分割は変わりません）", heading);
            CasteliaRendering.Normals = (CasteliaNormals)GUILayout.SelectionGrid((int)CasteliaRendering.Normals, CasteliaLegend.NormalsNames, 1);
            GUILayout.Label("表示（Scene View と Game View の両方）", heading);
            Displays();
            if (!CasteliaLegend.ShowsNormals(Shown)) GUILayout.Label("この表示は法線の求め方では変わりません。", text);
            CasteliaLegend.Draw(Shown);
            Playback();
            Wireframe();
            Summary();
            CameraControls();
            Overlays();
            Occluder();

            GUILayout.Space(8);
            Subdivision();
            if (Sample.ComparisonViews is { } views)
            {
                GUILayout.Space(8);
                GUILayout.Label("円筒の内外で比べる", heading);
                GUILayout.Label("真円に戻して止め、決まった位置から見ます。編集は「ひとつ戻す」で戻せます。", text);
                GUILayout.BeginHorizontal();
                foreach (var (name, z) in views)
                    if (GUILayout.Toggle(fixedView == z, name, GUI.skin.button) && fixedView != z)
                    {
                        editor.Restart();
                        Sample.PrepareComparison();
                        fixedView = z;
                        CasteliaStatistics.Invalidate();  // the shape is another one from here on
                        measured = null;
                    }
                GUILayout.EndHorizontal();
            }
            Details();
        }

        // Any click counts, also on the display chosen last: it ends the display of the influence.
        void Displays()
        {
            for (int i = 0; i < displays.Length; ++i)
            {
                if (i % 3 == 0) GUILayout.BeginHorizontal();
                bool on = Shown == displays[i];
                if (GUILayout.Toggle(on, CasteliaLegend.DisplayNames[(int)displays[i]], GUI.skin.button, GUILayout.Width(PanelWidth / 3 - 11)) != on)
                    (display, showInfluence) = (displays[i], false);
                if (i % 3 == 2 || i == displays.Length - 1) GUILayout.EndHorizontal();
            }
        }

        void Subdivision()
        {
            GUILayout.BeginHorizontal();
            GUILayout.Label("分割（Scene View と Game View の両方）", heading);
            if (GUILayout.Button("既定値", GUILayout.Width(60))) CasteliaRendering.Lod = CasteliaLod.Default;
            GUILayout.EndHorizontal();
            var lod = CasteliaRendering.Lod;
            int mode = GUILayout.Toolbar(lod.IsFixed ? 1 : 0, new[] { "適応（GPU が決める）", "固定（全片同じ）" });
            if (mode == 1)
            {
                Count("U", ref fixedU);
                Count("V", ref fixedV);
                lod.SetFixed(fixedU, fixedV);
            }
            else
            {
                lod.SetAdaptive();
                GUILayout.Label($"画面上の誤差: {lod.Pixels:0.00} px");
                float pixels = Exponential(lod.Pixels, 0.1f, 16);
                if (pixels != lod.Pixels) lod.Pixels = pixels;
                bool normal = GUILayout.Toggle(lod.UsesNormal, $"法線の角度差（分割の判定用）: {lod.NormalDegrees:0.0}°");
                if (lod.UsesNormal)
                {
                    float degrees = Exponential(lod.NormalDegrees, 0.5f, 60);
                    if (degrees != lod.NormalDegrees) lod.NormalDegrees = degrees;
                }
                bool depth = GUILayout.Toggle(lod.UsesDepth, lod.UsesDepth ? $"奥行きの差: {lod.Depth:0.00000}（形状の単位）" : "奥行きの差");
                float tolerance = lod.UsesDepth ? Exponential(lod.Depth, 0.00001f, 0.1f) : 0.001f;
                // At least one of the two is required, so the last one cannot be switched off.
                if (!normal && !depth) (normal, depth) = (lod.UsesNormal, lod.UsesDepth);
                if (depth != lod.UsesDepth || normal != lod.UsesNormal || depth && tolerance != lod.Depth)
                    lod.SetCriterion(normal && depth ? CasteliaCriterion.NormalAndDepth : depth ? CasteliaCriterion.Depth : CasteliaCriterion.Normal, tolerance);
            }
            if (!lod.Equals(CasteliaRendering.Lod)) CasteliaRendering.Lod = lod;
        }

        static void Count(string axis, ref int count)
        {
            GUILayout.BeginHorizontal();
            GUILayout.Label(axis, GUILayout.Width(16));
            count = 1 << GUILayout.SelectionGrid(Mathf.RoundToInt(Mathf.Log(count, 2)), counts, counts.Length);
            GUILayout.EndHorizontal();
        }

        // Returns exactly the given value while the slider rests.
        static float Exponential(float value, float least, float most)
        {
            float position = Mathf.Log(value), next = GUILayout.HorizontalSlider(position, Mathf.Log(least), Mathf.Log(most));
            return next == position ? value : Mathf.Exp(next);
        }

        // Always two lines, so that nothing below jumps while a new result is awaited.
        void Summary()
        {
            measure = GUILayout.Toggle(measure, "この形状を Game カメラで計測する（毎秒 約 6 回）");
            if (!measure) return;
            // Between a click and the next frame the statistics still belong to what was there before.
            if (Event.current.type == EventType.Layout)
                measured = fixedView == appliedView && CasteliaStatistics.Latest is { } m && m.Shape == Sample.Shape ? m : null;
            GUILayout.Label(measured == null ? "計測中…\n" : measured.Patches == 0 ? "カメラの視野に対象がありません。\n" :
                $"三角形 {measured.Triangles:N0}\n最大固定（64 × 64）の {measured.MaxTriangles:N0} に対して {measured.Reduction:0.0}% 減", heading);
        }

        void Details()
        {
            var m = measured;
            if (!measure || m == null) return;
            GUILayout.Space(8);
            showDetails = GUILayout.Toggle(showDetails, "計測の詳細");
            if (!showDetails) return;
            var points = Sample.Shape.EditablePoints;
            GUILayout.Label($"対象 Bézier {m.Patches} 片（分解後）、元の制御点 {(points != null ? points.Length + " 個" : "GPU 上のみ")}\n" +
                            $"{m.Lod}、描画 {m.Width} × {m.Height}、フレーム {m.Frame}", text);
            if (m.Patches == 0) return;
            GUILayout.Label("三角形はクリップと遮蔽の前の数で、線画を重ねても増えません。処理時間の比ではありません。", text);
            GUILayout.Label($"隣の片に合わせて増えた片: U {m.RaisedU}、V {m.RaisedV}\n" +
                            $"近面 {m.Near}、上限でも未達 {m.Capped}、評価失敗 {m.RationalFailed}", text);
            if (GUILayout.Button("計測値と条件をコピー（JSON）")) GUIUtility.systemCopyBuffer = m.ToJson();
            showPieces = GUILayout.Toggle(showPieces, m.Patches > m.Pieces.Count ? $"片ごとの値（先頭 {m.Pieces.Count} 片）" : "片ごとの値");
            if (showPieces) Pieces(m);
        }

        void Pieces(CasteliaMeasurement m)
        {
            GUILayout.Label("ID：自身の要求 → 描画（理由）", text);
            for (int i = 0; i < m.Pieces.Count; ++i)
            {
                var p = m.Pieces[i];
                string reason = m.Lod.IsFixed ? "固定" : "";
                void Add(bool condition, string name) { if (condition) reason += (reason == "" ? "" : "・") + name; }
                Add((p.flags & CasteliaPieceFlags.Near) != 0, "近面");
                Add((p.flags & CasteliaPieceFlags.Capped) != 0, "上限でも未達");
                Add((p.flags & CasteliaPieceFlags.RationalFailed) != 0, "評価失敗");
                Add((p.flags & CasteliaPieceFlags.LinearU) != 0, "U は直線のため要求 1");
                Add((p.flags & CasteliaPieceFlags.LinearV) != 0, "V は直線のため要求 1");
                if (reason == "") reason = "通常";
                Add(p.sizeU > p.requestU, "U は隣に合わせた");
                Add(p.sizeV > p.requestV, "V は隣に合わせた");
                string error = m.HasErrors(p) ? $"、誤差 {p.pixels:0.00} px" : "";
                GUILayout.Label($"{i}：{p.requestU}×{p.requestV} → {p.sizeU}×{p.sizeV}（{reason}{error}）", text);
            }
            GUILayout.Label("近面 = 制御網の一部がカメラの near より手前。面が実際に交差するとは限りません。", text);
        }
    }
}
