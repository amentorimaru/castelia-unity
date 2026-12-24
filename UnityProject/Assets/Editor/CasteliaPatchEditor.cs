using System;
using System.Runtime.InteropServices;
using UnityEditor;
using UnityEngine;
using UnityEngine.Experimental.Rendering;
using UnityEngine.Rendering;

namespace Castelia
{
    [CustomEditor(typeof(CasteliaPatch))]
    public sealed class CasteliaPatchEditor : Editor
    {
        [DllImport("CasteliaUnity")]
        static extern int CasteliaPreview([In] float[] points, int count, int wire,
            out IntPtr callback, out int eventId);

        readonly float[] xyz = new float[48];
        RenderTexture preview;
        bool wire;
        string error;

        void OnDisable()
        {
            if (preview) DestroyImmediate(preview);
        }

        public override void OnInspectorGUI()
        {
            var patch = (CasteliaPatch)target;
            if (GUILayout.Button("Reset control points"))
            {
                Undo.RecordObject(patch, "Reset Castelia patch");
                patch.Reset();
                Save(patch);
                SceneView.RepaintAll();
                error = null;
            }
            if (patch.Points == null || patch.Points.Length != 16) return;
            if (SystemInfo.graphicsDeviceType != GraphicsDeviceType.Direct3D12)
            {
                EditorGUILayout.HelpBox("Start the Windows Editor with -force-d3d12.", MessageType.Info);
                return;
            }
            if (Selection.activeGameObject != patch.gameObject) return;
            wire = EditorGUILayout.Toggle("Wireframe", wire);
            if (error != null)
            {
                EditorGUILayout.HelpBox(error, MessageType.Error);
                return;
            }
            var rect = GUILayoutUtility.GetAspectRect(1f);
            if (Event.current.type != EventType.Repaint) return;
            try
            {
                Draw(patch.Points, rect);
            }
            catch (Exception ex)
            {
                error = ex.Message;
                Repaint();
            }
        }

        void Draw(Vector3[] points, Rect rect)
        {
            if (!preview)
            {
                preview = new RenderTexture(512, 512, 0, GraphicsFormat.R8G8B8A8_UNorm);
                preview.hideFlags = HideFlags.HideAndDontSave;
            }
            if (!preview.IsCreated() && !preview.Create())
                throw new InvalidOperationException("Cannot create preview texture.");
            for (int i = 0; i < points.Length; ++i)
            {
                xyz[3*i] = points[i].x;
                xyz[3*i+1] = points[i].y;
                xyz[3*i+2] = points[i].z;
            }
            int result = CasteliaPreview(xyz, xyz.Length, wire ? 1 : 0, out var callback, out int id);
            if (result < 0)
                throw new InvalidOperationException($"Castelia D3D12 preview failed ({result}).");
            using (var commands = new CommandBuffer { name = "Castelia shared grid" })
            {
                commands.SetRenderTarget(preview);
                commands.ClearRenderTarget(false, true, new Color(0.02f, 0.025f, 0.04f, 1));
                commands.IssuePluginEvent(callback, id);
                Graphics.ExecuteCommandBuffer(commands);
            }
            EditorGUI.DrawPreviewTexture(rect, preview);
            if (result > 0) Repaint();
        }

        static void Save(CasteliaPatch patch)
        {
            PrefabUtility.RecordPrefabInstancePropertyModifications(patch);
            EditorUtility.SetDirty(patch);
        }

        void OnSceneGUI()
        {
            var patch = (CasteliaPatch)target;
            var p = patch.Points;
            if (p == null || p.Length != 16) return;
            var t = patch.transform;
            using (new Handles.DrawingScope(new Color(0.45f, 0.8f, 1f)))
            {
                for (int i = 0; i < p.Length; ++i)
                {
                    Vector3 world = t.TransformPoint(p[i]);
                    if (i % 4 != 3) Handles.DrawLine(world, t.TransformPoint(p[i + 1]));
                    if (i < 12) Handles.DrawLine(world, t.TransformPoint(p[i + 4]));
                    EditorGUI.BeginChangeCheck();
                    float size = HandleUtility.GetHandleSize(world) * 0.07f;
                    var moved = Handles.FreeMoveHandle(world, size, Vector3.zero, Handles.SphereHandleCap);
                    if (!EditorGUI.EndChangeCheck()) continue;
                    Undo.RecordObject(patch, "Move Castelia control point");
                    p[i] = t.InverseTransformPoint(moved);
                    Save(patch);
                    Repaint();
                }
            }
        }
    }
}
