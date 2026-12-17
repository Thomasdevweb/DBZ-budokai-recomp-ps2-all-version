// FR : Rendu Direct3D 11 (Windows).
// Direct3D 11 backend of the GPU renderer (Windows; ps2_gpu_dev.hpp,
// DEC-079). The shader is the Vulkan one translated to HLSL by SPIRV-Cross
// at build time (vertex stage with --flip-vert-y: Direct3D's y = +1 is the
// first row) and compiled by d3dcompiler_47.dll at run time. Images are
// R32_UINT textures bound as unordered access views u0 (frame), u1 (Z), u5
// (larger texture source); buffers as raw shader resource views t2, t3, t4,
// t6; the push constants as constant buffer b0. Pixel order: rasterizer
// ordered views (D3D11.3, ROVsSupported) when the shader compiles with them,
// else one draw per group (the runtime orders unordered access between
// draws). Transfers from host memory happen when called (UpdateSubresource);
// read-backs go through staging textures mapped at submit().
#include "graphics/ps2_gpu_dev.hpp"

#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <d3d11.h>
#include <d3dcompiler.h>
#include <dxgi.h>

#include <algorithm>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "gs_draw_frag_hlsl.h"
#include "gs_draw_frag_il_hlsl.h"
#include "gs_draw_vert_hlsl.h"
#include "gs_draw_frag_native_hlsl.h"
#include "gs_draw_vert_native_hlsl.h"
#include "gs_draw_zconv_frag_depth_hlsl.h"
#include "gs_draw_zconv_frag_zb_hlsl.h"
#include "gs_draw_zconv_vert_hlsl.h"

namespace ps2gpu {
namespace {

template <class T> void com_release(T*& p) {
    if (p) p->Release();
    p = nullptr;
}

struct DImage final : Image {
    ID3D11Texture2D* tex = nullptr;
    ID3D11UnorderedAccessView* uav = nullptr;
    ID3D11RenderTargetView* rtv = nullptr; // DEC-146: native drawing writes it as a render target
    // DEC-146: depth buffer of a Z image, made at its first use
    ID3D11Texture2D* depth = nullptr;
    ID3D11DepthStencilView* dsv = nullptr;
    ID3D11ShaderResourceView* depth_srv = nullptr;
};
DImage* D(Image* i) { return static_cast<DImage*>(i); }

struct Staging {
    ID3D11Texture2D* tex = nullptr;
    uint32_t w = 0, h = 0;
};
struct Readback {
    size_t staging;
    uint32_t w, h;
    Stage s;
    size_t off;
    uint32_t row_len;
};

class DxDev final : public Dev {
public:
    ~DxDev() override;
    bool init(const DevOptions& o, char* err, size_t err_size);

    const char* name() const override { return name_.c_str(); }
    bool interlock() const override { return interlock_; }
    uint32_t max_dim() const override { return D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION; }
    uint32_t max_viewport() const override { return D3D11_REQ_TEXTURE2D_U_OR_V_DIMENSION; }
    // ISSUE-120: buffers up to 128 MiB on every Direct3D 11 device
    size_t max_storage() const override { return size_t{128} << 20; }

    Image* make_image(uint32_t w, uint32_t h) override;
    void free_image(Image* im) override;
    uint32_t* stage(Stage s, size_t words) override;
    bool ensure(Buf b, size_t bytes, bool* grown) override;
    void upload(Buf b, size_t offset, const void* data, size_t bytes) override;

    void begin() override { readbacks_.clear(); }
    void stage_to_image(Stage s, size_t off, uint32_t row_len, Image* im, int x, int y, uint32_t w, uint32_t h) override;
    void image_to_stage(Image* im, int x, int y, uint32_t w, uint32_t h, Stage s, size_t off, uint32_t row_len) override;
    void stage_to_image_scaled(Stage s, size_t off, Image* dst, int x, int y, uint32_t w, uint32_t h) override;
    void copy_image(Image* src, Image* dst, int x, int y, uint32_t w, uint32_t h) override;
    void draw(const Pass& p, const Group* groups, size_t n) override;
    bool native() const override { return ps_n_ != nullptr; } // DEC-146
    void draw_native(const Pass& p, uint32_t nverts, int ax, int ay, uint32_t aw, uint32_t ah) override;
    bool submit() override;

private:
    bool make_native(); // DEC-146
    void set_draw(const Pass& p, ID3D11VertexShader* vs, ID3D11PixelShader* ps);
    bool failed(HRESULT hr, const char* what);
    void drain_messages();
    ID3DBlob* compile(const char* src, const char* target, std::string& log);

    HMODULE compiler_dll_ = nullptr;
    pD3DCompile compile_ = nullptr;
    ID3D11Device* dev_ = nullptr;
    ID3D11DeviceContext* ctx_ = nullptr;
    ID3D11InfoQueue* info_ = nullptr;
    std::string name_;
    bool interlock_ = false;
    ID3D11VertexShader* vs_ = nullptr;
    ID3D11PixelShader* ps_ = nullptr;
    ID3D11InputLayout* layout_ = nullptr;
    ID3D11RasterizerState* rs_ = nullptr;
    ID3D11DepthStencilState* ds_ = nullptr;
    // DEC-146: native drawing
    ID3D11VertexShader* vs_n_ = nullptr;
    ID3D11PixelShader* ps_n_ = nullptr;
    ID3D11VertexShader* vs_z_ = nullptr;
    ID3D11PixelShader* ps_zd_ = nullptr;
    ID3D11PixelShader* ps_zb_ = nullptr;
    ID3D11DepthStencilState* ds_always_ = nullptr; // depth written whatever it was (Z image -> depth)
    ID3D11DepthStencilState* ds_gequal_ = nullptr;
    ID3D11Buffer* cb_ = nullptr;
    ID3D11Buffer* bufs_[B_COUNT] = {};
    ID3D11ShaderResourceView* srvs_[B_COUNT] = {};
    size_t buf_size_[B_COUNT] = {};
    DImage* dummy_ = nullptr; // u5 when the pass reads no larger texture
    std::vector<uint32_t> stages_[ST_COUNT];
    std::vector<uint32_t> scaled_;
    std::vector<Staging> staging_;
    std::vector<Readback> readbacks_;
};

bool DxDev::failed(HRESULT hr, const char* what) {
    if (SUCCEEDED(hr)) return false;
    ++api_errors;
    std::fprintf(stderr, "ps2_gpu (Direct3D 11): %s failed (HRESULT 0x%08lx)\n", what, static_cast<unsigned long>(hr));
    return true;
}

// debug layer messages (warnings and errors), when the layer is installed
void DxDev::drain_messages() {
    if (!info_) return;
    UINT64 n = info_->GetNumStoredMessages();
    for (UINT64 i = 0; i < n; ++i) {
        SIZE_T len = 0;
        if (FAILED(info_->GetMessage(i, nullptr, &len)) || !len) continue;
        std::vector<char> buf(len);
        auto* m = reinterpret_cast<D3D11_MESSAGE*>(buf.data());
        if (FAILED(info_->GetMessage(i, m, &len))) continue;
        if (m->Severity > D3D11_MESSAGE_SEVERITY_WARNING) continue;
        ++validation_messages;
        std::fprintf(stderr, "ps2_gpu Direct3D 11 debug: %.*s\n", static_cast<int>(m->DescriptionByteLength), m->pDescription);
    }
    info_->ClearStoredMessages();
}

Image* DxDev::make_image(uint32_t w, uint32_t h) {
    auto* im = new DImage();
    im->w = w;
    im->h = h;
    D3D11_TEXTURE2D_DESC td{};
    td.Width = w;
    td.Height = h;
    td.MipLevels = 1;
    td.ArraySize = 1;
    td.Format = DXGI_FORMAT_R32_UINT;
    td.SampleDesc.Count = 1;
    td.Usage = D3D11_USAGE_DEFAULT;
    td.BindFlags = D3D11_BIND_UNORDERED_ACCESS | D3D11_BIND_RENDER_TARGET;
    if (failed(dev_->CreateTexture2D(&td, nullptr, &im->tex), "CreateTexture2D") ||
        failed(dev_->CreateUnorderedAccessView(im->tex, nullptr, &im->uav), "CreateUnorderedAccessView") ||
        failed(dev_->CreateRenderTargetView(im->tex, nullptr, &im->rtv), "CreateRenderTargetView")) {
        free_image(im);
        return nullptr;
    }
    return im;
}

void DxDev::free_image(Image* im) {
    if (!im) return;
    com_release(D(im)->depth_srv);
    com_release(D(im)->dsv);
    com_release(D(im)->depth);
    com_release(D(im)->rtv);
    com_release(D(im)->uav);
    com_release(D(im)->tex);
    delete im;
}

uint32_t* DxDev::stage(Stage s, size_t words) {
    if (stages_[s].size() < words) stages_[s].resize(words);
    return stages_[s].data();
}

bool DxDev::ensure(Buf b, size_t bytes, bool* grown) {
    if (buf_size_[b] >= bytes) return true;
    size_t size = (std::max(bytes, buf_size_[b] * 2) + 15u) & ~size_t{15};
    com_release(srvs_[b]);
    com_release(bufs_[b]);
    buf_size_[b] = 0;
    if (grown) *grown = true;
    D3D11_BUFFER_DESC bd{};
    bd.ByteWidth = static_cast<UINT>(size);
    bd.Usage = D3D11_USAGE_DEFAULT;
    if (b == B_VERT) {
        bd.BindFlags = D3D11_BIND_VERTEX_BUFFER;
    } else {
        bd.BindFlags = D3D11_BIND_SHADER_RESOURCE;
        bd.MiscFlags = D3D11_RESOURCE_MISC_BUFFER_ALLOW_RAW_VIEWS;
    }
    if (failed(dev_->CreateBuffer(&bd, nullptr, &bufs_[b]), "CreateBuffer")) return false;
    if (b != B_VERT) {
        D3D11_SHADER_RESOURCE_VIEW_DESC sd{};
        sd.Format = DXGI_FORMAT_R32_TYPELESS;
        sd.ViewDimension = D3D11_SRV_DIMENSION_BUFFEREX;
        sd.BufferEx.FirstElement = 0;
        sd.BufferEx.NumElements = static_cast<UINT>(size / 4);
        sd.BufferEx.Flags = D3D11_BUFFEREX_SRV_FLAG_RAW;
        if (failed(dev_->CreateShaderResourceView(bufs_[b], &sd, &srvs_[b]), "CreateShaderResourceView")) return false;
    }
    buf_size_[b] = size;
    return true;
}

void DxDev::upload(Buf b, size_t offset, const void* data, size_t bytes) {
    if (!bytes || offset + bytes > buf_size_[b]) return;
    D3D11_BOX box{static_cast<UINT>(offset), 0, 0, static_cast<UINT>(offset + bytes), 1, 1};
    ctx_->UpdateSubresource(bufs_[b], 0, &box, data, 0, 0);
}

void DxDev::stage_to_image(Stage s, size_t off, uint32_t row_len, Image* im, int x, int y, uint32_t w, uint32_t h) {
    D3D11_BOX box{static_cast<UINT>(x), static_cast<UINT>(y), 0, static_cast<UINT>(x) + w, static_cast<UINT>(y) + h, 1};
    ctx_->UpdateSubresource(D(im)->tex, 0, &box, stages_[s].data() + off, row_len * 4u, 0);
}

void DxDev::image_to_stage(Image* im, int x, int y, uint32_t w, uint32_t h, Stage s, size_t off, uint32_t row_len) {
    // a staging texture not yet used in this submission, large enough
    size_t k = staging_.size();
    for (size_t i = 0; i < staging_.size(); ++i) {
        bool used = std::any_of(readbacks_.begin(), readbacks_.end(), [&](const Readback& r) { return r.staging == i; });
        if (!used && staging_[i].w >= w && staging_[i].h >= h) { k = i; break; }
    }
    if (k == staging_.size()) {
        Staging st;
        st.w = std::max<uint32_t>(w, 64);
        st.h = std::max<uint32_t>(h, 64);
        D3D11_TEXTURE2D_DESC td{};
        td.Width = st.w;
        td.Height = st.h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_UINT;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_STAGING;
        td.CPUAccessFlags = D3D11_CPU_ACCESS_READ;
        if (failed(dev_->CreateTexture2D(&td, nullptr, &st.tex), "CreateTexture2D (staging)")) return;
        staging_.push_back(st);
    }
    D3D11_BOX box{static_cast<UINT>(x), static_cast<UINT>(y), 0, static_cast<UINT>(x) + w, static_cast<UINT>(y) + h, 1};
    ctx_->CopySubresourceRegion(staging_[k].tex, 0, 0, 0, 0, D(im)->tex, 0, &box);
    readbacks_.push_back({k, w, h, s, off, row_len});
}

// enlarged on the CPU (each word repeated sx x sy times), then uploaded:
// Direct3D 11 has no integer scaled copy; a page is at most 256 x 128 words
void DxDev::stage_to_image_scaled(Stage s, size_t off, Image* dst, int x, int y, uint32_t w, uint32_t h) {
    const uint32_t* src = stages_[s].data() + off;
    if (!w || !h) return;
    scaled_.resize(size_t{w} * h);
    for (uint32_t row = 0; row < h; ++row) {
        const uint32_t* line = src + size_t{row * 32u / h} * 64u;
        uint32_t* o = scaled_.data() + size_t{row} * w;
        for (uint32_t col = 0; col < w; ++col) o[col] = line[col * 64u / w];
    }
    const UINT x0 = static_cast<UINT>(x), y0 = static_cast<UINT>(y);
    D3D11_BOX box{x0, y0, 0, x0 + w, y0 + h, 1};
    ctx_->UpdateSubresource(D(dst)->tex, 0, &box, scaled_.data(), w * 4u, 0);
}

void DxDev::copy_image(Image* src, Image* dst, int x, int y, uint32_t w, uint32_t h) {
    D3D11_BOX box{static_cast<UINT>(x), static_cast<UINT>(y), 0, static_cast<UINT>(x) + w, static_cast<UINT>(y) + h, 1};
    ctx_->CopySubresourceRegion(D(dst)->tex, 0, static_cast<UINT>(x), static_cast<UINT>(y), 0, D(src)->tex, 0, &box);
}

void DxDev::set_draw(const Pass& p, ID3D11VertexShader* vs, ID3D11PixelShader* ps) {
    struct { PushConstants pc; } cb{p.pc}; // constant buffers: multiples of 16 bytes (32)
    ctx_->UpdateSubresource(cb_, 0, nullptr, &cb, 0, 0);
    const UINT stride = sizeof(Vertex), zero = 0;
    ctx_->IASetInputLayout(layout_);
    ctx_->IASetVertexBuffers(0, 1, &bufs_[B_VERT], &stride, &zero);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs, nullptr, 0);
    ctx_->VSSetConstantBuffers(0, 1, &cb_);
    ctx_->PSSetShader(ps, nullptr, 0);
    ctx_->PSSetConstantBuffers(0, 1, &cb_);
    ID3D11ShaderResourceView* srv[7] = {nullptr, nullptr, srvs_[B_PRIM], srvs_[B_VRAM], srvs_[B_CLUT], nullptr, srvs_[B_REP]};
    ctx_->PSSetShaderResources(0, 7, srv);
    ctx_->RSSetState(rs_);
}

void DxDev::draw(const Pass& p, const Group* groups, size_t n) {
    set_draw(p, vs_, ps_);
    ID3D11UnorderedAccessView* uav[6] = {D(p.fb)->uav, D(p.zb)->uav, nullptr, nullptr, nullptr, D(p.src ? p.src : dummy_)->uav};
    ctx_->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 6, uav, nullptr);
    ctx_->RSSetState(rs_);
    ctx_->OMSetDepthStencilState(ds_, 0);
    D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(p.vw), static_cast<float>(p.vh), 0.0f, 1.0f};
    ctx_->RSSetViewports(1, &vp);
    D3D11_RECT sc{p.sc_x, p.sc_y, p.sc_x + static_cast<LONG>(p.sc_w), p.sc_y + static_cast<LONG>(p.sc_h)};
    ctx_->RSSetScissorRects(1, &sc);
    for (size_t g = 0; g < n; ++g) ctx_->Draw(groups[g].count, groups[g].first);
    ID3D11UnorderedAccessView* none[6] = {};
    ctx_->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 6, none, nullptr);
    ID3D11ShaderResourceView* no_srv[7] = {};
    ctx_->PSSetShaderResources(0, 7, no_srv);
}

// DEC-146: the Z image's values over the area to the depth buffer, the
// primitives drawn in order with the depth test into the frame image as a
// render target, then the depth back to the Z image (bits 24..31 kept).
// Unordered access views start after the render target (slot 1); the
// conversions take the Z image as u1 and the depth texture as t0.
void DxDev::draw_native(const Pass& p, uint32_t nverts, int ax, int ay, uint32_t aw, uint32_t ah) {
    if (!nverts || !aw || !ah) return;
    DImage* z = D(p.zb);
    if (!z->depth) {
        D3D11_TEXTURE2D_DESC td{};
        td.Width = z->w;
        td.Height = z->h;
        td.MipLevels = 1;
        td.ArraySize = 1;
        td.Format = DXGI_FORMAT_R32_TYPELESS;
        td.SampleDesc.Count = 1;
        td.Usage = D3D11_USAGE_DEFAULT;
        td.BindFlags = D3D11_BIND_DEPTH_STENCIL | D3D11_BIND_SHADER_RESOURCE;
        D3D11_DEPTH_STENCIL_VIEW_DESC dv{};
        dv.Format = DXGI_FORMAT_D32_FLOAT;
        dv.ViewDimension = D3D11_DSV_DIMENSION_TEXTURE2D;
        D3D11_SHADER_RESOURCE_VIEW_DESC sv{};
        sv.Format = DXGI_FORMAT_R32_FLOAT;
        sv.ViewDimension = D3D11_SRV_DIMENSION_TEXTURE2D;
        sv.Texture2D.MipLevels = 1;
        if (failed(dev_->CreateTexture2D(&td, nullptr, &z->depth), "CreateTexture2D (depth)") ||
            failed(dev_->CreateDepthStencilView(z->depth, &dv, &z->dsv), "CreateDepthStencilView") ||
            failed(dev_->CreateShaderResourceView(z->depth, &sv, &z->depth_srv), "CreateShaderResourceView (depth)")) {
            com_release(z->depth_srv);
            com_release(z->dsv);
            com_release(z->depth);
            return;
        }
    }
    const LONG x1 = std::min({static_cast<LONG>(ax) + static_cast<LONG>(aw), static_cast<LONG>(p.fb->w), static_cast<LONG>(z->w)});
    const LONG y1 = std::min({static_cast<LONG>(ay) + static_cast<LONG>(ah), static_cast<LONG>(p.fb->h), static_cast<LONG>(z->h)});
    if (x1 <= ax || y1 <= ay) return;
    D3D11_VIEWPORT vp{0.0f, 0.0f, static_cast<float>(p.vw), static_cast<float>(p.vh), 0.0f, 1.0f};
    const D3D11_RECT sc{ax, ay, x1, y1};
    // Z image -> depth
    ID3D11UnorderedAccessView* zu = z->uav;
    ctx_->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, z->dsv, 1, 1, &zu, nullptr); // u1
    ctx_->IASetInputLayout(nullptr);
    ctx_->IASetPrimitiveTopology(D3D11_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
    ctx_->VSSetShader(vs_z_, nullptr, 0);
    ctx_->PSSetShader(ps_zd_, nullptr, 0);
    ctx_->RSSetState(rs_);
    ctx_->RSSetViewports(1, &vp);
    ctx_->RSSetScissorRects(1, &sc);
    ctx_->OMSetDepthStencilState(ds_always_, 0);
    ctx_->Draw(3, 0);
    // the primitives, in order
    set_draw(p, vs_n_, ps_n_);
    ID3D11UnorderedAccessView* uav[5] = {nullptr, nullptr, nullptr, nullptr, D(p.src ? p.src : dummy_)->uav}; // u1 .. u5
    ID3D11RenderTargetView* rtv = D(p.fb)->rtv;
    ctx_->OMSetRenderTargetsAndUnorderedAccessViews(1, &rtv, z->dsv, 1, 5, uav, nullptr);
    ctx_->OMSetDepthStencilState(ds_gequal_, 0);
    ctx_->Draw(nverts, 0);
    // depth -> Z image
    ctx_->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 1, 1, &zu, nullptr); // u1
    ctx_->IASetInputLayout(nullptr);
    ctx_->VSSetShader(vs_z_, nullptr, 0);
    ctx_->PSSetShader(ps_zb_, nullptr, 0);
    ctx_->OMSetDepthStencilState(ds_, 0);
    ctx_->PSSetShaderResources(0, 1, &z->depth_srv); // t0
    ctx_->Draw(3, 0);
    ID3D11UnorderedAccessView* none[6] = {};
    ctx_->OMSetRenderTargetsAndUnorderedAccessViews(0, nullptr, nullptr, 0, 6, none, nullptr);
    ID3D11ShaderResourceView* no_srv[7] = {};
    ctx_->PSSetShaderResources(0, 7, no_srv);
}

// DEC-146: offered when its shaders and states are made; otherwise the layered draw only
bool DxDev::make_native() {
    std::string log;
    auto vs = [&](const char* src, ID3D11VertexShader** out) {
        ID3DBlob* b = compile(src, "vs_5_0", log);
        if (!b) return false;
        const bool ok = SUCCEEDED(dev_->CreateVertexShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, out));
        b->Release();
        return ok;
    };
    auto ps = [&](const char* src, ID3D11PixelShader** out) {
        ID3DBlob* b = compile(src, "ps_5_0", log);
        if (!b) return false;
        const bool ok = SUCCEEDED(dev_->CreatePixelShader(b->GetBufferPointer(), b->GetBufferSize(), nullptr, out));
        b->Release();
        return ok;
    };
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = TRUE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ALL;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    D3D11_DEPTH_STENCIL_DESC dg = dd;
    dg.DepthFunc = D3D11_COMPARISON_GREATER_EQUAL;
    ID3D11PixelShader* n = nullptr;
    const bool ok = vs(gs_draw_vert_native_hlsl, &vs_n_) && vs(gs_draw_zconv_vert_hlsl, &vs_z_) && ps(gs_draw_zconv_frag_depth_hlsl, &ps_zd_) &&
                    ps(gs_draw_zconv_frag_zb_hlsl, &ps_zb_) && SUCCEEDED(dev_->CreateDepthStencilState(&dd, &ds_always_)) &&
                    SUCCEEDED(dev_->CreateDepthStencilState(&dg, &ds_gequal_)) && ps(gs_draw_frag_native_hlsl, &n);
    if (!ok) {
        std::fprintf(stderr, "ps2_gpu (Direct3D 11): native drawing unavailable %s\n", log.c_str());
        com_release(n);
        return false;
    }
    ps_n_ = n; // last: native() true only with all of them
    return true;
}

bool DxDev::submit() {
    bool ok = true;
    for (const Readback& r : readbacks_) {
        D3D11_MAPPED_SUBRESOURCE m{};
        if (failed(ctx_->Map(staging_[r.staging].tex, 0, D3D11_MAP_READ, 0, &m), "Map")) { ok = false; continue; }
        uint32_t* dst = stages_[r.s].data() + r.off;
        for (uint32_t y = 0; y < r.h; ++y)
            std::memcpy(dst + size_t{y} * r.row_len, static_cast<const uint8_t*>(m.pData) + size_t{y} * m.RowPitch, size_t{r.w} * 4u);
        ctx_->Unmap(staging_[r.staging].tex, 0);
    }
    readbacks_.clear();
    if (failed(dev_->GetDeviceRemovedReason(), "the device (removed)")) ok = false;
    drain_messages();
    return ok;
}

ID3DBlob* DxDev::compile(const char* src, const char* target, std::string& log) {
    // SPIRV-Cross writes register spaces for shader model 5.1 (needed for
    // rasterizer ordered views there); Direct3D 11 shaders are 5.0: removed
    std::string s = src;
    for (size_t at; (at = s.find(", space0)")) != std::string::npos;) s.erase(at, 8);
    ID3DBlob *code = nullptr, *errors = nullptr;
    // IEEE strictness: the vertex positions are exact (see gs_draw.vert)
    HRESULT hr = compile_(s.data(), s.size(), "gs_draw", nullptr, nullptr, "main", target, D3DCOMPILE_IEEE_STRICTNESS, 0, &code, &errors);
    if (errors) {
        log.assign(static_cast<const char*>(errors->GetBufferPointer()), errors->GetBufferSize());
        errors->Release();
    }
    if (FAILED(hr)) { com_release(code); return nullptr; }
    return code;
}

bool DxDev::init(const DevOptions& opt, char* err, size_t err_size) {
    auto set_err = [&](const std::string& m) { if (err && err_size) std::snprintf(err, err_size, "%s", m.c_str()); return false; };
    compiler_dll_ = LoadLibraryW(L"d3dcompiler_47.dll");
    if (compiler_dll_) compile_ = reinterpret_cast<pD3DCompile>(reinterpret_cast<void*>(GetProcAddress(compiler_dll_, "D3DCompile")));
    if (!compile_) return set_err("d3dcompiler_47.dll not found");
    const D3D_FEATURE_LEVEL levels[] = {D3D_FEATURE_LEVEL_11_1, D3D_FEATURE_LEVEL_11_0};
    const D3D_DRIVER_TYPE type = opt.prefer_software ? D3D_DRIVER_TYPE_WARP : D3D_DRIVER_TYPE_HARDWARE;
    HRESULT hr = E_FAIL;
    for (int debug = opt.validation ? 1 : 0; debug >= 0 && FAILED(hr); --debug) {
        // the debug layer is an optional Windows component: without it, none
        const UINT flags = debug ? D3D11_CREATE_DEVICE_DEBUG : 0;
        for (int l = 0; l < 2 && FAILED(hr); ++l) // Windows 7 runtimes refuse 11_1 in the list
            hr = D3D11CreateDevice(nullptr, type, nullptr, flags, levels + l, static_cast<UINT>(2 - l), D3D11_SDK_VERSION, &dev_, nullptr, &ctx_);
    }
    if (FAILED(hr)) return set_err("no Direct3D 11 device (feature level 11_0)");
    if (opt.validation) {
        if (SUCCEEDED(dev_->QueryInterface(__uuidof(ID3D11InfoQueue), reinterpret_cast<void**>(&info_)))) info_->ClearStoredMessages();
    }
    {
        IDXGIDevice* dx = nullptr;
        IDXGIAdapter* ad = nullptr;
        DXGI_ADAPTER_DESC desc{};
        if (SUCCEEDED(dev_->QueryInterface(__uuidof(IDXGIDevice), reinterpret_cast<void**>(&dx))) && SUCCEEDED(dx->GetAdapter(&ad)) &&
            SUCCEEDED(ad->GetDesc(&desc))) {
            char utf8[256];
            int n = WideCharToMultiByte(CP_UTF8, 0, desc.Description, -1, utf8, sizeof utf8, nullptr, nullptr);
            name_ = n > 0 ? utf8 : "Direct3D 11";
        } else {
            name_ = "Direct3D 11";
        }
        com_release(ad);
        com_release(dx);
    }
    D3D11_FEATURE_DATA_D3D11_OPTIONS2 o2{};
    const bool rov = !opt.no_interlock &&
                     SUCCEEDED(dev_->CheckFeatureSupport(D3D11_FEATURE_D3D11_OPTIONS2, &o2, sizeof o2)) && o2.ROVsSupported;

    std::string log;
    ID3DBlob* vsb = compile(gs_draw_vert_hlsl, "vs_5_0", log);
    if (!vsb) return set_err("vertex shader: " + log);
    hr = dev_->CreateVertexShader(vsb->GetBufferPointer(), vsb->GetBufferSize(), nullptr, &vs_);
    const D3D11_INPUT_ELEMENT_DESC ie[5] = {
        {"TEXCOORD", 0, DXGI_FORMAT_R32G32_FLOAT, 0, offsetof(Vertex, x), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 1, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, r), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 2, DXGI_FORMAT_R32_FLOAT, 0, offsetof(Vertex, z), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 3, DXGI_FORMAT_R32_UINT, 0, offsetof(Vertex, pid), D3D11_INPUT_PER_VERTEX_DATA, 0},
        {"TEXCOORD", 4, DXGI_FORMAT_R32G32B32A32_FLOAT, 0, offsetof(Vertex, s), D3D11_INPUT_PER_VERTEX_DATA, 0}};
    if (SUCCEEDED(hr)) hr = dev_->CreateInputLayout(ie, 5, vsb->GetBufferPointer(), vsb->GetBufferSize(), &layout_);
    vsb->Release();
    if (failed(hr, "vertex shader / input layout")) return set_err("vertex shader rejected by the device");
    ID3DBlob* psb = nullptr;
    if (rov) { // rasterizer ordered views: shader model 5.0 with D3D11.3 (to confirm on each driver)
        psb = compile(gs_draw_frag_il_hlsl, "ps_5_0", log);
        if (psb && FAILED(dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps_))) com_release(psb);
        if (psb) interlock_ = true;
        else std::fprintf(stderr, "ps2_gpu (Direct3D 11): ordered views refused, barriers used (%s)\n", log.c_str());
    }
    if (!psb) {
        psb = compile(gs_draw_frag_hlsl, "ps_5_0", log);
        if (!psb) return set_err("pixel shader: " + log);
        if (failed(dev_->CreatePixelShader(psb->GetBufferPointer(), psb->GetBufferSize(), nullptr, &ps_), "CreatePixelShader")) {
            psb->Release();
            return set_err("pixel shader rejected by the device");
        }
    }
    psb->Release();

    D3D11_RASTERIZER_DESC rd{};
    rd.FillMode = D3D11_FILL_SOLID;
    rd.CullMode = D3D11_CULL_NONE;
    rd.DepthClipEnable = TRUE;
    rd.ScissorEnable = TRUE;
    D3D11_DEPTH_STENCIL_DESC dd{};
    dd.DepthEnable = FALSE;
    dd.DepthWriteMask = D3D11_DEPTH_WRITE_MASK_ZERO;
    dd.DepthFunc = D3D11_COMPARISON_ALWAYS;
    D3D11_BUFFER_DESC cbd{};
    cbd.ByteWidth = 32;
    cbd.Usage = D3D11_USAGE_DEFAULT;
    cbd.BindFlags = D3D11_BIND_CONSTANT_BUFFER;
    if (failed(dev_->CreateRasterizerState(&rd, &rs_), "CreateRasterizerState") ||
        failed(dev_->CreateDepthStencilState(&dd, &ds_), "CreateDepthStencilState") ||
        failed(dev_->CreateBuffer(&cbd, nullptr, &cb_), "CreateBuffer (constants)"))
        return set_err("Direct3D 11 state creation failed");
    dummy_ = static_cast<DImage*>(make_image(1, 1));
    if (!dummy_) return set_err("Direct3D 11 image creation failed");
    // DEC-146: PS2_NATIVE_DRAW=0 keeps the layered draw for everything
    const char* nd = std::getenv("PS2_NATIVE_DRAW");
    if (!(nd && nd[0] == '0')) make_native();
    drain_messages();
    return true;
}

DxDev::~DxDev() {
    if (ctx_) ctx_->ClearState();
    free_image(dummy_);
    for (auto& s : staging_) com_release(s.tex);
    for (auto& v : srvs_) com_release(v);
    for (auto& b : bufs_) com_release(b);
    com_release(cb_);
    com_release(ps_n_);
    com_release(vs_n_);
    com_release(ps_zd_);
    com_release(ps_zb_);
    com_release(vs_z_);
    com_release(ds_always_);
    com_release(ds_gequal_);
    com_release(ds_);
    com_release(rs_);
    com_release(layout_);
    com_release(ps_);
    com_release(vs_);
    com_release(info_);
    com_release(ctx_);
    com_release(dev_);
    if (compiler_dll_) FreeLibrary(compiler_dll_);
}

} // namespace

Dev* make_d3d11(const DevOptions& o, char* err, size_t err_size) {
    auto* d = new DxDev();
    if (!d->init(o, err, err_size)) { delete d; return nullptr; }
    return d;
}

} // namespace ps2gpu
