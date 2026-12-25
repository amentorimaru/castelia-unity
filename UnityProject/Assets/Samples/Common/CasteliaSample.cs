using System;
using UnityEngine;

namespace Castelia.Samples
{
    /// <summary>Positions and weights of a shape at one moment.</summary>
    public sealed class CasteliaShapeState
    {
        readonly Vector3[] points;
        readonly float[] weights;
        public Vector3[] Points => points;

        public CasteliaShapeState(CasteliaShape shape)
        {
            points = (Vector3[])shape.EditablePoints.Clone();
            weights = (float[])shape.EditableWeights?.Clone();
        }

        public void Write(CasteliaShape shape)
        {
            points.CopyTo(shape.EditablePoints, 0);
            weights?.CopyTo(shape.EditableWeights, 0);
            shape.MarkChanged();
        }
    }

    /// <summary>Playback shared by the samples. A sample only writes control points or weights in Apply().</summary>
    public abstract class CasteliaSample : MonoBehaviour
    {
        [SerializeField] string title;
        [SerializeField, TextArea] string instructions;
        [SerializeField] bool playing = true;
        [SerializeField, Range(0, 3)] float speed = 1;
        float time;
        CasteliaShape shape;
        CasteliaShapeState initial;

        public string Title => title;
        public string Instructions => instructions;
        public bool Playing => playing;
        public CasteliaShape Shape => shape ? shape : shape = GetComponent<CasteliaShape>();

        /// <summary>What to try next in the Game view, in one or two sentences.</summary>
        public virtual string Hint => Tip(false);
        internal virtual string ButtonName(bool english) => Title;
        internal virtual string Tip(bool english) => Instructions;
        internal virtual string EditedWeightHint => null;
        /// <summary>Whether single points can be dragged in the Game view.</summary>
        public virtual bool Editable => false;
        /// <summary>Whether the sample has changes by hand that can be undone.</summary>
        public virtual bool Undoable => Editable;
        /// <summary>
        /// Whether positions and weights depend on each other, so that the Inspector and the Scene view must not change single ones.
        /// </summary>
        internal virtual bool FixedPoints => false;
        /// <summary>Waves have a row of their own in the panel.</summary>
        internal virtual bool IsWave => false;
        /// <summary>The sample itself, or the one of its settings that is chosen.</summary>
        internal virtual CasteliaSample Active => this;
        /// <summary>Choice between the settings of a sample. True when another one was chosen.</summary>
        internal virtual bool Settings(DemoPanel ui) => false;
        /// <summary>Whether to name degree, points and pieces of the input.</summary>
        internal virtual bool ShowsInput => false;
        /// <summary>Whether point i gets a marker. False for further points at the same place.</summary>
        internal virtual bool Marked(int i) => true;
        internal virtual float MarkerRadius => Editable ? 7 : 2;
        /// <summary>The number of points in the details, or null for the length of the pool.</summary>
        internal virtual string PointCount(bool english) => null;
        /// <summary>The point to begin with.</summary>
        public virtual int SuggestedPoint => -1;
        /// <summary>Whether the weight of the selected point can be changed.</summary>
        public virtual bool EditsWeight => false;
        /// <summary>What playing does to a shape edited by hand, or null when it keeps the edits.</summary>
        public virtual string OverwrittenByPlaying => null;
        /// <summary>Camera positions in the space of the sample, looking along -z, to compare subdivisions.</summary>
        public virtual (string name, float z)[] ComparisonViews => Views(false);
        internal virtual (string name, float z)[] Views(bool english) => null;

        /// <summary>True from a manual change until the sample is played or restarted.</summary>
        public bool Edited { get; internal set; }
        /// <summary>Raised before a control of the sample changes the shape, so that the change can be undone.</summary>
        public event Action Editing;

        public void Describe(string title, string instructions)
        {
            this.title = title;
            this.instructions = instructions;
        }

        protected virtual void Awake()
        {
            // Edits in Play mode change this instance only; Unity discards them when Play mode ends.
            if (Application.isPlaying && Shape.EditablePoints != null) initial = new CasteliaShapeState(Shape);
        }

        /// <summary>Stops where it is, or continues from there.</summary>
        public void SetPlaying(bool value)
        {
            if (value && !playing)
            {
                if (Edited) Resume(ref time);
                Edited = false;
            }
            playing = value;
        }

        /// <summary>Stops in the present form, for a change by hand.</summary>
        public void BeginEdit()
        {
            SetPlaying(false);
            Editing?.Invoke();
            Edited = true;
        }

        /// <summary>Back to the shape at the start of Play mode. Keeps playing or stopped.</summary>
        public void Restart()
        {
            time = 0;
            Edited = false;
            Restore();
        }

        protected virtual void Update()
        {
            if (!Application.isPlaying || !playing) return;
            time += speed * Time.deltaTime;
            Apply(time);
        }

        /// <summary>Writes the shape at the given time.</summary>
        protected abstract void Apply(float time);
        /// <summary>Writes the initial shape.</summary>
        protected virtual void Restore() => initial?.Write(Shape);
        /// <summary>Called when playback continues after a change by hand.</summary>
        protected virtual void Resume(ref float time) { }
        /// <summary>The form for the comparison views, whatever was saved in the scene.</summary>
        public virtual void PrepareComparison() { }
        /// <summary>Extra IMGUI controls of this sample.</summary>
        public virtual void Controls() { }
        internal virtual void Controls(DemoPanel ui) => Controls();
    }
}
