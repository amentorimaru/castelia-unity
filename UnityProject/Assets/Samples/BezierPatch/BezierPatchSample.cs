using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>One bicubic Bezier patch. C# moves the four inner control points; all 16 can be dragged in both views.</summary>
    [RequireComponent(typeof(CasteliaPatch))]
    public sealed class BezierPatchSample : CasteliaSample
    {
        static readonly int[] inner = { 5, 6, 9, 10 };
        [SerializeField] float height = 0.8f;
        CasteliaPatch patch;
        Vector3[] resting;

        internal override string ButtonName(bool english) => "Bézier";
        internal override string Tip(bool english) => english
            ? "Drag the glowing point, then try a corner."
            : "光る点をドラッグして、角の点と比べてみましょう。";
        public override bool Editable => true;
        internal override bool ShowsInput => true;
        public override int SuggestedPoint => 5;

        protected override void Awake()
        {
            base.Awake();
            patch = GetComponent<CasteliaPatch>();
            resting = (Vector3[])patch.Points.Clone();
        }

        protected override void Apply(float time)
        {
            for (int k = 0; k < inner.Length; ++k)
                patch.Points[inner[k]] = resting[inner[k]] + height * Mathf.Sin(1.5f * time) * (k % 2 == 0 ? Vector3.up : Vector3.down);
            patch.MarkChanged();
        }

        protected override void Resume(ref float time)
        {
            time = 0;  // moves around the points as they were left
            patch.Points.CopyTo(resting, 0);
        }

        protected override void Restore()
        {
            base.Restore();
            patch.Points.CopyTo(resting, 0);
        }
    }
}
