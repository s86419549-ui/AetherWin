#include <metal_stdlib>
using namespace metal;

struct VertexIn {
    float4 pos   [[attribute(0)]];
    float4 color [[attribute(1)]];
    float2 uv    [[attribute(2)]];
};

struct FrameUniforms {
    float4x4 mvp;
    float4x4 mv;
    float4x4 texMat0;
    float4 viewport;      // x, y, width, height
    float4 fogColor;      // r, g, b, a
    float4 fogParams;     // fogEnable, fogStart, fogEnd, alphaTestEnable
    float4 extraParams;   // alphaRef, alphaFunc, hasTexture, rangeFogEnable
    float4 textureFactor; // r, g, b, a
    float4 fogExtra;      // fogTableMode, fogVertexMode, fogDensity, isPerspective
    uint4 tssColor;       // colorOp, arg1, arg2, tex0TransformFlags
    uint4 tssAlpha;       // alphaOp, arg1, arg2, unused
};

struct VertexOut {
    float4 position [[position]];
    float4 color;
    float3 uvq;
    float uvProjected;
    float fogFactor;
    float eyeDepth;
    float applyFog;
};

inline float compute_fog_factor(uint mode, float dist, float start, float end, float density) {
    if (mode == 1u) {           // D3DFOG_EXP
        return clamp(exp(-density * dist), 0.0, 1.0);
    } else if (mode == 2u) {    // D3DFOG_EXP2
        float f = density * dist;
        return clamp(exp(-(f * f)), 0.0, 1.0);
    } else if (mode == 3u) {    // D3DFOG_LINEAR
        float range = end - start;
        if (abs(range) < 1e-5) {
            return (dist <= start) ? 1.0 : 0.0;
        }
        return clamp((end - dist) / range, 0.0, 1.0);
    }
    return 1.0;
}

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
    out.uvq = float3(in.uv, 1.0);
    out.uvProjected = 0.0;
    out.fogFactor = 1.0;
    out.eyeDepth = 0.0;
    out.applyFog = 0.0;
    return out;
}

vertex VertexOut vs_3d_mvp(VertexIn in [[stage_in]],
                           constant FrameUniforms& u [[buffer(1)]]) {
    VertexOut out;
    float4 pos = u.mvp * float4(in.pos.xyz, 1.0);
    float4 viewPos = u.mv * float4(in.pos.xyz, 1.0);
    out.position = pos;
    out.color = in.color;

    uint ttff = u.tssColor.w;
    uint ttffCount = ttff & 0xFFu;
    bool uvProj = (ttff & 0x100u) != 0u;
    if (ttffCount == 0u) {
        out.uvq = float3(in.uv, 1.0);
        out.uvProjected = 0.0;
    } else {
        float4 t = u.texMat0 * float4(in.uv.x, in.uv.y, 1.0, 0.0);
        if (ttffCount == 1u) {
            out.uvq = float3(t.x, 0.0, 1.0);
            out.uvProjected = 0.0;
        } else if (ttffCount == 2u) {
            out.uvq = float3(t.xy, 1.0);
            out.uvProjected = 0.0;
        } else if (ttffCount == 3u) {
            out.uvq = float3(t.xy, t.z);
            out.uvProjected = uvProj ? 1.0 : 0.0;
        } else {
            out.uvq = float3(t.xy, t.w);
            out.uvProjected = uvProj ? 1.0 : 0.0;
        }
    }

    float viewDepth = (u.extraParams.w > 0.5) ? length(viewPos.xyz) : abs(viewPos.z);
    float tableDepth = (u.fogExtra.w > 0.5)
                           ? viewDepth
                           : clamp(pos.z / max(abs(pos.w), 1e-5), 0.0, 1.0);
    out.eyeDepth = tableDepth;
    out.applyFog = 1.0;
    uint vtxMode = uint(u.fogExtra.y + 0.5);
    if (u.fogParams.x > 0.5 && vtxMode != 0u) {
        out.fogFactor = compute_fog_factor(vtxMode, viewDepth, u.fogParams.y, u.fogParams.z, u.fogExtra.z);
    } else {
        out.fogFactor = 1.0;
    }
    return out;
}

inline bool eval_alpha_test(float alpha, float ref, uint func) {
    int a8 = int(round(clamp(alpha, 0.0, 1.0) * 255.0));
    int r8 = int(round(clamp(ref, 0.0, 1.0) * 255.0));
    switch (func) {
        case 1: return false;      // D3DCMP_NEVER
        case 2: return a8 < r8;    // D3DCMP_LESS
        case 3: return a8 == r8;   // D3DCMP_EQUAL
        case 4: return a8 <= r8;   // D3DCMP_LESSEQUAL
        case 5: return a8 > r8;    // D3DCMP_GREATER
        case 6: return a8 != r8;   // D3DCMP_NOTEQUAL
        case 7: return a8 >= r8;   // D3DCMP_GREATEREQUAL
        case 8: return true;       // D3DCMP_ALWAYS
        default: return true;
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

inline float combine_tss_alpha(uint op, float a1, float a2, float texA, float diffA, float tfactorA) {
    switch (op) {
        case 1u:  return diffA;                                     // D3DTOP_DISABLE
        case 2u:  return a1;                                        // D3DTOP_SELECTARG1
        case 3u:  return a2;                                        // D3DTOP_SELECTARG2
        case 4u:  return a1 * a2;                                   // D3DTOP_MODULATE
        case 5u:  return clamp(a1 * a2 * 2.0, 0.0, 1.0);            // D3DTOP_MODULATE2X
        case 6u:  return clamp(a1 * a2 * 4.0, 0.0, 1.0);            // D3DTOP_MODULATE4X
        case 7u:  return clamp(a1 + a2, 0.0, 1.0);                  // D3DTOP_ADD
        case 8u:  return clamp(a1 + a2 - 0.5, 0.0, 1.0);            // D3DTOP_ADDSIGNED
        case 9u:  return clamp((a1 + a2 - 0.5) * 2.0, 0.0, 1.0);    // D3DTOP_ADDSIGNED2X
        case 10u: return clamp(a1 - a2, 0.0, 1.0);                  // D3DTOP_SUBTRACT
        case 11u: return clamp(a1 + a2 - a1 * a2, 0.0, 1.0);        // D3DTOP_ADDSMOOTH
        case 12u: return mix(a2, a1, diffA);                        // D3DTOP_BLENDDIFFUSEALPHA
        case 13u: return mix(a2, a1, texA);                         // D3DTOP_BLENDTEXTUREALPHA
        case 14u: return mix(a2, a1, tfactorA);                     // D3DTOP_BLENDFACTORALPHA
        default:  return a1 * a2;
    }
}

inline float3 apply_stage_fog(float3 rgb, VertexOut in, constant FrameUniforms& u) {
    if (u.fogParams.x <= 0.5 || in.applyFog <= 0.5) {
        return rgb;
    }
    uint tblMode = uint(u.fogExtra.x + 0.5);
    uint vtxMode = uint(u.fogExtra.y + 0.5);
    if (tblMode != 0u) {
        float f = compute_fog_factor(tblMode, in.eyeDepth, u.fogParams.y, u.fogParams.z, u.fogExtra.z);
        return mix(u.fogColor.rgb, rgb, f);
    }
    if (vtxMode != 0u) {
        return mix(u.fogColor.rgb, rgb, in.fogFactor);
    }
    return rgb;
}

fragment float4 fs_textured(VertexOut in [[stage_in]],
                            constant FrameUniforms& u [[buffer(1)]],
                            texture2d<float> tex [[texture(0)]],
                            sampler samp [[sampler(0)]]) {
    float2 sampleUv = (in.uvProjected > 0.5 && abs(in.uvq.z) > 1e-6)
                          ? (in.uvq.xy / in.uvq.z)
                          : in.uvq.xy;
    float4 texCol = tex.sample(samp, sampleUv);
    if (u.tssAlpha.w != 0u) {
        texCol.a = 1.0;
    }
    if (u.tssColor.x == 1u) {
        float4 c = in.color;
        if (u.fogParams.w > 0.5 && !eval_alpha_test(c.a, u.extraParams.x, uint(u.extraParams.y + 0.5))) {
            discard_fragment();
        }
        c.rgb = apply_stage_fog(c.rgb, in, u);
        return c;
    }
    float4 a1c = select_tss_arg(u.tssColor.y, texCol, in.color, u.textureFactor);
    float4 a2c = select_tss_arg(u.tssColor.z, texCol, in.color, u.textureFactor);
    float4 a1a = select_tss_arg(u.tssAlpha.y, texCol, in.color, u.textureFactor);
    float4 a2a = select_tss_arg(u.tssAlpha.z, texCol, in.color, u.textureFactor);
    float4 c;
    c.rgb = combine_tss_rgb(u.tssColor.x, a1c.rgb, a2c.rgb, texCol, in.color, u.textureFactor);
    c.a   = combine_tss_alpha(u.tssAlpha.x, a1a.a, a2a.a, texCol.a, in.color.a, u.textureFactor.a);
    if (u.fogParams.w > 0.5 && !eval_alpha_test(c.a, u.extraParams.x, uint(u.extraParams.y + 0.5))) {
        discard_fragment();
    }
    c.rgb = apply_stage_fog(c.rgb, in, u);
    return c;
}

fragment float4 fs_untextured(VertexOut in [[stage_in]],
                              constant FrameUniforms& u [[buffer(1)]]) {
    float4 c;
    if (u.tssColor.x == 1u) {
        c = in.color;
    } else {
        float4 texCol = float4(1.0);
        bool c1Tex = ((u.tssColor.y & 0x0Fu) == 2u);
        bool c2Tex = ((u.tssColor.z & 0x0Fu) == 2u);
        float4 a1c = select_tss_arg(u.tssColor.y, texCol, in.color, u.textureFactor);
        float4 a2c = select_tss_arg(u.tssColor.z, texCol, in.color, u.textureFactor);

        if (u.tssColor.x == 2u) {
            c.rgb = c1Tex ? in.color.rgb : a1c.rgb;
        } else if (u.tssColor.x == 3u) {
            c.rgb = c2Tex ? in.color.rgb : a2c.rgb;
        } else if (c1Tex && c2Tex) {
            c.rgb = in.color.rgb;
        } else if (c1Tex) {
            c.rgb = a2c.rgb;
        } else if (c2Tex) {
            c.rgb = a1c.rgb;
        } else {
            c.rgb = combine_tss_rgb(u.tssColor.x, a1c.rgb, a2c.rgb, texCol, in.color, u.textureFactor);
        }

        bool a1Tex = ((u.tssAlpha.y & 0x0Fu) == 2u);
        bool a2Tex = ((u.tssAlpha.z & 0x0Fu) == 2u);
        float4 a1a = select_tss_arg(u.tssAlpha.y, texCol, in.color, u.textureFactor);
        float4 a2a = select_tss_arg(u.tssAlpha.z, texCol, in.color, u.textureFactor);
        if (u.tssAlpha.x == 1u) {
            c.a = in.color.a;
        } else if (u.tssAlpha.x == 2u) {
            c.a = a1Tex ? in.color.a : a1a.a;
        } else if (u.tssAlpha.x == 3u) {
            c.a = a2Tex ? in.color.a : a2a.a;
        } else if (a1Tex && a2Tex) {
            c.a = in.color.a;
        } else if (a1Tex) {
            c.a = a2a.a;
        } else if (a2Tex) {
            c.a = a1a.a;
        } else {
            c.a = combine_tss_alpha(u.tssAlpha.x, a1a.a, a2a.a, texCol.a, in.color.a, u.textureFactor.a);
        }
    }
    if (u.fogParams.w > 0.5 && !eval_alpha_test(c.a, u.extraParams.x, uint(u.extraParams.y + 0.5))) {
        discard_fragment();
    }
    c.rgb = apply_stage_fog(c.rgb, in, u);
    return c;
}
