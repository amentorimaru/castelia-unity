using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>Biquadratic NURBS with fixed control points. Only the weight of point (1, 1) changes.</summary>
    [RequireComponent(typeof(CasteliaPatch))]
    public sealed class NurbsWeightSample : CasteliaSample
    {
        const int Point = 5;  // u = 1, v = 1
        [SerializeField] float largest = 6;
        CasteliaPatch patch;

        internal override string ButtonName(bool english) => "NURBS";
        internal override string Tip(bool english) => english
            ? "Select a point. Increase its weight to pull the surface closer."
            : "点を選び、重みを上げると面が近づきます。";
        public override bool Editable => true;
        public override int SuggestedPoint => Point;
        public override bool EditsWeight => true;
        internal override string EditedWeightHint => "Playing changes the weight at row 1, column 1. Positions stay fixed.";
        public override string OverwrittenByPlaying => "点 (1, 1) の重み";

        protected override void Awake()
        {
            base.Awake();
            patch = GetComponent<CasteliaPatch>();
        }

        void SetWeight(float value)
        {
            patch.Weights[Point] = value;
            patch.MarkChanged();
        }

        protected override void Apply(float time) => SetWeight(Mathf.Lerp(1, largest, 0.5f - 0.5f * Mathf.Cos(1.5f * time)));
    }
}
