using System.Collections.Generic;
using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>
    /// Control points of one sample in the Game view: shows them, picks and drags one, and undoes one operation at a time.
    /// Works on the points of the author, never on the pieces of the decomposition or the vertices of the wireframe.
    /// </summary>
    public sealed class CasteliaPointEditor
    {
        const float Radius = 7, PickRadius = 16;
        static readonly Color free = new Color(0.55f, 0.85f, 1f), chosen = new Color(1f, 0.85f, 0.2f), before = Color.white;

        readonly Dictionary<CasteliaSample, Stack<CasteliaShapeState>> histories = new Dictionary<CasteliaSample, Stack<CasteliaShapeState>>();
        readonly Dictionary<CasteliaSample, int> selections = new Dictionary<CasteliaSample, int>();
        CasteliaSample sample;
        Texture2D disc, ring;
        int control;             // IMGUI control that owns the mouse while a point is dragged, or 0
        bool moved, changing;    // the drag has begun an operation; a slider is being dragged
        Plane plane;
        Vector3 pressedAt, pressedPoint;
        CasteliaShapeState previous;  // before the last operation
        int previousPoint = -1;

        public int Selected { get; private set; } = -1;
        public bool Dragging => control != 0;
        public bool CanUndo => sample && histories.TryGetValue(sample, out var h) && h.Count > 0;

        public void Attach(CasteliaSample next)
        {
            if (sample == next) return;
            Release();
            if (sample)
            {
                sample.Editing -= Remember;
                sample.Shape.Highlight = -1;
                selections[sample] = Selected;
            }
            sample = next;
            previous = null;
            Selected = !sample ? -1 : selections.TryGetValue(sample, out int known) ? known : sample.SuggestedPoint;
            if (sample) sample.Editing += Remember;
        }

        public void Dispose()
        {
            Attach(null);
            Object.Destroy(disc);
            Object.Destroy(ring);
        }

        /// <summary>Ends a drag, also when the mouse button was released where nobody could see it.</summary>
        public void Release()
        {
            if (control != 0 && GUIUtility.hotControl == control) GUIUtility.hotControl = 0;
            control = 0;
            moved = changing = false;
        }

        // Before every change by hand. All changes during one press of the mouse button are one operation.
        void Remember()
        {
            if (changing) return;
            changing = true;
            if (!histories.TryGetValue(sample, out var history)) histories[sample] = history = new Stack<CasteliaShapeState>();
            previous = new CasteliaShapeState(sample.Shape);
            previousPoint = control != 0 ? Selected : -1;
            history.Push(previous);
        }

        public void Undo()
        {
            if (!CanUndo) return;
            Release();
            sample.SetPlaying(false);
            histories[sample].Pop().Write(sample.Shape);
            sample.Edited = true;
            previous = null;
        }

        /// <summary>Back to the shape at the start. Can be undone like any other operation.</summary>
        public void Restart()
        {
            Release();
            if (sample.Undoable) sample.BeginEdit();
            sample.SetPlaying(false);
            sample.Restart();
            previous = null;
            changing = false;
        }

        /// <summary>What is known about the selected point, and its weight where the sample is about weights.</summary>
        public void Controls() => Controls(new DemoPanel());

        internal void Controls(DemoPanel ui)
        {
            var points = sample.Shape.EditablePoints;
            if (!sample.Editable || Selected < 0 || Selected >= points.Length) return;
            ui.Value($"{ui.T("制御点", "Point")}  {Selected}     {points[Selected]:0.00}");
            if (!sample.EditsWeight || sample.Shape.EditableWeights is not { } weights) return;
            float weight = weights[Selected];
            ui.Value($"{ui.T("重み", "Weight")}   {weight:0.00}");
            float value = GUILayout.HorizontalSlider(weight, 0.01f, 10);
            GUILayout.BeginHorizontal();
            if (ui.Button("1")) value = 1;
            if (ui.Button("6")) value = 6;
            GUILayout.EndHorizontal();
            if (value == weight) return;
            sample.BeginEdit();
            weights[Selected] = value;
            sample.Shape.MarkChanged();
        }

        /// <summary>Call once per IMGUI event before the camera handles it. blocked: the mouse is over the panel.</summary>
        public void OnGUI(Camera camera, bool show, bool blocked)
        {
            int id = GUIUtility.GetControlID("CasteliaPoints".GetHashCode(), FocusType.Passive);
            var points = sample.Shape.EditablePoints;
            var e = Event.current;
            // Another control, or nobody, owns the mouse now: the release went unnoticed.
            if (control != 0 && GUIUtility.hotControl != control) Release();
            if (changing && control == 0 && GUIUtility.hotControl == 0 && e.type == EventType.Repaint) changing = false;
            if (points == null) return;
            switch (e.GetTypeForControl(id))
            {
                case EventType.MouseDown when e.button == 0 && show && !blocked && sample.Editable && GUIUtility.hotControl == 0:
                    int hit = Pick(camera, points, e.mousePosition);
                    if (hit < 0) break;
                    sample.SetPlaying(false);  // in the form of this very moment
                    Selected = hit;
                    control = GUIUtility.hotControl = id;
                    moved = changing = false;
                    pressedPoint = sample.transform.TransformPoint(points[hit]);
                    plane = new Plane(camera.transform.forward, pressedPoint);
                    pressedAt = OnPlane(camera, e.mousePosition);
                    e.Use();
                    break;
                case EventType.MouseDrag when control == id:
                    var world = pressedPoint + OnPlane(camera, e.mousePosition) - pressedAt;  // the point keeps its offset to the cursor
                    if (!moved) sample.BeginEdit();
                    moved = true;
                    points[Selected] = sample.transform.InverseTransformPoint(world);
                    sample.Shape.MarkChanged();
                    e.Use();
                    break;
                case EventType.MouseUp when control == id:
                    Release();
                    e.Use();
                    break;
                case EventType.Repaint when show:
                    Draw(camera, points);
                    break;
            }
        }

        Vector3 OnPlane(Camera camera, Vector2 mouse)
        {
            var ray = camera.ScreenPointToRay(new Vector3(mouse.x, Screen.height - mouse.y));
            return plane.Raycast(ray, out float distance) ? ray.GetPoint(distance) : pressedAt;
        }

        // GUI position, and the depth in z.
        Vector3 Project(Camera camera, Vector3 local)
        {
            var p = camera.WorldToScreenPoint(sample.transform.TransformPoint(local));
            return new Vector3(p.x, Screen.height - p.y, p.z);
        }

        // Among the points under the cursor the one in front wins. Turn the camera to reach the others.
        int Pick(Camera camera, Vector3[] points, Vector2 mouse)
        {
            int best = -1;
            float nearest = float.PositiveInfinity;
            for (int i = 0; i < points.Length; ++i)
            {
                var p = Project(camera, points[i]);
                if (p.z <= camera.nearClipPlane || p.z >= nearest || Vector2.Distance(p, mouse) > PickRadius) continue;
                best = i;
                nearest = p.z;
            }
            return best;
        }

        void Draw(Camera camera, Vector3[] points)
        {
            if (!disc) (disc, ring) = (Circle(0), Circle(0.62f));
            var projected = new Vector3[points.Length];
            float first = float.PositiveInfinity, last = 0;
            for (int i = 0; i < points.Length; ++i)
            {
                projected[i] = Project(camera, points[i]);
                first = Mathf.Min(first, projected[i].z);
                last = Mathf.Max(last, projected[i].z);
            }
            if (previous != null && previousPoint >= 0)
            {
                var from = Project(camera, previous.Points[previousPoint]);
                var to = projected[previousPoint];
                if (from.z > camera.nearClipPlane && to.z > camera.nearClipPlane && Vector2.Distance(from, to) > 1)
                {
                    Line(from, to, before);
                    Stamp(ring, from, Radius, before);
                }
            }
            for (int i = 0; i < points.Length; ++i)
            {
                if (projected[i].z <= camera.nearClipPlane || !sample.Marked(i)) continue;
                bool selected = sample.Editable && i == Selected;
                var color = selected ? chosen : free;
                if (!selected) color.a = Mathf.Lerp(1, 0.35f, Mathf.InverseLerp(first, last, projected[i].z));  // farther = fainter
                Stamp(disc, projected[i], sample.MarkerRadius, color);
                // The selected point breathes until something has been changed, to show where to begin.
                if (selected) Stamp(ring, projected[i], sample.Edited || Dragging ? 13 : 14 + 3 * Mathf.Sin(5 * Time.unscaledTime), chosen);
            }
        }

        static void Stamp(Texture2D texture, Vector2 center, float radius, Color color) =>
            GUI.DrawTexture(new Rect(center.x - radius, center.y - radius, 2 * radius, 2 * radius), texture, ScaleMode.StretchToFill, true, 0, color, 0, 0);

        static void Line(Vector2 a, Vector2 b, Color color)
        {
            var matrix = GUI.matrix;
            GUIUtility.RotateAroundPivot(Mathf.Atan2(b.y - a.y, b.x - a.x) * Mathf.Rad2Deg, a);
            GUI.DrawTexture(new Rect(a.x, a.y - 1, Vector2.Distance(a, b), 2), Texture2D.whiteTexture, ScaleMode.StretchToFill, true, 0, color, 0, 0);
            GUI.matrix = matrix;
        }

        // White with a dark rim, readable on any surface color. hole: inner radius of a ring, 0 to 1.
        static Texture2D Circle(float hole)
        {
            const int size = 64;
            var texture = new Texture2D(size, size, TextureFormat.RGBA32, false) { hideFlags = HideFlags.HideAndDontSave };
            for (int y = 0; y < size; ++y)
            for (int x = 0; x < size; ++x)
            {
                float r = new Vector2(x + 0.5f - size / 2f, y + 0.5f - size / 2f).magnitude / (size / 2f);
                float alpha = Mathf.Clamp01((1 - r) * 12) * Mathf.Clamp01((r - hole) * 12 + (hole == 0 ? 1 : 0));
                float shade = hole == 0 ? Mathf.Clamp01((0.8f - r) * 10) : 1;
                texture.SetPixel(x, y, new Color(shade, shade, shade, alpha));
            }
            texture.Apply();
            return texture;
        }
    }
}
