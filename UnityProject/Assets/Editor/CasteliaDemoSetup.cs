using System.IO;
using Castelia.Samples;
using UnityEditor;
using UnityEditor.SceneManagement;
using UnityEngine;
using UnityEngine.Rendering;
using UnityEngine.Rendering.Universal;

namespace Castelia
{
    /// <summary>
    /// Creates the URP assets, one Prefab per sample and the demo scene through the Editor API.
    /// Runs once when the project has neither a render pipeline nor any of these assets; also in the Castelia menu.
    /// </summary>
    static class CasteliaDemoSetup
    {
        const string Settings = "Assets/Settings", Samples = "Assets/Samples", ScenePath = Samples + "/CasteliaDemo.unity";
        const string RendererPath = Settings + "/CasteliaRenderer.asset", PipelinePath = Settings + "/CasteliaURP.asset";

        static string PrefabPath(string sample) => $"{Samples}/{sample}/{sample}.prefab";

        // Anything that CreateScene() would overwrite.
        static bool DemoExists()
        {
            if (File.Exists(ScenePath) || File.Exists(Samples + "/Common/Occluder.mat")) return true;
            foreach (var name in new[] { "BezierPatch", "NurbsWeight", "Cylinder", "CpuWave", "GpuWave", "Sphere" })
                if (File.Exists(PrefabPath(name))) return true;
            return false;
        }

        [InitializeOnLoadMethod]
        static void FirstOpen() => EditorApplication.delayCall += () =>
        {
            if (EditorApplication.isPlayingOrWillChangePlaymode || GraphicsSettings.defaultRenderPipeline || DemoExists() ||
                File.Exists(RendererPath) || File.Exists(PipelinePath)) return;
            SetUp();
        };

        [MenuItem("Castelia/Set Up Demo")]
        static void SetUp()
        {
            if (DemoExists() && !Application.isBatchMode &&
                !EditorUtility.DisplayDialog("Castelia", "サンプルの Prefab とデモ Scene を作り直します。これらへの変更は失われます。", "作り直す", "中止")) return;
            if (!EditorSceneManager.SaveCurrentModifiedScenesIfUserWantsTo()) return;
            SetUpPipeline();
            CreateScene();
            AssetDatabase.SaveAssets();
            Debug.Log("Castelia: " + ScenePath + " を作成しました。");
        }

        [MenuItem("Castelia/Open Demo Scene")]
        static void Open()
        {
            if (!File.Exists(ScenePath)) SetUp();
            else if (EditorSceneManager.SaveCurrentModifiedScenesIfUserWantsTo()) EditorSceneManager.OpenScene(ScenePath);
        }

        static void SetUpPipeline()
        {
            Directory.CreateDirectory(Settings);
            AssetDatabase.Refresh();
            // Keeps an existing URP asset and only adds the feature to its default renderer.
            var pipeline = GraphicsSettings.defaultRenderPipeline as UniversalRenderPipelineAsset;
            if (!pipeline)
            {
                // Assets of an earlier setup are assigned again as they are.
                pipeline = AssetDatabase.LoadAssetAtPath<UniversalRenderPipelineAsset>(PipelinePath);
                if (!pipeline)
                {
                    var data = AssetDatabase.LoadAssetAtPath<UniversalRendererData>(RendererPath);
                    if (!data)
                    {
                        data = ScriptableObject.CreateInstance<UniversalRendererData>();
                        AssetDatabase.CreateAsset(data, RendererPath);
                        data.postProcessData = AssetDatabase.LoadAssetAtPath<PostProcessData>(UniversalRenderPipelineAsset.packagePath + "/Runtime/Data/PostProcessData.asset");
                        ResourceReloader.ReloadAllNullIn(data, UniversalRenderPipelineAsset.packagePath);
                    }
                    pipeline = UniversalRenderPipelineAsset.Create(data);
                    pipeline.msaaSampleCount = 4;
                    AssetDatabase.CreateAsset(pipeline, PipelinePath);
                }
                GraphicsSettings.defaultRenderPipeline = pipeline;
                int quality = QualitySettings.GetQualityLevel();
                for (int i = 0; i < QualitySettings.names.Length; ++i)
                {
                    QualitySettings.SetQualityLevel(i, false);
                    QualitySettings.renderPipeline = pipeline;
                }
                QualitySettings.SetQualityLevel(quality, false);
                PlayerSettings.colorSpace = ColorSpace.Linear;
                PlayerSettings.SetUseDefaultGraphicsAPIs(BuildTarget.StandaloneWindows64, false);
                PlayerSettings.SetGraphicsAPIs(BuildTarget.StandaloneWindows64, new[] { GraphicsDeviceType.Direct3D12 });
            }
            foreach (var renderer in pipeline.rendererDataList)
            {
                if (!renderer || renderer.TryGetRendererFeature(out CasteliaRendererFeature _)) continue;
                var feature = ScriptableObject.CreateInstance<CasteliaRendererFeature>();
                feature.name = "Castelia Surfaces";
                AssetDatabase.AddObjectToAsset(feature, renderer);
                renderer.rendererFeatures.Add(feature);
                renderer.SetDirty();
                EditorUtility.SetDirty(renderer);
            }
            AssetDatabase.SaveAssets();
        }

        static void CreateScene()
        {
            var scene = EditorSceneManager.NewScene(NewSceneSetup.EmptyScene, NewSceneMode.Single);
            RenderSettings.ambientMode = AmbientMode.Flat;
            RenderSettings.ambientLight = new Color(0.45f, 0.48f, 0.55f);
            RenderSettings.skybox = null;

            var light = new GameObject("Directional Light").AddComponent<Light>();
            light.type = LightType.Directional;
            light.intensity = 1.1f;
            light.transform.rotation = Quaternion.Euler(50, 30, 0);

            var samples = new CasteliaSample[6];
            var bezier = NewSample<CasteliaPatch, BezierPatchSample>("BezierPatch", out var bezierShape, "双三次 Bézier（C# で更新）",
                "停止し、Scene View で制御点をドラッグすると形が変わります。再生すると内側の 4 点が動きます。");
            bezierShape.Color = new Color(0.25f, 0.6f, 0.95f);
            samples[0] = SaveSample(bezier, 0);

            var nurbs = NewSample<CasteliaPatch, NurbsWeightSample>("NurbsWeight", out var nurbsShape, "双二次 NURBS（重みだけを変更）",
                "制御点は動かず、点 (1, 1) の重みだけが 1〜6 で変わります。面がその点に引き寄せられます。");
            nurbsShape.Surface = CasteliaPatch.SurfaceKind.QuadraticNurbs;
            nurbsShape.Color = new Color(0.95f, 0.55f, 0.2f);
            nurbs.AddSimple();
            samples[1] = SaveSample(nurbs, 1);

            var cylinder = NewSample<CasteliaPatchNet, CylinderSample>("Cylinder", out var cylinderShape, "円筒（有理 Bézier 4 枚）",
                "重み √2/2 で断面が真円になります。1 に近づけると角へ膨らみ、戻すと円に戻ります。");
            cylinder.Build();
            cylinderShape.Color = new Color(0.45f, 0.8f, 0.45f);
            samples[2] = SaveSample(cylinder, 2);

            var cpu = NewSample<CasteliaPatchNet, CpuWaveSample>("CpuWave", out var cpuShape, "波面 6 × 6 枚（C# で更新）",
                "「分割数」や「線画」を選び、近景と遠景を切り替えると分割の変化が見えます。");
            cpu.Build();
            cpuShape.Color = new Color(0.3f, 0.75f, 0.8f);
            samples[3] = SaveSample(cpu, 3);

            var gpu = NewSample<CasteliaGpuPatches, GpuWaveSample>("GpuWave", out var gpuShape, "波面 16 × 16 枚（Compute Shader で更新）",
                "制御点は GPU 上だけにあり、CPU へ読み戻しません。操作は CPU 版と同じです。");
            gpu.Build(AssetDatabase.LoadAssetAtPath<ComputeShader>(Samples + "/GpuWave/GpuWave.compute"));
            gpuShape.Color = new Color(0.7f, 0.5f, 0.95f);
            samples[4] = SaveSample(gpu, 4);
            samples[5] = NewSphere();

            // An ordinary URP object to show the common depth buffer.
            var material = new Material(Shader.Find("Universal Render Pipeline/Lit")) { color = new Color(0.8f, 0.8f, 0.8f) };
            AssetDatabase.CreateAsset(material, Samples + "/Common/Occluder.mat");
            var cube = new GameObject("Occluder", typeof(MeshFilter), typeof(MeshRenderer));
            cube.GetComponent<MeshFilter>().sharedMesh = Resources.GetBuiltinResource<Mesh>("Cube.fbx");
            cube.GetComponent<MeshRenderer>().sharedMaterial = material;
            cube.transform.localScale = 0.6f * Vector3.one;

            var camera = new GameObject("Main Camera", typeof(Camera)) { tag = "MainCamera" }.GetComponent<Camera>();
            camera.clearFlags = CameraClearFlags.SolidColor;
            camera.backgroundColor = new Color(0.07f, 0.08f, 0.1f);
            camera.nearClipPlane = 0.05f;
            camera.gameObject.AddComponent<CasteliaDemo>().Define(samples, cube.transform);
            EditorSceneManager.SaveScene(scene, ScenePath);
        }

        static CasteliaSample NewSphere()
        {
            var sphere = NewSample<CasteliaPatchNet, SphereSample>("Sphere", out var shape, "球（有理 Bézier 8 枚）",
                "制御点は立方体の表面に並びます。重みだけで球になり、等しくすると外へ膨らみます。");
            sphere.Build();
            sphere.SetPlaying(false);
            shape.Color = new Color(0.35f, 0.55f, 0.9f);
            return SaveSample(sphere, 5);
        }

        /// <summary>Adds what is missing in a demo from before: the 3 x 3 NURBS and the sphere. Keeps everything else.</summary>
        [MenuItem("Castelia/Add Missing Samples")]
        static void AddMissing()
        {
            if (!File.Exists(ScenePath) || !EditorSceneManager.SaveCurrentModifiedScenesIfUserWantsTo()) return;
            string path = PrefabPath("NurbsWeight");
            if (File.Exists(path))
            {
                var root = PrefabUtility.LoadPrefabContents(path);
                var nurbs = root.GetComponent<NurbsWeightSample>();
                if (nurbs && nurbs.Active == nurbs)
                {
                    nurbs.AddSimple();
                    PrefabUtility.SaveAsPrefabAsset(root, path);
                }
                PrefabUtility.UnloadPrefabContents(root);
            }
            var scene = EditorSceneManager.OpenScene(ScenePath);
            var demo = Object.FindFirstObjectByType<CasteliaDemo>();
            if (!demo || Object.FindFirstObjectByType<SphereSample>()) return;
            CasteliaSample sphere;
            var prefab = AssetDatabase.LoadAssetAtPath<GameObject>(PrefabPath("Sphere"));
            if (prefab)
            {
                var o = (GameObject)PrefabUtility.InstantiatePrefab(prefab, scene);
                o.transform.position = Place(5);
                sphere = o.GetComponent<CasteliaSample>();
            }
            else sphere = NewSphere();
            var serialized = new SerializedObject(demo);
            var samples = serialized.FindProperty("samples");
            samples.arraySize++;
            samples.GetArrayElementAtIndex(samples.arraySize - 1).objectReferenceValue = sphere;
            serialized.ApplyModifiedPropertiesWithoutUndo();
            EditorSceneManager.SaveScene(scene);
            AssetDatabase.SaveAssets();
        }

        static Vector3 Place(int place) => new Vector3(6 * place, 0, 0);

        static TSample NewSample<TShape, TSample>(string name, out TShape shape, string title, string instructions)
            where TShape : CasteliaShape where TSample : CasteliaSample
        {
            var o = new GameObject(name);
            shape = o.AddComponent<TShape>();
            var sample = o.AddComponent<TSample>();
            sample.Describe(title, instructions);
            return sample;
        }

        static CasteliaSample SaveSample(CasteliaSample sample, int place)
        {
            var o = sample.gameObject;
            Directory.CreateDirectory(Path.GetDirectoryName(PrefabPath(o.name)));
            PrefabUtility.SaveAsPrefabAssetAndConnect(o, PrefabPath(o.name), InteractionMode.AutomatedAction);
            o.transform.position = Place(place);
            return sample;
        }
    }
}
