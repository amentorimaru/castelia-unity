using Castelia.Samples;
using UnityEditor;
using UnityEngine;

namespace Castelia
{
    /// <summary>Edits the shared pool, so a point on a common edge moves both patches.</summary>
    [CustomEditor(typeof(CasteliaPatchNet))]
    public sealed class CasteliaPatchNetEditor : CasteliaShapeEditor
    {
        // Asked each time: the sample may be added or removed while the shape is selected.
        bool FixedPoints => ((CasteliaPatchNet)target).TryGetComponent<CasteliaSample>(out var sample) && sample.FixedPoints;

        public override void OnInspectorGUI()
        {
            var net = (CasteliaPatchNet)target;
            serializedObject.Update();
            EditorGUI.BeginChangeCheck();
            EditorGUILayout.PropertyField(serializedObject.FindProperty("color"));
            if (EditorGUI.EndChangeCheck())
            {
                serializedObject.ApplyModifiedProperties();
                Refresh();
            }
            EditorGUILayout.LabelField("Patches", net.PatchCount.ToString());
            if (net.Points.Length > 0)
            {
                Selected = Mathf.Clamp(Selected, 0, net.Points.Length - 1);
                EditorGUI.BeginChangeCheck();
                Selected = EditorGUILayout.IntSlider("Shared point", Selected, 0, net.Points.Length - 1);
                if (EditorGUI.EndChangeCheck()) SceneView.RepaintAll();
                bool locked = FixedPoints;
                using (new EditorGUI.DisabledScope(locked))
                {
                    PositionField(net.Points);
                    if (net.Rational) WeightField(net.Weights);
                }
                if (locked) EditorGUILayout.HelpBox("このサンプルの制御点と重みは連動しているため、1 点ずつは変更できません。重みは Play 中の Game View で変えられます。", MessageType.Info);
                if (net.Rational && GUILayout.Button("Reset weights")) Edit("Reset NURBS weights", net.ResetWeights);
                if (GUILayout.Button("Reset control points")) Edit("Reset Castelia patches", net.ResetPoints);
            }
            Common();
        }

        void OnSceneGUI()
        {
            var net = (CasteliaPatchNet)target;
            if (net.Points.Length == 0) return;
            using (new Handles.DrawingScope(new Color(0.45f, 0.8f, 1f)))
            {
                var lines = net.ControlNet();
                if (lines && Event.current.type == EventType.Repaint)
                    using (new Handles.DrawingScope(net.transform.localToWorldMatrix))
                        Handles.DrawLines(lines.vertices, lines.GetIndices(0));
                PointHandles(net.Points, i => net.Rational ? $"{i}  w = {net.Weights[i]:0.##}" : i.ToString(), !FixedPoints);
            }
        }
    }
}
