using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>A wave whose control points are written by a compute shader. C# never sees them.</summary>
    [ExecuteAlways, RequireComponent(typeof(CasteliaGpuPatches))]
    public sealed class GpuWaveSample : CasteliaSample
    {
        [SerializeField] ComputeShader compute;
        [SerializeField] float amplitude = 0.16f;
        CasteliaGpuPatches patches;
        GraphicsBuffer written;

        CasteliaGpuPatches Patches => patches ? patches : patches = GetComponent<CasteliaGpuPatches>();

        internal override string ButtonName(bool english) => "GPU";
        internal override bool IsWave => true;
        internal override string Tip(bool english) => english
            ? "A compute shader updates the points. The GPU subdivides and draws 256 patches. Points stay on the GPU."
            : "Compute Shader が制御点を更新。GPU が 256 片を分割・描画します。制御点の表示と編集はできません。";

        /// <summary>Called once when the Prefab is made.</summary>
        public void Build(ComputeShader compute)
        {
            this.compute = compute;
            Patches.Define(16, 16, false, new Bounds(Vector3.zero, new Vector3(2, 1.4f, 2)));
        }

        void OnEnable() => Refresh();

        protected override void Update()
        {
            base.Update();
            Refresh();
        }

        // A new buffer (first use, reload, changed size) is empty, also outside Play mode.
        void Refresh()
        {
            if (compute && Patches.isActiveAndEnabled && written != Patches.Buffer) Apply(0);
        }

        protected override void Restore() => Apply(0);

        protected override void Apply(float time)
        {
            if (!compute || !SystemInfo.supportsComputeShaders) return;
            written = Patches.Buffer;
            compute.SetBuffer(0, "ControlPoints", written);
            compute.SetInt("PatchesU", Patches.PatchesU);
            compute.SetInt("PatchesV", Patches.PatchesV);
            compute.SetFloat("Amplitude", amplitude);
            compute.SetFloat("Phase", time);
            compute.Dispatch(0, (Patches.PatchesU + 7) / 8, (Patches.PatchesV + 7) / 8, 1);
            Patches.MarkChanged();
        }
    }
}
