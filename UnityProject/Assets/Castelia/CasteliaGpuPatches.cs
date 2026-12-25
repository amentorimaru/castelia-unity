using System;
using UnityEngine;

namespace Castelia
{
    /// <summary>
    /// A grid of bicubic Bezier patches whose control points live in a GPU buffer. A compute shader writes 16 float4 per
    /// patch; the plugin copies them on the GPU and nothing is read back.
    /// </summary>
    [AddComponentMenu("")]  // needs a component that writes the buffer, see the GPU wave sample
    public sealed class CasteliaGpuPatches : CasteliaShape
    {
        [SerializeField, Range(1, 64)] int patchesU = 8, patchesV = 8;
        [SerializeField] bool rational;
        [SerializeField] Bounds bounds = new Bounds(Vector3.zero, new Vector3(2, 1, 2));
        // Pointers are kept once this many updates in a row have seen the same one.
        const int StableUpdates = 4;
        GraphicsBuffer buffer;
        int generation;  // of the device that owns the buffer
        IntPtr pointer;
        int unchanged;
        (int, int) seamGrid;

        public int PatchesU => patchesU;
        public int PatchesV => patchesV;

        /// <summary>
        /// StructuredBuffer of float4: control point (u, v) of patch (pu, pv) is [16 * (PatchesV * pu + pv) + 4 * u + v].
        /// Non-rational: (x, y, z, 1). Rational: (w x, w y, w z, w) with w in [1e-12, 1]; write all four together.
        /// Call MarkChanged() after dispatching. Write it on the GPU only: SetData may replace the native resource, whose
        /// pointer is kept here. A new, empty buffer is returned after the size or the graphics device has changed.
        /// </summary>
        public GraphicsBuffer Buffer
        {
            get
            {
                int count = 16 * patchesU * patchesV;
                if (Usable && buffer.count == count) return buffer;
                Release();
                generation = CasteliaNative.Generation;
                buffer = new GraphicsBuffer(GraphicsBuffer.Target.Structured, count, 16) { name = "Castelia control points" };
                return buffer;
            }
        }

        bool Usable => buffer != null && buffer.IsValid() && generation == CasteliaNative.Generation;

        void Release()
        {
            buffer?.Dispose();  // the plugin keeps its own reference while a frame uses it
            buffer = null;
            pointer = IntPtr.Zero;
            unchanged = 0;
        }

        // GetNativeBufferPtr waits for the render thread, so it is not called on every frame of an animation.
        IntPtr Pointer()
        {
            if (unchanged >= StableUpdates) return pointer;
            var now = buffer.GetNativeBufferPtr();
            unchanged = now != IntPtr.Zero && now == pointer ? unchanged + 1 : 0;
            return pointer = now;
        }

        public void Define(int patchesU, int patchesV, bool rational, Bounds bounds)
        {
            this.patchesU = patchesU;
            this.patchesV = patchesV;
            this.rational = rational;
            this.bounds = bounds;
            MarkChanged();
        }

        protected override void Describe(CasteliaDescription d)
        {
            if (!Usable || buffer.count != 16 * patchesU * patchesV) throw new InvalidOperationException("制御点を書き込む Compute Shader がまだ実行されていません。");
            d.PatchCount = patchesU * patchesV;
            if (seamGrid != (patchesU, patchesV)) d.Seams = CasteliaGrid.Seams(patchesU, patchesV);
            seamGrid = (patchesU, patchesV);
            d.GpuPoints = buffer;
            d.GpuPointer = Pointer();
            d.GpuRational = rational;
            d.Bounds = bounds;
        }

        protected override void OnDisable()
        {
            base.OnDisable();
            Release();
        }
    }
}
