/*
    This source file is part of Rigs of Rods
    Copyright 2013-2026 Petr Ohlidal

    For more information, see http://www.rigsofrods.org/

    Rigs of Rods is free software: you can redistribute it and/or modify
    it under the terms of the GNU General Public License version 3, as
    published by the Free Software Foundation.

    Rigs of Rods is distributed in the hope that it will be useful,
    but WITHOUT ANY WARRANTY; without even the implied warranty of
    MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE. See the
    GNU General Public License for more details.

    You should have received a copy of the GNU General Public License
    along with Rigs of Rods. If not, see <http://www.gnu.org/licenses/>.
*/

/// @file
/// Cg fragment programs of RoR (nicemetal) and of mods don't know any fog: in D3D9 days the fixed function put it on top of what they
/// returned. Render systems without it need the fog in the shader. This adds it to the Cg source at load, so all of them get it, also
/// those which come with a mod. `SceneFog::AttachToMaterials()` feeds it.
///
/// A program whose code mentions 'fog' looks after it itself and stays as it is.

#pragma once

#include "D3D11ShaderFix.h"

#include <string>
#include <vector>

namespace RoR {
namespace CgSceneFog {

/// Where the program gets the distance along the view direction from
struct Depth
{
    const char* param;
    const char* value;
};
static const Depth DEPTH_HLSL = { "", "d3d11_SvPosition.w" };                                    //!< See D3D11ShaderFix::FixFunctionParams()
static const Depth DEPTH_GLSL = { "float4 rorFragCoord : POSITION, ", "(1.0 / rorFragCoord.w)" }; //!< CgToGlsl makes it gl_FragCoord

/// The same length, but comments and preprocessor lines are blank
inline std::string BlankComments(std::string s)
{
    bool is_line_start = true;
    for (size_t i = 0; i < s.size(); ++i)
    {
        size_t end = i;
        if (s.compare(i, 2, "//") == 0 || (is_line_start && s[i] == '#'))
        {
            end = std::min(s.find('\n', i), s.size());
        }
        else if (s.compare(i, 2, "/*") == 0)
        {
            const size_t close = s.find("*/", i + 2);
            end = (close == std::string::npos) ? s.size() : close + 2;
        }
        if (end > i)
        {
            for (; i < end; ++i) { if (s[i] != '\n') { s[i] = ' '; } }
            --i;
            continue;
        }
        if (s[i] == '\n') { is_line_start = true; }
        else if (s[i] != ' ' && s[i] != '\t' && s[i] != '\r') { is_line_start = false; }
    }
    return s;
}

/// `s[open]` is a bracket; returns where it's closed
inline size_t FindClosing(const std::string& s, size_t open)
{
    const char opening = s[open], closing = (opening == '(') ? ')' : '}';
    int depth = 0;
    for (size_t i = open; i < s.size(); ++i)
    {
        if (s[i] == opening) { ++depth; }
        else if (s[i] == closing && --depth == 0) { return i; }
    }
    return std::string::npos;
}

inline bool IsColourSemantic(const std::string& sem) { return sem == "COLOR" || sem == "COLOR0"; }

inline bool IsColourType(const std::string& t)
{
    return t == "float4" || t == "half4" || t == "fixed4" || t == "float3" || t == "half3" || t == "fixed3";
}

/// `src` is the Cg source of a fragment program
inline std::string AddTo(const std::string& src, const Depth& depth)
{
    using namespace RoR::D3D11ShaderFix;

    const std::string call = std::string(", ") + depth.value + ", fogColour, fogParams, fogBlend, fogMode)";
    auto fogged = [&call](const std::string& name) { return name + ".xyz = rorSceneFog(" + name + ".xyz" + call + ";"; };

    struct Edit { size_t begin, end; std::string text; };
    std::vector<Edit> edits;
    const std::string code = BlankComments(src);

    for (size_t i = 0; i < code.size(); ++i)
    {
        if (code[i] == '{') // A struct
        {
            i = FindClosing(code, i);
            if (i == std::string::npos) { break; }
            continue;
        }
        if (code[i] != '(') { continue; }

        const size_t params_begin = i + 1;
        const size_t params_end = FindClosing(code, i);
        if (params_end == std::string::npos) { break; }
        i = params_end;

        // The definition of a function: ")" [":" semantic] "{"
        size_t body_begin = code.find_first_not_of(" \t\r\n", params_end + 1);
        std::string return_semantic;
        if (body_begin != std::string::npos && code[body_begin] == ':')
        {
            const size_t colon = body_begin;
            body_begin = code.find('{', colon);
            if (body_begin == std::string::npos) { break; }
            return_semantic = Upper(Trim(code.substr(colon + 1, body_begin - colon - 1)));
        }
        if (body_begin == std::string::npos || code[body_begin] != '{') { continue; }
        const size_t body_end = FindClosing(code, body_begin);
        if (body_end == std::string::npos) { break; }
        i = body_end;

        if (Upper(src.substr(params_begin, body_end - params_begin)).find("FOG") != std::string::npos) { continue; }

        // Where does the colour come out?
        std::string out_colour, return_type;
        bool has_position = false, is_empty = true;
        size_t start = params_begin;
        for (size_t p = params_begin; p <= params_end; ++p)
        {
            if (code[p] == '(') { p = FindClosing(code, p); continue; }
            if (code[p] != ',' && p != params_end) { continue; }

            std::string param = Trim(code.substr(start, p - start));
            start = p + 1;
            if (param.empty() || param == "void") { continue; }
            is_empty = false;
            if (StartsWithWord(param, "uniform")) { continue; }
            const std::string semantic = Semantic(param);
            has_position |= IsPositionSemantic(semantic) || semantic == "WPOS";
            if (StartsWithWord(param, "out") && IsColourSemantic(semantic))
            {
                param = Trim(param.substr(3));
                const size_t type_end = param.find_first_of(" \t\r\n");
                if (type_end == std::string::npos || !IsColourType(param.substr(0, type_end))) { continue; }
                param = Trim(param.substr(type_end));
                size_t name_end = 0;
                while (name_end < param.size() && IsIdentChar(param[name_end])) { ++name_end; }
                out_colour = param.substr(0, name_end);
            }
        }
        if (IsColourSemantic(return_semantic))
        {
            size_t e = code.find_last_not_of(" \t\r\n", params_begin - 2);
            while (e != std::string::npos && e > 0 && IsIdentChar(code[e])) { --e; } // Name
            e = code.find_last_not_of(" \t\r\n", e);
            size_t b = (e == std::string::npos) ? 0 : e + 1;
            const size_t type_end = b;
            while (b > 0 && IsIdentChar(code[b - 1])) { --b; }
            return_type = code.substr(b, type_end - b);
        }
        // Not a vertex program, and nothing which D3D11ShaderFix would name differently
        if (has_position || (out_colour.empty() && !IsColourType(return_type))) { continue; }

        edits.push_back({ params_end, params_end, std::string(is_empty ? "" : ",\n\t") + depth.param
            + "uniform float4 fogColour, uniform float4 fogParams, uniform float4 fogBlend, uniform float fogMode" });
        for (size_t r = FindWord(code, "return", body_begin); r != std::string::npos && r < body_end; r = FindWord(code, "return", r + 1))
        {
            const size_t semicolon = code.find(';', r);
            if (semicolon == std::string::npos) { break; }
            if (out_colour.empty())
            {
                edits.push_back({ r, r + 6, "{ " + return_type + " rorColour = " });
                edits.push_back({ semicolon, semicolon + 1, "; " + fogged("rorColour") + " return rorColour; }" });
            }
            else
            {
                edits.push_back({ r, semicolon + 1, "{ " + fogged(out_colour) + " return; }" });
            }
        }
        if (!out_colour.empty())
        {
            edits.push_back({ body_end, body_end, "\t" + fogged(out_colour) + "\n" });
        }
    }

    if (edits.empty()) { return src; }

    std::string out = src;
    for (auto it = edits.rbegin(); it != edits.rend(); ++it) // From the end, so the positions stay right
    {
        out.replace(it->begin, it->end - it->begin, it->text);
    }

    // The same formula as FFPLib_Fog.glsl. fogMode is Ogre::FogMode, 0 is off
    return "float3 rorSceneFog(float3 colour, float depth, float4 fogColour, float4 fogParams, float4 fogBlend, float fogMode)\n"
        "{\n"
        "\tfloat clear = 1.0;\n"
        "\tif (fogMode == 1.0) { clear = exp(-fogParams.x * depth); }\n"
        "\telse if (fogMode == 2.0) { clear = exp(-fogParams.x * depth * fogParams.x * depth); }\n"
        "\telse if (fogMode == 3.0) { clear = saturate((fogParams.z - depth) * fogParams.w); }\n"
        "\treturn lerp(fogColour.xyz * fogBlend.x + fogBlend.yyy, colour, clear);\n"
        "}\n\n" + out;
}

} // namespace CgSceneFog
} // namespace RoR
