using System;
using System.Collections.Generic;
using System.Globalization;
using System.Runtime.InteropServices;
using System.Text;
using UnityEngine;

namespace Castelia
{
    /// <summary>CASTELIA_LOD_* of the SDK version in use. No flag: the ordinary criteria decided.</summary>
    [Flags]
    public enum CasteliaPieceFlags
    {
        None = 0,
        /// <summary>The control net reaches the near plane; the surface itself need not.</summary>
        Near = 1,
        /// <summary>The tolerance is not met with the largest count.</summary>
        Capped = 2,
        RationalFailed = 4,
        /// <summary>The surface is straight along this axis, so one segment was requested. Only from SDK versions after 7a38e7a.</summary>
        LinearU = 8,
        LinearV = 16
    }

    /// <summary>What the GPU decided for one Bezier piece.</summary>
    [StructLayout(LayoutKind.Sequential)]
    public struct CasteliaPiece
    {
        /// <summary>Counts wanted by the piece itself, before common edges are reconciled.</summary>
        public int requestU, requestV;
        /// <summary>Counts that are drawn.</summary>
        public int sizeU, sizeV;
        public CasteliaPieceFlags flags;
        /// <summary>Errors of the last samples. See CasteliaMeasurement.HasErrors before showing them.</summary>
        public float pixels, normalDegrees, depth;
    }

    /// <summary>
    /// Statistics of one shape in one camera and one frame, with the conditions they were taken under. Everything is
    /// copied when the frame is handed to the renderer: later changes of the shape or the camera do not alter a result.
    /// </summary>
    public sealed class CasteliaMeasurement
    {
        const int MaxListedPoints = 64;

        /// <summary>Only to tell what was measured. May have changed or gone since.</summary>
        public CasteliaShape Shape { get; internal set; }
        public string ShapeName { get; internal set; }
        public string CameraName { get; internal set; }
        /// <summary>Counts the requests of this session. The larger one is the newer frame.</summary>
        public int Request { get; internal set; }
        public int Frame { get; internal set; }
        public CasteliaDisplay Display { get; internal set; }
        public CasteliaNormals Normals { get; internal set; }
        public bool Wireframe { get; internal set; }
        public CasteliaLod Lod { get; internal set; }
        public int Width { get; internal set; }
        public int Height { get; internal set; }
        public float NearPlane { get; internal set; }
        public Matrix4x4 World { get; internal set; }
        public Matrix4x4 View { get; internal set; }
        public Matrix4x4 Projection { get; internal set; }

        /// <summary>Bezier pieces submitted for this camera. Zero when the shape is outside the view.</summary>
        public int Patches { get; internal set; }
        /// <summary>Sum of 2 nu nv, before clipping and occlusion. A wireframe on top does not count again.</summary>
        public int Triangles { get; internal set; }
        /// <summary>Pieces whose count was raised along an axis by a common edge.</summary>
        public int RaisedU { get; internal set; }
        public int RaisedV { get; internal set; }
        public int Near { get; internal set; }
        public int Capped { get; internal set; }
        public int RationalFailed { get; internal set; }
        /// <summary>The first pieces, at most 16.</summary>
        public IReadOnlyList<CasteliaPiece> Pieces { get; internal set; } = Array.Empty<CasteliaPiece>();

        /// <summary>Triangles if the same pieces were all divided 64 x 64.</summary>
        public int MaxTriangles => 2 * CasteliaLod.MaxCount * CasteliaLod.MaxCount * Patches;
        /// <summary>Saving against MaxTriangles in percent. Not a saving of time.</summary>
        public float Reduction => Patches == 0 ? 0 : 100 * (1 - (float)Triangles / MaxTriangles);

        /// <summary>False where the SDK takes no samples; the numbers in the piece then mean nothing.</summary>
        public bool HasErrors(in CasteliaPiece p) =>
            !Lod.IsFixed && (p.flags & (CasteliaPieceFlags.Near | CasteliaPieceFlags.RationalFailed)) == 0 && !float.IsInfinity(p.pixels) && !float.IsNaN(p.pixels);

        Vector3[] points;
        float[] weights;
        string pointsOmitted;

        /// <summary>Keeps the control points of this frame. Large shapes are left out, with the reason.</summary>
        internal void Capture(CasteliaShape shape)
        {
            if (!(shape.EditablePoints is { } source)) pointsOmitted = "The control points exist only on the GPU";
            else if (source.Length > MaxListedPoints) pointsOmitted = $"{source.Length} control points, more than {MaxListedPoints}";
            else (points, weights) = ((Vector3[])source.Clone(), (float[])shape.EditableWeights?.Clone());
        }

        /// <summary>Everything needed to repeat the measurement elsewhere. Matrices are row by row, for column vectors.</summary>
        public string ToJson()
        {
            var s = new StringBuilder("{\n");
            void Field(string name, string value, bool last = false) => s.Append("  \"").Append(name).Append("\": ").Append(value).Append(last ? "\n" : ",\n");
            string Number(float x) => float.IsNaN(x) || float.IsInfinity(x) ? "null" : x.ToString("R", CultureInfo.InvariantCulture);
            string Text(string x) => "\"" + x.Replace("\\", "\\\\").Replace("\"", "\\\"") + "\"";
            string Numbers(IEnumerable<float> values) => "[" + string.Join(", ", System.Linq.Enumerable.Select(values, Number)) + "]";
            string Matrix(Matrix4x4 m)
            {
                var values = new float[16];
                for (int i = 0; i < 16; ++i) values[i] = m[i / 4, i % 4];
                return Numbers(values);
            }
            Field("sdk", Text(CasteliaNative.SdkCommit));
            Field("unity", Text(Application.unityVersion));
            Field("device", Text(SystemInfo.graphicsDeviceName));
            Field("shape", Text(ShapeName));
            Field("camera", Text(CameraName));
            Field("request", Request.ToString());
            Field("frame", Frame.ToString());
            Field("display", Text(Display.ToString()));
            Field("normals", Text(Normals.ToString()));
            Field("wireframe", Wireframe ? "true" : "false");
            Field("width", Width.ToString());
            Field("height", Height.ToString());
            Field("near", Number(NearPlane));
            Field("world", Matrix(World));
            Field("view", Matrix(View));
            Field("gpuProjection", Matrix(Projection));
            Field("fixed", $"[{Lod.FixedU}, {Lod.FixedV}]");
            Field("tolerancePixels", Number(Lod.Pixels));
            Field("criterion", Text(Lod.Criterion.ToString()));
            Field("normalDegrees", Number(Lod.NormalDegrees));
            Field("depthTolerance", Number(Lod.Depth));
            if (points == null) Field("pointsOmitted", Text(pointsOmitted ?? ""));
            else
            {
                var values = new float[3 * points.Length];
                for (int i = 0; i < values.Length; ++i) values[i] = points[i / 3][i % 3];
                Field("points", Numbers(values));
                if (weights != null) Field("weights", Numbers(weights));
            }
            Field("patches", Patches.ToString());
            Field("triangles", Triangles.ToString());
            Field("maxTriangles", MaxTriangles.ToString());
            Field("raised", $"[{RaisedU}, {RaisedV}]");
            Field("near_capped_failed", $"[{Near}, {Capped}, {RationalFailed}]");
            var pieces = new List<string>();
            for (int i = 0; i < Pieces.Count; ++i)
            {
                var p = Pieces[i];
                string errors = HasErrors(p) ? $"{Number(p.pixels)}, {(Lod.UsesNormal ? Number(p.normalDegrees) : "null")}, {(Lod.UsesDepth ? Number(p.depth) : "null")}" : "null, null, null";
                pieces.Add($"    {{\"id\": {i}, \"request\": [{p.requestU}, {p.requestV}], \"size\": [{p.sizeU}, {p.sizeV}], \"flags\": {(int)p.flags}, \"errors\": [{errors}]}}");
            }
            Field("pieces", "[\n" + string.Join(",\n", pieces) + "\n  ]", true);
            return s.Append('}').ToString();
        }
    }

    /// <summary>
    /// Measures one shape in one camera a few times per second. The GPU adds up its own decisions and the sums are read
    /// some frames later, so drawing never waits. Without a target nothing is computed, copied or read.
    /// </summary>
    public static class CasteliaStatistics
    {
        const float Interval = 0.15f, Timeout = 1;
        static readonly Dictionary<int, CasteliaMeasurement> pending = new Dictionary<int, CasteliaMeasurement>();
        static CasteliaShape shape;
        static Camera camera;
        static CasteliaMeasurement latest;
        static CasteliaLod lod;
        static int lastId, generation;
        static float requested = float.NegativeInfinity;

        /// <summary>Starts measuring, or stops with null. Results of another shape or camera are dropped.</summary>
        public static void SetTarget(CasteliaShape newShape, Camera newCamera)
        {
            if (!newShape || !newCamera) (newShape, newCamera) = (null, null);
            if (ReferenceEquals(shape, newShape) && ReferenceEquals(camera, newCamera)) return;
            (shape, camera) = (newShape, newCamera);
            Invalidate();
        }

        /// <summary>The newest result, or null while there is none for the current target, device and settings.</summary>
        public static CasteliaMeasurement Latest =>
            latest != null && latest.Shape && latest.Lod.Equals(CasteliaRendering.Lod) && generation == CasteliaNative.Generation ? latest : null;

        /// <summary>
        /// Drops the result and all requests under way; they are ignored if they still arrive. Call it once the camera has
        /// jumped or the shape was exchanged. Not meant for ordinary motion, where a result may lag a few frames.
        /// </summary>
        public static void Invalidate()
        {
            pending.Clear();
            latest = null;
            requested = float.NegativeInfinity;
        }

        // Called for every camera before its shapes are submitted.
        internal static void Update(Camera drawn, ref CasteliaNative.View view, List<(CasteliaShape shape, Matrix4x4 world)> visible)
        {
            if (!shape || drawn != camera) return;
            if (generation != CasteliaNative.Generation || !lod.Equals(view.lod))
            {
                (generation, lod) = (CasteliaNative.Generation, view.lod);
                Invalidate();
            }
            while (CasteliaNative.TakeMeasurement(out var m))
            {
                if (!pending.Remove(m.id, out var result)) continue;  // invalidated meanwhile
                result.Patches = m.patches;
                result.Triangles = m.triangles;
                (result.RaisedU, result.RaisedV) = (m.raisedU, m.raisedV);
                (result.Near, result.Capped, result.RationalFailed) = (m.nearby, m.capped, m.failed);
                result.Pieces = new ArraySegment<CasteliaPiece>(m.pieces, 0, m.listed);
                if (latest == null || latest.Request < result.Request) latest = result;
            }
            float now = Time.realtimeSinceStartup;
            if (now - requested < Interval) return;
            if (pending.Count >= 3)
            {
                if (now - requested > Timeout) pending.Clear();  // events that Unity never executed
                return;
            }
            requested = now;
            var next = new CasteliaMeasurement
            {
                Shape = shape, ShapeName = shape.name, CameraName = camera.name, Request = ++lastId, Frame = Time.frameCount,
                Display = CasteliaRendering.Display, Normals = CasteliaRendering.Normals, Wireframe = CasteliaRendering.ShowWireframe, Lod = view.lod,
                Width = (int)view.width, Height = (int)view.height, NearPlane = view.nearPlane,
                World = shape.transform.localToWorldMatrix, View = view.view, Projection = view.projection
            };
            next.Capture(shape);
            if (!visible.Exists(v => v.shape == shape))
            {
                pending.Clear();
                latest = next;  // zero patches
                return;
            }
            view.measuredShape = shape.Handle;
            view.measurement = lastId;
            pending.Add(lastId, next);
        }
    }
}
