// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Puddles and reflections, shared by the physically based ground and wet surfaces. Needs OgreUnifiedShader.h.

#define MAX_HIGHLIGHT 5.0   // Of the sun in water: it may shine, but not turn whole puddles white
#define SKY_BLUR 5.0        // Mipmap for the roughest surface: 4 x 4 pixels per face

// Dave Hoskins, "Hash without Sine"
float RoR_Hash(in f32vec2 p)
{
    f32vec3 p3 = fract(f32vec3(p.x, p.y, p.x) * 0.1031);
    p3 += dot(p3, p3.yzx + 33.33);
    return fract((p3.x + p3.y) * p3.z);
}

// Smooth random values from 0 to 1, one per unit
float RoR_ValueNoise(in f32vec2 p)
{
    f32vec2 cell = floor(p);
    vec2 f = fract(p);
    f = f * f * (3.0 - 2.0 * f);
    return mix(mix(RoR_Hash(cell), RoR_Hash(cell + vec2(1.0, 0.0)), f.x),
               mix(RoR_Hash(cell + vec2(0.0, 1.0)), RoR_Hash(cell + vec2(1.0, 1.0)), f.x), f.y);
}

// 1 = under water. `pos` is in the world, in meters, and `up` the vertical part of the normal; `water` is 0 - 1.
// Everything uses the same pattern, so a puddle goes on where the road meets the ground.
float RoR_Puddle(in f32vec2 pos, in float up, in float occlusion, in float water)
{
    float height = 0.55 * RoR_ValueNoise(pos * 0.13) + 0.25 * RoR_ValueNoise(pos * 0.61 + 3.7) + 0.2 * occlusion;
    float level = mix(0.3, 0.52, water) * smoothstep(0.96, 0.998, up); // Runs off from 16 to 4 degrees
    return smoothstep(0.0, 0.05, level - height + 0.025) * saturate(water * 10.0);
}

// What a surface reflects of the sky. The mipmaps are blurred like a rough surface does it.
vec3 RoR_SkyReflection(in samplerCube skyLight, in mat4 inverseView, in vec3 normal, in vec3 view, in float roughness)
{
    vec3 dir = mix(reflect(-view, normal), normal, roughness * roughness * roughness * roughness);
    dir = mul(inverseView, vec4(dir, 0.0)).xyz;
    dir.y = max(dir.y, 0.02); // There is only sky, no ground
    return textureCubeLod(skyLight, normalize(vec3(dir.x, dir.y, -dir.z)), SKY_BLUR * roughness * (2.0 - roughness)).rgb;
}

// Karis 2014, "Physically Based Shading on Mobile"
vec3 RoR_EnvironmentReflectance(in vec3 f0, in float roughness, in float NoV)
{
    vec4 r = roughness * vec4(-1.0, -0.0275, -0.572, 0.022) + vec4(1.0, 0.0425, 1.04, -0.04);
    float a004 = min(r.x * r.x, exp2(-9.28 * NoV)) * r.x + r.y;
    vec2 ab = vec2(-1.04, 1.04) * a004 + r.zw;
    return f0 * ab.x + vec3_splat(ab.y);
}

// GGX with Smith shadowing. Light colours are meant for a diffuse term without 1/pi, so it's left out here, too.
vec3 RoR_Highlight(in vec3 normal, in vec3 view, in f32vec3 light, in float NoL, in float NoV, in float a2, in vec3 f0)
{
    f32vec3 h = normalize(view + light);
    float32_t NoH = saturate(dot(normal, h));
    float LoH = saturate(dot(light, h));
    float32_t d = (NoH * a2 - NoH) * NoH + 1.0;
    float shadowing = 0.5 / (NoL * sqrt(NoV * NoV * (1.0 - a2) + a2) + NoV * sqrt(NoL * NoL * (1.0 - a2) + a2));
    vec3 fresnel = f0 + (vec3_splat(1.0) - f0) * pow(1.0 - LoH, 5.0);
    return fresnel * min(a2 / (d * d) * shadowing, MAX_HIGHLIGHT);
}
