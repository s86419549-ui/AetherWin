#include <metal_stdlib>
using namespace metal;

struct VertexIn {
    float4 pos   [[attribute(0)]];
    float4 color [[attribute(1)]];
    float2 uv    [[attribute(2)]];
};

struct FrameUniforms {
    float4x4 mvp;
    float4 viewport;      // x, y, width, height
    float4 fogColor;      // r, g, b, a
    float4 fogParams;     // fogEnable, fogStart, fogEnd, alphaTestEnable
    float4 extraParams;   // alphaRef, unused...
};

struct VertexOut {
    float4 position [[position]];
    float4 color;
    float2 uv;
    float fogFactor;
};

vertex VertexOut vs_2d_rhw(VertexIn in [[stage_in]],
                           constant FrameUniforms& u [[buffer(1)]]) {
    VertexOut out;
    float w = max(u.viewport.z, 1.0);
    float h = max(u.viewport.w, 1.0);
    float ndcX = (in.pos.x / w) * 2.0 - 1.0;
    float ndcY = 1.0 - (in.pos.y / h) * 2.0;
    float ndcZ = clamp(in.pos.z, 0.0, 1.0);
    out.position = float4(ndcX, ndcY, ndcZ, 1.0);
    out.color = in.color;
    out.uv = in.uv;
    out.fogFactor = 1.0;
    return out;
}

vertex VertexOut vs_3d_mvp(VertexIn in [[stage_in]],
                           constant FrameUniforms& u [[buffer(1)]]) {
    VertexOut out;
    float4 pos = u.mvp * float4(in.pos.xyz, 1.0);
    out.position = pos;
    out.color = in.color;
    out.uv = in.uv;
    if (u.fogParams.x > 0.5) {
        float dist = abs(pos.w);
        float range = max(u.fogParams.z - u.fogParams.y, 0.0001);
        out.fogFactor = clamp((u.fogParams.z - dist) / range, 0.0, 1.0);
    } else {
        out.fogFactor = 1.0;
    }
    return out;
}

fragment float4 fs_textured(VertexOut in [[stage_in]],
                            constant FrameUniforms& u [[buffer(1)]],
                            texture2d<float> tex [[texture(0)]],
                            sampler samp [[sampler(0)]]) {
    float4 c = tex.sample(samp, in.uv) * in.color;
    if (u.fogParams.w > 0.5 && c.a < u.extraParams.x) {
        discard_fragment();
    }
    if (u.fogParams.x > 0.5) {
        c.rgb = mix(u.fogColor.rgb, c.rgb, in.fogFactor);
    }
    return c;
}

fragment float4 fs_untextured(VertexOut in [[stage_in]],
                              constant FrameUniforms& u [[buffer(1)]]) {
    float4 c = in.color;
    if (u.fogParams.w > 0.5 && c.a < u.extraParams.x) {
        discard_fragment();
    }
    if (u.fogParams.x > 0.5) {
        c.rgb = mix(u.fogColor.rgb, c.rgb, in.fogFactor);
    }
    return c;
}
