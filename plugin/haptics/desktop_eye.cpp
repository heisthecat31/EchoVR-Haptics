// Desktop Eye: redraws Echo's desktop window so it can show the right eye instead of the game's own
// copy of the left eye.
//
// D3D12 (what Echo uses): just before each IDXGISwapChain::Present we draw from the game's own eye
// textures, so the view keeps the game's full rendered FOV. D3D11 fallback: an Oculus mirror texture
// (undistorted, symmetric FOV), which only shows the headset's real FOV.
#include "desktop_eye.h"
#include "detours.h"
#include <d3d11.h>
#include <d3d12.h>
#include <dxgi1_4.h>
#include <d3dcompiler.h>
#include <atomic>
#include <cstdio>
#include <cstring>
#include <cstdarg>
#include <cmath>

#pragma comment(lib, "d3d11.lib")
#pragma comment(lib, "d3d12.lib")
#pragma comment(lib, "user32.lib")

void LogMessage(const char* fmt, ...);   // patches.cpp

// ---- LibOVR (SDK 1.x C API) --------------------------------------------------------------------
typedef int ovrResult;
typedef void* ovrSession;
typedef void* ovrTextureSwapChain;
typedef void* ovrMirrorTexture;

struct ovrMirrorTextureDesc {
    int Format;
    int Width;
    int Height;
    unsigned int MiscFlags;
    unsigned int MirrorOptions;
};

const int OVR_FORMAT_R8G8B8A8_UNORM_SRGB = 5;
const int OVR_FORMAT_B8G8R8A8_UNORM_SRGB = 7;
const unsigned ovrTextureMisc_DX_Typeless = 0x0001;
const unsigned ovrMirrorOption_ForceSymmetricFov = 0x0040;   // Default (0) = undistorted, both eyes

typedef ovrResult(__cdecl* pf_CommitTextureSwapChain)(ovrSession, ovrTextureSwapChain);
typedef ovrResult(__cdecl* pf_CreateMirrorTextureWithOptionsDX)(ovrSession, IUnknown*, const ovrMirrorTextureDesc*, ovrMirrorTexture*);
typedef ovrResult(__cdecl* pf_GetMirrorTextureBufferDX)(ovrSession, ovrMirrorTexture, IID, void**);
typedef void(__cdecl* pf_DestroyMirrorTexture)(ovrSession, ovrMirrorTexture);

static pf_CommitTextureSwapChain Real_CommitTextureSwapChain = nullptr;
static pf_CreateMirrorTextureWithOptionsDX ovr_CreateMirrorTextureWithOptionsDX = nullptr;
static pf_GetMirrorTextureBufferDX ovr_GetMirrorTextureBufferDX = nullptr;
static pf_DestroyMirrorTexture ovr_DestroyMirrorTexture = nullptr;

typedef HRESULT(STDMETHODCALLTYPE* pf_Present)(IDXGISwapChain*, UINT, UINT);
static pf_Present Real_Present = nullptr;

// ---- State --------------------------------------------------------------------------------------
static std::atomic<int> g_Mode{ DESKTOP_EYE_LEFT };
static std::atomic<ovrSession> g_Session{ nullptr };
static std::atomic<float> g_EyeAspect{ 0.0f };   // width / height of one eye with symmetric FOV; 0 = unknown

// Render-thread only (Present).
static ID3D11Device* g_Device = nullptr;
static ID3D11VertexShader* g_VS = nullptr;
static ID3D11PixelShader* g_PS = nullptr;
static ID3D11Buffer* g_CB = nullptr;
static ID3D11SamplerState* g_Sampler = nullptr;
static ID3D11RasterizerState* g_Raster = nullptr;
static ID3D11BlendState* g_Blend = nullptr;
static ID3D11DepthStencilState* g_Depth = nullptr;
static bool g_ResourcesFailed = false;

static ovrMirrorTexture g_Mirror = nullptr;
static ovrSession g_MirrorSession = nullptr;
static ID3D11ShaderResourceView* g_MirrorSRV = nullptr;
static int g_MirrorW = 0, g_MirrorH = 0;
static DXGI_FORMAT g_MirrorViewFormat = DXGI_FORMAT_UNKNOWN;
static std::atomic<int> g_MirrorFailedMode{ -1 };   // don't retry a failed create every frame until the mode changes

// One line per reason, the first time it happens (the draw runs every frame).
static std::atomic<unsigned> g_Logged{ 0 };
static void LogOnce(unsigned bit, const char* fmt, ...) {
    if (g_Logged.fetch_or(bit) & bit) return;
    char msg[400];
    va_list args;
    va_start(args, fmt);
    vsnprintf(msg, sizeof(msg), fmt, args);
    va_end(args);
    LogMessage("desktop eye: %s", msg);
}

template <class T> static void SafeRelease(T*& p) { if (p) { p->Release(); p = nullptr; } }

struct MirrorConstants {
    float rectLeft[4];    // u0, v0, uSize, vSize in the mirror texture
    float rectRight[4];
    float mode[4];
};

static const char* SHADER_SOURCE = R"(
cbuffer C : register(b0) { float4 rectLeft; float4 rectRight; float4 mode; };
Texture2D mirrorTex : register(t0);
SamplerState samp : register(s0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V VSMain(uint id : SV_VertexID) {
    V o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uv;
    return o;
}
float4 PSMain(V i) : SV_Target {
    return float4(mirrorTex.Sample(samp, rectRight.xy + i.uv * rectRight.zw).rgb, 1);
}
)";

typedef HRESULT(WINAPI* pf_D3DCompile)(LPCVOID, SIZE_T, LPCSTR, const D3D_SHADER_MACRO*, ID3DInclude*, LPCSTR, LPCSTR,
                                       UINT, UINT, ID3DBlob**, ID3DBlob**);

static void ReleaseMirror() {
    SafeRelease(g_MirrorSRV);
    if (g_Mirror && g_MirrorSession && ovr_DestroyMirrorTexture) ovr_DestroyMirrorTexture(g_MirrorSession, g_Mirror);
    g_Mirror = nullptr;
    g_MirrorSession = nullptr;
    g_MirrorW = g_MirrorH = 0;
}

static void ReleaseResources() {
    ReleaseMirror();
    SafeRelease(g_VS); SafeRelease(g_PS); SafeRelease(g_CB); SafeRelease(g_Sampler);
    SafeRelease(g_Raster); SafeRelease(g_Blend); SafeRelease(g_Depth);
    SafeRelease(g_Device);
}

static bool CreateResources(ID3D11Device* device) {
    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    pf_D3DCompile compile = compiler ? (pf_D3DCompile)GetProcAddress(compiler, "D3DCompile") : nullptr;
    if (!compile) { LogMessage("desktop eye: d3dcompiler_47.dll not available"); return false; }

    ID3DBlob *vs = nullptr, *ps = nullptr, *err = nullptr;
    size_t len = strlen(SHADER_SOURCE);
    if (FAILED(compile(SHADER_SOURCE, len, "desktop_eye", nullptr, nullptr, "VSMain", "vs_4_0", 0, 0, &vs, &err)) ||
        FAILED(compile(SHADER_SOURCE, len, "desktop_eye", nullptr, nullptr, "PSMain", "ps_4_0", 0, 0, &ps, &err))) {
        LogMessage("desktop eye: shader compile failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
        SafeRelease(vs); SafeRelease(ps); SafeRelease(err);
        return false;
    }
    bool ok = SUCCEEDED(device->CreateVertexShader(vs->GetBufferPointer(), vs->GetBufferSize(), nullptr, &g_VS)) &&
              SUCCEEDED(device->CreatePixelShader(ps->GetBufferPointer(), ps->GetBufferSize(), nullptr, &g_PS));
    SafeRelease(vs); SafeRelease(ps); SafeRelease(err);

    D3D11_BUFFER_DESC cb = {};
    cb.ByteWidth = sizeof(MirrorConstants);
    cb.Usage = D3D11_USAGE_DYNAMIC;
    cb.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    cb.CPUAccessFlags = D3D11_CPU_ACCESS_WRITE;
    ok = ok && SUCCEEDED(device->CreateBuffer(&cb, nullptr, &g_CB));

    D3D11_SAMPLER_DESC sd = {};
    sd.Filter = D3D11_FILTER_MIN_MAG_MIP_LINEAR;
    sd.AddressU = sd.AddressV = sd.AddressW = D3D11_TEXTURE_ADDRESS_CLAMP;
    sd.MaxLOD = D3D11_FLOAT32_MAX;
    ok = ok && SUCCEEDED(device->CreateSamplerState(&sd, &g_Sampler));

    D3D11_RASTERIZER_DESC rd = {};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    ok = ok && SUCCEEDED(device->CreateRasterizerState(&rd, &g_Raster));

    D3D11_BLEND_DESC bd = {};
    bd.RenderTarget[0].RenderTargetWriteMask = D3D11_COLOR_WRITE_ENABLE_ALL;
    ok = ok && SUCCEEDED(device->CreateBlendState(&bd, &g_Blend));

    D3D11_DEPTH_STENCIL_DESC dd = {};
    dd.DepthEnable = FALSE;
    dd.StencilEnable = FALSE;
    ok = ok && SUCCEEDED(device->CreateDepthStencilState(&dd, &g_Depth));

    if (!ok) LogMessage("desktop eye: couldn't create D3D11 resources");
    return ok;
}

// The mirror's view format passes the runtime's encoded pixels straight through to the back buffer:
// an sRGB back buffer decodes then re-encodes, a UNORM one copies the bytes as they are.
static void MirrorFormatFor(DXGI_FORMAT backBuffer, int& ovrFormat, DXGI_FORMAT& viewFormat) {
    switch (backBuffer) {
    case DXGI_FORMAT_B8G8R8A8_UNORM:
    case DXGI_FORMAT_B8G8R8A8_TYPELESS:
        ovrFormat = OVR_FORMAT_B8G8R8A8_UNORM_SRGB; viewFormat = DXGI_FORMAT_B8G8R8A8_UNORM; break;
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
        ovrFormat = OVR_FORMAT_B8G8R8A8_UNORM_SRGB; viewFormat = DXGI_FORMAT_B8G8R8A8_UNORM_SRGB; break;
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
        ovrFormat = OVR_FORMAT_R8G8B8A8_UNORM_SRGB; viewFormat = DXGI_FORMAT_R8G8B8A8_UNORM_SRGB; break;
    default:
        ovrFormat = OVR_FORMAT_R8G8B8A8_UNORM_SRGB; viewFormat = DXGI_FORMAT_R8G8B8A8_UNORM; break;
    }
}

static bool EnsureMirror(ID3D11Device* device, ovrSession session, const D3D11_TEXTURE2D_DESC& bb, int mode) {
    float aspect = g_EyeAspect.load();
    if (aspect <= 0.1f || aspect > 4.0f) aspect = 0.9f;   // roughly a Rift eye, until ovr_GetHmdDesc tells us
    int h = (int)bb.Height;
    if (h > 2048) h = 2048;
    int halfW = (int)(h * aspect + 0.5f);
    int w = halfW * 2;

    int ovrFormat;
    DXGI_FORMAT viewFormat;
    MirrorFormatFor(bb.Format, ovrFormat, viewFormat);

    if (g_Mirror && g_MirrorSession == session && g_MirrorW == w && g_MirrorH == h && g_MirrorViewFormat == viewFormat)
        return true;
    ReleaseMirror();
    if (g_MirrorFailedMode == mode) return false;

    ovrMirrorTextureDesc desc = {};
    desc.Format = ovrFormat;
    desc.Width = w;
    desc.Height = h;
    desc.MiscFlags = ovrTextureMisc_DX_Typeless;
    desc.MirrorOptions = ovrMirrorOption_ForceSymmetricFov;
    ovrResult rc = ovr_CreateMirrorTextureWithOptionsDX(session, device, &desc, &g_Mirror);
    if (rc < 0 || !g_Mirror) {
        LogMessage("desktop eye: ovr_CreateMirrorTextureWithOptionsDX failed (%d)", rc);
        g_Mirror = nullptr;
        g_MirrorFailedMode = mode;
        return false;
    }
    g_MirrorSession = session;

    ID3D11Texture2D* tex = nullptr;
    rc = ovr_GetMirrorTextureBufferDX(session, g_Mirror, __uuidof(ID3D11Texture2D), (void**)&tex);
    if (rc < 0 || !tex) {
        LogMessage("desktop eye: ovr_GetMirrorTextureBufferDX failed (%d)", rc);
        ReleaseMirror();
        g_MirrorFailedMode = mode;
        return false;
    }
    D3D11_SHADER_RESOURCE_VIEW_DESC sv = {};
    sv.Format = viewFormat;
    sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
    sv.Texture2D.MipLevels = 1;
    HRESULT hr = device->CreateShaderResourceView(tex, &sv, &g_MirrorSRV);
    tex->Release();
    if (FAILED(hr)) {
        LogMessage("desktop eye: couldn't view the mirror texture (0x%08lx)", (unsigned long)hr);
        ReleaseMirror();
        g_MirrorFailedMode = mode;
        return false;
    }
    g_MirrorW = w;
    g_MirrorH = h;
    g_MirrorViewFormat = viewFormat;
    LogMessage("desktop eye: mirror %dx%d created for a %ux%u window", w, h, bb.Width, bb.Height);
    return true;
}

// Saves and restores everything the draw changes on the game's immediate context.
struct ContextState {
    ID3D11InputLayout* layout = nullptr;
    D3D11_PRIMITIVE_TOPOLOGY topology = D3D11_PRIMITIVE_TOPOLOGY_UNDEFINED;
    ID3D11VertexShader* vs = nullptr;
    ID3D11PixelShader* ps = nullptr;
    ID3D11GeometryShader* gs = nullptr;
    ID3D11HullShader* hs = nullptr;
    ID3D11DomainShader* ds = nullptr;
    ID3D11ShaderResourceView* srv = nullptr;
    ID3D11SamplerState* sampler = nullptr;
    ID3D11Buffer* cb = nullptr;
    ID3D11RasterizerState* raster = nullptr;
    D3D11_VIEWPORT viewports[D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE];
    UINT viewportCount = D3D11_VIEWPORT_AND_SCISSORRECT_OBJECT_COUNT_PER_PIPELINE;
    ID3D11RenderTargetView* rtvs[D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT] = {};
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11BlendState* blend = nullptr;
    float blendFactor[4] = {};
    UINT sampleMask = 0;
    ID3D11DepthStencilState* depth = nullptr;
    UINT stencilRef = 0;

    void Save(ID3D11DeviceContext* c) {
        c->IAGetInputLayout(&layout);
        c->IAGetPrimitiveTopology(&topology);
        c->VSGetShader(&vs, nullptr, nullptr);
        c->PSGetShader(&ps, nullptr, nullptr);
        c->GSGetShader(&gs, nullptr, nullptr);
        c->HSGetShader(&hs, nullptr, nullptr);
        c->DSGetShader(&ds, nullptr, nullptr);
        c->PSGetShaderResources(0, 1, &srv);
        c->PSGetSamplers(0, 1, &sampler);
        c->PSGetConstantBuffers(0, 1, &cb);
        c->RSGetState(&raster);
        c->RSGetViewports(&viewportCount, viewports);
        c->OMGetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, &dsv);
        c->OMGetBlendState(&blend, blendFactor, &sampleMask);
        c->OMGetDepthStencilState(&depth, &stencilRef);
    }
    void Restore(ID3D11DeviceContext* c) {
        c->IASetInputLayout(layout);
        c->IASetPrimitiveTopology(topology);
        c->VSSetShader(vs, nullptr, 0);
        c->PSSetShader(ps, nullptr, 0);
        c->GSSetShader(gs, nullptr, 0);
        c->HSSetShader(hs, nullptr, 0);
        c->DSSetShader(ds, nullptr, 0);
        c->PSSetShaderResources(0, 1, &srv);
        c->PSSetSamplers(0, 1, &sampler);
        c->PSSetConstantBuffers(0, 1, &cb);
        c->RSSetState(raster);
        c->RSSetViewports(viewportCount, viewports);
        c->OMSetRenderTargets(D3D11_SIMULTANEOUS_RENDER_TARGET_COUNT, rtvs, dsv);
        c->OMSetBlendState(blend, blendFactor, sampleMask);
        c->OMSetDepthStencilState(depth, stencilRef);

        SafeRelease(layout); SafeRelease(vs); SafeRelease(ps); SafeRelease(gs); SafeRelease(hs); SafeRelease(ds);
        SafeRelease(srv); SafeRelease(sampler); SafeRelease(cb); SafeRelease(raster);
        for (auto& r : rtvs) SafeRelease(r);
        SafeRelease(dsv); SafeRelease(blend); SafeRelease(depth);
    }
};

static void DrawMirror(IDXGISwapChain* swapChain, int mode, ovrSession session) {
    ID3D11Device* device = nullptr;
    if (FAILED(swapChain->GetDevice(__uuidof(ID3D11Device), (void**)&device))) {
        LogOnce(0x4, "the desktop swap chain isn't D3D11, skipped");
        return;
    }

    if (device != g_Device) {
        ReleaseResources();
        g_ResourcesFailed = false;
        g_Device = device;
        g_Device->AddRef();
    }
    if (!g_VS && !g_ResourcesFailed) g_ResourcesFailed = !CreateResources(device);
    if (g_ResourcesFailed) { device->Release(); return; }

    ID3D11Texture2D* backBuffer = nullptr;
    if (FAILED(swapChain->GetBuffer(0, __uuidof(ID3D11Texture2D), (void**)&backBuffer))) { device->Release(); return; }
    D3D11_TEXTURE2D_DESC bb;
    backBuffer->GetDesc(&bb);
    LogOnce(0x8, "desktop back buffer %ux%u format %d samples %u", bb.Width, bb.Height, (int)bb.Format, bb.SampleDesc.Count);
    if (bb.SampleDesc.Count != 1) LogOnce(0x10, "multisampled back buffer, skipped");

    ID3D11RenderTargetView* rtv = nullptr;
    if (bb.SampleDesc.Count == 1 && EnsureMirror(device, session, bb, mode)) {
        D3D11_RENDER_TARGET_VIEW_DESC rd = {};
        rd.ViewDimension = D3D11_RTV_DIMENSION_TEXTURE2D;
        rd.Format = bb.Format == DXGI_FORMAT_R8G8B8A8_TYPELESS ? DXGI_FORMAT_R8G8B8A8_UNORM
                  : bb.Format == DXGI_FORMAT_B8G8R8A8_TYPELESS ? DXGI_FORMAT_B8G8R8A8_UNORM : bb.Format;
        device->CreateRenderTargetView(backBuffer, &rd, &rtv);
    }

    if (rtv) {
        ID3D11DeviceContext* ctx = nullptr;
        device->GetImmediateContext(&ctx);

        // Crop each eye's half of the mirror to the window's aspect, around its centre.
        float eyeAspect = (float)(g_MirrorW / 2) / (float)g_MirrorH;
        float windowAspect = (float)bb.Width / (float)bb.Height;
        float cw = 1.0f, ch = 1.0f;
        if (windowAspect > eyeAspect) ch = eyeAspect / windowAspect;
        else cw = windowAspect / eyeAspect;
        MirrorConstants k = {};
        float u = 0.5f * (1.0f - cw) * 0.5f, v = 0.5f * (1.0f - ch);
        k.rectLeft[0] = u;         k.rectLeft[1] = v;  k.rectLeft[2] = cw * 0.5f;  k.rectLeft[3] = ch;
        k.rectRight[0] = 0.5f + u; k.rectRight[1] = v; k.rectRight[2] = cw * 0.5f; k.rectRight[3] = ch;
        k.mode[0] = (float)mode;

        ContextState saved;
        saved.Save(ctx);

        D3D11_MAPPED_SUBRESOURCE mapped;
        if (SUCCEEDED(ctx->Map(g_CB, 0, D3D11_MAP_WRITE_DISCARD, 0, &mapped))) {
            memcpy(mapped.pData, &k, sizeof(k));
            ctx->Unmap(g_CB, 0);

            D3D11_VIEWPORT vp = { 0.0f, 0.0f, (float)bb.Width, (float)bb.Height, 0.0f, 1.0f };
            ctx->OMSetRenderTargets(1, &rtv, nullptr);
            ctx->OMSetBlendState(g_Blend, nullptr, 0xffffffff);
            ctx->OMSetDepthStencilState(g_Depth, 0);
            ctx->RSSetState(g_Raster);
            ctx->RSSetViewports(1, &vp);
            ctx->IASetInputLayout(nullptr);
            ctx->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
            ctx->VSSetShader(g_VS, nullptr, 0);
            ctx->PSSetShader(g_PS, nullptr, 0);
            ctx->GSSetShader(nullptr, nullptr, 0);
            ctx->HSSetShader(nullptr, nullptr, 0);
            ctx->DSSetShader(nullptr, nullptr, 0);
            ctx->PSSetShaderResources(0, 1, &g_MirrorSRV);
            ctx->PSSetSamplers(0, 1, &g_Sampler);
            ctx->PSSetConstantBuffers(0, 1, &g_CB);
            ctx->Draw(3, 0);
        }

        saved.Restore(ctx);
        ctx->Release();
        rtv->Release();
    }
    backBuffer->Release();
    device->Release();
}

// ---- D3D12 (this Echo build renders with D3D12) -------------------------------------------------
// The Oculus mirror texture shows only what the headset's lenses show (the real HMD FOV), so with a
// widened FOV it looks zoomed in next to Echo's own view. Instead we read the game's eye images
// directly: the eye layer it submits (ovr_SubmitFrame / ovr_EndFrame) names its swap chains,
// viewports and FOVs, and ovr_CommitTextureSwapChain tells us which buffer of each chain was just
// finished. Right before Present we draw the right eye into the back buffer on the
// game's command queue, which already holds that frame's eye rendering ahead of us.
static std::atomic<ID3D12CommandQueue*> g_Queue{ nullptr };

typedef ovrResult(__cdecl* pf_GetTextureSwapChainCurrentIndex)(ovrSession, ovrTextureSwapChain, int*);
typedef ovrResult(__cdecl* pf_GetTextureSwapChainBufferDX)(ovrSession, ovrTextureSwapChain, int, IID, void**);
typedef ovrResult(__cdecl* pf_SubmitFrame)(ovrSession, long long, const void*, const void* const*, unsigned int);
static pf_GetTextureSwapChainCurrentIndex ovr_GetTextureSwapChainCurrentIndex = nullptr;
static pf_GetTextureSwapChainBufferDX ovr_GetTextureSwapChainBufferDX = nullptr;
static pf_SubmitFrame Real_SubmitFrame = nullptr;
static pf_SubmitFrame Real_EndFrame = nullptr;

struct EyeLayer {
    ovrTextureSwapChain chain[2] = {};
    int viewport[2][4] = {};   // x, y, w, h in pixels
    float fov[2][4] = {};      // Up, Down, Left, Right tangents
    bool valid = false;
};

// Written on the game's frame-submit thread, read in Present.
static SRWLOCK g_EyeLock = SRWLOCK_INIT;
static EyeLayer g_EyeLayer;
const int MAX_CHAINS = 16;
static ovrTextureSwapChain g_Chains[MAX_CHAINS] = {};
static int g_ChainIndex[MAX_CHAINS] = {};   // buffer index of each chain's last commit

static void RecordCommit(ovrSession session, ovrTextureSwapChain chain) {
    if (!ovr_GetTextureSwapChainCurrentIndex) return;
    int index = -1;
    if (ovr_GetTextureSwapChainCurrentIndex(session, chain, &index) < 0 || index < 0) return;
    AcquireSRWLockExclusive(&g_EyeLock);
    int slot = -1;
    for (int i = 0; i < MAX_CHAINS; ++i) {
        if (g_Chains[i] == chain) { slot = i; break; }
        if (!g_Chains[i] && slot < 0) slot = i;
    }
    if (slot < 0) slot = (int)(((uintptr_t)chain >> 4) % MAX_CHAINS);   // table full: reuse a slot
    g_Chains[slot] = chain;
    g_ChainIndex[slot] = index;
    ReleaseSRWLockExclusive(&g_EyeLock);
}

static int CommittedIndexLocked(ovrTextureSwapChain chain) {
    for (int i = 0; i < MAX_CHAINS; ++i)
        if (g_Chains[i] == chain) return g_ChainIndex[i];
    return -1;
}

static bool IsKnownChainLocked(const void* p) {
    if (!p) return false;
    for (int i = 0; i < MAX_CHAINS; ++i)
        if (g_Chains[i] == p) return true;
    return false;
}

// Layer types that start with ColorTexture[2], Viewport[2], Fov[2] after the header:
// EyeFov (1), EyeFovDepth (2 / 11), EyeFovMultires (7).
static void RecordLayers(const void* const* layers, unsigned count) {
    if (!layers) return;
    for (unsigned i = 0; i < count; ++i) {
        const unsigned char* layer = (const unsigned char*)layers[i];
        if (!layer) continue;
        int type = *(const int*)layer;
        if (type != 1 && type != 2 && type != 7 && type != 11) continue;
        // The header's size changed between SDK versions, so find ColorTexture[0] by looking for a
        // swap chain the game has committed.
        AcquireSRWLockExclusive(&g_EyeLock);
        size_t off = 0;
        for (size_t o = 8; o <= 8 + 256; o += 8) {
            if (IsKnownChainLocked(*(void* const*)(layer + o))) { off = o; break; }
        }
        if (off) {
            EyeLayer e;
            memcpy(e.chain, layer + off, sizeof(e.chain));
            memcpy(e.viewport, layer + off + 16, sizeof(e.viewport));
            memcpy(e.fov, layer + off + 48, sizeof(e.fov));
            if (!e.chain[1]) e.chain[1] = e.chain[0];
            e.valid = true;
            bool first = !g_EyeLayer.valid;
            g_EyeLayer = e;
            ReleaseSRWLockExclusive(&g_EyeLock);
            if (first) {
                LogMessage("desktop eye: eye layer type %d (header %zu bytes): left %dx%d at %d,%d  right %dx%d at %d,%d  "
                           "left FOV U%.3f D%.3f L%.3f R%.3f  right FOV U%.3f D%.3f L%.3f R%.3f  %s",
                           type, off, e.viewport[0][2], e.viewport[0][3], e.viewport[0][0], e.viewport[0][1],
                           e.viewport[1][2], e.viewport[1][3], e.viewport[1][0], e.viewport[1][1],
                           e.fov[0][0], e.fov[0][1], e.fov[0][2], e.fov[0][3], e.fov[1][0], e.fov[1][1], e.fov[1][2], e.fov[1][3],
                           e.chain[0] == e.chain[1] ? "shared texture" : "one texture per eye");
            }
            return;
        }
        ReleaseSRWLockExclusive(&g_EyeLock);
    }
}

static ovrResult __cdecl Hooked_SubmitFrame(ovrSession s, long long frame, const void* scale, const void* const* layers, unsigned count) {
    RecordLayers(layers, count);
    return Real_SubmitFrame(s, frame, scale, layers, count);
}
static ovrResult __cdecl Hooked_EndFrame(ovrSession s, long long frame, const void* scale, const void* const* layers, unsigned count) {
    RecordLayers(layers, count);
    return Real_EndFrame(s, frame, scale, layers, count);
}

struct EyeConstants {
    float vp[2][4];    // each eye's viewport in its texture: u0, v0, uSize, vSize
    float fov[2][4];   // Left, Right, Up, Down tangents
    float view[4];     // shown area in tangent space: x left, x right, y top, y bottom
    float flags[4];    // use left eye, use right eye, sRGB-encode the result
};

static const char* EYES_SHADER = R"(
cbuffer C : register(b0) { float4 vp[2]; float4 fov[2]; float4 view; float4 flags; };
Texture2D eyeTex[2] : register(t0);
SamplerState samp : register(s0);
struct V { float4 pos : SV_Position; float2 uv : TEXCOORD0; };
V VSMain(uint id : SV_VertexID) {
    V o;
    float2 uv = float2((id << 1) & 2, id & 2);
    o.pos = float4(uv * float2(2, -2) + float2(-1, 1), 0, 1);
    o.uv = uv;
    return o;
}
float4 Eye(uint e, float2 t) {
    float4 f = fov[e];
    float2 uv = float2((t.x + f.x) / (f.x + f.y), (f.z - t.y) / (f.z + f.w));
    float inside = all(uv >= 0) && all(uv <= 1) ? 1 : 0;
    float3 c = eyeTex[e].SampleLevel(samp, vp[e].xy + saturate(uv) * vp[e].zw, 0).rgb;
    return float4(c * inside, inside);
}
float3 ToSrgb(float3 c) {
    c = saturate(c);
    return c <= 0.0031308 ? c * 12.92 : 1.055 * pow(c, 1.0 / 2.4) - 0.055;
}
float4 PSMain(V i) : SV_Target {
    float2 t = float2(lerp(view.x, view.y, i.uv.x), lerp(view.z, view.w, i.uv.y));
    float4 sum = 0;
    if (flags.x > 0.5) sum += Eye(0, t);
    if (flags.y > 0.5) sum += Eye(1, t);
    float3 c = sum.w > 0 ? sum.rgb / sum.w : 0;
    if (flags.z > 0.5) c = ToSrgb(c);
    return float4(c, 1);
}
)";

namespace d12 {
const UINT MAX_BUFFERS = 8;
static ID3D12Device* device = nullptr;
static ID3D12RootSignature* rootSig = nullptr;
static ID3D12PipelineState* pso = nullptr;
static DXGI_FORMAT psoFormat = DXGI_FORMAT_UNKNOWN;
static ID3D12DescriptorHeap* rtvHeap = nullptr;
static ID3D12DescriptorHeap* srvHeap = nullptr;   // two SRVs per back buffer
static UINT rtvStride = 0, srvStride = 0;
static ID3D12CommandAllocator* allocators[MAX_BUFFERS] = {};
static UINT64 allocatorFence[MAX_BUFFERS] = {};
static ID3D12GraphicsCommandList* list = nullptr;
static ID3D12Fence* fence = nullptr;
static UINT64 fenceValue = 0;
static HANDLE fenceEvent = nullptr;
static bool failed = false;
static ID3DBlob* vsBlob = nullptr;
static ID3DBlob* psBlob = nullptr;

static void ReleaseAll() {
    if (fence && fenceValue && fence->GetCompletedValue() < fenceValue) {
        fence->SetEventOnCompletion(fenceValue, fenceEvent);
        WaitForSingleObject(fenceEvent, 2000);
    }
    SafeRelease(pso); SafeRelease(rootSig); SafeRelease(rtvHeap); SafeRelease(srvHeap);
    for (auto& a : allocators) SafeRelease(a);
    memset(allocatorFence, 0, sizeof(allocatorFence));
    SafeRelease(list); SafeRelease(fence);
    SafeRelease(device);
    psoFormat = DXGI_FORMAT_UNKNOWN;
    fenceValue = 0;
}

static bool CreateBase(ID3D12Device* dev) {
    device = dev;
    device->AddRef();

    HMODULE compiler = LoadLibraryW(L"d3dcompiler_47.dll");
    pf_D3DCompile compile = compiler ? (pf_D3DCompile)GetProcAddress(compiler, "D3DCompile") : nullptr;
    if (!compile) { LogMessage("desktop eye: d3dcompiler_47.dll not available"); return false; }
    ID3DBlob* err = nullptr;
    size_t len = strlen(EYES_SHADER);
    if (!vsBlob && FAILED(compile(EYES_SHADER, len, "desktop_eye", nullptr, nullptr, "VSMain", "vs_5_0", 0, 0, &vsBlob, &err))) {
        LogMessage("desktop eye: VS compile failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
        SafeRelease(err);
        return false;
    }
    if (!psBlob && FAILED(compile(EYES_SHADER, len, "desktop_eye", nullptr, nullptr, "PSMain", "ps_5_0", 0, 0, &psBlob, &err))) {
        LogMessage("desktop eye: PS compile failed: %s", err ? (const char*)err->GetBufferPointer() : "?");
        SafeRelease(err);
        return false;
    }

    // Root signature: b0 = root constants, t0-t1 = SRV table, s0 = static linear clamp sampler.
    D3D12_DESCRIPTOR_RANGE range = {};
    range.RangeType = D3D12_DESCRIPTOR_RANGE_TYPE_SRV;
    range.NumDescriptors = 2;
    D3D12_ROOT_PARAMETER params[2] = {};
    params[0].ParameterType = D3D12_ROOT_PARAMETER_TYPE_32BIT_CONSTANTS;
    params[0].Constants.Num32BitValues = sizeof(EyeConstants) / 4;
    params[0].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    params[1].ParameterType = D3D12_ROOT_PARAMETER_TYPE_DESCRIPTOR_TABLE;
    params[1].DescriptorTable.NumDescriptorRanges = 1;
    params[1].DescriptorTable.pDescriptorRanges = &range;
    params[1].ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_STATIC_SAMPLER_DESC sampler = {};
    sampler.Filter = D3D12_FILTER_MIN_MAG_MIP_LINEAR;
    sampler.AddressU = sampler.AddressV = sampler.AddressW = D3D12_TEXTURE_ADDRESS_MODE_CLAMP;
    sampler.MaxLOD = D3D12_FLOAT32_MAX;
    sampler.ShaderVisibility = D3D12_SHADER_VISIBILITY_PIXEL;
    D3D12_ROOT_SIGNATURE_DESC rs = {};
    rs.NumParameters = 2;
    rs.pParameters = params;
    rs.NumStaticSamplers = 1;
    rs.pStaticSamplers = &sampler;
    ID3DBlob* rsBlob = nullptr;
    if (FAILED(D3D12SerializeRootSignature(&rs, D3D_ROOT_SIGNATURE_VERSION_1, &rsBlob, &err)) ||
        FAILED(device->CreateRootSignature(0, rsBlob->GetBufferPointer(), rsBlob->GetBufferSize(), IID_PPV_ARGS(&rootSig)))) {
        LogMessage("desktop eye: root signature failed");
        SafeRelease(rsBlob); SafeRelease(err);
        return false;
    }
    SafeRelease(rsBlob); SafeRelease(err);

    D3D12_DESCRIPTOR_HEAP_DESC rh = {};
    rh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_RTV;
    rh.NumDescriptors = MAX_BUFFERS;
    D3D12_DESCRIPTOR_HEAP_DESC sh = {};
    sh.Type = D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV;
    sh.NumDescriptors = 2 * MAX_BUFFERS;
    sh.Flags = D3D12_DESCRIPTOR_HEAP_FLAG_SHADER_VISIBLE;
    if (FAILED(device->CreateDescriptorHeap(&rh, IID_PPV_ARGS(&rtvHeap))) ||
        FAILED(device->CreateDescriptorHeap(&sh, IID_PPV_ARGS(&srvHeap))) ||
        FAILED(device->CreateFence(0, D3D12_FENCE_FLAG_NONE, IID_PPV_ARGS(&fence)))) {
        LogMessage("desktop eye: descriptor heaps or fence failed");
        return false;
    }
    rtvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_RTV);
    srvStride = device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);
    if (!fenceEvent) fenceEvent = CreateEventW(nullptr, FALSE, FALSE, nullptr);
    return true;
}

static bool EnsurePso(DXGI_FORMAT rtvFormat) {
    if (pso && psoFormat == rtvFormat) return true;
    if (fence && fenceValue && fence->GetCompletedValue() < fenceValue) {
        fence->SetEventOnCompletion(fenceValue, fenceEvent);
        WaitForSingleObject(fenceEvent, 2000);
    }
    SafeRelease(pso);
    D3D12_GRAPHICS_PIPELINE_STATE_DESC pd = {};
    pd.pRootSignature = rootSig;
    pd.VS = { vsBlob->GetBufferPointer(), vsBlob->GetBufferSize() };
    pd.PS = { psBlob->GetBufferPointer(), psBlob->GetBufferSize() };
    pd.BlendState.RenderTarget[0].RenderTargetWriteMask = D3D12_COLOR_WRITE_ENABLE_ALL;
    pd.SampleMask = UINT_MAX;
    pd.RasterizerState.FillMode = D3D12_FILL_MODE_SOLID;
    pd.RasterizerState.CullMode = D3D12_CULL_MODE_NONE;
    pd.RasterizerState.DepthClipEnable = TRUE;
    pd.PrimitiveTopologyType = D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE;
    pd.NumRenderTargets = 1;
    pd.RTVFormats[0] = rtvFormat;
    pd.SampleDesc.Count = 1;
    if (FAILED(device->CreateGraphicsPipelineState(&pd, IID_PPV_ARGS(&pso)))) {
        LogMessage("desktop eye: pipeline state failed for format %d", (int)rtvFormat);
        return false;
    }
    psoFormat = rtvFormat;
    return true;
}

static D3D12_RESOURCE_BARRIER Transition(ID3D12Resource* r, D3D12_RESOURCE_STATES from, D3D12_RESOURCE_STATES to) {
    D3D12_RESOURCE_BARRIER b = {};
    b.Type = D3D12_RESOURCE_BARRIER_TYPE_TRANSITION;
    b.Transition.pResource = r;
    b.Transition.Subresource = D3D12_RESOURCE_BARRIER_ALL_SUBRESOURCES;
    b.Transition.StateBefore = from;
    b.Transition.StateAfter = to;
    return b;
}

static DXGI_FORMAT RtvFormat(DXGI_FORMAT f) {
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    default: return f;
    }
}

static bool IsSrgb(DXGI_FORMAT f) {
    return f == DXGI_FORMAT_R8G8B8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8A8_UNORM_SRGB || f == DXGI_FORMAT_B8G8R8X8_UNORM_SRGB;
}

// How to read an eye texture so the result can be written to a non-sRGB back buffer: 8-bit formats
// are read as raw bytes (already sRGB-encoded, which is what the headset and Echo's own copy show);
// typed sRGB and float formats give linear values, which the shader encodes.
static DXGI_FORMAT EyeViewFormat(DXGI_FORMAT f, bool& encode) {
    encode = false;
    switch (f) {
    case DXGI_FORMAT_R8G8B8A8_TYPELESS: return DXGI_FORMAT_R8G8B8A8_UNORM;
    case DXGI_FORMAT_B8G8R8A8_TYPELESS: return DXGI_FORMAT_B8G8R8A8_UNORM;
    case DXGI_FORMAT_B8G8R8X8_TYPELESS: return DXGI_FORMAT_B8G8R8X8_UNORM;
    case DXGI_FORMAT_R10G10B10A2_TYPELESS: return DXGI_FORMAT_R10G10B10A2_UNORM;
    case DXGI_FORMAT_R16G16B16A16_TYPELESS: encode = true; return DXGI_FORMAT_R16G16B16A16_FLOAT;
    case DXGI_FORMAT_R16G16B16A16_FLOAT:
    case DXGI_FORMAT_R11G11B10_FLOAT:
    case DXGI_FORMAT_R8G8B8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8A8_UNORM_SRGB:
    case DXGI_FORMAT_B8G8R8X8_UNORM_SRGB: encode = true; return f;
    default: return f;
    }
}

// Shown area in tangent space: the right eye's full view, cropped to the window's aspect around
// its centre.
static void ViewRect(const EyeLayer& e, float windowAspect, float out[4]) {
    // fov[1] = Up, Down, Left, Right
    float l = e.fov[1][2], r = e.fov[1][3], u = e.fov[1][0], d = e.fov[1][1];
    float x0 = -l, x1 = r, yTop = u, yBottom = -d;
    float w = x1 - x0, h = yTop - yBottom;
    float cx = 0.5f * (x0 + x1), cy = 0.5f * (yTop + yBottom);
    if (w / h > windowAspect) w = h * windowAspect;
    else h = w / windowAspect;
    out[0] = cx - 0.5f * w; out[1] = cx + 0.5f * w;
    out[2] = cy + 0.5f * h; out[3] = cy - 0.5f * h;
}

static void Draw(IDXGISwapChain* swapChain, ID3D12Device* dev, ID3D12CommandQueue* queue, int mode, ovrSession session) {
    if (dev != device) {
        ReleaseAll();
        failed = false;
        if (!CreateBase(dev)) { failed = true; return; }
    }
    if (failed) return;

    EyeLayer e;
    int bufIndex[2] = { -1, -1 };
    AcquireSRWLockShared(&g_EyeLock);
    e = g_EyeLayer;
    if (e.valid) { bufIndex[0] = CommittedIndexLocked(e.chain[0]); bufIndex[1] = CommittedIndexLocked(e.chain[1]); }
    ReleaseSRWLockShared(&g_EyeLock);
    if (!e.valid) { LogOnce(0x200, "no eye layer seen yet (ovr_SubmitFrame / ovr_EndFrame)"); return; }
    if (bufIndex[0] < 0 || bufIndex[1] < 0) return;

    ID3D12Resource* eyeRes[2] = {};
    for (int i = 0; i < 2; ++i) {
        ovrResult rc = ovr_GetTextureSwapChainBufferDX(session, e.chain[i], bufIndex[i], __uuidof(ID3D12Resource), (void**)&eyeRes[i]);
        if (rc < 0 || !eyeRes[i]) {
            LogOnce(0x400, "ovr_GetTextureSwapChainBufferDX failed (%d)", rc);
            SafeRelease(eyeRes[0]); SafeRelease(eyeRes[1]);
            return;
        }
    }
    D3D12_RESOURCE_DESC ed[2] = { eyeRes[0]->GetDesc(), eyeRes[1]->GetDesc() };
    LogOnce(0x800, "eye textures %llux%u format %d array %u samples %u", (unsigned long long)ed[0].Width, ed[0].Height,
            (int)ed[0].Format, ed[0].DepthOrArraySize, ed[0].SampleDesc.Count);
    if (ed[0].SampleDesc.Count != 1 || ed[1].SampleDesc.Count != 1 || ed[0].DepthOrArraySize != 1 || ed[1].DepthOrArraySize != 1) {
        LogOnce(0x1000, "multisampled or array eye textures aren't supported, skipped");
        SafeRelease(eyeRes[0]); SafeRelease(eyeRes[1]);
        return;
    }

    IDXGISwapChain3* sc3 = nullptr;
    if (FAILED(swapChain->QueryInterface(IID_PPV_ARGS(&sc3)))) {
        LogOnce(0x20, "swap chain has no IDXGISwapChain3, skipped");
        SafeRelease(eyeRes[0]); SafeRelease(eyeRes[1]);
        return;
    }
    UINT index = sc3->GetCurrentBackBufferIndex();
    DXGI_SWAP_CHAIN_DESC scd;
    sc3->GetDesc(&scd);
    ID3D12Resource* backBuffer = nullptr;
    if (index >= MAX_BUFFERS || FAILED(sc3->GetBuffer(index, IID_PPV_ARGS(&backBuffer)))) {
        sc3->Release();
        SafeRelease(eyeRes[0]); SafeRelease(eyeRes[1]);
        return;
    }
    sc3->Release();

    D3D12_RESOURCE_DESC bb = backBuffer->GetDesc();
    DXGI_FORMAT rtvFormat = RtvFormat(scd.BufferDesc.Format != DXGI_FORMAT_UNKNOWN ? scd.BufferDesc.Format : bb.Format);
    LogOnce(0x40, "D3D12 back buffer %llux%u format %d (%u buffers)", (unsigned long long)bb.Width, bb.Height, (int)rtvFormat, scd.BufferCount);
    if (bb.SampleDesc.Count != 1 || !EnsurePso(rtvFormat)) {
        backBuffer->Release();
        SafeRelease(eyeRes[0]); SafeRelease(eyeRes[1]);
        return;
    }

    // Reuse this buffer's allocator and descriptors once the GPU is done with their last use.
    if (!allocators[index] && FAILED(device->CreateCommandAllocator(D3D12_COMMAND_LIST_TYPE_DIRECT, IID_PPV_ARGS(&allocators[index])))) {
        backBuffer->Release();
        SafeRelease(eyeRes[0]); SafeRelease(eyeRes[1]);
        return;
    }
    if (fence->GetCompletedValue() < allocatorFence[index]) {
        fence->SetEventOnCompletion(allocatorFence[index], fenceEvent);
        WaitForSingleObject(fenceEvent, 2000);
    }
    allocators[index]->Reset();
    if (!list) {
        if (FAILED(device->CreateCommandList(0, D3D12_COMMAND_LIST_TYPE_DIRECT, allocators[index], pso, IID_PPV_ARGS(&list)))) {
            backBuffer->Release();
            SafeRelease(eyeRes[0]); SafeRelease(eyeRes[1]);
            return;
        }
    } else {
        list->Reset(allocators[index], pso);
    }

    D3D12_CPU_DESCRIPTOR_HANDLE rtv = rtvHeap->GetCPUDescriptorHandleForHeapStart();
    rtv.ptr += (SIZE_T)index * rtvStride;
    D3D12_RENDER_TARGET_VIEW_DESC rd = {};
    rd.Format = rtvFormat;
    rd.ViewDimension = D3D12_RTV_DIMENSION_TEXTURE2D;
    device->CreateRenderTargetView(backBuffer, &rd, rtv);

    EyeConstants k = {};
    bool encode = false;
    for (int i = 0; i < 2; ++i) {
        bool enc = false;
        D3D12_SHADER_RESOURCE_VIEW_DESC sv = {};
        sv.Format = EyeViewFormat(ed[i].Format, enc);
        sv.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
        sv.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
        sv.Texture2D.MipLevels = 1;
        D3D12_CPU_DESCRIPTOR_HANDLE h = srvHeap->GetCPUDescriptorHandleForHeapStart();
        h.ptr += (SIZE_T)(index * 2 + i) * srvStride;
        device->CreateShaderResourceView(eyeRes[i], &sv, h);
        encode = encode || enc;

        float tw = (float)ed[i].Width, th = (float)ed[i].Height;
        const int* v = e.viewport[i];
        int vw = v[2] > 0 ? v[2] : (int)tw, vh = v[3] > 0 ? v[3] : (int)th;
        k.vp[i][0] = v[0] / tw; k.vp[i][1] = v[1] / th; k.vp[i][2] = vw / tw; k.vp[i][3] = vh / th;
        k.fov[i][0] = e.fov[i][2]; k.fov[i][1] = e.fov[i][3]; k.fov[i][2] = e.fov[i][0]; k.fov[i][3] = e.fov[i][1];
    }
    ViewRect(e, (float)bb.Width / (float)bb.Height, k.view);
    k.flags[0] = 0.0f;   // left eye unused
    k.flags[1] = 1.0f;
    k.flags[2] = encode && !IsSrgb(rtvFormat) ? 1.0f : 0.0f;

    // The runtime keeps eye buffers in RENDER_TARGET state between the game's frames; read them in
    // PIXEL_SHADER_RESOURCE and put them back. A shared texture (both eyes in one) gets one barrier.
    UINT nb = 1;
    D3D12_RESOURCE_BARRIER before[3] = { Transition(backBuffer, D3D12_RESOURCE_STATE_PRESENT, D3D12_RESOURCE_STATE_RENDER_TARGET) };
    D3D12_RESOURCE_BARRIER after[3] = { Transition(backBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PRESENT) };
    for (int i = 0; i < 2; ++i) {
        if (i == 1 && eyeRes[1] == eyeRes[0]) break;
        before[nb] = Transition(eyeRes[i], D3D12_RESOURCE_STATE_RENDER_TARGET, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
        after[nb] = Transition(eyeRes[i], D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_RENDER_TARGET);
        ++nb;
    }
    D3D12_VIEWPORT vp = { 0.0f, 0.0f, (float)bb.Width, (float)bb.Height, 0.0f, 1.0f };
    D3D12_RECT scissor = { 0, 0, (LONG)bb.Width, (LONG)bb.Height };
    D3D12_GPU_DESCRIPTOR_HANDLE table = srvHeap->GetGPUDescriptorHandleForHeapStart();
    table.ptr += (UINT64)index * 2 * srvStride;

    list->ResourceBarrier(nb, before);
    list->SetGraphicsRootSignature(rootSig);
    list->SetDescriptorHeaps(1, &srvHeap);
    list->SetGraphicsRoot32BitConstants(0, sizeof(k) / 4, &k, 0);
    list->SetGraphicsRootDescriptorTable(1, table);
    list->RSSetViewports(1, &vp);
    list->RSSetScissorRects(1, &scissor);
    list->OMSetRenderTargets(1, &rtv, FALSE, nullptr);
    list->IASetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    list->DrawInstanced(3, 1, 0, 0);
    list->ResourceBarrier(nb, after);
    if (SUCCEEDED(list->Close())) {
        ID3D12CommandList* lists[] = { list };
        queue->ExecuteCommandLists(1, lists);
        queue->Signal(fence, ++fenceValue);
        allocatorFence[index] = fenceValue;
        LogOnce(0x80, "first D3D12 desktop frame drawn from the eye textures (mode %d, view x %.2f..%.2f y %.2f..%.2f, %s)",
                mode, k.view[0], k.view[1], k.view[2], k.view[3], k.flags[2] > 0.5f ? "sRGB-encoded" : "bytes passed through");
    }
    backBuffer->Release();
    // The runtime holds its own references; ours only needed to last until the commands were queued.
    SafeRelease(eyeRes[0]); SafeRelease(eyeRes[1]);
}
}  // namespace d12

typedef ovrResult(__cdecl* pf_CreateTextureSwapChainDX)(ovrSession, IUnknown*, const void*, ovrTextureSwapChain*);
static pf_CreateTextureSwapChainDX Real_CreateTextureSwapChainDX = nullptr;

static ovrResult __cdecl Hooked_CreateTextureSwapChainDX(ovrSession session, IUnknown* d3dPtr, const void* desc, ovrTextureSwapChain* out) {
    if (d3dPtr && !g_Queue.load()) {
        ID3D12CommandQueue* queue = nullptr;
        if (SUCCEEDED(d3dPtr->QueryInterface(IID_PPV_ARGS(&queue)))) {
            g_Queue = queue;   // keeps the reference for the life of the process
            LogMessage("desktop eye: game's D3D12 command queue captured");
        }
    }
    return Real_CreateTextureSwapChainDX(session, d3dPtr, desc, out);
}

static HRESULT STDMETHODCALLTYPE Hooked_Present(IDXGISwapChain* swapChain, UINT syncInterval, UINT flags) {
    int mode = g_Mode.load();
    ovrSession session = g_Session.load();
    LogOnce(0x1, "Present called (mode %d, session %s)", mode, session ? "captured" : "not yet");
    if (mode != DESKTOP_EYE_LEFT && !session) LogOnce(0x2, "no Oculus session seen yet (ovr_CommitTextureSwapChain not called)");
    if (mode != DESKTOP_EYE_LEFT && session && !(flags & DXGI_PRESENT_TEST)) {
        ID3D12Device* dev12 = nullptr;
        if (SUCCEEDED(swapChain->GetDevice(IID_PPV_ARGS(&dev12)))) {
            ID3D12CommandQueue* queue = g_Queue.load();
            if (queue && ovr_GetTextureSwapChainBufferDX) d12::Draw(swapChain, dev12, queue, mode, session);
            else LogOnce(0x100, "D3D12 window but the game's command queue or eye layer hooks aren't available");
            dev12->Release();
        } else {
            DrawMirror(swapChain, mode, session);
        }
    } else if (mode == DESKTOP_EYE_LEFT && g_Mirror) {
        ReleaseMirror();   // the game's own view: give the runtime its mirror work back
    }
    return Real_Present(swapChain, syncInterval, flags);
}

static ovrResult __cdecl Hooked_CommitTextureSwapChain(ovrSession session, ovrTextureSwapChain chain) {
    if (session && g_Session.load() != session) {
        g_Session = session;
        LogMessage("desktop eye: Oculus session captured");
    }
    if (session && chain) RecordCommit(session, chain);
    return Real_CommitTextureSwapChain(session, chain);
}

// ---- Public -------------------------------------------------------------------------------------
static pf_Present FindPresent() {
    WNDCLASSEXW wc = { sizeof(wc) };
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"EchoVRHapticsDummyWindow";
    RegisterClassExW(&wc);
    HWND hwnd = CreateWindowExW(0, wc.lpszClassName, L"", WS_OVERLAPPEDWINDOW, 0, 0, 16, 16, nullptr, nullptr, wc.hInstance, nullptr);
    if (!hwnd) return nullptr;

    DXGI_SWAP_CHAIN_DESC sd = {};
    sd.BufferCount = 1;
    sd.BufferDesc.Width = 16;
    sd.BufferDesc.Height = 16;
    sd.BufferDesc.Format = DXGI_FORMAT_R8G8B8A8_UNORM;
    sd.BufferUsage = DXGI_USAGE_RENDER_TARGET_OUTPUT;
    sd.OutputWindow = hwnd;
    sd.SampleDesc.Count = 1;
    sd.Windowed = TRUE;
    sd.SwapEffect = DXGI_SWAP_EFFECT_DISCARD;

    IDXGISwapChain* swapChain = nullptr;
    ID3D11Device* device = nullptr;
    ID3D11DeviceContext* ctx = nullptr;
    pf_Present present = nullptr;
    if (SUCCEEDED(D3D11CreateDeviceAndSwapChain(nullptr, D3D_DRIVER_TYPE_HARDWARE, nullptr, 0, nullptr, 0,
                                                D3D11_SDK_VERSION, &sd, &swapChain, &device, nullptr, &ctx))) {
        present = (pf_Present)(*(void***)swapChain)[8];
    }
    SafeRelease(swapChain); SafeRelease(ctx); SafeRelease(device);
    DestroyWindow(hwnd);
    UnregisterClassW(wc.lpszClassName, wc.hInstance);
    return present;
}

void DesktopEye_AttachOvr(HMODULE libOVR) {
    Real_CommitTextureSwapChain = (pf_CommitTextureSwapChain)GetProcAddress(libOVR, "ovr_CommitTextureSwapChain");
    ovr_CreateMirrorTextureWithOptionsDX = (pf_CreateMirrorTextureWithOptionsDX)GetProcAddress(libOVR, "ovr_CreateMirrorTextureWithOptionsDX");
    ovr_GetMirrorTextureBufferDX = (pf_GetMirrorTextureBufferDX)GetProcAddress(libOVR, "ovr_GetMirrorTextureBufferDX");
    ovr_DestroyMirrorTexture = (pf_DestroyMirrorTexture)GetProcAddress(libOVR, "ovr_DestroyMirrorTexture");
    if (!Real_CommitTextureSwapChain || !ovr_CreateMirrorTextureWithOptionsDX || !ovr_GetMirrorTextureBufferDX ||
        !ovr_DestroyMirrorTexture) {
        LogMessage("desktop eye: the Oculus runtime is missing a mirror function, desktop eye disabled");
        Real_CommitTextureSwapChain = nullptr;
        return;
    }
    DetourAttach(&(PVOID&)Real_CommitTextureSwapChain, Hooked_CommitTextureSwapChain);
    Real_CreateTextureSwapChainDX = (pf_CreateTextureSwapChainDX)GetProcAddress(libOVR, "ovr_CreateTextureSwapChainDX");
    if (Real_CreateTextureSwapChainDX) DetourAttach(&(PVOID&)Real_CreateTextureSwapChainDX, Hooked_CreateTextureSwapChainDX);

    // The game's eye layer (D3D12 path reads the eye textures directly).
    ovr_GetTextureSwapChainCurrentIndex = (pf_GetTextureSwapChainCurrentIndex)GetProcAddress(libOVR, "ovr_GetTextureSwapChainCurrentIndex");
    ovr_GetTextureSwapChainBufferDX = (pf_GetTextureSwapChainBufferDX)GetProcAddress(libOVR, "ovr_GetTextureSwapChainBufferDX");
    Real_SubmitFrame = (pf_SubmitFrame)GetProcAddress(libOVR, "ovr_SubmitFrame");
    Real_EndFrame = (pf_SubmitFrame)GetProcAddress(libOVR, "ovr_EndFrame");
    if (!ovr_GetTextureSwapChainCurrentIndex || !ovr_GetTextureSwapChainBufferDX || (!Real_SubmitFrame && !Real_EndFrame)) {
        LogMessage("desktop eye: the Oculus runtime is missing an eye layer function, D3D12 desktop eye disabled");
        ovr_GetTextureSwapChainBufferDX = nullptr;
        return;
    }
    if (Real_SubmitFrame) DetourAttach(&(PVOID&)Real_SubmitFrame, Hooked_SubmitFrame);
    if (Real_EndFrame) DetourAttach(&(PVOID&)Real_EndFrame, Hooked_EndFrame);
}

bool DesktopEye_FindPresent() {
    if (!Real_CommitTextureSwapChain) return false;   // nothing to mirror from
    Real_Present = FindPresent();
    if (!Real_Present) LogMessage("desktop eye: couldn't find IDXGISwapChain::Present, desktop eye disabled");
    return Real_Present != nullptr;
}

void DesktopEye_AttachPresent() {
    if (Real_Present) DetourAttach(&(PVOID&)Real_Present, Hooked_Present);
}

void DesktopEye_SetMode(int mode) {
    if (mode < DESKTOP_EYE_LEFT || mode > DESKTOP_EYE_RIGHT) mode = DESKTOP_EYE_LEFT;
    if (g_Mode.exchange(mode) != mode) g_MirrorFailedMode = -1;
}

void DesktopEye_SetEyeFov(const float t[2][4]) {
    // With ovrMirrorOption_ForceSymmetricFov each eye spans 2*max(left,right) by 2*max(up,down).
    float h = 0.0f, v = 0.0f;
    for (int i = 0; i < 2; ++i) {
        float up = t[i][0], down = t[i][1], left = t[i][2], right = t[i][3];
        float hh = 2.0f * (left > right ? left : right);
        float vv = 2.0f * (up > down ? up : down);
        if (hh > h) h = hh;
        if (vv > v) v = vv;
    }
    if (h > 0.0f && v > 0.0f) g_EyeAspect = h / v;
}
