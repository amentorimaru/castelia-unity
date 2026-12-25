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
        const float InitialYaw = -30, InitialPitch = 30, Far = 40, PanelWidth = DemoPanel.Width;
        static readonly string[] modesJa = { "通常", "分割数", "パッチ", "法線", "ゼブラ", "線画" };
        static readonly string[] modesEn = { "Shaded", "Cells", "Patches", "Normals", "Zebra", "Wire" };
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
        readonly DrawHistory history = new DrawHistory();
        DemoPanel ui;

        CasteliaSample Sample => samples[current].Active;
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
            CasteliaRendering.Normals = CasteliaRendering.DefaultNormals;
            distance = targetDistance = Fit();
        }

        // The Scene view goes on with the settings from before.
        void OnDisable()
        {
            editor.Dispose();
            CasteliaRendering.Filter = null;
            (CasteliaRendering.Display, CasteliaRendering.Normals, CasteliaRendering.ShowControlNets, CasteliaRendering.ShowWireframe, CasteliaRendering.Lod) = editorSettings;
            CasteliaStatistics.SetTarget(null, null);
            history.Clear();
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
            if (measure && page == 1) history.Update(Sample.Shape, CasteliaStatistics.Latest);
            else history.Clear();
        }

        void OnGUI()
        {
            ui ??= new DemoPanel();
            editor.Attach(Sample);
            var panel = new Rect(0, 0, PanelWidth, Screen.height);
            bool blocked = panel.Contains(Event.current.mousePosition);
            editor.OnGUI(view, showPoints, blocked);
            Navigate(blocked);

            ui.Header(panel);
            // Keep the graphs in sight while scrolling to the LOD controls.
            bool showChart = page == 1 && measure;
            if (Event.current.type == EventType.Layout)
                measured = showChart && fixedView == appliedView && CasteliaStatistics.Latest is { } m && m.Shape == Sample.Shape ? m : null;
            float bottom = Screen.height - (showChart ? DrawHistory.Height : 0);
            GUILayout.BeginArea(new Rect(16, 56, PanelWidth - 16, Mathf.Max(1, bottom - 56)));
            scroll = GUILayout.BeginScrollView(scroll, false, false, GUIStyle.none, GUI.skin.verticalScrollbar);
            GUILayout.BeginVertical(GUILayout.Width(DemoPanel.ContentWidth));
            Panel();
            GUILayout.Space(12);
            GUILayout.EndVertical();
            GUILayout.EndScrollView();
            GUILayout.EndArea();
            if (showChart && Event.current.type == EventType.Repaint)
                history.Draw(ui, measured, bottom);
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
            if (CasteliaRendering.Problem is { } problem)
                ui.Hint(ui.T(problem, "Rendering unavailable. Check the Console, D3D12 and CasteliaUnity.dll."));

            GUILayout.BeginHorizontal();
            Choose(false);
            GUILayout.EndHorizontal();
            GUILayout.BeginHorizontal();
            GUILayout.Label(ui.T("波面", "Waves"), GUILayout.Width(105));
            Choose(true);
            GUILayout.EndHorizontal();
            GUILayout.Space(10);
            page = ui.Pair(page, ui.T("編集", "Edit"), ui.T("解析", "Inspect"));
            if (samples[current].Settings(ui)) Switched();
            if (Sample.ShowsInput) ui.Hint(Input(Sample.Shape));
            if (Sample.Shape.Error != null)
                ui.Hint(ui.T("描画エラー　", "Render error   ") + Sample.Shape.Error);
            if (page == 0) Make();
            else Inspect();
        }

        // The shapes to edit in one row, the wave generators in the next, whatever their order in the scene.
        void Choose(bool waves)
        {
            for (int i = 0; i < samples.Length; i++)
                if (samples[i].IsWave == waves && ui.Button(samples[i].ButtonName(ui.English), i == current) && i != current)
                {
                    current = i;
                    Switched();
                }
        }

        // Nothing that belongs to the shape from before may be shown with the new one.
        void Switched()
        {
            fixedView = null;
            measured = null;
            history.Clear();
            editor.Attach(Sample);
        }

        string Input(CasteliaShape shape)
        {
            bool cubic = shape.Degrees.u == 3;
            int points = shape.EditablePoints.Length, pieces = shape.PieceCount;
            return ui.T($"{(cubic ? "双三次" : "双二次")} · {points} 点 · {pieces} 片",
                $"{(cubic ? "Bicubic" : "Biquadratic")} · {points} points · {pieces} {(pieces == 1 ? "patch" : "patches")}");
        }

        void CameraControls()
        {
            if (page == 0) ui.Section("カメラ", "Camera");
            else GUILayout.Space(6);
            GUILayout.BeginHorizontal();
            if (ui.Button(ui.T("近景", "Near"))) Approach(0.75f * Fit());
            if (ui.Button(ui.T("遠景", "Far"))) Approach(Far);
            if (ui.Button(ui.T("全体", "Fit")))
            {
                (yaw, pitch) = (InitialYaw, InitialPitch);
                Approach(Fit());
            }
            GUILayout.EndHorizontal();
            if (page == 0)
                ui.Hint(ui.T("背景をドラッグで回転、ホイールでズーム", "Drag the background to orbit. Scroll to zoom."));
        }

        void Make()
        {
            GUILayout.Space(9);
            ui.Hint(Sample.Tip(ui.English));
            GUILayout.Space(4);
            editor.Controls(ui);
            Sample.Controls(ui);

            GUILayout.BeginHorizontal();
            GUI.enabled = editor.CanUndo;
            if (ui.Button(ui.T("取消", "Undo"))) editor.Undo();
            GUI.enabled = true;
            if (ui.Button(ui.T("初期化", "Reset"))) editor.Restart();
            Playback();
            GUILayout.EndHorizontal();
            PlaybackHint();

            ui.Section("表示", "View");
            if (Sample.Editable)
            {
                showInfluence = ui.Toggle("影響範囲", "Influence", showInfluence);
                if (Shown == CasteliaDisplay.Influence) ui.Legend(Shown);
            }
            Overlays();
            CameraControls();
        }

        void Playback()
        {
            if (ui.Button(Sample.Playing ? ui.T("停止", "Pause") : ui.T("再生", "Play")))
                Sample.SetPlaying(!Sample.Playing);
        }

        void PlaybackHint()
        {
            if (Sample.Playing || !Sample.Edited) return;
            ui.Hint(Sample.OverwrittenByPlaying is { } lost
                ? ui.T($"再生すると{lost}が変わります。位置は残ります。", Sample.EditedWeightHint)
                : ui.T("編集した形から動きます。", "Animation starts from your edited shape."));
        }

        void Overlays()
        {
            GUILayout.BeginHorizontal();
            GUI.enabled = Sample.Shape.EditablePoints != null;
            if (ui.Button(ui.T("制御点", "Points"), GUI.enabled && showPoints)) showPoints = !showPoints;
            if (ui.Button(ui.T("制御網", "Net"), GUI.enabled && CasteliaRendering.ShowControlNets))
                CasteliaRendering.ShowControlNets = !CasteliaRendering.ShowControlNets;
            GUI.enabled = true;
            CasteliaRendering.ShowWireframe = ui.Toggle("格子", "Grid", CasteliaRendering.ShowWireframe);
            showOccluder = ui.Toggle("立方体", "Cube", showOccluder);
            GUILayout.EndHorizontal();
        }

        void Inspect()
        {
            ui.Section("法線", "Normals");
            CasteliaRendering.Normals = (CasteliaNormals)ui.Pair((int)CasteliaRendering.Normals,
                ui.T("頂点補間", "Vertex"), ui.T("ピクセル", "Pixel"));
            ui.Section("表示", "View");
            Displays();
            if (!CasteliaLegend.ShowsNormals(Shown))
                ui.Hint(ui.T("この表示では法線の切り替えは無効です。", "Normal settings have no effect in this view."));
            ui.Legend(Shown);
            Overlays();
            GUILayout.Space(6);
            GUILayout.BeginHorizontal();
            Playback();
            measure = ui.Toggle("計測", "Stats", measure);
            GUILayout.EndHorizontal();
            PlaybackHint();
            CameraControls();

            Subdivision();
            if (Sample.Views(ui.English) is { } views)
            {
                ui.Section("視点", "Viewpoints");
                ui.Hint(ui.T("真円に戻して停止します。取消で編集を復元できます。", "Resets to a circle and pauses. Undo restores your edits."));
                GUILayout.BeginHorizontal();
                foreach (var (name, z) in views)
                    if (ui.Button(name, fixedView == z) && fixedView != z)
                    {
                        editor.Restart();
                        Sample.PrepareComparison();
                        fixedView = z;
                        CasteliaStatistics.Invalidate();
                        measured = null;
                    }
                GUILayout.EndHorizontal();
            }
            Details();
        }

        // A display click also ends the influence overlay.
        void Displays()
        {
            for (int i = 0; i < displays.Length; ++i)
            {
                if (i % 3 == 0) GUILayout.BeginHorizontal();
                if (ui.Button((ui.English ? modesEn : modesJa)[i], Shown == displays[i]))
                    (display, showInfluence) = (displays[i], false);
                if (i % 3 == 2 || i == displays.Length - 1) GUILayout.EndHorizontal();
            }
        }

        void Subdivision()
        {
            ui.Section("分割", "Subdivision");
            var lod = CasteliaRendering.Lod;
            GUILayout.BeginHorizontal();
            if (ui.Button(ui.T("適応", "Adaptive"), !lod.IsFixed)) lod.SetAdaptive();
            if (ui.Button(ui.T("固定", "Fixed"), lod.IsFixed)) lod.SetFixed(fixedU, fixedV);
            if (ui.Button(ui.T("既定", "Default"))) lod = CasteliaLod.Default;
            GUILayout.EndHorizontal();
            if (lod.IsFixed)
            {
                Count("U", ref fixedU);
                Count("V", ref fixedV);
                lod.SetFixed(fixedU, fixedV);
            }
            else
            {
                ui.Value($"{ui.T("画面誤差", "Screen error")}   {lod.Pixels:0.00} px");
                float pixels = Exponential(lod.Pixels, 0.1f, 16);
                if (pixels != lod.Pixels) lod.Pixels = pixels;
                bool normal = Criterion(ui.T("角度", "Angle"), lod.UsesNormal, $"{lod.NormalDegrees:0.0}°");
                if (lod.UsesNormal)
                {
                    float degrees = Exponential(lod.NormalDegrees, 0.5f, 60);
                    if (degrees != lod.NormalDegrees) lod.NormalDegrees = degrees;
                }
                bool depth = Criterion(ui.T("深度", "Depth"), lod.UsesDepth, $"{lod.Depth:0.00000}");
                float tolerance = lod.UsesDepth ? Exponential(lod.Depth, 0.00001f, 0.1f) : 0.001f;
                if (!normal && !depth) (normal, depth) = (lod.UsesNormal, lod.UsesDepth);
                if (depth != lod.UsesDepth || normal != lod.UsesNormal || depth && tolerance != lod.Depth)
                    lod.SetCriterion(normal && depth ? CasteliaCriterion.NormalAndDepth : depth ? CasteliaCriterion.Depth : CasteliaCriterion.Normal, tolerance);
            }
            if (!lod.Equals(CasteliaRendering.Lod)) CasteliaRendering.Lod = lod;
        }

        bool Criterion(string label, bool enabled, string value)
        {
            GUILayout.BeginHorizontal();
            bool click = ui.Button(label, enabled, 110);
            ui.Value(enabled ? value : "—");
            GUILayout.EndHorizontal();
            return click ? !enabled : enabled;
        }

        void Count(string axis, ref int count)
        {
            GUILayout.BeginHorizontal();
            GUILayout.Label(axis, GUILayout.Width(16));
            for (int i = 0; i < counts.Length; ++i)
                if (ui.Button(counts[i], count == (1 << i))) count = 1 << i;
            GUILayout.EndHorizontal();
        }

        // Returns exactly the given value while the slider rests.
        static float Exponential(float value, float least, float most)
        {
            float position = Mathf.Log(value), next = GUILayout.HorizontalSlider(position, Mathf.Log(least), Mathf.Log(most));
            return next == position ? value : Mathf.Exp(next);
        }

        void Details()
        {
            var m = measured;
            if (!measure || m == null) return;
            GUILayout.Space(8);
            showDetails = ui.Toggle("詳細", "Details", showDetails);
            if (!showDetails) return;
            var points = Sample.Shape.EditablePoints;
            string count = Sample.PointCount(ui.English) ??
                $"{ui.T("制御点", "Points")}  {(points != null ? points.Length.ToString() : ui.T("GPU のみ", "GPU only"))}";
            ui.Value($"{ui.T("パッチ", "Patches")}  {(points != null ? Sample.Shape.PieceCount : m.Patches)}    {count}");
            ui.Hint($"{ui.Describe(m.Lod)}\n{m.Width} × {m.Height}    {ui.T("フレーム", "Frame")}  {m.Frame}");
            if (m.Patches == 0)
            {
                ui.Hint(ui.T("カメラの外にあるため、描画していません。", "Outside the camera. Nothing is drawn."));
                return;
            }
            ui.Hint(ui.T($"最大 {m.MaxTriangles:N0} 枚から {m.Reduction:0.0}% 削減",
                $"{m.Reduction:0.0}% fewer than the maximum of {m.MaxTriangles:N0}"));
            ui.Hint(ui.T("GPU 時間は曲面と線画の描画のみ。制御点の更新と分割計算は含みません。",
                "GPU time includes surface drawing and any wire overlay. It excludes point updates and LOD."));
            ui.Hint(ui.T("遮蔽やクリップ前の三角形数です。線画は含みません。",
                "Triangle count before clipping and occlusion. The wire overlay is excluded."));
            ui.Hint(ui.T($"隣接調整   U {m.RaisedU}   V {m.RaisedV}\n近面 {m.Near}   上限超過 {m.Capped}   評価失敗 {m.RationalFailed}",
                $"Matched edges   U {m.RaisedU}   V {m.RaisedV}\nNear {m.Near}   Capped {m.Capped}   Failed {m.RationalFailed}"));
            GUILayout.BeginHorizontal();
            if (ui.Button("JSON")) GUIUtility.systemCopyBuffer = m.ToJson();
            if (ui.Button("CSV")) GUIUtility.systemCopyBuffer = history.Csv();
            showPieces = ui.Toggle("内訳", "Breakdown", showPieces);
            GUILayout.EndHorizontal();
            if (showPieces) Pieces(m);
        }

        void Pieces(CasteliaMeasurement m)
        {
            ui.Hint(ui.T($"ID   要求 → 描画    {m.Pieces.Count} / {m.Patches} 片",
                $"ID   Requested → Drawn    {m.Pieces.Count} / {m.Patches} patches"));
            for (int i = 0; i < m.Pieces.Count; ++i)
            {
                var p = m.Pieces[i];
                string reason = m.Lod.IsFixed ? ui.T("固定", "Fixed") : "";
                void Add(bool condition, string name) { if (condition) reason += (reason == "" ? "" : " · ") + name; }
                Add((p.flags & CasteliaPieceFlags.Near) != 0, ui.T("近面", "Near"));
                Add((p.flags & CasteliaPieceFlags.Capped) != 0, ui.T("上限超過", "Capped"));
                Add((p.flags & CasteliaPieceFlags.RationalFailed) != 0, ui.T("評価失敗", "Failed"));
                Add((p.flags & CasteliaPieceFlags.LinearU) != 0, ui.T("直線 U=1", "Linear U=1"));
                Add((p.flags & CasteliaPieceFlags.LinearV) != 0, ui.T("直線 V=1", "Linear V=1"));
                if (reason == "") reason = ui.T("通常", "Regular");
                Add(p.sizeU > p.requestU, ui.T("U 調整", "Matched U"));
                Add(p.sizeV > p.requestV, ui.T("V 調整", "Matched V"));
                string error = m.HasErrors(p) ? $" · {p.pixels:0.00} px" : "";
                ui.Value($"{i}     {p.requestU}×{p.requestV} → {p.sizeU}×{p.sizeV}");
                ui.Hint(reason + error);
            }
            ui.Hint(ui.T("近面は制御網で判定します。曲面が交差するとは限りません。",
                "Near checks the control net. The surface may not cross the near plane."));
        }
    }
}
