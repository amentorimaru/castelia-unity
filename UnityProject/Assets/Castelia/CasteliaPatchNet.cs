using System;
using UnityEngine;

namespace Castelia
{
    /// <summary>
    /// Several patches over one pool of control points. Patches refer to the pool by index, so a point (and its weight)
    /// on a common edge exists once and moving it moves both sides. Edges that belong together are listed as seams.
    /// </summary>
    [AddComponentMenu("")]  // built from code, see the samples
    public sealed class CasteliaPatchNet : CasteliaShape
    {
        [SerializeField] int degreeU = 3, degreeV = 3, countU = 4, countV = 4;
        [SerializeField, HideInInspector] double[] knotsU, knotsV;
        [SerializeField, HideInInspector] Vector3[] points = Array.Empty<Vector3>();
        [SerializeField, HideInInspector] float[] weights = Array.Empty<float>();  // empty: non-rational
        [SerializeField, HideInInspector] int[] indices = Array.Empty<int>();
        [SerializeField, HideInInspector] CasteliaSeam[] seams = Array.Empty<CasteliaSeam>();
        [SerializeField, HideInInspector] Vector3[] initialPoints = Array.Empty<Vector3>();
        [SerializeField, HideInInspector] float[] initialWeights = Array.Empty<float>();
        [SerializeField, HideInInspector] bool distinctNetLines;
        Vector3[] patchPoints;
        float[] patchWeights;

        /// <summary>The shared pool. Call MarkChanged() after writing to the arrays.</summary>
        public Vector3[] Points => points;
        public float[] Weights => weights;
        public override Vector3[] EditablePoints => points;
        public override float[] EditableWeights => Rational ? weights : null;
        public bool Rational => weights.Length > 0;
        public int PatchCount => indices.Length / (countU * countV);

        protected override bool DistinctNetLines => distinctNetLines;
        /// <summary>For shapes with collapsed edges: common lines of the control net are drawn once, not once per patch, and fainter.</summary>
        public void ShowDistinctNetLines()
        {
            distinctNetLines = true;
            MarkChanged();
        }

        /// <summary>Defines the shape. indices holds countU * countV pool indices per patch, v fastest.</summary>
        public void Define(int degreeU, int degreeV, int countU, int countV, Vector3[] points, float[] weights, int[] indices,
            CasteliaSeam[] seams, double[] knotsU = null, double[] knotsV = null)
        {
            this.degreeU = degreeU;
            this.degreeV = degreeV;
            this.countU = countU;
            this.countV = countV;
            this.points = points;
            this.weights = weights ?? Array.Empty<float>();
            this.indices = indices;
            this.seams = seams ?? Array.Empty<CasteliaSeam>();
            this.knotsU = knotsU;
            this.knotsV = knotsV;
            initialPoints = (Vector3[])points.Clone();
            initialWeights = (float[])this.weights.Clone();
            MarkChanged();
        }

        public void ResetPoints()
        {
            points = (Vector3[])initialPoints.Clone();
            MarkChanged();
        }

        public void ResetWeights()
        {
            weights = (float[])initialWeights.Clone();
            MarkChanged();
        }

        protected override void Describe(CasteliaDescription d)
        {
            if (indices.Length == 0) throw new InvalidOperationException("パッチが定義されていません。");
            if (Rational && weights.Length != points.Length) throw new InvalidOperationException("重みと制御点の数が一致しません。");
            d.DegreeU = degreeU;
            d.DegreeV = degreeV;
            d.CountU = countU;
            d.CountV = countV;
            d.PatchCount = PatchCount;
            d.KnotsU = knotsU;
            d.KnotsV = knotsV;
            d.Seams = seams;
            Array.Resize(ref patchPoints, indices.Length);
            Array.Resize(ref patchWeights, indices.Length);
            for (int i = 0; i < indices.Length; ++i)
            {
                patchPoints[i] = points[indices[i]];
                if (Rational) patchWeights[i] = weights[indices[i]];
            }
            d.Points = patchPoints;
            d.Weights = Rational ? patchWeights : null;
            d.Influence = null;
            if (Highlight < 0 || Highlight >= points.Length) return;
            d.Influence = new float[indices.Length];  // every use of a shared point contributes
            for (int i = 0; i < indices.Length; ++i) d.Influence[i] = indices[i] == Highlight ? 1 : 0;
        }
    }

    /// <summary>Indices and seams of patchesU x patchesV patches in a regular grid.</summary>
    public static class CasteliaGrid
    {
        /// <summary>Pool size along one axis with degree + 1 points per patch. A closed axis joins the last patch to the first.</summary>
        public static int PoolSize(int patches, int degree, bool closed = false) => patches * degree + (closed ? 0 : 1);

        /// <summary>Pool index = poolV * i + j. Neighbouring patches share their boundary row.</summary>
        public static int[] Indices(int patchesU, int patchesV, int degreeU, int degreeV, bool closedU = false)
        {
            int poolU = PoolSize(patchesU, degreeU, closedU), poolV = PoolSize(patchesV, degreeV);
            var result = new int[patchesU * patchesV * (degreeU + 1) * (degreeV + 1)];
            int n = 0;
            for (int pu = 0; pu < patchesU; ++pu)
            for (int pv = 0; pv < patchesV; ++pv)
            for (int i = 0; i <= degreeU; ++i)
            for (int j = 0; j <= degreeV; ++j)
                result[n++] = (pu * degreeU + i) % poolU * poolV + pv * degreeV + j;
            return result;
        }

        public static CasteliaSeam[] Seams(int patchesU, int patchesV, bool closedU = false)
        {
            var result = new System.Collections.Generic.List<CasteliaSeam>();
            for (int pu = 0; pu < patchesU; ++pu)
            for (int pv = 0; pv < patchesV; ++pv)
            {
                int p = pu * patchesV + pv;
                if (pu + 1 < patchesU || closedU)
                    result.Add(new CasteliaSeam(p, CasteliaEdge.UMax, (pu + 1) % patchesU * patchesV + pv, CasteliaEdge.UMin));
                if (pv + 1 < patchesV) result.Add(new CasteliaSeam(p, CasteliaEdge.VMax, p + 1, CasteliaEdge.VMin));
            }
            return result.ToArray();
        }
    }
}
