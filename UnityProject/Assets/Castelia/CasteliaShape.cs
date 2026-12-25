using System;
using System.Collections.Generic;
using System.Linq;
using UnityEngine;
using UnityEngine.Rendering;

namespace Castelia
{
    public enum CasteliaEdge { UMin, UMax, VMin, VMax }

    /// <summary>
    /// Two patch edges that are the same curve. Subdivisions are aligned across it and the boundary is drawn without
    /// cracks. The boundary control points and weights must already agree; nothing is welded by distance.
    /// </summary>
    [Serializable]
    public struct CasteliaSeam
    {
        public int patchA;
        public CasteliaEdge edgeA;
        public int patchB;
        public CasteliaEdge edgeB;
        [SerializeField] int reversed;
        public bool Reversed { get => reversed != 0; set => reversed = value ? 1 : 0; }

        public CasteliaSeam(int patchA, CasteliaEdge edgeA, int patchB, CasteliaEdge edgeB, bool reversed = false)
        {
            this.patchA = patchA;
            this.edgeA = edgeA;
            this.patchB = patchB;
            this.edgeB = edgeB;
            this.reversed = reversed ? 1 : 0;
        }
    }

    /// <summary>
    /// What a shape hands to the renderer. All patches of a shape share degrees, control point counts and knots.
    /// Control point (u, v) of patch p is Points[CountU * CountV * p + CountV * u + v] in local space.
    /// </summary>
    public sealed class CasteliaDescription
    {
        public int DegreeU = 3, DegreeV = 3, CountU = 4, CountV = 4, PatchCount = 1;
        public Vector3[] Points;
        public float[] Weights;            // null: non-rational
        public double[] KnotsU, KnotsV;    // null: Bezier
        public CasteliaSeam[] Seams;
        public float[] Influence;          // null, or one value per control point for CasteliaDisplay.Influence
        // Instead of Points: 16 float4 per bicubic Bezier piece, written by a compute shader.
        // Rational pieces hold (w x, w y, w z, w) with w in [1e-12, 1].
        public GraphicsBuffer GpuPoints;
        public bool GpuRational;
        internal IntPtr GpuPointer;        // of GpuPoints if known to be unchanged, else zero
        public Bounds Bounds;              // local; encloses the control points
    }

    /// <summary>
    /// One surface shape made of one or more patches. Derived classes only describe control points; decomposition,
    /// subdivision and drawing are shared by all shapes (CasteliaRendererFeature and the native plugin).
    /// </summary>
    [ExecuteAlways, DisallowMultipleComponent]
    public abstract class CasteliaShape : MonoBehaviour
    {
        static readonly List<CasteliaShape> active = new List<CasteliaShape>();
        public static IReadOnlyList<CasteliaShape> Active => active;

        [SerializeField] Color color = new Color(0.25f, 0.6f, 0.95f);
        public Color Color { get => color; set => color = value; }

        /// <summary>
        /// The control points as the author sees them: a shared point occurs once, and a NURBS keeps its points from
        /// before the decomposition. Null when they exist only on the GPU. Call MarkChanged() after writing.
        /// </summary>
        public virtual Vector3[] EditablePoints => null;
        /// <summary>Weights of EditablePoints, or null for a non-rational shape.</summary>
        public virtual float[] EditableWeights => null;

        int highlight = -1;
        /// <summary>
        /// Point of EditablePoints whose influence CasteliaDisplay.Influence shows, or -1. Costs an update of the shape
        /// when it changes and nothing while it is -1.
        /// </summary>
        public int Highlight
        {
            get => highlight;
            set
            {
                if (highlight == value) return;
                highlight = value;
                MarkChanged();
            }
        }

        readonly CasteliaDescription description = new CasteliaDescription();
        int handle, generation;
        bool changed = true, netChanged = true;
        Mesh net;

        /// <summary>Why the shape is not drawn, or null.</summary>
        public string Error { get; private set; }
        internal int Handle => handle;
        internal Bounds LocalBounds => description.Bounds;
        /// <summary>Degree along u and v as entered, before any degree elevation of the SDK. Valid once drawn.</summary>
        internal (int u, int v) Degrees => (description.DegreeU, description.DegreeV);
        /// <summary>Bezier pieces of the whole shape, whether or not a camera sees them. Valid once drawn.</summary>
        internal int PieceCount => description.PatchCount * Spans(description.KnotsU) * Spans(description.KnotsV);

        // Knot intervals that are not empty.
        static int Spans(double[] knots)
        {
            int count = 0;
            for (int i = 1; i < (knots?.Length ?? 0); ++i)
                if (knots[i] > knots[i - 1]) ++count;
            return Mathf.Max(1, count);
        }

        /// <summary>For a net around the shape: every line between two places once, none without length, all fainter.</summary>
        protected virtual bool DistinctNetLines => false;

        protected abstract void Describe(CasteliaDescription description);

        /// <summary>Call after changing control points, weights or structure from code.</summary>
        public void MarkChanged()
        {
            changed = netChanged = true;
            ++Revision;
        }

        /// <summary>Counts changes of all shapes. The Editor repaints the views when it moves on.</summary>
        internal static int Revision { get; private set; }

        protected virtual void OnEnable()
        {
            active.Add(this);
            MarkChanged();
        }

        protected virtual void OnDisable()
        {
            active.Remove(this);
            if (handle != 0) CasteliaNative.Destroy(handle);
            handle = 0;
            if (net) CoreUtils.Destroy(net);
            net = null;
        }

        // Also called after Undo, Redo and Prefab changes.
        protected virtual void OnValidate() => MarkChanged();

        /// <summary>Hands changes to the native plugin. A moving camera or Transform alone costs nothing here.</summary>
        internal bool Synchronize()
        {
            int current = CasteliaNative.Generation;
            if (handle != 0 && generation != current)
            {
                // The device was initialized again and the plugin has forgotten all shapes, also those at rest.
                CasteliaNative.Destroy(handle);
                handle = 0;
                MarkChanged();  // through Revision, the Editor lets samples refill their GPU buffers
            }
            if (changed)
            {
                changed = false;
                Error = null;
                try
                {
                    Describe(description);
                    if (description.GpuPoints == null) description.Bounds = Enclose(description.Points);
                    if (handle == 0)
                    {
                        handle = CasteliaNative.Create();
                        generation = current;
                    }
                    Error = CasteliaNative.Update(handle, description);
                }
                catch (Exception e) when (!(e is DllNotFoundException))
                {
                    Error = e.Message;
                }
            }
            return Error == null;
        }

        static Bounds Enclose(Vector3[] points)
        {
            if (points == null || points.Length == 0) return default;
            var bounds = new Bounds(points[0], Vector3.zero);
            foreach (var p in points) bounds.Encapsulate(p);
            return bounds;
        }

        static List<int> Distinct(Vector3[] points, List<int> lines)
        {
            var result = new List<int>();
            var known = new HashSet<(Vector3, Vector3)>();
            for (int i = 0; i < lines.Count; i += 2)
            {
                Vector3 a = points[lines[i]], b = points[lines[i + 1]];
                if (a.Equals(b) || known.Contains((b, a)) || !known.Add((a, b))) continue;
                result.Add(lines[i]);
                result.Add(lines[i + 1]);
            }
            return result;
        }

        /// <summary>Line mesh of the control net, or null when the points only exist on the GPU.</summary>
        internal Mesh ControlNet()
        {
            var d = description;
            if (Error != null || d.GpuPoints != null || d.Points == null) return null;
            if (net && !netChanged) return net;
            netChanged = false;
            if (!net) net = new Mesh { name = "Castelia control net", hideFlags = HideFlags.HideAndDontSave, indexFormat = IndexFormat.UInt32 };
            var lines = new List<int>();
            for (int i = 0; i < d.Points.Length; ++i)
            {
                if (i % d.CountV != d.CountV - 1) { lines.Add(i); lines.Add(i + 1); }
                if (i / d.CountV % d.CountU != d.CountU - 1) { lines.Add(i); lines.Add(i + d.CountV); }
            }
            if (DistinctNetLines) lines = Distinct(d.Points, lines);
            net.Clear();
            net.SetVertices(d.Points);
            if (DistinctNetLines) net.SetColors(Enumerable.Repeat(new Color(1, 1, 1, 0.45f), d.Points.Length).ToArray());
            net.SetIndices(lines, MeshTopology.Lines, 0);
            return net;
        }
    }
}
