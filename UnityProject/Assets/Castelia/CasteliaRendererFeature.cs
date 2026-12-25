using System;
using System.Collections.Generic;
using UnityEngine;
using UnityEngine.Rendering;
using UnityEngine.Rendering.RenderGraphModule;
using UnityEngine.Rendering.Universal;

namespace Castelia
{
    /// <summary>Same order as DISPLAY_* in surface.hlsl.</summary>
    public enum CasteliaDisplay { Shaded, Wireframe, ShadedWireframe, Subdivision, Normal, PatchId, Influence, Zebra }

    /// <summary>
    /// Where the normal of a pixel comes from. Shape, subdivision and depth are the same with both. Affects the shading,
    /// Normal and Zebra; the other displays do not evaluate anything per pixel.
    /// </summary>
    public enum CasteliaNormals
    {
        /// <summary>Of the vertices, from the partial derivatives there, interpolated over the triangle.</summary>
        Interpolated,
        /// <summary>From the partial derivatives of the Bezier piece at the interpolated parameters of the pixel.</summary>
        PerPixel
    }

    /// <summary>What to show. Shared by the Scene view and the Game view.</summary>
    public static class CasteliaRendering
    {
        public static CasteliaDisplay Display { get; set; }
        /// <summary>What every view and the demo start with. Interpolated stays available for comparison.</summary>
        public const CasteliaNormals DefaultNormals = CasteliaNormals.PerPixel;
        public static CasteliaNormals Normals { get; set; } = DefaultNormals;
        public static bool ShowControlNets { get; set; }
        /// <summary>Adds the wireframe to any filled display.</summary>
        public static bool ShowWireframe { get; set; }
        /// <summary>How finely surfaces are divided. For the Scene view, the Game view and the Inspector preview alike.</summary>
        public static CasteliaLod Lod { get; set; } = CasteliaLod.Default;
        /// <summary>Optional: return false to hide a shape from a camera.</summary>
        public static Func<CasteliaShape, Camera, bool> Filter { get; set; }
        public static Color WireColor { get; set; } = Color.white;
        /// <summary>Why nothing is drawn at all, or null. Problems of one shape are in CasteliaShape.Error.</summary>
        public static string Problem => CasteliaNative.Problem;
        /// <summary>Formats of the last camera target, for the record.</summary>
        public static string Target { get; internal set; } = "";

        static CasteliaNative.Item[] items = new CasteliaNative.Item[16];
        static bool submitted;
        static string logged;

        internal static CasteliaNative.Item Item(CasteliaShape shape, CasteliaDisplay display, Matrix4x4 world, bool linear) => new CasteliaNative.Item
        {
            shape = shape.Handle,
            display = (int)display,
            world = world,
            color = linear ? shape.Color.linear : shape.Color,
            wireColor = WireColor,
            overlay = ShowWireframe ? 1 : 0,
            normals = (int)Normals
        };

        /// <summary>The shapes that a camera shows, with their matrices. Surfaces and control nets both use this list.</summary>
        internal static void Collect(Camera camera, Plane[] frustum, List<(CasteliaShape shape, Matrix4x4 world)> visible)
        {
            visible.Clear();
            foreach (var shape in CasteliaShape.Active)
            {
                if ((camera.cullingMask & (1 << shape.gameObject.layer)) == 0) continue;
                if (StageFilter != null && !StageFilter(shape.gameObject, camera)) continue;
                if (Filter != null && !Filter(shape, camera)) continue;
                if (!shape.Synchronize()) continue;
                var world = shape.transform.localToWorldMatrix;
                if (GeometryUtility.TestPlanesAABB(frustum, WorldBounds(shape.LocalBounds, world))) visible.Add((shape, world));
            }
        }

        /// <summary>Hands the visible shapes to the plugin. Zero is returned when there is nothing to do.</summary>
        internal static IntPtr Submit(in CasteliaNative.View view, List<(CasteliaShape shape, Matrix4x4 world)> visible)
        {
            int count = 0;
            if (visible.Count > items.Length) Array.Resize(ref items, Mathf.Max(visible.Count, 2 * items.Length));
            foreach (var (shape, world) in visible) items[count++] = Item(shape, Display, world, true);
            ReportErrors();
            // One empty frame after the last shape lets the plugin release buffers.
            if (count == 0 && !submitted) return IntPtr.Zero;
            submitted = count > 0;
            return CasteliaNative.Submit(view, items, count);
        }

        internal static void ReportErrors()
        {
            var error = CasteliaNative.TakeError();
            if (error == null || error == logged) return;
            logged = error;
            Debug.LogWarning("Castelia: " + error);
        }

        /// <summary>Set by the Editor: in Prefab Mode a camera shows only the objects of its own stage.</summary>
        internal static Func<GameObject, Camera, bool> StageFilter;

        static Bounds WorldBounds(Bounds b, Matrix4x4 m)
        {
            Vector3 e = b.extents, extents = default;
            for (int r = 0; r < 3; ++r) extents[r] = Mathf.Abs(m[r, 0]) * e.x + Mathf.Abs(m[r, 1]) * e.y + Mathf.Abs(m[r, 2]) * e.z;
            return new Bounds(m.MultiplyPoint3x4(b.center), 2 * extents);
        }
    }

    /// <summary>Draws all active shapes of a Scene or Game camera after URP's opaque objects, into the same color and depth.</summary>
    [DisallowMultipleRendererFeature("Castelia Surfaces")]
    public sealed class CasteliaRendererFeature : ScriptableRendererFeature
    {
        SurfacePass pass;
        string reported;

        public override void Create() => pass = new SurfacePass
        {
            renderPassEvent = RenderPassEvent.AfterRenderingOpaques,
            // Always a render texture: known format, viewport at the origin, flipped projection.
            requiresIntermediateTexture = true
        };

        public override void AddRenderPasses(ScriptableRenderer renderer, ref RenderingData data)
        {
            var type = data.cameraData.cameraType;
            if (type != CameraType.Game && type != CameraType.SceneView) return;
            var problem = CasteliaRendering.Problem;
            if (problem == null) renderer.EnqueuePass(pass);
            else if (problem != reported) Debug.LogWarning("Castelia: " + problem);
            reported = problem;
        }

        protected override void Dispose(bool disposing) => pass?.Dispose();

        sealed class SurfacePass : ScriptableRenderPass
        {
            sealed class EventData
            {
                public IntPtr callback, token;
                public int id;
            }
            sealed class NetData
            {
                public Material material;
                public readonly List<(Mesh mesh, Matrix4x4 world)> nets = new List<(Mesh, Matrix4x4)>();
            }

            static readonly ProfilingSampler surfaces = new ProfilingSampler("Castelia surfaces");
            readonly Plane[] frustum = new Plane[6];
            readonly List<(CasteliaShape shape, Matrix4x4 world)> visible = new List<(CasteliaShape, Matrix4x4)>();
            Material netMaterial;
            string unsupported;

            public void Dispose()
            {
                CoreUtils.Destroy(netMaterial);
                netMaterial = null;
            }

            public override void RecordRenderGraph(RenderGraph graph, ContextContainer frame)
            {
                var camera = frame.Get<UniversalCameraData>();
                var resources = frame.Get<UniversalResourceData>();
                var color = graph.GetRenderTargetInfo(resources.activeColorTexture);
                var depth = graph.GetRenderTargetInfo(resources.activeDepthTexture);
                CasteliaRendering.Target = $"{color.format} / {depth.format} / MSAA {color.msaaSamples}x / {(SystemInfo.usesReversedZBuffer ? "reversed" : "normal")} Z";
                var view = new CasteliaNative.View
                {
                    view = camera.GetViewMatrix(),
                    projection = GL.GetGPUProjectionMatrix(camera.GetProjectionMatrix(), true),
                    width = color.width,
                    height = color.height,
                    nearPlane = camera.camera.nearClipPlane,
                    orthographic = camera.camera.orthographic ? 1 : 0,
                    colorFormat = CasteliaNative.Dxgi(color.format),
                    depthFormat = CasteliaNative.Dxgi(depth.format),
                    samples = color.msaaSamples,
                    reversedZ = SystemInfo.usesReversedZBuffer ? 1 : 0,
                    encodeGamma = QualitySettings.activeColorSpace == ColorSpace.Gamma ? 1 : 0
                };
                if (view.colorFormat == 0 || view.depthFormat == 0 || color.volumeDepth > 1)
                {
                    if (unsupported != CasteliaRendering.Target) Debug.LogWarning("Castelia: 未対応の描画先です: " + CasteliaRendering.Target);
                    unsupported = CasteliaRendering.Target;
                    return;
                }
                view.lod = CasteliaRendering.Lod;
                SetLight(ref view, frame.Get<UniversalLightData>());
                GeometryUtility.CalculateFrustumPlanes(camera.camera, frustum);
                CasteliaRendering.Collect(camera.camera, frustum, visible);
                CasteliaStatistics.Update(camera.camera, ref view, visible);
                var token = CasteliaRendering.Submit(view, visible);
                if (token != IntPtr.Zero)
                {
                    // Dispatches and barriers are not allowed inside a render pass, hence two events.
                    using (var builder = graph.AddUnsafePass<EventData>("Castelia LOD", out var data))
                    {
                        (data.callback, data.id) = CasteliaNative.Prepare;
                        data.token = token;
                        builder.AllowPassCulling(false);
                        builder.SetRenderFunc(static (EventData d, UnsafeGraphContext c) => c.cmd.IssuePluginEventAndData(d.callback, d.id, d.token));
                    }
                    var drawTimer = CasteliaStatistics.TimerFor(view.measurement) ?? surfaces;
                    using (var builder = graph.AddRasterRenderPass<EventData>("Castelia surfaces", out var data, drawTimer))
                    {
                        (data.callback, data.id) = CasteliaNative.Draw;
                        data.token = token;
                        builder.SetRenderAttachment(resources.activeColorTexture, 0, AccessFlags.ReadWrite);
                        builder.SetRenderAttachmentDepth(resources.activeDepthTexture, AccessFlags.ReadWrite);
                        builder.AllowPassCulling(false);
                        builder.SetRenderFunc(static (EventData d, RasterGraphContext c) => c.cmd.IssuePluginEventAndData(d.callback, d.id, d.token));
                    }
                    using (var builder = graph.AddUnsafePass<EventData>("Castelia restore", out var data))
                    {
                        (data.callback, data.id) = CasteliaNative.Restore;
                        builder.AllowPassCulling(false);
                        builder.SetRenderFunc(static (EventData d, UnsafeGraphContext c) => c.cmd.IssuePluginEventAndData(d.callback, d.id, IntPtr.Zero));
                    }
                }
                if (CasteliaRendering.ShowControlNets) DrawControlNets(graph, resources);
            }

            void DrawControlNets(RenderGraph graph, UniversalResourceData resources)
            {
                if (!netMaterial)
                {
                    var shader = Shader.Find("Hidden/Castelia/ControlNet");
                    if (!shader) return;
                    netMaterial = CoreUtils.CreateEngineMaterial(shader);
                }
                using var builder = graph.AddRasterRenderPass<NetData>("Castelia control nets", out var data);
                data.material = netMaterial;
                data.nets.Clear();  // pass data is reused by the graph
                foreach (var (shape, world) in visible)
                    if (shape.ControlNet() is { } net) data.nets.Add((net, world));
                builder.SetRenderAttachment(resources.activeColorTexture, 0, AccessFlags.ReadWrite);
                builder.SetRenderAttachmentDepth(resources.activeDepthTexture, AccessFlags.Read);
                builder.AllowPassCulling(false);
                builder.SetRenderFunc(static (NetData d, RasterGraphContext c) =>
                {
                    foreach (var (mesh, world) in d.nets) c.cmd.DrawMesh(mesh, world, d.material);
                });
            }

            static void SetLight(ref CasteliaNative.View view, UniversalLightData lights)
            {
                view.lightDirection = new Vector3(-0.4f, 0.8f, -0.45f).normalized;  // without a main light
                view.lightColor = Vector3.one;
                if (lights.mainLightIndex >= 0)
                {
                    var light = lights.visibleLights[lights.mainLightIndex];
                    view.lightDirection = -light.localToWorldMatrix.GetColumn(2);
                    view.lightColor = (Vector4)light.finalColor;
                }
                if (RenderSettings.ambientMode == AmbientMode.Skybox)
                {
                    var probe = RenderSettings.ambientProbe;
                    view.ambient = new Vector3(probe[0, 0], probe[1, 0], probe[2, 0]);  // constant term
                }
                else view.ambient = (Vector4)RenderSettings.ambientLight.linear;
            }
        }
    }
}
