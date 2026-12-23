/*
    This source file is part of Rigs of Rods
    Copyright 2026 Rigs of Rods contributors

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

#include "FlexbodyGpu.h"

#include "Application.h"

#include <cstddef>
#include <cstring>

#ifdef _WIN32
#   ifndef NOMINMAX
#       define NOMINMAX
#   endif
#   include <windows.h>
#   include <d3d11.h>
#   include <d3dcompiler.h>
// RoR isn't linked with the render system. Without this, compilers may look for the functions of its headers there.
#   ifndef OGRE_STATIC_LIB
#       define OGRE_STATIC_LIB
#       include <RenderSystems/Direct3D11/OgreD3D11HardwareBuffer.h>
#       undef OGRE_STATIC_LIB
#   else
#       include <RenderSystems/Direct3D11/OgreD3D11HardwareBuffer.h>
#   endif
#else
#   include <dlfcn.h>
#endif

using namespace Ogre;
using namespace RoR;

namespace {

static_assert(sizeof(NodeSB) == 4 * sizeof(float) && offsetof(NodeSB, AbsPosition) == 0, "The shaders read a node as 4 floats");
static_assert(sizeof(Vector3) == 3 * sizeof(float), "OGRE must be built with single precision");

const size_t GROUP_SIZE = 64; //!< Vertices, see the shaders

/// The part which HLSL and GLSL have in common. `DeformFlexbody()` does the same on the processor.
const char* const SHADER_MAIN = R"(
    vec3 diff_x = node(numbers.y) - ref;
    vec3 diff_y = node(numbers.z) - ref;
    vec3 up = cross(diff_x, diff_y);
    // Nothing if they are parallel, e.g. with the same node twice, but no tiny rest of the rounding which becomes a full length
    up = (dot(up, up) > 1e-12 * dot(diff_x, diff_x) * dot(diff_y, diff_y)) ? normalised(up) : vec3(0.0, 0.0, 0.0);

    vec3 position = diff_x * coords.x + diff_y * coords.y + up * coords.z + (ref - center);
    vec3 normal = normalised(diff_x * src_normal.x + diff_y * src_normal.y + up * src_normal.z);

    uint at = id * 3u;
    result[at] = position.x;
    result[at + 1u] = position.y;
    result[at + 2u] = position.z;
    at += num_vertices * 3u;
    result[at] = normal.x;
    result[at + 1u] = normal.y;
    result[at + 2u] = normal.z;
}
)";

struct SourceVertex //!< For the shaders
{
    float coords[4];
    float normal[4];
};

struct SourceNumbers //!< For the shaders
{
    uint32_t ref, nx, ny, unused;
};

void FillSource(Locator_t const* locators, Vector3 const* src_normals, size_t num_vertices,
    std::vector<SourceVertex>& vertices, std::vector<SourceNumbers>& numbers)
{
    vertices.resize(num_vertices);
    numbers.resize(num_vertices);
    for (size_t i = 0; i < num_vertices; i++)
    {
        Locator_t const& locator = locators[i];
        numbers[i] = { locator.ref, locator.nx, locator.ny, 0 };
        vertices[i] = { { locator.coords.x, locator.coords.y, locator.coords.z, 0.f }, { src_normals[i].x, src_normals[i].y, src_normals[i].z, 0.f } };
    }
}

// ------------------------------------------------ Direct3D 11 ------------------------------------------------

#ifdef _WIN32

const char* const HLSL_START = R"(
#define vec3 float3
Buffer<float4> nodes : register(t0);
Buffer<uint4> all_numbers : register(t1);
Buffer<float4> vertices : register(t2);
RWBuffer<float> result : register(u0);
cbuffer Body : register(b0)
{
    float3 center;
    uint num_vertices;
};

float3 node(uint number) { return nodes[number].xyz; }
float3 normalised(float3 v) { float square = dot(v, v); return (square > 0.0) ? v * rsqrt(square) : v; }

[numthreads(64, 1, 1)]
void main(uint3 thread : SV_DispatchThreadID)
{
    uint id = thread.x;
    if (id >= num_vertices) { return; }
    uint4 numbers = all_numbers[id];
    float3 coords = vertices[id * 2].xyz;
    float3 src_normal = vertices[id * 2 + 1].xyz;
    float3 ref = node(numbers.x);
)";

class FlexbodyD3D11 : public FlexbodyGpu
{
    struct Constants
    {
        float center[3];
        UINT num_vertices;
    };

    struct BodyD3D11 : public Body
    {
        UINT num_vertices = 0;
        ComPtr<ID3D11ShaderResourceView> numbers, vertices;
        ComPtr<ID3D11Buffer> result;
        ComPtr<ID3D11UnorderedAccessView> result_view;
        std::vector<HardwareVertexBufferSharedPtr> targets; //!< Kept so that OGRE doesn't delete them
    };

    static ID3D11Device* GetDevice()
    {
        ID3D11Device* device = nullptr;
        Root::getSingleton().getRenderSystem()->getCustomAttribute("D3DDEVICE", &device);
        return device;
    }

    /// Something the shader reads as numbers of the given format
    bool CreateSource(void const* data, size_t num_bytes, DXGI_FORMAT format, size_t format_bytes, ComPtr<ID3D11ShaderResourceView>& view,
        ComPtr<ID3D11Buffer>* dynamic_buffer = nullptr)
    {
        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = static_cast<UINT>(num_bytes);
        desc.Usage = dynamic_buffer ? D3D11_USAGE_DYNAMIC : D3D11_USAGE_IMMUTABLE;
        desc.CPUAccessFlags = dynamic_buffer ? D3D11_CPU_ACCESS_WRITE : 0;
        desc.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        D3D11_SUBRESOURCE_DATA content = {};
        content.pSysMem = data;
        ComPtr<ID3D11Buffer> buffer;
        if (FAILED(m_device->CreateBuffer(&desc, data ? &content : nullptr, buffer.GetAddressOf()))) { return false; }

        D3D11_SHADER_RESOURCE_VIEW_DESC view_desc = {};
        view_desc.Format = format;
        view_desc.ViewDimension = D3D11_SRV_DIMENSION_BUFFER;
        view_desc.Buffer.NumElements = static_cast<UINT>(num_bytes / format_bytes);
        if (FAILED(m_device->CreateShaderResourceView(buffer.Get(), &view_desc, view.ReleaseAndGetAddressOf()))) { return false; }
        if (dynamic_buffer) { *dynamic_buffer = buffer; }
        return true;
    }

public:
    bool Init()
    {
        m_device = GetDevice();
        if (!m_device || m_device->GetFeatureLevel() < D3D_FEATURE_LEVEL_11_0) { return false; }
        m_device->GetImmediateContext(m_context.GetAddressOf());

        // OGRE needs the same library for its shaders
        HMODULE compiler = LoadLibraryA("d3dcompiler_47.dll");
        pD3DCompile compile = compiler ? reinterpret_cast<pD3DCompile>(GetProcAddress(compiler, "D3DCompile")) : nullptr;
        if (compile == nullptr) { return false; }

        const std::string source = std::string(HLSL_START) + SHADER_MAIN;
        ComPtr<ID3DBlob> code, errors;
        if (FAILED(compile(source.c_str(), source.size(), "FlexbodyGpu", nullptr, nullptr, "main", "cs_5_0", 0, 0, code.GetAddressOf(), errors.GetAddressOf())))
        {
            LOG(fmt::format("[RoR|Flexbody] Compute shader: {}", errors ? static_cast<const char*>(errors->GetBufferPointer()) : "unknown error"));
            return false;
        }
        if (FAILED(m_device->CreateComputeShader(code->GetBufferPointer(), code->GetBufferSize(), nullptr, m_shader.GetAddressOf()))) { return false; }

        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = sizeof(Constants);
        desc.Usage = D3D11_USAGE_DYNAMIC;
        desc.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
        desc.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
        return SUCCEEDED(m_device->CreateBuffer(&desc, nullptr, m_constants.GetAddressOf()));
    }

    std::unique_ptr<Body> CreateBody(Locator_t const* locators, Vector3 const* src_normals, size_t num_vertices,
        std::vector<HardwareVertexBufferSharedPtr> const& targets) override
    {
        std::vector<SourceVertex> vertices;
        std::vector<SourceNumbers> numbers;
        FillSource(locators, src_normals, num_vertices, vertices, numbers);

        auto body = std::make_unique<BodyD3D11>();
        body->num_vertices = static_cast<UINT>(num_vertices);
        body->targets = targets;
        if (!this->CreateSource(numbers.data(), num_vertices * sizeof(SourceNumbers), DXGI_FORMAT_R32G32B32A32_UINT, sizeof(SourceNumbers), body->numbers)
            || !this->CreateSource(vertices.data(), num_vertices * sizeof(SourceVertex), DXGI_FORMAT_R32G32B32A32_FLOAT, 4 * sizeof(float), body->vertices))
        {
            return nullptr;
        }

        D3D11_BUFFER_DESC desc = {};
        desc.ByteWidth = static_cast<UINT>(num_vertices * 2 * sizeof(Vector3));
        desc.Usage = D3D11_USAGE_DEFAULT;
        desc.BindFlags = D3D11_BIND_UNORDERED_ACCESS;
        D3D11_UNORDERED_ACCESS_VIEW_DESC view_desc = {};
        view_desc.Format = DXGI_FORMAT_R32_FLOAT;
        view_desc.ViewDimension = D3D11_UAV_DIMENSION_BUFFER;
        view_desc.Buffer.NumElements = static_cast<UINT>(num_vertices * 6);
        if (FAILED(m_device->CreateBuffer(&desc, nullptr, body->result.GetAddressOf()))
            || FAILED(m_device->CreateUnorderedAccessView(body->result.Get(), &view_desc, body->result_view.GetAddressOf())))
        {
            return nullptr;
        }
        return body;
    }

    void SetNodes(NodeSB const* nodes, size_t num_nodes) override
    {
        if (num_nodes > m_max_nodes)
        {
            m_max_nodes = 0;
            if (!this->CreateSource(nullptr, num_nodes * sizeof(NodeSB), DXGI_FORMAT_R32G32B32A32_FLOAT, sizeof(NodeSB), m_nodes_view, &m_nodes)) { return; }
            m_max_nodes = num_nodes;
        }
        D3D11_MAPPED_SUBRESOURCE mapped;
        if (SUCCEEDED(m_context->Map(m_nodes.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped)))
        {
            std::memcpy(mapped.pData, nodes, num_nodes * sizeof(NodeSB));
            m_context->Unmap(m_nodes.Get(), 0);
        }
    }

    void Deform(Body& base, Vector3 const& center) override
    {
        BodyD3D11& body = static_cast<BodyD3D11&>(base);
        D3D11_MAPPED_SUBRESOURCE mapped;
        if (m_max_nodes == 0 || FAILED(m_context->Map(m_constants.Get(), 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) { return; }
        const Constants constants = { { center.x, center.y, center.z }, body.num_vertices };
        std::memcpy(mapped.pData, &constants, sizeof(constants));
        m_context->Unmap(m_constants.Get(), 0);

        // OGRE sets all of this itself before it runs a compute shader, and nothing else uses it
        ID3D11ShaderResourceView* sources[] = { m_nodes_view.Get(), body.numbers.Get(), body.vertices.Get() };
        m_context->CSSetShader(m_shader.Get(), nullptr, 0);
        m_context->CSSetConstantBuffers(0, 1, m_constants.GetAddressOf());
        m_context->CSSetShaderResources(0, 3, sources);
        m_context->CSSetUnorderedAccessViews(0, 1, body.result_view.GetAddressOf(), nullptr);
        m_context->Dispatch(static_cast<UINT>((body.num_vertices + GROUP_SIZE - 1) / GROUP_SIZE), 1, 1);
        ID3D11UnorderedAccessView* nothing = nullptr;
        m_context->CSSetUnorderedAccessViews(0, 1, &nothing, nullptr);
    }

    void Copy(Body& base) override
    {
        BodyD3D11& body = static_cast<BodyD3D11&>(base);
        UINT position = 0;
        for (HardwareVertexBufferSharedPtr const& target : body.targets)
        {
            const UINT size = static_cast<UINT>(target->getSizeInBytes());
            const D3D11_BOX box = { position, 0, 0, position + size, 1, 1 };
            m_context->CopySubresourceRegion(target->_getImpl<D3D11HardwareBuffer>()->getD3DBuffer(), 0, 0, 0, 0, body.result.Get(), 0, &box);
            position += size;
        }
    }

    bool IsDeviceCurrent() const override { return m_device.Get() == GetDevice(); }

private:
    ComPtr<ID3D11Device> m_device;
    ComPtr<ID3D11DeviceContext> m_context;
    ComPtr<ID3D11ComputeShader> m_shader;
    ComPtr<ID3D11Buffer> m_constants;
    ComPtr<ID3D11Buffer> m_nodes;
    ComPtr<ID3D11ShaderResourceView> m_nodes_view;
    size_t m_max_nodes = 0;
};

#endif // _WIN32

// ------------------------------------------------ OpenGL 4.3 ------------------------------------------------

#ifdef _WIN32
#   define ROR_GL_CALL __stdcall
#else
#   define ROR_GL_CALL
#endif

const char* const GLSL_START = R"(#version 430
layout(local_size_x = 64) in;
layout(std430, binding = 4) readonly buffer Nodes { vec4 nodes[]; };
layout(std430, binding = 5) readonly buffer Numbers { uvec4 all_numbers[]; };
layout(std430, binding = 6) readonly buffer Vertices { vec4 vertices[]; };
layout(std430, binding = 7) writeonly buffer Result { float result[]; };
uniform vec3 center;
uniform uint num_vertices;

vec3 node(uint number) { return nodes[number].xyz; }
vec3 normalised(vec3 v) { float square = dot(v, v); return (square > 0.0) ? v * inversesqrt(square) : v; }

void main()
{
    uint id = gl_GlobalInvocationID.x;
    if (id >= num_vertices) { return; }
    uvec4 numbers = all_numbers[id];
    vec3 coords = vertices[id * 2u].xyz;
    vec3 src_normal = vertices[id * 2u + 1u].xyz;
    vec3 ref = node(numbers.x);
)";

class FlexbodyGL : public FlexbodyGpu
{
    typedef unsigned int GLenum;
    typedef unsigned int GLuint;
    typedef int GLint;
    typedef int GLsizei;

    enum : GLenum
    {
        ARRAY_BUFFER = 0x8892, ARRAY_BUFFER_BINDING = 0x8894, COPY_READ_BUFFER = 0x8F36, COPY_WRITE_BUFFER = 0x8F37,
        SHADER_STORAGE_BUFFER = 0x90D2, SHADER_STORAGE_BUFFER_BINDING = 0x90D3,
        STATIC_DRAW = 0x88E4, STREAM_DRAW = 0x88E0, DYNAMIC_COPY = 0x88EA,
        CURRENT_PROGRAM = 0x8B8D, COMPUTE_SHADER = 0x91B9, COMPILE_STATUS = 0x8B81, LINK_STATUS = 0x8B82,
        MAJOR_VERSION = 0x821B, MINOR_VERSION = 0x821C, BUFFER_UPDATE_BARRIER_BIT = 0x00000200
    };

    enum Binding { NODES = 4, NUMBERS, VERTICES, RESULT }; //!< See the shader. OGRE starts at 0.

    // Taken from the driver, RoR isn't linked with OpenGL
    void   (ROR_GL_CALL* GetIntegerv)(GLenum, GLint*);
    GLuint (ROR_GL_CALL* CreateShader)(GLenum);
    void   (ROR_GL_CALL* ShaderSource)(GLuint, GLsizei, const char* const*, const GLint*);
    void   (ROR_GL_CALL* CompileShader)(GLuint);
    void   (ROR_GL_CALL* GetShaderiv)(GLuint, GLenum, GLint*);
    void   (ROR_GL_CALL* GetShaderInfoLog)(GLuint, GLsizei, GLsizei*, char*);
    void   (ROR_GL_CALL* DeleteShader)(GLuint);
    GLuint (ROR_GL_CALL* CreateProgram)();
    void   (ROR_GL_CALL* AttachShader)(GLuint, GLuint);
    void   (ROR_GL_CALL* LinkProgram)(GLuint);
    void   (ROR_GL_CALL* GetProgramiv)(GLuint, GLenum, GLint*);
    void   (ROR_GL_CALL* DeleteProgram)(GLuint);
    void   (ROR_GL_CALL* UseProgram)(GLuint);
    GLint  (ROR_GL_CALL* GetUniformLocation)(GLuint, const char*);
    void   (ROR_GL_CALL* Uniform3f)(GLint, float, float, float);
    void   (ROR_GL_CALL* Uniform1ui)(GLint, GLuint);
    void   (ROR_GL_CALL* GenBuffers)(GLsizei, GLuint*);
    void   (ROR_GL_CALL* DeleteBuffers)(GLsizei, const GLuint*);
    void   (ROR_GL_CALL* BindBuffer)(GLenum, GLuint);
    void   (ROR_GL_CALL* BindBufferBase)(GLenum, GLuint, GLuint);
    void   (ROR_GL_CALL* BufferData)(GLenum, ptrdiff_t, const void*, GLenum);
    void   (ROR_GL_CALL* CopyBufferSubData)(GLenum, GLenum, ptrdiff_t, ptrdiff_t, ptrdiff_t);
    void   (ROR_GL_CALL* DispatchCompute)(GLuint, GLuint, GLuint);
    void   (ROR_GL_CALL* MemoryBarrier_)(unsigned int);

    struct Target
    {
        HardwareVertexBufferSharedPtr buffer; //!< Kept so that OGRE doesn't delete it
        GLuint id;
    };

    struct BodyGL : public Body
    {
        BodyGL(FlexbodyGL& owner): gl(owner) { gl.GenBuffers(3, buffers); }
        ~BodyGL() { gl.DeleteBuffers(3, buffers); }

        FlexbodyGL& gl;
        GLuint num_vertices = 0;
        GLuint buffers[3]; //!< Numbers, vertices, result
        std::vector<Target> targets;
    };

    static void* FindFunction(const char* name)
    {
#ifdef _WIN32
        static HMODULE library = GetModuleHandleA("opengl32.dll");
        if (library == nullptr) { return nullptr; }
        typedef PROC (WINAPI* Finder)(LPCSTR);
        static Finder finder = reinterpret_cast<Finder>(GetProcAddress(library, "wglGetProcAddress"));
        void* function = finder ? reinterpret_cast<void*>(finder(name)) : nullptr;
        return function ? function : reinterpret_cast<void*>(GetProcAddress(library, name)); // The oldest functions are only there
#else
        typedef void* (*Finder)(const char*);
        static void* library = dlopen("libGL.so.1", RTLD_LAZY);
        static Finder finder = library ? reinterpret_cast<Finder>(dlsym(library, "glXGetProcAddressARB")) : nullptr;
        return finder ? finder(name) : nullptr;
#endif
    }

    template <typename T> void Find(T& function, const char* name)
    {
        function = reinterpret_cast<T>(FindFunction(name));
        m_has_functions &= (function != nullptr);
    }

    GLuint GetInteger(GLenum what)
    {
        GLint value = 0;
        GetIntegerv(what, &value);
        return static_cast<GLuint>(value);
    }

    void Upload(GLuint buffer, size_t num_bytes, void const* data, GLenum usage)
    {
        const GLuint previous = this->GetInteger(SHADER_STORAGE_BUFFER_BINDING); // OGRE remembers what it has bound
        BindBuffer(SHADER_STORAGE_BUFFER, buffer);
        BufferData(SHADER_STORAGE_BUFFER, static_cast<ptrdiff_t>(num_bytes), data, usage);
        BindBuffer(SHADER_STORAGE_BUFFER, previous);
    }

public:
    ~FlexbodyGL()
    {
        if (m_nodes != 0) { DeleteBuffers(1, &m_nodes); }
        if (m_program != 0) { DeleteProgram(m_program); }
    }

    bool Init()
    {
        this->Find(GetIntegerv, "glGetIntegerv");
        if (!m_has_functions) { return false; }
        const GLuint major = this->GetInteger(MAJOR_VERSION), minor = this->GetInteger(MINOR_VERSION);
        if (major < 4 || (major == 4 && minor < 3)) { return false; }

        this->Find(CreateShader, "glCreateShader");
        this->Find(ShaderSource, "glShaderSource");
        this->Find(CompileShader, "glCompileShader");
        this->Find(GetShaderiv, "glGetShaderiv");
        this->Find(GetShaderInfoLog, "glGetShaderInfoLog");
        this->Find(DeleteShader, "glDeleteShader");
        this->Find(CreateProgram, "glCreateProgram");
        this->Find(AttachShader, "glAttachShader");
        this->Find(LinkProgram, "glLinkProgram");
        this->Find(GetProgramiv, "glGetProgramiv");
        this->Find(DeleteProgram, "glDeleteProgram");
        this->Find(UseProgram, "glUseProgram");
        this->Find(GetUniformLocation, "glGetUniformLocation");
        this->Find(Uniform3f, "glUniform3f");
        this->Find(Uniform1ui, "glUniform1ui");
        this->Find(GenBuffers, "glGenBuffers");
        this->Find(DeleteBuffers, "glDeleteBuffers");
        this->Find(BindBuffer, "glBindBuffer");
        this->Find(BindBufferBase, "glBindBufferBase");
        this->Find(BufferData, "glBufferData");
        this->Find(CopyBufferSubData, "glCopyBufferSubData");
        this->Find(DispatchCompute, "glDispatchCompute");
        this->Find(MemoryBarrier_, "glMemoryBarrier");
        if (!m_has_functions) { return false; }

        const std::string source = std::string(GLSL_START) + SHADER_MAIN;
        const char* text = source.c_str();
        const GLuint shader = CreateShader(COMPUTE_SHADER);
        ShaderSource(shader, 1, &text, nullptr);
        CompileShader(shader);
        GLint is_ok = 0;
        GetShaderiv(shader, COMPILE_STATUS, &is_ok);
        if (!is_ok)
        {
            char message[1024] = {};
            GetShaderInfoLog(shader, sizeof(message), nullptr, message);
            LOG(fmt::format("[RoR|Flexbody] Compute shader: {}", message));
            DeleteShader(shader);
            return false;
        }
        m_program = CreateProgram();
        AttachShader(m_program, shader);
        LinkProgram(m_program);
        DeleteShader(shader); // The program still has it
        GetProgramiv(m_program, LINK_STATUS, &is_ok);
        m_center = GetUniformLocation(m_program, "center");
        m_num_vertices = GetUniformLocation(m_program, "num_vertices");
        GenBuffers(1, &m_nodes);
        return is_ok != 0;
    }

    std::unique_ptr<Body> CreateBody(Locator_t const* locators, Vector3 const* src_normals, size_t num_vertices,
        std::vector<HardwareVertexBufferSharedPtr> const& targets) override
    {
        std::vector<SourceVertex> vertices;
        std::vector<SourceNumbers> numbers;
        FillSource(locators, src_normals, num_vertices, vertices, numbers);

        auto body = std::make_unique<BodyGL>(*this);
        body->num_vertices = static_cast<GLuint>(num_vertices);
        this->Upload(body->buffers[0], num_vertices * sizeof(SourceNumbers), numbers.data(), STATIC_DRAW);
        this->Upload(body->buffers[1], num_vertices * sizeof(SourceVertex), vertices.data(), STATIC_DRAW);
        this->Upload(body->buffers[2], num_vertices * 2 * sizeof(Vector3), nullptr, DYNAMIC_COPY);
        for (HardwareVertexBufferSharedPtr const& buffer : targets)
        {
            // OGRE doesn't tell the number of a buffer, but it's bound after writing to it
            const std::vector<float> zeros(buffer->getSizeInBytes() / sizeof(float), 0.f);
            buffer->writeData(0, buffer->getSizeInBytes(), zeros.data());
            body->targets.push_back({ buffer, this->GetInteger(ARRAY_BUFFER_BINDING) });
        }
        return body;
    }

    void SetNodes(NodeSB const* nodes, size_t num_nodes) override
    {
        this->Upload(m_nodes, num_nodes * sizeof(NodeSB), nodes, STREAM_DRAW);
    }

    void Deform(Body& base, Vector3 const& center) override
    {
        BodyGL& body = static_cast<BodyGL&>(base);
        const GLuint previous_program = this->GetInteger(CURRENT_PROGRAM);
        const GLuint previous_buffer = this->GetInteger(SHADER_STORAGE_BUFFER_BINDING);
        UseProgram(m_program);
        Uniform3f(m_center, center.x, center.y, center.z);
        Uniform1ui(m_num_vertices, body.num_vertices);
        BindBufferBase(SHADER_STORAGE_BUFFER, NODES, m_nodes);
        BindBufferBase(SHADER_STORAGE_BUFFER, NUMBERS, body.buffers[0]);
        BindBufferBase(SHADER_STORAGE_BUFFER, VERTICES, body.buffers[1]);
        BindBufferBase(SHADER_STORAGE_BUFFER, RESULT, body.buffers[2]);
        DispatchCompute(static_cast<GLuint>((body.num_vertices + GROUP_SIZE - 1) / GROUP_SIZE), 1, 1);
        UseProgram(previous_program);
        BindBuffer(SHADER_STORAGE_BUFFER, previous_buffer);
        m_needs_barrier = true;
    }

    void Copy(Body& base) override
    {
        if (m_needs_barrier)
        {
            MemoryBarrier_(BUFFER_UPDATE_BARRIER_BIT);
            m_needs_barrier = false;
        }
        BodyGL& body = static_cast<BodyGL&>(base);
        BindBuffer(COPY_READ_BUFFER, body.buffers[2]);
        ptrdiff_t position = 0;
        for (Target const& target : body.targets)
        {
            const ptrdiff_t size = static_cast<ptrdiff_t>(target.buffer->getSizeInBytes());
            BindBuffer(COPY_WRITE_BUFFER, target.id);
            CopyBufferSubData(COPY_READ_BUFFER, COPY_WRITE_BUFFER, position, 0, size);
            position += size;
        }
        BindBuffer(COPY_READ_BUFFER, 0); // Like OGRE does
        BindBuffer(COPY_WRITE_BUFFER, 0);
    }

private:
    bool m_has_functions = true;
    bool m_needs_barrier = false;
    GLuint m_program = 0;
    GLuint m_nodes = 0;
    GLint m_center = -1;
    GLint m_num_vertices = -1;
};

template <typename T> std::unique_ptr<FlexbodyGpu> CreateIfPossible()
{
    auto gpu = std::make_unique<T>();
    if (!gpu->Init()) { return nullptr; }
    return gpu;
}

} // namespace

FlexbodyGpu::FlexbodyGpu()
{
    static int s_last_serial = 0;
    m_serial = ++s_last_serial;
}

std::unique_ptr<FlexbodyGpu> FlexbodyGpu::Create()
{
    std::unique_ptr<FlexbodyGpu> gpu;
    const String& render_system = Root::getSingleton().getRenderSystem()->getName();
#ifdef _WIN32
    if (render_system.find("Direct3D11") != String::npos)
    {
        gpu = CreateIfPossible<FlexbodyD3D11>();
    }
#endif
    if (render_system.find("OpenGL 3+") != String::npos)
    {
        gpu = CreateIfPossible<FlexbodyGL>();
    }
    LOG(fmt::format("[RoR|Flexbody] {}: vehicle bodies are deformed on the {}", render_system, gpu ? "graphics card" : "processor"));
    return gpu;
}
