using UnityEditor;
using UnityEditor.SceneManagement;
using UnityEngine;

namespace Castelia
{
    /// <summary>Editor services for the runtime: Unity does not notice control points changed from code, so the views are repainted here.</summary>
    static class CasteliaRepaint
    {
        static int seen;

        [InitializeOnLoadMethod]
        static void Initialize()
        {
            CasteliaRendering.StageFilter = StageUtility.IsGameObjectRenderedByCamera;
            EditorApplication.update += Update;
        }

        static void Update()
        {
            if (seen == CasteliaShape.Revision) return;
            seen = CasteliaShape.Revision;
            SceneView.RepaintAll();
            if (!Application.isPlaying) EditorApplication.QueuePlayerLoopUpdate();
        }
    }
}
