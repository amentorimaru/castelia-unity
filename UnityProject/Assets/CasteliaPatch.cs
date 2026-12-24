using UnityEngine;

namespace Castelia
{
    [DisallowMultipleComponent]
    public sealed class CasteliaPatch : MonoBehaviour
    {
        [SerializeField, HideInInspector] Vector3[] points;
        public Vector3[] Points => points;

        public void Reset()
        {
            points = new Vector3[16];
            for (int u = 0; u < 4; ++u)
            for (int v = 0; v < 4; ++v)
            {
                float y = u == 1 ? 0.75f : u == 2 ? -0.45f : 0;
                points[4 * u + v] = new Vector3(u / 1.5f - 1, y, v / 1.5f - 1);
            }
        }
    }
}
