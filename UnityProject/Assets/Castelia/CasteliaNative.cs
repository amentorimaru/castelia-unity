using System;
using System.Runtime.InteropServices;
using System.Text;
using UnityEngine;
using UnityEngine.Experimental.Rendering;
using UnityEngine.Rendering;

[assembly: System.Runtime.CompilerServices.InternalsVisibleTo("Assembly-CSharp-Editor")]

namespace Castelia
{
    /// <summary>Functions and blittable structures of CasteliaUnity.dll. Keep in sync with surface.hpp and plugin.cpp.</summary>
    static class CasteliaNative
    {
        const string Dll = "CasteliaUnity";

        [StructLayout(LayoutKind.Sequential)]
        public struct View
        {
            public Matrix4x4 view, projection;
            public float width, height, nearPlane;
            public int orthographic;
            public int colorFormat, depthFormat;
            public int samples;
            public int reversedZ;
            public int encodeGamma;
            public Vector3 lightDirection, lightColor, ambient;
            public CasteliaLod lod;
            public int measuredShape, measurement;  // 0 = nothing is measured
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct Item
        {
            public int shape;
            public int display;
            public Matrix4x4 world;
            public Vector4 color, wireColor;
            public int overlay, normals;
        }

        [StructLayout(LayoutKind.Sequential)]
        public struct Measurement
        {
            public int id, shape;
            public int patches, triangles, raisedU, raisedV, nearby, capped, failed, listed;
            [MarshalAs(UnmanagedType.ByValArray, SizeConst = 16)] public CasteliaPiece[] pieces;
        }

        [DllImport(Dll)] static extern int CasteliaStatus();
        [DllImport(Dll)] static extern int CasteliaGeneration();
        [DllImport(Dll)] static extern void CasteliaEvents(out IntPtr callback, out int prepare, out int draw, out int restore);
        [DllImport(Dll)] static extern int CasteliaTakeError([Out] byte[] text, int capacity);
        [DllImport(Dll)] static extern int CasteliaShapeCreate();
        [DllImport(Dll)] static extern void CasteliaShapeDestroy(int shape);
        [DllImport(Dll)]
        static extern int CasteliaShapeUpdate(int shape, int degreeU, int degreeV, int countU, int countV, int patchCount,
            [In] Vector3[] points, int pointFloats, [In] float[] weights, int weightCount, [In] float[] influence, int influenceCount, [In] double[] knotsU, int knotCountU,
            [In] double[] knotsV, int knotCountV, [In] CasteliaSeam[] seams, int seamCount, IntPtr gpuPoints, int gpuRational,
            [Out] byte[] error, int capacity);
        [DllImport(Dll)] static extern IntPtr CasteliaSubmit(in View view, [In] Item[] items, int count);

        [DllImport(Dll)] static extern int CasteliaTakeMeasurement(out Measurement measurement);
        [DllImport(Dll)] static extern int CasteliaSdkCommit([Out] byte[] text, int capacity);

        static readonly byte[] text = new byte[512];
        static bool missing;
        static string missingReason, rendererReason;
        static IntPtr callback;
        static int prepareEvent, drawEvent, restoreEvent;

        /// <summary>Why nothing can be drawn, or null. Never throws.</summary>
        public static string Problem
        {
            get
            {
                if (SystemInfo.graphicsDeviceType != GraphicsDeviceType.Direct3D12)
                    return $"Castelia は D3D12 でのみ描画します（現在: {SystemInfo.graphicsDeviceType}）。Windows の Editor を -force-d3d12 で起動してください。";
                if (missing) return missingReason;
                try
                {
                    int status = CasteliaStatus();
                    if (status == 0)
                    {
                        if (callback == IntPtr.Zero) CasteliaEvents(out callback, out prepareEvent, out drawEvent, out restoreEvent);
                        rendererReason = null;
                    }
                    return status switch
                    {
                        0 => null,
                        -1 => "CasteliaUnity.dll が初期化されていません。Editor を再起動してください。",
                        -2 => "CasteliaUnity.dll は D3D12 以外のデバイスで読み込まれました。Editor を -force-d3d12 で再起動してください。",
                        -3 => "Unity の D3D12 プラグイン API v8 が見つかりません。Unity 6000.0.62f1 を使用してください。",
                        _ => rendererReason ??= "D3D12 レンダラーを初期化できません（WaveOps 対応 GPU が必要です）: " + TakeError()
                    };
                }
                catch (Exception e) when (e is DllNotFoundException || e is EntryPointNotFoundException || e is BadImageFormatException)
                {
                    missing = true;  // checked again after the next domain reload
                    missingReason = e is DllNotFoundException
                        ? "CasteliaUnity.dll を読み込めません。リポジトリ直下で build.cmake を実行してください。"
                        : "CasteliaUnity.dll の版が C# と一致しません。Editor を閉じて build.cmake を実行してください。";
                    return missingReason;
                }
            }
        }

        /// <summary>
        /// Changes when the graphics device was initialized again: shape handles and buffer pointers from before are
        /// invalid. Zero while there is no device to draw with.
        /// </summary>
        public static int Generation => Problem == null ? CasteliaGeneration() : 0;

        public static int Create() => CasteliaShapeCreate();
        public static void Destroy(int shape) => CasteliaShapeDestroy(shape);

        /// <summary>Copies the description. Returns null or the reason why the shape cannot be drawn.</summary>
        public static string Update(int shape, CasteliaDescription d)
        {
            bool gpu = d.GpuPoints != null;
            // Slow: waits for the render thread. Still the default, because Unity may replace the resource behind a
            // buffer whenever its data is set from C#.
            var pointer = !gpu ? IntPtr.Zero : d.GpuPointer != IntPtr.Zero ? d.GpuPointer : d.GpuPoints.GetNativeBufferPtr();
            if (gpu && pointer == IntPtr.Zero) return "GPU バッファがまだ作成されていません。";
            int ok = CasteliaShapeUpdate(shape, d.DegreeU, d.DegreeV, d.CountU, d.CountV, d.PatchCount,
                gpu ? null : d.Points, gpu || d.Points == null ? 0 : 3 * d.Points.Length,
                gpu ? null : d.Weights, gpu || d.Weights == null ? 0 : d.Weights.Length,
                gpu ? null : d.Influence, gpu || d.Influence == null ? 0 : d.Influence.Length,
                d.KnotsU, d.KnotsU?.Length ?? 0, d.KnotsV, d.KnotsV?.Length ?? 0, d.Seams, d.Seams?.Length ?? 0,
                pointer, d.GpuRational ? 1 : 0, text, text.Length);
            return ok != 0 ? null : Text(Array.IndexOf(text, (byte)0));
        }

        /// <summary>Last error of the render thread, or null.</summary>
        public static string TakeError()
        {
            int n = CasteliaTakeError(text, text.Length);
            return n > 0 ? Text(n) : null;
        }

        /// <summary>The oldest finished measurement. Never waits for the GPU.</summary>
        public static bool TakeMeasurement(out Measurement m) => CasteliaTakeMeasurement(out m) != 0;

        public static string SdkCommit => Text(CasteliaSdkCommit(text, text.Length));

        public static IntPtr Submit(in View view, Item[] items, int count) => CasteliaSubmit(in view, items, count);

        // Prepare runs outside a render pass, Draw inside one. Restore has to follow Draw, outside again: without it Unity
        // may go on with the plugin's root signature and crash (see deviceEvent in plugin.cpp).
        public static (IntPtr callback, int id) Prepare => (callback, prepareEvent);
        public static (IntPtr callback, int id) Draw => (callback, drawEvent);
        public static (IntPtr callback, int id) Restore => (callback, restoreEvent);

        static string Text(int length) => Encoding.UTF8.GetString(text, 0, Mathf.Max(length, 0));

        /// <summary>DXGI_FORMAT of a render target, or 0 if it is not supported.</summary>
        public static int Dxgi(GraphicsFormat format) => format switch
        {
            GraphicsFormat.R16G16B16A16_SFloat => 10,
            GraphicsFormat.D32_SFloat_S8_UInt => 20,
            GraphicsFormat.A2B10G10R10_UNormPack32 => 24,
            GraphicsFormat.B10G11R11_UFloatPack32 => 26,
            GraphicsFormat.R8G8B8A8_UNorm => 28,
            GraphicsFormat.R8G8B8A8_SRGB => 29,
            GraphicsFormat.D32_SFloat => 40,
            GraphicsFormat.D24_UNorm_S8_UInt => 45,
            GraphicsFormat.D16_UNorm => 55,
            GraphicsFormat.B8G8R8A8_UNorm => 87,
            GraphicsFormat.B8G8R8A8_SRGB => 91,
            _ => 0
        };
    }
}
