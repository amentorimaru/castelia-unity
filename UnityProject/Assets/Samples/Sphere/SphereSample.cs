using System.Linq;
using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>
    /// Eight rational Bezier patches of degree 2 x 2. The control points lie on the surface of a cube and never move.
    /// With q = sqrt(2)/2 the weights make an exact sphere that touches the six faces; with q = 1 the shape bulges.
    /// </summary>
    [RequireComponent(typeof(CasteliaPatchNet))]
    public sealed class SphereSample : CasteliaSample
    {
        const int Around = 8, Rows = 5;  // pool index = Rows * i + j, i around from +Z to +X, j from the south to the north pole
        const float Radius = 0.8f;
        static readonly float sphere = Mathf.Sqrt(0.5f);
        CasteliaPatchNet net;
        CasteliaPatchNet Net => net ? net : net = GetComponent<CasteliaPatchNet>();

        internal override string ButtonName(bool english) => english ? "Sphere" : "球";
        internal override string Tip(bool english) => english
            ? "Weights turn a cube of control points into a sphere."
            : "立方体に並ぶ点から、重みで球を作ります。";
        public override bool Undoable => true;
        internal override bool FixedPoints => true;
        // All eight points of a pole share one place, but not their weights: they stay separate in the data.
        internal override bool Marked(int i) => i % Rows is > 0 and < Rows - 1 || i < Rows;
        internal override float MarkerRadius => 5;
        internal override string PointCount(bool english)
        {
            int places = Enumerable.Range(0, Net.Points.Length).Count(Marked);
            return english ? $"Positions {places} · Pool {Net.Points.Length}" : $"制御点位置 {places} · 共有配列 {Net.Points.Length}";
        }

        /// <summary>Creates the patches. Called once when the Prefab is made.</summary>
        public void Build()
        {
            Vector2[] ring = { new(0, 1), new(1, 1), new(1, 0), new(1, -1), new(0, -1), new(-1, -1), new(-1, 0), new(-1, 1) };  // x, z
            int[] width = { 0, 1, 1, 1, 0 }, height = { -1, -1, 0, 1, 1 };
            var points = new Vector3[Around * Rows];
            for (int i = 0; i < Around; ++i)
            for (int j = 0; j < Rows; ++j)
                points[Rows * i + j] = Radius * new Vector3(width[j] * ring[i].x, height[j], width[j] * ring[i].y);
            // The collapsed edges at the poles are no seams.
            Net.Define(2, 2, 3, 3, points, Weights(new float[points.Length], sphere),
                CasteliaGrid.Indices(4, 2, 2, 2, true), CasteliaGrid.Seams(4, 2, true));
            Net.ShowDistinctNetLines();
        }

        // Product of one factor per direction: 1 at the ends of an arc, q in its middle.
        static float[] Weights(float[] weights, float q)
        {
            for (int i = 0; i < Around; ++i)
            for (int j = 0; j < Rows; ++j)
                weights[Rows * i + j] = (i % 2 == 0 ? 1 : q) * (j % 2 == 0 ? 1 : q);
            return weights;
        }

        // The weights are the only record of q, so undo and reset cannot disagree with the slider.
        float Q
        {
            get => Net.Weights[Rows];
            set
            {
                Weights(Net.Weights, value);
                Net.MarkChanged();
            }
        }

        protected override void Apply(float time) => Q = Mathf.Lerp(sphere, 1, 0.5f - 0.5f * Mathf.Cos(1.5f * time));
        protected override void Resume(ref float time) => time = Mathf.Acos(1 - 2 * Mathf.InverseLerp(sphere, 1, Q)) / 1.5f;

        public override void Controls() => Controls(new DemoPanel());

        internal override void Controls(DemoPanel ui)
        {
            float q = Q, next = q;
            bool chosen = false;
            GUILayout.BeginHorizontal();
            if (ui.Button(ui.T("球面", "Sphere"), q == sphere)) (next, chosen) = (sphere, true);
            if (ui.Button(ui.T("等重み", "Uniform"), q == 1)) (next, chosen) = (1, true);
            GUILayout.EndHorizontal();
            ui.Value($"{ui.T("重み", "Weight")}   {q:0.000}");
            float slider = GUILayout.HorizontalSlider(q, sphere, 1);
            if (!chosen && slider != q) next = slider;
            if (chosen) SetPlaying(false);
            if (next == q) return;
            BeginEdit();
            Q = next;
        }
    }
}
