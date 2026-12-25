Shader "Hidden/Castelia/ControlNet"
{
    SubShader
    {
        Tags { "RenderPipeline" = "UniversalPipeline" }
        Pass
        {
            ZTest Always  // the net often lies inside the surface
            ZWrite Off
            Cull Off
            Blend SrcAlpha OneMinusSrcAlpha
            HLSLPROGRAM
            #pragma vertex Vertex
            #pragma fragment Fragment
            #include "Packages/com.unity.render-pipelines.universal/ShaderLibrary/Core.hlsl"
            // Meshes without colors read as white. The alpha makes the lines of a dense net fainter.
            struct Varyings { float4 clip : SV_Position; nointerpolation half alpha : ALPHA; };
            Varyings Vertex(float3 position : POSITION, half4 color : COLOR)
            {
                Varyings o;
                o.clip = TransformObjectToHClip(position);
                o.alpha = color.a;
                return o;
            }
            half4 Fragment(Varyings v) : SV_Target { return half4(1, 0.6, 0.1, 0.8 * v.alpha); }
            ENDHLSL
        }
    }
}
