using System;
using System.Runtime.InteropServices;
using UnityEngine;

namespace Castelia
{
    /// <summary>What a subdivision has to satisfy in addition to the error on the screen.</summary>
    public enum CasteliaCriterion { Normal, Depth, NormalAndDepth }

    /// <summary>
    /// Subdivision settings, passed to the SDK as they are (SurfaceFrameOptions). Adaptive by default; with fixed counts
    /// every piece gets the same grid and the tolerances are ignored.
    /// </summary>
    [Serializable, StructLayout(LayoutKind.Sequential)]
    public struct CasteliaLod : IEquatable<CasteliaLod>
    {
        [SerializeField] float pixels, normalDegrees, depth;
        [SerializeField] CasteliaCriterion criterion;
        [SerializeField] int fixedU, fixedV;

        public const int MaxCount = 64;

        /// <summary>Adaptive, 1 pixel, normals within 10 degrees: the defaults of the SDK.</summary>
        public static CasteliaLod Default => new CasteliaLod { pixels = 1, normalDegrees = 10 };

        public bool IsFixed => fixedU > 0;
        public int FixedU => fixedU;
        public int FixedV => fixedV;
        /// <summary>Largest deviation on the screen in pixels.</summary>
        public float Pixels { get => pixels; set => pixels = Mathf.Clamp(value, 0.01f, 1000); }
        public float NormalDegrees { get => normalDegrees; set => normalDegrees = Mathf.Clamp(value, 0.1f, 179); }
        /// <summary>Largest deviation along the view in units of the shape. Zero while depth is not used.</summary>
        public float Depth => depth;
        public CasteliaCriterion Criterion => criterion;
        public bool UsesNormal => criterion != CasteliaCriterion.Depth;
        public bool UsesDepth => criterion != CasteliaCriterion.Normal;

        /// <summary>The depth tolerance is needed, and must be positive, when depth is used.</summary>
        public void SetCriterion(CasteliaCriterion value, float depthTolerance = 0.001f)
        {
            criterion = value;
            depth = UsesDepth ? Mathf.Max(depthTolerance, 1e-6f) : 0;
        }

        /// <summary>The same grid for all pieces. Counts are rounded to powers of two from 1 to 64.</summary>
        public void SetFixed(int u, int v)
        {
            fixedU = Mathf.ClosestPowerOfTwo(Mathf.Clamp(u, 1, MaxCount));
            fixedV = Mathf.ClosestPowerOfTwo(Mathf.Clamp(v, 1, MaxCount));
        }

        public void SetAdaptive() => fixedU = fixedV = 0;

        public bool Equals(CasteliaLod o) => pixels == o.pixels && normalDegrees == o.normalDegrees && depth == o.depth &&
                                             criterion == o.criterion && fixedU == o.fixedU && fixedV == o.fixedV;
        public override bool Equals(object o) => o is CasteliaLod lod && Equals(lod);
        public override int GetHashCode() => (pixels, normalDegrees, depth, criterion, fixedU, fixedV).GetHashCode();

        public override string ToString()
        {
            if (IsFixed) return $"固定 {fixedU} × {fixedV}";
            string text = $"適応 画面 {pixels:0.##} px";
            if (UsesNormal) text += $"、法線 {normalDegrees:0.#}°";
            if (UsesDepth) text += $"、深度 {depth:0.#####}";
            return text;
        }
    }
}
