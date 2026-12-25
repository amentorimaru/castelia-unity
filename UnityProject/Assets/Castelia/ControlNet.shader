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
            float4 Vertex(float3 position : POSITION) : SV_Position { return TransformObjectToHClip(position); }
            half4 Fragment() : SV_Target { return half4(1, 0.6, 0.1, 0.8); }
            ENDHLSL
        }
    }
}
