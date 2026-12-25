using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>
    /// Biquadratic NURBS with fixed control points. Only the weight of point (1, 1) changes. The sample shows one of two
    /// independent settings: 3 x 3 points without an inner knot, or 4 x 4 points with one inner knot per axis.
    /// </summary>
    [RequireComponent(typeof(CasteliaShape))]
    public sealed class NurbsWeightSample : CasteliaSample
    {
        [SerializeField] float largest = 6;
        [SerializeField, HideInInspector] int point = 5;  // u = 1, v = 1
        [SerializeField] NurbsWeightSample simple;        // the 3 x 3 setting, or null in scenes from before
        bool full;

        internal override CasteliaSample Active => simple && !full ? simple : this;
        internal override bool ShowsInput => true;
        bool Simple => Shape.EditablePoints.Length == 9;
        internal override string ButtonName(bool english) => "NURBS";
        internal override string Tip(bool english) => Simple
            ? english ? "Compare weights 1 and 6 at the center." : "中央を選んで、重みを 1 と 6 で比べます。"
            : english
            ? "Select a point. Increase its weight to pull the surface closer."
            : "点を選び、重みを上げると面が近づきます。";
        public override bool Editable => true;
        public override int SuggestedPoint => point;
        public override bool EditsWeight => true;
        internal override string EditedWeightHint => "Playing changes the weight at row 1, column 1. Positions stay fixed.";
        public override string OverwrittenByPlaying => "点 (1, 1) の重み";

        protected override void Awake()
        {
            base.Awake();
            if (Application.isPlaying && simple) SetPlaying(false);  // waits until it is chosen and played
        }

        /// <summary>Creates the 3 x 3 setting next to this one. Called when the Prefab is made or completed.</summary>
        public CasteliaPatchNet AddSimple()
        {
            var o = new GameObject("NurbsWeight3x3");
            o.transform.SetParent(transform, false);
            o.transform.localPosition = new Vector3(0, 0, 4);
            var net = o.AddComponent<CasteliaPatchNet>();
            net.Color = Shape.Color;
            var points = new Vector3[9];
            var weights = new float[points.Length];
            var indices = new int[points.Length];
            for (int i = 0; i < points.Length; ++i)
            {
                points[i] = new Vector3(i / 3 - 1, i == 4 ? 1 : 0, i % 3 - 1);
                weights[i] = 1;
                indices[i] = i;
            }
            net.Define(2, 2, 3, 3, points, weights, indices, null, new double[] { 0, 0, 0, 1, 1, 1 }, new double[] { 0, 0, 0, 1, 1, 1 });
            simple = o.AddComponent<NurbsWeightSample>();
            simple.point = 4;
            simple.Describe(Title, Instructions);
            simple.SetPlaying(false);
            return net;
        }

        internal override bool Settings(DemoPanel ui)
        {
            if (!simple) return false;
            ui.Section("制御網", "Net");
            bool chosen = ui.Pair(full ? 1 : 0, "3×3", "4×4") == 1;
            if (chosen == full) return false;
            Active.SetPlaying(false);
            full = chosen;
            return true;
        }

        void SetWeight(float value)
        {
            Shape.EditableWeights[point] = value;
            Shape.MarkChanged();
        }

        protected override void Apply(float time) => SetWeight(Mathf.Lerp(1, largest, 0.5f - 0.5f * Mathf.Cos(1.5f * time)));
    }
}
