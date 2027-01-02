// Reading the scene texture of a compositor, for the unified shaders (OgreUnifiedShader.h).
//
// On D3D11 a texture with anti-aliasing has several samples per pixel and can't be read like others: the result was black.
// The programs for it have SCENE_MULTISAMPLED. The other render systems put the samples together on their own.

#ifdef SCENE_MULTISAMPLED

#define SCENE_TEXTURE(name, reg) Texture2DMS<float4> name : register(t ## reg)

int2 scenePixel(Texture2DMS<float4> tex, float2 pixel)
{
    float2 size;
    float samples;
    tex.GetDimensions(size.x, size.y, samples);
    return int2(clamp(pixel, 0.0, size - 1.0));
}

/// The pixel at 'uv' like on the screen: the average of its samples
float4 sceneResolved(Texture2DMS<float4> tex, float2 uv)
{
    float2 size;
    float samples;
    tex.GetDimensions(size.x, size.y, samples);
    int2 pixel = scenePixel(tex, uv * size);

    float4 sum = 0.0;
    for (int i = 0; i < int(samples); i++)
        sum += tex.Load(pixel, i);
    return sum / samples;
}

/// Only the first sample: a depth between two surfaces would be in the air
float4 sceneSample(Texture2DMS<float4> tex, float2 uv)
{
    float2 size;
    float samples;
    tex.GetDimensions(size.x, size.y, samples);
    return tex.Load(scenePixel(tex, uv * size), 0);
}

/// Between the pixels, like a bilinear filter
float4 sceneSmooth(Texture2DMS<float4> tex, float2 uv)
{
    float2 size;
    float samples;
    tex.GetDimensions(size.x, size.y, samples);
    float2 pos = uv * size - 0.5;
    float2 base = floor(pos);
    float2 f = pos - base;

    float4 top    = lerp(tex.Load(scenePixel(tex, base),                    0), tex.Load(scenePixel(tex, base + float2(1.0, 0.0)), 0), f.x);
    float4 bottom = lerp(tex.Load(scenePixel(tex, base + float2(0.0, 1.0)), 0), tex.Load(scenePixel(tex, base + float2(1.0, 1.0)), 0), f.x);
    return lerp(top, bottom, f.y);
}

#else

#define SCENE_TEXTURE(name, reg) SAMPLER2D(name, reg)
#define sceneResolved texture2D
#define sceneSample texture2D
#define sceneSmooth texture2D

#endif
