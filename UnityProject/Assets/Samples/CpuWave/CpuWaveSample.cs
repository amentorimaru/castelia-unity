using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>
    /// A wave over a grid of bicubic patches, computed in C#. The heights are control values of a uniform cubic B-spline;
    /// converting them to Bezier control points makes neighbouring patches join smoothly (C2), not only without gaps.
    /// </summary>
    [RequireComponent(typeof(CasteliaPatchNet))]
    public sealed class CpuWaveSample : CasteliaSample
    {
        const int Patches = 6, Pool = 3 * Patches + 1, Spline = Patches + 3;
        [SerializeField] float amplitude = 0.35f;
        CasteliaPatchNet net;
        readonly float[] heights = new float[Spline * Spline];

        CasteliaPatchNet Net => net ? net : net = GetComponent<CasteliaPatchNet>();

        internal override string ButtonName(bool english) => "CPU";
        internal override bool IsWave => true;
        internal override string Tip(bool english) => english
            ? "C# updates 361 points. The GPU subdivides and draws 36 patches. View only."
            : "C# が制御点 361 個を更新。GPU が 36 片を分割・描画します。点の編集はできません。";

        /// <summary>Creates the patches. Called once when the Prefab is made.</summary>
        public void Build()
        {
            Net.Define(3, 3, 4, 4, Points(new Vector3[Pool * Pool], 0), null,
                CasteliaGrid.Indices(Patches, Patches, 3, 3), CasteliaGrid.Seams(Patches, Patches));
        }

        protected override void Apply(float time)
        {
            Points(Net.Points, time);
            Net.MarkChanged();
        }

        protected override void Restore() => Apply(0);

        Vector3[] Points(Vector3[] points, float time)
        {
            for (int i = 0; i < Spline; ++i)
            for (int j = 0; j < Spline; ++j)
            {
                float x = 2f * (i - 1) / Patches - 1, z = 2f * (j - 1) / Patches - 1;
                float r = Mathf.Sqrt(x * x + z * z);
                heights[Spline * i + j] = amplitude * Mathf.Cos(6 * r - 3 * time) / (1 + 2 * r);
            }
            for (int i = 0; i < Pool; ++i)
            for (int j = 0; j < Pool; ++j)
            {
                BezierWeights(i, out int si, out Vector3 wi);
                BezierWeights(j, out int sj, out Vector3 wj);
                float y = 0;
                for (int a = 0; a < 3; ++a)
                for (int b = 0; b < 3; ++b) y += wi[a] * wj[b] * heights[Spline * (si + a) + sj + b];
                points[Pool * i + j] = new Vector3(2f * i / (Pool - 1) - 1, y, 2f * j / (Pool - 1) - 1);
            }
            return points;
        }

        /// <summary>Bezier control point k of a uniform cubic B-spline as a combination of three control values from first.</summary>
        static void BezierWeights(int k, out int first, out Vector3 weights)
        {
            first = k / 3;
            switch (k % 3)
            {
                case 0: weights = new Vector3(1, 4, 1) / 6; break;
                case 1: weights = new Vector3(0, 2, 1) / 3; break;
                default: weights = new Vector3(0, 1, 2) / 3; break;
            }
        }
    }
}
