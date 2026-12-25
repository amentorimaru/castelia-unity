using UnityEngine;

namespace Castelia
{
    /// <summary>One editable 4 x 4 grid, shown as a bicubic Bezier patch or as a biquadratic NURBS with fixed knots.</summary>
    [AddComponentMenu("Castelia/Castelia Patch")]
    public sealed class CasteliaPatch : CasteliaShape
    {
        public enum SurfaceKind { BicubicBezier, QuadraticNurbs }
        static readonly double[] knots = { 0, 0, 0, 0.5, 1, 1, 1 };

        [SerializeField] SurfaceKind surface = SurfaceKind.BicubicBezier;
        [SerializeField] float[] weights = UnitWeights();
        [SerializeField, HideInInspector] Vector3[] points;
        /// <summary>Local positions, index 4 * u + v. Call MarkChanged() after writing to the array.</summary>
        public Vector3[] Points => points;
        /// <summary>Used by the NURBS only. Call MarkChanged() after writing to the array.</summary>
        public float[] Weights => weights;
        public override Vector3[] EditablePoints => points;
        public override float[] EditableWeights => surface == SurfaceKind.QuadraticNurbs ? weights : null;
        public SurfaceKind Surface
        {
            get => surface;
            set { surface = value; MarkChanged(); }
        }

        protected override void Describe(CasteliaDescription d)
        {
            bool nurbs = surface == SurfaceKind.QuadraticNurbs;
            d.DegreeU = d.DegreeV = nurbs ? 2 : 3;
            d.KnotsU = d.KnotsV = nurbs ? knots : null;
            d.Points = points;
            d.Weights = nurbs ? weights : null;
            d.Influence = null;
            if (Highlight < 0 || Highlight >= points.Length) return;
            d.Influence = new float[points.Length];
            d.Influence[Highlight] = 1;
        }

        protected override void OnEnable()
        {
            if (points == null || points.Length == 0) ResetPoints();  // added from code
            base.OnEnable();
        }

        static float[] UnitWeights()
        {
            var values = new float[16];
            for (int i = 0; i < values.Length; ++i) values[i] = 1f;
            return values;
        }

        public void ResetWeights()
        {
            weights = UnitWeights();
            MarkChanged();
        }

        public void Reset()
        {
            ResetWeights();
            ResetPoints();
        }

        public void ResetPoints()
        {
            points = new Vector3[16];
            for (int u = 0; u < 4; ++u)
            for (int v = 0; v < 4; ++v)
            {
                float y = u == 1 ? 0.75f : u == 2 ? -0.45f : 0;
                points[4 * u + v] = new Vector3(u / 1.5f - 1, y, v / 1.5f - 1);
            }
            MarkChanged();
        }
    }
}
