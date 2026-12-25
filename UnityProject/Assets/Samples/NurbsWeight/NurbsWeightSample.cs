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

        public override string Hint =>
            "点を選び、位置はそのままで「引き寄せる強さ（重み）」を変えてみてください。1 より大きいと面がその点に近づき、1 に戻すと元の形に戻ります。";
        public override bool Editable => true;
        public override int SuggestedPoint => Point;
        public override bool EditsWeight => true;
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
