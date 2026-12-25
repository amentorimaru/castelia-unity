using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>
    /// Four rational Bezier quarters (quadratic arc times linear height). With the middle weight sqrt(2)/2 the section is
    /// an exact circle; other weights deform it while the seams stay closed.
    /// </summary>
    [RequireComponent(typeof(CasteliaPatchNet))]
    public sealed class CylinderSample : CasteliaSample
    {
        static readonly float circle = Mathf.Sqrt(0.5f);
        CasteliaPatchNet net;
        CasteliaPatchNet Net => net ? net : net = GetComponent<CasteliaPatchNet>();

        public override string Hint =>
            "縦の継ぎ目にある点をつまんで動かしてみてください。隣り合う 2 枚が一緒に変わり、継ぎ目は開きません（滑らかさまでは保証しません）。";
        public override bool Editable => true;
        public override int SuggestedPoint => 13;  // on a seam, facing the camera of the demo
        public override string OverwrittenByPlaying => "円弧の中央の重み";
        // The distances of the measurements that the SDK is compared with.
        public override (string name, float z)[] ComparisonViews => new[] { ("外側", 2f), ("面の近く", 0.88f), ("内側", 0.4f), ("中心", 0f) };

        // The circle of Build(), not the possibly edited shape of the scene.
        public override void PrepareComparison()
        {
            Net.ResetPoints();
            Net.ResetWeights();
        }

        /// <summary>Creates the patches. Called once when the Prefab is made.</summary>
        public void Build()
        {
            // Around the circle: arc end (weight 1), tangent corner (weight sqrt(2)/2), next arc end, ...
            Vector2[] ring = { new(1, 0), new(1, 1), new(0, 1), new(-1, 1), new(-1, 0), new(-1, -1), new(0, -1), new(1, -1) };
            var points = new Vector3[2 * ring.Length];
            var weights = new float[points.Length];
            for (int i = 0; i < points.Length; ++i)
            {
                var p = ring[i / 2];
                points[i] = new Vector3(0.8f * p.x, i % 2 == 0 ? -0.8f : 0.8f, 0.8f * p.y);
                weights[i] = i / 2 % 2 == 0 ? 1 : circle;
            }
            Net.Define(2, 1, 3, 2, points, weights, CasteliaGrid.Indices(4, 1, 2, 1, true), CasteliaGrid.Seams(4, 1, true));
        }

        void SetWeight(float value)
        {
            for (int i = 0; i < Net.Weights.Length; ++i)
                if (i / 2 % 2 == 1) Net.Weights[i] = value;
            Net.MarkChanged();
        }

        protected override void Apply(float time) => SetWeight(Mathf.Lerp(circle, 1, 0.5f - 0.5f * Mathf.Cos(1.5f * time)));

        public override void Controls()
        {
            float weight = Net.Weights[2];
            GUILayout.Label($"円弧の中央の重み: {weight:0.000}（√2/2 = {circle:0.000} で真円）");
            float edited = GUILayout.HorizontalSlider(weight, 0.1f, 3);
            if (edited == weight) return;
            BeginEdit();
            SetWeight(edited);
        }
    }
}
