using UnityEditor;
using UnityEngine;

namespace Castelia
{
    [CustomEditor(typeof(CasteliaPatch))]
    public sealed class CasteliaPatchEditor : CasteliaShapeEditor
    {
        protected override void OnEnable()
        {
            base.OnEnable();
            Selected = 5;
        }

        public override void OnInspectorGUI()
        {
            var patch = (CasteliaPatch)target;
            serializedObject.Update();
            EditorGUI.BeginChangeCheck();
            EditorGUILayout.PropertyField(serializedObject.FindProperty("surface"));
            EditorGUILayout.PropertyField(serializedObject.FindProperty("color"));
            if (EditorGUI.EndChangeCheck())
            {
                serializedObject.ApplyModifiedProperties();
                Refresh();
            }

            bool nurbs = patch.Surface == CasteliaPatch.SurfaceKind.QuadraticNurbs;
            bool validPoints = patch.Points != null && patch.Points.Length == 16;
            bool validWeights = patch.Weights != null && patch.Weights.Length == 16;
            EditorGUI.BeginChangeCheck();
            int u = EditorGUILayout.IntSlider("Point U", Selected / 4, 0, 3);
            int v = EditorGUILayout.IntSlider("Point V", Selected % 4, 0, 3);
            if (EditorGUI.EndChangeCheck())
            {
                Selected = 4 * u + v;
                SceneView.RepaintAll();
            }
            if (validPoints) PositionField(patch.Points);
            if (nurbs && validWeights) WeightField(patch.Weights);
            if (!validPoints || nurbs && !validWeights)
                EditorGUILayout.HelpBox("Reset to initialize the 4 x 4 grid.", MessageType.Warning);

            if (nurbs && GUILayout.Button("Reset weights")) Edit("Reset NURBS weights", patch.ResetWeights);
            if (GUILayout.Button("Reset control points")) Edit("Reset Castelia patch", patch.ResetPoints);
            Common();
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
                }
                bool nurbs = patch.Surface == CasteliaPatch.SurfaceKind.QuadraticNurbs && patch.Weights.Length == 16;
                PointHandles(p, i => nurbs ? $"({i / 4}, {i % 4}) w = {patch.Weights[i]:0.##}" : $"({i / 4}, {i % 4})");
            }
        }
    }
}
