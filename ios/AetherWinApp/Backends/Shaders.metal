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
    float4 extraParams;   // alphaRef, alphaFunc, hasTexture, unused
    float4 textureFactor; // r, g, b, a
    uint4 tssColor;       // colorOp, arg1, arg2, unused
    uint4 tssAlpha;       // alphaOp, arg1, arg2, unused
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

inline bool eval_alpha_test(float alpha, float ref, uint func) {
    switch (func) {
        case 1: return false;              // D3DCMP_NEVER
        case 2: return alpha < ref;        // D3DCMP_LESS
        case 3: return abs(alpha - ref) < (0.5 / 255.0);  // D3DCMP_EQUAL
        case 4: return alpha <= ref;       // D3DCMP_LESSEQUAL
        case 5: return alpha > ref;        // D3DCMP_GREATER
        case 6: return abs(alpha - ref) >= (0.5 / 255.0); // D3DCMP_NOTEQUAL
        case 7: return alpha >= ref;       // D3DCMP_GREATEREQUAL
        case 8: return true;               // D3DCMP_ALWAYS
        default: return alpha >= ref;
    }
}

inline float4 select_tss_arg(uint arg, float4 texCol, float4 diffCol, float4 tfactor) {
    uint base = arg & 0x0Fu;
    float4 val;
    if (base == 2u) {           // D3DTA_TEXTURE
        val = texCol;
    } else if (base == 3u) {    // D3DTA_TFACTOR
        val = tfactor;
    } else {                    // D3DTA_DIFFUSE (0) / D3DTA_CURRENT (1)
        val = diffCol;
    }
    if (arg & 0x10u) {          // D3DTA_COMPLEMENT
        val = 1.0 - val;
    }
    if (arg & 0x20u) {          // D3DTA_ALPHAREPLICATE
        val.rgb = float3(val.a);
    }
    return val;
}

inline float3 combine_tss_rgb(uint op, float3 a1, float3 a2, float4 texCol, float4 diffCol, float4 tfactor) {
    switch (op) {
        case 1u:  return diffCol.rgb;                               // D3DTOP_DISABLE
        case 2u:  return a1;                                        // D3DTOP_SELECTARG1
        case 3u:  return a2;                                        // D3DTOP_SELECTARG2
        case 4u:  return a1 * a2;                                   // D3DTOP_MODULATE
        case 5u:  return clamp(a1 * a2 * 2.0, 0.0, 1.0);            // D3DTOP_MODULATE2X
        case 6u:  return clamp(a1 * a2 * 4.0, 0.0, 1.0);            // D3DTOP_MODULATE4X
        case 7u:  return clamp(a1 + a2, 0.0, 1.0);                  // D3DTOP_ADD
        case 8u:  return clamp(a1 + a2 - 0.5, 0.0, 1.0);            // D3DTOP_ADDSIGNED
        case 10u: return clamp(a1 - a2, 0.0, 1.0);                  // D3DTOP_SUBTRACT
        case 12u: return mix(a2, a1, diffCol.a);                    // D3DTOP_BLENDDIFFUSEALPHA
        case 13u: return mix(a2, a1, texCol.a);                     // D3DTOP_BLENDTEXTUREALPHA
        case 14u: return mix(a2, a1, tfactor.a);                    // D3DTOP_BLENDFACTORALPHA
        default:  return a1 * a2;
    }
}

inline float combine_tss_alpha(uint op, float a1, float a2, float diffA) {
    switch (op) {
        case 1u:  return diffA;                                     // D3DTOP_DISABLE
        case 2u:  return a1;                                        // D3DTOP_SELECTARG1
        case 3u:  return a2;                                        // D3DTOP_SELECTARG2
        case 4u:  return a1 * a2;                                   // D3DTOP_MODULATE
        case 5u:  return clamp(a1 * a2 * 2.0, 0.0, 1.0);            // D3DTOP_MODULATE2X
        case 6u:  return clamp(a1 * a2 * 4.0, 0.0, 1.0);            // D3DTOP_MODULATE4X
        case 7u:  return clamp(a1 + a2, 0.0, 1.0);                  // D3DTOP_ADD
        case 8u:  return clamp(a1 + a2 - 0.5, 0.0, 1.0);            // D3DTOP_ADDSIGNED
        case 10u: return clamp(a1 - a2, 0.0, 1.0);                  // D3DTOP_SUBTRACT
        default:  return a1 * a2;
    }
}

fragment float4 fs_textured(VertexOut in [[stage_in]],
                            constant FrameUniforms& u [[buffer(1)]],
                            texture2d<float> tex [[texture(0)]],
                            sampler samp [[sampler(0)]]) {
    float4 texCol = tex.sample(samp, in.uv);
    float4 a1c = select_tss_arg(u.tssColor.y, texCol, in.color, u.textureFactor);
    float4 a2c = select_tss_arg(u.tssColor.z, texCol, in.color, u.textureFactor);
    float4 a1a = select_tss_arg(u.tssAlpha.y, texCol, in.color, u.textureFactor);
    float4 a2a = select_tss_arg(u.tssAlpha.z, texCol, in.color, u.textureFactor);
    float4 c;
    c.rgb = combine_tss_rgb(u.tssColor.x, a1c.rgb, a2c.rgb, texCol, in.color, u.textureFactor);
    c.a   = combine_tss_alpha(u.tssAlpha.x, a1a.a, a2a.a, in.color.a);
    if (u.fogParams.w > 0.5 && !eval_alpha_test(c.a, u.extraParams.x, uint(u.extraParams.y + 0.5))) {
        discard_fragment();
    }
    if (u.fogParams.x > 0.5) {
        c.rgb = mix(u.fogColor.rgb, c.rgb, in.fogFactor);
    }
    return c;
}

fragment float4 fs_untextured(VertexOut in [[stage_in]],
                              constant FrameUniforms& u [[buffer(1)]]) {
    float4 texCol = float4(1.0);
    float4 a1c = select_tss_arg(u.tssColor.y, texCol, in.color, u.textureFactor);
    float4 a2c = select_tss_arg(u.tssColor.z, texCol, in.color, u.textureFactor);
    float4 a1a = select_tss_arg(u.tssAlpha.y, texCol, in.color, u.textureFactor);
    float4 a2a = select_tss_arg(u.tssAlpha.z, texCol, in.color, u.textureFactor);
    float4 c;
    if (u.tssColor.x == 1u) {
        c.rgb = in.color.rgb;
    } else if (u.tssColor.y == 2u && u.tssColor.x == 4u) {
        c.rgb = a2c.rgb;
    } else if (u.tssColor.y == 2u && u.tssColor.x == 2u) {
        c.rgb = in.color.rgb;
    } else {
        c.rgb = combine_tss_rgb(u.tssColor.x, a1c.rgb, a2c.rgb, texCol, in.color, u.textureFactor);
    }
    if (u.tssAlpha.x == 1u) {
        c.a = in.color.a;
    } else if (u.tssAlpha.y == 2u && u.tssAlpha.x == 4u) {
        c.a = a2a.a;
    } else if (u.tssAlpha.y == 2u && u.tssAlpha.x == 2u) {
        c.a = in.color.a;
    } else {
        c.a = combine_tss_alpha(u.tssAlpha.x, a1a.a, a2a.a, in.color.a);
    }
    if (u.fogParams.w > 0.5 && !eval_alpha_test(c.a, u.extraParams.x, uint(u.extraParams.y + 0.5))) {
        discard_fragment();
    }
    if (u.fogParams.x > 0.5) {
        c.rgb = mix(u.fogColor.rgb, c.rgb, in.fogFactor);
    }
    return c;
}
