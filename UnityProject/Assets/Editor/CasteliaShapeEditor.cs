using System;
using UnityEditor;
using UnityEditor.SceneManagement;
using UnityEngine;
using UnityEngine.Experimental.Rendering;
using UnityEngine.Rendering;
using UnityEngine.Rendering.Universal;

namespace Castelia
{
    /// <summary>Inspector parts common to all shapes: problems, display mode, preview, and editing of a control point pool.</summary>
    [CustomEditor(typeof(CasteliaShape), true)]
    public class CasteliaShapeEditor : Editor
    {
        RenderTexture preview;
        static bool wire;
        protected int Selected;

        protected virtual void OnEnable() => Undo.undoRedoPerformed += Refresh;

        protected virtual void OnDisable()
        {
            Undo.undoRedoPerformed -= Refresh;
            if (target) ((CasteliaShape)target).Highlight = -1;
            if (preview) DestroyImmediate(preview);
        }

        public override void OnInspectorGUI()
        {
            EditorGUI.BeginChangeCheck();
            DrawDefaultInspector();
            if (EditorGUI.EndChangeCheck()) Refresh();
            Common();
        }

        /// <summary>Redraws the Scene view and, outside Play mode, the Game view.</summary>
        protected void Refresh()
        {
            Repaint();
            SceneView.RepaintAll();
            if (!Application.isPlaying) EditorApplication.QueuePlayerLoopUpdate();
        }

        protected void Edit(string name, Action change)
        {
            var shape = (CasteliaShape)target;
            Undo.RecordObject(shape, name);
            change();
            shape.MarkChanged();
            PrefabUtility.RecordPrefabInstancePropertyModifications(shape);
            EditorUtility.SetDirty(shape);
            Refresh();
        }

        protected void Common()
        {
            var shape = (CasteliaShape)target;
            EditorGUILayout.Space();
            EditorGUI.BeginChangeCheck();
            CasteliaRendering.Display = (CasteliaDisplay)EditorGUILayout.Popup("Display (all views)", (int)CasteliaRendering.Display, CasteliaLegend.DisplayNames);
            CasteliaRendering.Normals = (CasteliaNormals)EditorGUILayout.Popup("Normals (all views)", (int)CasteliaRendering.Normals, CasteliaLegend.NormalsNames);
            CasteliaRendering.ShowControlNets = EditorGUILayout.Toggle("Control nets (all views)", CasteliaRendering.ShowControlNets);
            CasteliaRendering.ShowWireframe = EditorGUILayout.Toggle("Wireframe (all views)", CasteliaRendering.ShowWireframe);
            if (EditorGUI.EndChangeCheck()) Refresh();
            shape.Highlight = CasteliaRendering.Display == CasteliaDisplay.Influence && shape.EditablePoints != null ? Selected : -1;
            CasteliaLegend.Draw(CasteliaRendering.Display);

            using (new EditorGUILayout.HorizontalScope())
            {
                EditorGUILayout.LabelField("Subdivision (all views)", CasteliaRendering.Lod.ToString());
                if (!CasteliaRendering.Lod.Equals(CasteliaLod.Default) && GUILayout.Button("Default", GUILayout.Width(60)))
                {
                    CasteliaRendering.Lod = CasteliaLod.Default;
                    Refresh();
                }
            }

            var problem = CasteliaRendering.Problem;
            if (problem != null)
            {
                EditorGUILayout.HelpBox(problem, MessageType.Error);
                return;
            }
            if (!HasRendererFeature())
                EditorGUILayout.HelpBox("使用中の URP Renderer に Castelia Surfaces がありません。メニューの Castelia > Set Up Demo を実行するか、Renderer に追加してください。", MessageType.Warning);
            if (!shape.isActiveAndEnabled) return;
            if (!shape.Synchronize())
            {
                EditorGUILayout.HelpBox("描画できません: " + shape.Error, MessageType.Error);
                return;
            }
            if (CasteliaRendering.Target.Length > 0) EditorGUILayout.LabelField("Camera target", CasteliaRendering.Target);
            wire = EditorGUILayout.Toggle("Preview wireframe", wire);
            var rect = GUILayoutUtility.GetAspectRect(1f);
            if (Event.current.type == EventType.Repaint) DrawPreview(shape, rect);
        }

        static bool HasRendererFeature()
        {
            if (!(GraphicsSettings.currentRenderPipeline is UniversalRenderPipelineAsset urp)) return false;
            foreach (var data in urp.rendererDataList)
                if (data)
                    foreach (var feature in data.rendererFeatures)
                        if (feature is CasteliaRendererFeature && feature.isActive) return true;
            return false;
        }

        // Fixed oblique orthographic view in local space, independent of the cameras and of the Transform.
        void DrawPreview(CasteliaShape shape, Rect rect)
        {
            const int size = 512;
            if (!preview) preview = new RenderTexture(size, size, GraphicsFormat.R8G8B8A8_UNorm, GraphicsFormat.D32_SFloat_S8_UInt) { hideFlags = HideFlags.HideAndDontSave };
            if (!preview.IsCreated() && !preview.Create()) return;
            var bounds = shape.LocalBounds;
            var extents = bounds.extents;
            float half = 1.25f * Mathf.Max(1e-3f, extents.x, 0.8f * extents.y + 0.6f * extents.z);
            float distance = 2 * extents.magnitude + 1;
            var rotation = Quaternion.LookRotation(new Vector3(0, -0.6f, 0.8f), new Vector3(0, 0.8f, 0.6f));
            var camera = Matrix4x4.TRS(bounds.center - distance * (rotation * Vector3.forward), rotation, Vector3.one);
            var view = new CasteliaNative.View
            {
                view = Matrix4x4.Scale(new Vector3(1, 1, -1)) * camera.inverse,
                projection = GL.GetGPUProjectionMatrix(Matrix4x4.Ortho(-half, half, -half, half, 0.01f, 2 * distance), true),
                width = size,
                height = size,
                nearPlane = 0.01f,
                orthographic = 1,
                colorFormat = CasteliaNative.Dxgi(GraphicsFormat.R8G8B8A8_UNorm),
                depthFormat = CasteliaNative.Dxgi(GraphicsFormat.D32_SFloat_S8_UInt),
                samples = 1,
                reversedZ = SystemInfo.usesReversedZBuffer ? 1 : 0,
                encodeGamma = 1,
                lod = CasteliaRendering.Lod,
                lightDirection = new Vector3(-0.43f, 0.86f, -0.26f),
                lightColor = Vector3.one,
                ambient = 0.2f * Vector3.one
            };
            var item = CasteliaRendering.Item(shape, wire ? CasteliaDisplay.Wireframe : CasteliaDisplay.Shaded, Matrix4x4.identity, true);
            var token = CasteliaNative.Submit(view, new[] { item }, 1);
            var (callback, prepare) = CasteliaNative.Prepare;
            var draw = CasteliaNative.Draw.id;
            using (var commands = new CommandBuffer { name = "Castelia preview" })
            {
                commands.IssuePluginEventAndData(callback, prepare, token);
                commands.SetRenderTarget(preview);
                commands.ClearRenderTarget(true, true, new Color(0.02f, 0.025f, 0.04f, 1));
                commands.IssuePluginEventAndData(callback, draw, token);
                commands.IssuePluginEventAndData(callback, CasteliaNative.Restore.id, IntPtr.Zero);
                Graphics.ExecuteCommandBuffer(commands);
            }
            CasteliaRendering.ReportErrors();
            EditorGUI.DrawPreviewTexture(rect, preview);
        }

        /// <summary>Numeric position of the selected point.</summary>
        protected void PositionField(Vector3[] points)
        {
            EditorGUI.BeginChangeCheck();
            var value = EditorGUILayout.Vector3Field("Local position", points[Selected]);
            if (EditorGUI.EndChangeCheck()) Edit("Move Castelia control point", () => points[Selected] = value);
        }

        protected void WeightField(float[] weights)
        {
            EditorGUI.BeginChangeCheck();
            // The range is a choice of this demo, not a limit of the SDK.
            float value = EditorGUILayout.Slider("Weight", weights[Selected], 0.01f, 10f);
            if (EditorGUI.EndChangeCheck()) Edit("Change NURBS weight", () => weights[Selected] = value);
        }

        /// <summary>Drag handles for all points. Dragging selects the point, and moves it if movable.</summary>
        protected void PointHandles(Vector3[] points, Func<int, string> label, bool movable = true)
        {
            var t = ((CasteliaShape)target).transform;
            for (int i = 0; i < points.Length; ++i)
            {
                Vector3 world = t.TransformPoint(points[i]);
                float size = HandleUtility.GetHandleSize(world) * 0.07f;
                if (i == Selected)
                {
                    using (new Handles.DrawingScope(Color.yellow))
                    {
                        Handles.DrawWireDisc(world, SceneView.currentDrawingSceneView.camera.transform.forward, size * 1.5f);
                        Handles.Label(world, "  " + label(i));
                    }
                }
                EditorGUI.BeginChangeCheck();
                int id = GUIUtility.GetControlID(FocusType.Passive);
                var moved = Handles.FreeMoveHandle(id, world, size, Vector3.zero, Handles.SphereHandleCap);
                if (GUIUtility.hotControl == id && Selected != i)
                {
                    Selected = i;
                    Repaint();
                }
                if (!EditorGUI.EndChangeCheck() || !movable) continue;
                int index = i;
                Edit("Move Castelia control point", () => points[index] = t.InverseTransformPoint(moved));
            }
        }
    }
}
