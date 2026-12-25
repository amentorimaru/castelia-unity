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

        internal override string ButtonName(bool english) => english ? "Cylinder" : "円筒";
        internal override string Tip(bool english) => english
            ? "Drag a seam point to move both patches."
            : "継ぎ目の点を動かすと、隣の面も動きます。";
        public override bool Editable => true;
        public override int SuggestedPoint => 13;  // on a seam, facing the camera of the demo
        public override string OverwrittenByPlaying => "円弧の中央の重み";
        internal override string EditedWeightHint => "Playing changes arc weights. Point positions stay fixed.";
        // The distances of the measurements that the SDK is compared with.
        internal override (string name, float z)[] Views(bool english) => new[]
        {
            (english ? "Outside" : "外側", 2f), (english ? "Surface" : "表面付近", 0.88f),
            (english ? "Inside" : "内側", 0.4f), (english ? "Center" : "中心", 0f)
        };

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

        public override void Controls() => Controls(new DemoPanel());

        internal override void Controls(DemoPanel ui)
        {
            float weight = Net.Weights[2];
            ui.Value($"{ui.T("円弧の重み", "Arc weight")}   {weight:0.000}     {ui.T("真円", "Circle")}   √2/2");
            float edited = GUILayout.HorizontalSlider(weight, 0.1f, 3);
            if (edited == weight) return;
            BeginEdit();
            SetWeight(edited);
        }
    }
}
