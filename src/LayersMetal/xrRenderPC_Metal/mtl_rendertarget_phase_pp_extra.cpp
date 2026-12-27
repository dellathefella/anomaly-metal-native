// mtl_rendertarget_phase_pp_extra.cpp — Anomaly post-processing chain on
// Metal: SMAA, DoF, gasmask overlays, blur, pp_bloom, LUT and nightvision.
// Ported from Layers/xrRender/rendertarget_phase_*.cpp and the R3 blenders
// (Layers/xrRenderPC_R3/blender_*.cpp) onto the R2/Metal CBlender_Compile API.
//
// The chain runs in phase_combine() on rt_Generic_0 (the combine_1 output)
// before combine_2 reads it, in the same order as the DX11 R3 combine:
//   phase_blur -> phase_pp_bloom -> phase_dof -> phase_lut ->
//   phase_gasmask_dudv/drops -> phase_nightvision -> phase_smaa
// (In Anomaly 1.5.3 the pp_bloom / pp_lut / nightvision / post_processing
// shaders are stubs that return the image unchanged; the real effects are
// SMAA, DoF, blur and the gasmask overlays.)

#include "stdafx.h"
#include "mtl_rendertarget.h"
#include "Layers/xrRender/ResourceManager.h"
#include "Layers/xrRender/Blender_Recorder.h"
#include "xrEngine/IGame_Persistent.h"
#include "xrEngine/Environment.h"

namespace xray::render::RENDER_NAMESPACE
{
// ---------------------------------------------------------------------------
// Blenders (R2-style: FFP "null" VS + C++ sampler bindings)
// ---------------------------------------------------------------------------
class CBlender_pp_base : public IBlender
{
public:
    LPCSTR getComment() override { return "INTERNAL: anomaly pp"; }
    BOOL canBeDetailed() override { return FALSE; }
    BOOL canBeLMAPped() override { return FALSE; }
};

class CBlender_pp_bloom : public CBlender_pp_base
{
public:
    CBlender_pp_bloom() { description.CLS = 0; }
    void Compile(CBlender_Compile& C) override
    {
        IBlender::Compile(C);
        C.r_Pass("null", "pp_bloom", FALSE, FALSE, FALSE);
        C.r_Sampler_clf("s_image", r2_RT_generic0);
        C.r_Sampler_clf("s_blur_2", r2_RT_blur_2);
        C.r_Sampler_clf("s_blur_4", r2_RT_blur_4);
        C.r_Sampler_clf("s_blur_8", r2_RT_blur_8);
        C.r_End();
    }
};

class CBlender_lut : public CBlender_pp_base
{
public:
    CBlender_lut() { description.CLS = 0; }
    void Compile(CBlender_Compile& C) override
    {
        IBlender::Compile(C);
        C.r_Pass("null", "pp_lut", FALSE, FALSE, FALSE);
        C.r_Sampler_clf("s_image", r2_RT_generic0);
        C.r_Sampler_clf("s_lut_atlas", "shaders\\lut_atlas");
        C.r_End();
    }
};

class CBlender_nightvision : public CBlender_pp_base
{
public:
    CBlender_nightvision() { description.CLS = 0; }
    void Compile(CBlender_Compile& C) override
    {
        IBlender::Compile(C);
        switch (C.iElement)
        {
        case 0:
            C.r_Pass("null", "copy_nomsaa", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_generic", r2_RT_generic0);
            break;
        case 1:
        case 2:
        case 3:
            C.r_Pass("null", C.iElement == 1 ? "nightvision_gen_1"
                              : C.iElement == 2 ? "nightvision_gen_2"
                                                : "nightvision_gen_3",
                     FALSE, FALSE, FALSE);
            C.r_Sampler_rtf("s_position", r2_RT_P);
            C.r_Sampler_clf("s_image", r2_RT_generic0);
            C.r_Sampler_clf("s_bloom_new", r2_RT_pp_bloom);
            C.r_Sampler_clf("s_blur_2", r2_RT_blur_2);
            C.r_Sampler_clf("s_blur_4", r2_RT_blur_4);
            C.r_Sampler_clf("s_blur_8", r2_RT_blur_8);
            break;
        }
        C.r_End();
    }
};

class CBlender_gasmask_dudv : public CBlender_pp_base
{
public:
    CBlender_gasmask_dudv() { description.CLS = 0; }
    void Compile(CBlender_Compile& C) override
    {
        IBlender::Compile(C);
        C.r_Pass("null", "gasmask_dudv", FALSE, FALSE, FALSE);
        C.r_Sampler_clf("s_image", r2_RT_generic0);
        C.r_Sampler_clf("s_mask_droplets", "shaders\\gasmasks\\mask_droplets");
        C.r_Sampler_clf("s_mask_nm_1", "shaders\\gasmasks\\mask_nm_1");
        C.r_Sampler_clf("s_mask_nm_2", "shaders\\gasmasks\\mask_nm_2");
        C.r_Sampler_clf("s_mask_nm_3", "shaders\\gasmasks\\mask_nm_3");
        C.r_Sampler_clf("s_mask_nm_4", "shaders\\gasmasks\\mask_nm_4");
        C.r_Sampler_clf("s_mask_nm_5", "shaders\\gasmasks\\mask_nm_5");
        C.r_Sampler_clf("s_mask_nm_6", "shaders\\gasmasks\\mask_nm_6");
        C.r_Sampler_clf("s_mask_nm_7", "shaders\\gasmasks\\mask_nm_7");
        C.r_Sampler_clf("s_mask_nm_8", "shaders\\gasmasks\\mask_nm_8");
        C.r_Sampler_clf("s_mask_nm_9", "shaders\\gasmasks\\mask_nm_9");
        C.r_Sampler_clf("s_mask_nm_10", "shaders\\gasmasks\\mask_nm_10");
        C.r_End();
    }
};

class CBlender_gasmask_drops : public CBlender_pp_base
{
public:
    CBlender_gasmask_drops() { description.CLS = 0; }
    void Compile(CBlender_Compile& C) override
    {
        IBlender::Compile(C);
        C.r_Pass("null", "gasmask_drops", FALSE, FALSE, FALSE);
        C.r_Sampler_clf("s_image", r2_RT_generic0);
        C.r_End();
    }
};

class CBlender_smaa : public CBlender_pp_base
{
public:
    CBlender_smaa() { description.CLS = 0; }
    void Compile(CBlender_Compile& C) override
    {
        IBlender::Compile(C);
        switch (C.iElement)
        {
        case 0: // edge detection
            C.r_Pass("pp_smaa_ed", "pp_smaa_ed", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_generic0);
            break;
        case 1: // blending weight
            C.r_Pass("pp_smaa_bc", "pp_smaa_bc", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_generic0);
            C.r_Sampler_clf("s_edgetex", r2_RT_smaa_edgetex);
            C.r_Sampler_clf("s_areatex", "shaders\\smaa\\area_tex_dx11");
            C.r_Sampler_clf("s_searchtex", "shaders\\smaa\\search_tex");
            break;
        case 2: // neighbourhood blending
            C.r_Pass("pp_smaa_nb", "pp_smaa_nb", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_generic0);
            C.r_Sampler_clf("s_blendtex", r2_RT_smaa_blendtex);
            break;
        }
        C.r_End();
    }
};

class CBlender_dof : public CBlender_pp_base
{
public:
    CBlender_dof() { description.CLS = 0; }
    void Compile(CBlender_Compile& C) override
    {
        IBlender::Compile(C);
        switch (C.iElement)
        {
        case 0:
            C.r_Pass("null", "depth_of_field", FALSE, FALSE, FALSE);
            C.r_Sampler_rtf("s_position", r2_RT_P);
            C.r_Sampler_clf("s_image", r2_RT_generic0);
            C.r_Sampler_clf("s_blur_2", r2_RT_blur_2);
            break;
        case 1:
            C.r_Pass("null", "post_processing", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("samplero_pepero", r2_RT_dof);
            break;
        }
        C.r_End();
    }
};

class CBlender_blur : public CBlender_pp_base
{
public:
    CBlender_blur() { description.CLS = 0; }
    void Compile(CBlender_Compile& C) override
    {
        IBlender::Compile(C);
        switch (C.iElement)
        {
        case 0: // fullres horizontal
            C.r_Pass("null", "pp_blur", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_generic0);
            C.r_Sampler_rtf("s_position", r2_RT_P);
            C.r_Sampler_clf("s_lut_atlas", "shaders\\lut_atlas");
            break;
        case 1: // fullres vertical
            C.r_Pass("null", "pp_blur", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_blur_h_2);
            C.r_Sampler_rtf("s_position", r2_RT_P);
            C.r_Sampler_clf("s_lut_atlas", "shaders\\lut_atlas");
            break;
        case 2: // halfres horizontal
            C.r_Pass("null", "pp_blur", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_generic0);
            C.r_Sampler_rtf("s_position", r2_RT_P);
            C.r_Sampler_clf("s_lut_atlas", "shaders\\lut_atlas");
            break;
        case 3: // halfres vertical
            C.r_Pass("null", "pp_blur", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_blur_h_4);
            C.r_Sampler_rtf("s_position", r2_RT_P);
            C.r_Sampler_clf("s_lut_atlas", "shaders\\lut_atlas");
            break;
        case 4: // quarterres horizontal
            C.r_Pass("null", "pp_blur", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_generic0);
            C.r_Sampler_rtf("s_position", r2_RT_P);
            C.r_Sampler_clf("s_lut_atlas", "shaders\\lut_atlas");
            break;
        case 5: // quarterres vertical
            C.r_Pass("null", "pp_blur", FALSE, FALSE, FALSE);
            C.r_Sampler_clf("s_image", r2_RT_blur_h_8);
            C.r_Sampler_rtf("s_position", r2_RT_P);
            C.r_Sampler_clf("s_lut_atlas", "shaders\\lut_atlas");
            break;
        }
        C.r_End();
    }
};

// ---------------------------------------------------------------------------
// Creation (called from the shared R2 CRenderTarget constructor on Metal)
// ---------------------------------------------------------------------------
void CRenderTarget::mtl_init_pp_chain()
{
    const u32 w = Device.dwWidth, h = Device.dwHeight;
    rt_pp_bloom.create(r2_RT_pp_bloom, w, h, D3DFMT_A8R8G8B8);
    rt_blur_2.create(r2_RT_blur_2, w / 2, h / 2, D3DFMT_A8R8G8B8);
    rt_blur_h_2.create(r2_RT_blur_h_2, w / 2, h / 2, D3DFMT_A8R8G8B8);
    rt_blur_4.create(r2_RT_blur_4, w / 4, h / 4, D3DFMT_A8R8G8B8);
    rt_blur_h_4.create(r2_RT_blur_h_4, w / 4, h / 4, D3DFMT_A8R8G8B8);
    rt_blur_8.create(r2_RT_blur_8, w / 8, h / 8, D3DFMT_A8R8G8B8);
    rt_blur_h_8.create(r2_RT_blur_h_8, w / 8, h / 8, D3DFMT_A8R8G8B8);
    rt_smaa_edgetex.create(r2_RT_smaa_edgetex, w, h, D3DFMT_A8R8G8B8);
    rt_smaa_blendtex.create(r2_RT_smaa_blendtex, w, h, D3DFMT_A8R8G8B8);
    rt_dof.create(r2_RT_dof, w, h, D3DFMT_A8R8G8B8);

    {
        CBlender_pp_bloom b;
        s_pp_bloom.create(&b, "r2" DELIMITER "pp_bloom");
    }
    {
        CBlender_lut b;
        s_lut.create(&b, "r2" DELIMITER "lut");
    }
    {
        CBlender_nightvision b;
        s_nightvision.create(&b, "r2" DELIMITER "nightvision");
    }
    {
        CBlender_gasmask_dudv b;
        s_gasmask_dudv.create(&b, "r2" DELIMITER "gasmask_dudv");
    }
    {
        CBlender_gasmask_drops b;
        s_gasmask_drops.create(&b, "r2" DELIMITER "gasmask_drops");
    }
    {
        CBlender_smaa b;
        s_smaa.create(&b, "r3" DELIMITER "smaa");
    }
    {
        CBlender_dof b;
        s_dof.create(&b, "r2" DELIMITER "dof");
    }
    {
        CBlender_blur b;
        s_blur.create(&b, "r2" DELIMITER "blur");
    }
}

// ---------------------------------------------------------------------------
// Phases
// ---------------------------------------------------------------------------
void CRenderTarget::phase_pp_bloom()
{
    u32 Offset = 0;
    const float d_Z = EPS_S, d_W = 1.0f;
    const u32 C = color_rgba(0, 0, 0, 255);
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const Fvector2 p0 = { 0.5f / w, 0.5f / h };
    const Fvector2 p1 = { (w + 0.5f) / w, (h + 0.5f) / h };

    u_setrt(RCache, rt_pp_bloom, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);

    FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
    pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
    pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
    pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
    pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
    RImplementation.Vertex.Unlock(4, g_combine->vb_stride);

    RCache.set_Element(s_pp_bloom->E[0]);
    RCache.set_c("pp_bloom_thresh", ps_pp_bloom_thresh.x, ps_pp_bloom_thresh.y, ps_pp_bloom_thresh.z,
                 ps_pp_bloom_thresh.w);
    RCache.set_c("pp_bloom_weight", ps_pp_bloom_weight.x, ps_pp_bloom_weight.y, ps_pp_bloom_weight.z,
                 ps_pp_bloom_weight.w);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_lut()
{
    u32 Offset = 0;
    const float d_Z = EPS_S, d_W = 1.0f;
    const u32 C = color_rgba(0, 0, 0, 255);
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const Fvector2 p0 = { 0.5f / w, 0.5f / h };
    const Fvector2 p1 = { (w + 0.5f) / w, (h + 0.5f) / h };

    u_setrt(RCache, rt_Generic_0, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);

    FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
    pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
    pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
    pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
    pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
    RImplementation.Vertex.Unlock(4, g_combine->vb_stride);

    RCache.set_Element(s_lut->E[0]);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_nightvision()
{
    u32 Offset = 0;
    const float d_Z = EPS_S, d_W = 1.0f;
    const u32 C = color_rgba(0, 0, 0, 255);
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const Fvector2 p0 = { 0.5f / w, 0.5f / h };
    const Fvector2 p1 = { (w + 0.5f) / w, (h + 0.5f) / h };

    u_setrt(RCache, rt_Generic_0, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);

    FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
    pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
    pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
    pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
    pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
    RImplementation.Vertex.Unlock(4, g_combine->vb_stride);

    RCache.set_Element(s_nightvision->E[ps_r2_nightvision]);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_gasmask_dudv()
{
    u32 Offset = 0;
    const float d_Z = EPS_S, d_W = 1.0f;
    const u32 C = color_rgba(0, 0, 0, 255);
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const Fvector2 p0 = { 0.5f / w, 0.5f / h };
    const Fvector2 p1 = { (w + 0.5f) / w, (h + 0.5f) / h };

    u_setrt(RCache, rt_Generic_0, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);

    FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
    pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
    pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
    pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
    pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
    RImplementation.Vertex.Unlock(4, g_combine->vb_stride);

    RCache.set_Element(s_gasmask_dudv->E[0]);
    RCache.set_c("mask_control", ps_r2_mask_control.x, ps_r2_mask_control.y, ps_r2_mask_control.z,
                 ps_r2_mask_control.w);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_gasmask_drops()
{
    u32 Offset = 0;
    const float d_Z = EPS_S, d_W = 1.0f;
    const u32 C = color_rgba(0, 0, 0, 255);
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const Fvector2 p0 = { 0.5f / w, 0.5f / h };
    const Fvector2 p1 = { (w + 0.5f) / w, (h + 0.5f) / h };

    u_setrt(RCache, rt_Generic_0, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);

    FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
    pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
    pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
    pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
    pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
    RImplementation.Vertex.Unlock(4, g_combine->vb_stride);

    RCache.set_Element(s_gasmask_drops->E[0]);
    RCache.set_c("drops_control", ps_r2_drops_control.x, ps_r2_drops_control.y, ps_r2_drops_control.z, 0.f);
    RCache.set_c("mask_control", ps_r2_mask_control.x, ps_r2_mask_control.y, ps_r2_mask_control.z,
                 ps_r2_mask_control.w);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_smaa()
{
    u32 Offset = 0;
    const float d_Z = EPS_S, d_W = 1.0f;
    const u32 C = color_rgba(0, 0, 0, 255);
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const Fvector2 p0 = { 0.5f / w, 0.5f / h };
    const Fvector2 p1 = { (w + 0.5f) / w, (h + 0.5f) / h };

    auto quad = [&]() {
        FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
        pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
        pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
        pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
        pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
        RImplementation.Vertex.Unlock(4, g_combine->vb_stride);
    };

    // Edge detection
    u_setrt(RCache, rt_smaa_edgetex, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);
    RCache.ClearRT(rt_smaa_edgetex, Fcolor().set(0.f, 0.f, 0.f, 0.f));
    quad();
    RCache.set_Element(s_smaa->E[0]);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

    // Blending weight
    u_setrt(RCache, rt_smaa_blendtex, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);
    RCache.ClearRT(rt_smaa_blendtex, Fcolor().set(0.f, 0.f, 0.f, 0.f));
    quad();
    RCache.set_Element(s_smaa->E[1]);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

    // Neighbourhood blending into rt_Generic_0
    u_setrt(RCache, rt_Generic_0, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);
    quad();
    RCache.set_Element(s_smaa->E[2]);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_dof()
{
    u32 Offset = 0;
    const float d_Z = EPS_S, d_W = 1.0f;
    const u32 C = color_rgba(0, 0, 0, 255);
    const float w = float(Device.dwWidth), h = float(Device.dwHeight);
    const Fvector2 p0 = { 0.5f / w, 0.5f / h };
    const Fvector2 p1 = { (w + 0.5f) / w, (h + 0.5f) / h };

    Fvector2 vDofKernel;
    vDofKernel.set(0.5f / Device.dwWidth, 0.5f / Device.dwHeight);
    vDofKernel.mul(ps_r2_dof_kernel_size);
    Fvector3 dof;
    g_pGamePersistent->GetCurrentDof(dof);

    auto quad = [&]() {
        FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
        pv->set(0, h, d_Z, d_W, C, p0.x, p1.y); pv++;
        pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
        pv->set(w, h, d_Z, d_W, C, p1.x, p1.y); pv++;
        pv->set(w, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
        RImplementation.Vertex.Unlock(4, g_combine->vb_stride);
    };

    // DoF accumulation into rt_dof
    u_setrt(RCache, rt_dof, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);
    quad();
    RCache.set_Element(s_dof->E[0]);
    RCache.set_c("dof_params", dof.x, dof.y, dof.z, ps_r2_dof_sky);
    RCache.set_c("dof_kernel", vDofKernel.x, vDofKernel.y, ps_r2_dof_kernel_size, 0.f);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);

    // Copy rt_dof back into rt_Generic_0
    u_setrt(RCache, rt_Generic_0, nullptr, nullptr, nullptr);
    RCache.set_CullMode(CULL_NONE);
    RCache.set_Stencil(FALSE);
    quad();
    RCache.set_Element(s_dof->E[1]);
    RCache.set_Geometry(g_combine);
    RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
}

void CRenderTarget::phase_blur()
{
    u32 Offset = 0;
    const float d_Z = EPS_S, d_W = 1.0f;
    const u32 C = color_rgba(0, 0, 0, 255);
    const float fw = float(Device.dwWidth), fh = float(Device.dwHeight);
    const Fvector2 p0 = { 0.5f / fw, 0.5f / fh };
    const Fvector2 p1 = { (fw + 0.5f) / fw, (fh + 0.5f) / fh };

    // The FFP stub VS maps pixel coordinates to clip space with screen_res =
    // the device size, so the quad always spans the full screen (fw x fh) even
    // when the blur RT is smaller; blur_params carries the RT size for the
    // texel step.
    auto pass = [&](const ref_rt& rt, int elem, float w, float h, float bx, float by) {
        u_setrt(RCache, rt, nullptr, nullptr, nullptr);
        RCache.set_CullMode(CULL_NONE);
        RCache.set_Stencil(FALSE);
        FVF::TL* pv = (FVF::TL*)RImplementation.Vertex.Lock(4, g_combine->vb_stride, Offset);
        pv->set(0, fh, d_Z, d_W, C, p0.x, p1.y); pv++;
        pv->set(0, 0, d_Z, d_W, C, p0.x, p0.y); pv++;
        pv->set(fw, fh, d_Z, d_W, C, p1.x, p1.y); pv++;
        pv->set(fw, 0, d_Z, d_W, C, p1.x, p0.y); pv++;
        RImplementation.Vertex.Unlock(4, g_combine->vb_stride);
        RCache.set_Element(s_blur->E[elem]);
        RCache.set_c("blur_params", bx, by, w, h);
        RCache.set_Geometry(g_combine);
        RCache.Render(D3DPT_TRIANGLELIST, Offset, 0, 4, 0, 2);
    };

    float w = fw * 0.5f, h = fh * 0.5f;
    pass(rt_blur_h_2, 0, w, h, 1.f, 0.f);
    pass(rt_blur_2, 1, w, h, 0.f, 1.f);

    w = fw * 0.25f;
    h = fh * 0.25f;
    pass(rt_blur_h_4, 2, w, h, 1.f, 0.f);
    pass(rt_blur_4, 3, w, h, 0.f, 1.f);

    w = fw * 0.125f;
    h = fh * 0.125f;
    pass(rt_blur_h_8, 4, w, h, 1.f, 0.f);
    pass(rt_blur_8, 5, w, h, 0.f, 1.f);
}
} // namespace xray::render::RENDER_NAMESPACE
