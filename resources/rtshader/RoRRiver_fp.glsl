OGRE_NATIVE_GLSL_VERSION_DIRECTIVE
// This file is part of Rigs of Rods, see http://www.rigsofrods.org/ (GPLv3).
//
// Flowing water, see `RiverWater`. The waves are a texture which moves along with the current. As it's faster in the middle than
// at the shore, that would tear the picture apart. So it starts again every few seconds: there are two of them which take turns,
// each one is invisible in the moment it jumps back (Vlachos 2010, "Water Flow in Portal 2").

#include <OgreUnifiedShader.h>
#include "RoRLib_Water.glsl"

SAMPLER2D(waves, 0);            // Slope of the waves in x and y, bubbles, foam
#ifdef RIVER_SKY
SAMPLERCUBE(sky, 1);
#endif

OGRE_UNIFORMS(
    uniform vec4 camera;
    uniform vec4 time;
    uniform vec4 sunPosition;
    uniform vec4 sunColour;
    uniform vec4 waterColour;   // Of the sea. w = brightness of water with its own colour
    uniform vec4 skyColour;
    uniform vec4 fogColour;
    uniform vec4 fogParams;
    uniform float fogMode;
)

#define CYCLE 1.5               // Seconds. 600 is a multiple of it, see RoRRiver.material
#define LARGE_WAVES 6.5         // Meters
#define SMALL_WAVES 2.9
#define LARGE_STREAKS 7.3
#define SMALL_STREAKS 3.1
#define STREAK_STEP 0.5         // Meters between the samples of a streak
#define STREAK_MIPMAP 4.5       // Points about as large as the step, else each detail would be there several times
#define SUN_ROUGHNESS 0.0009    // Alpha of GGX, squared
#define WATER_F0 0.02

// Each kind of waves is turned another way, so that no pattern shows. The columns are the axes of the texture
f32vec2 TurnLarge(in f32vec2 v)     { return FULL_VEC4(0.8 * v.x + 0.6 * v.y, 0.8 * v.y - 0.6 * v.x, 0.0, 0.0).xy; }
f32vec2 TurnLargeBack(in f32vec2 v) { return FULL_VEC4(0.8 * v.x - 0.6 * v.y, 0.8 * v.y + 0.6 * v.x, 0.0, 0.0).xy; }
f32vec2 TurnSmall(in f32vec2 v)     { return FULL_VEC4(0.385 * v.x - 0.923 * v.y, 0.385 * v.y + 0.923 * v.x, 0.0, 0.0).xy; }
f32vec2 TurnSmallBack(in f32vec2 v) { return FULL_VEC4(0.385 * v.x + 0.923 * v.y, 0.385 * v.y - 0.923 * v.x, 0.0, 0.0).xy; }

// All waves in one of the two pictures, from -0.5 to 0.5: slope in X and Z, bubbles, foam. `age`: seconds from the middle of its time.
// White water is drawn out along the flow, `streak` is one step of that and `far` how much coarser it is in the distance.
f32vec4 WavesAt(in f32vec2 pos, in f32vec2 flow, in float32_t age, in float32_t turn, in f32vec2 streak, in float32_t white, in float32_t far)
{
    f32vec2 moved = pos - flow * age;
    f32vec2 jump = FULL_VEC4(turn * 0.24, turn * 0.205, 0.0, 0.0).xy; // Not the same waves again
    f32vec4 large = texture2D(waves, TurnLarge(moved) / LARGE_WAVES + jump) - 0.5;
    f32vec4 small = texture2D(waves, TurnSmall(moved) / SMALL_WAVES - jump) - 0.5;
    float32_t foam = 0.5 * (large.w + small.w);
    if (white > 0.0)
    {
        float32_t drawnOut = 0.0;
        for (int i = 0; i < 4; ++i)
        {
            f32vec2 place = moved + streak * (float(i) - 1.5);
            drawnOut += texture2DLod(waves, TurnLarge(place) / LARGE_STREAKS + jump.yx, STREAK_MIPMAP + far).w - 0.5;
            drawnOut += texture2DLod(waves, TurnSmall(place) / SMALL_STREAKS - jump.yx, STREAK_MIPMAP + far).w - 0.5; // One alone would repeat visibly
        }
        foam = mix(foam, 0.6 * foam + 0.2 * drawnOut, white);
    }
    f32vec2 slope = TurnLargeBack(large.xy) * 1.2 + TurnSmallBack(small.xy) * 0.8;
    return FULL_VEC4(slope, 0.5 * (large.z + small.z), foam);
}

MAIN_PARAMETERS
IN(f32vec4 place, TEXCOORD0)
IN(f32vec4 current, TEXCOORD1)
IN(f32vec4 light, TEXCOORD2)
IN(f32vec4 surface, TEXCOORD3)
IN(f32vec4 tint, TEXCOORD4)
MAIN_DECLARATION
{
    float32_t depth = current.z;
    float32_t share = saturate(depth / 0.08) * current.w; // The edge is soft
    if (share <= 0.0)
    {
        discard;
    }
    f32vec2 pos = place.xz;
    float32_t speed = length(current.xy);

    f32vec3 toCamera = camera.xyz - place.xyz;
    float32_t dist = length(toCamera);
    f32vec3 view = toCamera / max(dist, 0.001);

    // White water, more of it the steeper it gets, and a thin line along the shore
    float32_t rapids = smoothstep(0.03, 0.4, surface.w);
    float32_t shore = 0.45 * (1.0 - smoothstep(0.0, 0.3, depth)) * saturate(speed);
    float32_t amount = saturate(light.w * 1.5 * max(rapids, shore));

    // They hardly take turns at different times here and there: that would move them apart by speed * time, and tear them into swirls
    float32_t t = time.x / CYCLE + RoR_ValueNoise(pos * 0.015);
    float32_t first = fract(t);
    float32_t second = fract(t + 0.5);
    float32_t secondShare = abs(1.0 - 2.0 * first);
    f32vec2 streak = current.xy / max(speed, 0.001) * STREAK_STEP * saturate(speed / 4.0);
    float32_t white = saturate(amount * 4.0);
    float32_t far = max(log2(max(dist, 1.0) / 250.0), 0.0);
    f32vec4 pattern = mix(WavesAt(pos, current.xy, (first - 0.5) * CYCLE, floor(t), streak, white, far),
                          WavesAt(pos, current.xy, (second - 0.5) * CYCLE, floor(t + 0.5) + 7.0, streak, white, far), secondShare);
    pattern /= sqrt(secondShare * secondShare + (1.0 - secondShare) * (1.0 - secondShare)); // The mean of two is paler, the river would pulsate

    float32_t side = (dot(view, surface.xyz) < 0.0) ? -1.0 : 1.0; // From below
    float32_t height = mix(0.22, 1.1, saturate(speed / 5.0)) * saturate(0.3 + depth * 2.0);
    f32vec3 normal = normalize(surface.xyz + FULL_VEC4(pattern.x * height, 0.0, pattern.y * height, 0.0).xyz) * side;
    float32_t NoV = max(dot(normal, view), 0.02);

    // What comes back from below, the ground itself is already in the picture
    float32_t through = 1.0 - exp(-1.6 * max(depth, 0.0) / (place.w * max(abs(view.y), 0.35)));
    float32_t mirror = WATER_F0 + (1.0 - WATER_F0) * pow(1.0 - NoV, 5.0);

    f32vec3 dir = reflect(-view, normal);
    float32_t up = max(dir.y, 0.03);
#ifdef RIVER_SKY
    f32vec3 mirrored = textureCubeLod(sky, normalize(vec3(dir.x, up, -dir.z)), 1.0).rgb;
#else
    f32vec3 mirrored = skyColour.rgb;
#endif
    mirrored *= mix(0.4, 1.0, smoothstep(0.0, 0.35, dir.y)); // Low above the water, there are the banks and not the sky

    f32vec3 deep = waterColour.rgb * (1.0 - tint.w) + tint.xyz * waterColour.w;
    f32vec3 colour = deep * through * (1.0 - mirror) + mirrored * mirror;
    float32_t opacity = 1.0 - (1.0 - through) * (1.0 - mirror);
    if (sunPosition.w < 0.5)
    {
        f32vec3 toSun = normalize(sunPosition.xyz);
        float32_t NoL = saturate(dot(normal, toSun));
        if (NoL > 0.0)
        {
            colour += RoR_Highlight(normal, view, toSun, NoL, NoV, SUN_ROUGHNESS, vec3_splat(WATER_F0)) * sunColour.rgb * NoL;
        }
    }

    // The foam gathers at some places more than at others, like behind stones
    float32_t gathered = 0.4 + 1.1 * pattern.w + 0.35 * (RoR_ValueNoise(pos * 0.23 + 3.0) - 0.5);
    float32_t foam = saturate(smoothstep(1.0 - amount, 1.7 - amount, gathered) * (1.0 + 0.8 * pattern.z)) * white; // None in calm water
    colour = mix(colour, light.xyz * (0.62 + 0.32 * saturate(0.5 + pattern.w + pattern.z * 0.5)), foam); // Thin foam is darker
    opacity = mix(opacity, 1.0, foam);

    float32_t clear = 1.0;
    if (fogMode > 2.5)      { clear = saturate((fogParams.z - dist) * fogParams.w); }
    else if (fogMode > 1.5) { clear = exp(-dist * dist * fogParams.x * fogParams.x); }
    else if (fogMode > 0.5) { clear = exp(-dist * fogParams.x); }
    colour = mix(fogColour.rgb * opacity, colour, clear);

    gl_FragColor = vec4(colour * share, opacity * share);
}
