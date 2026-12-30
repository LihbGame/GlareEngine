#include "Ocean.h"
#include "VolumetricClouds/VolumetricClouds.h"
#include "Ocean/OceanConfig.hlsli"
#include "Graphics/BufferManager.h"
#include "Graphics/Render.h"
#include "Graphics/SamplerManager.h"
#include "EngineGUI.h"
#include "CompiledShaders/OceanRowsCS.h"
#include "CompiledShaders/OceanColumnsCS.h"
#include "CompiledShaders/OceanSurfaceCS.h"
#include "CompiledShaders/OceanMipChainCS.h"
#include "CompiledShaders/OceanMip128CS.h"
#include "CompiledShaders/OceanFoamBakeCS.h"
#include "CompiledShaders/OceanFoamNormalCS.h"
#include "CompiledShaders/OceanSkyEnvCS.h"
#include "CompiledShaders/OceanSkySHCS.h"
#include "CompiledShaders/OceanTrailCS.h"
#include "CompiledShaders/OceanSkyVS.h"
#include "CompiledShaders/OceanSkyPS.h"
#include "CompiledShaders/OceanVS.h"
#include "CompiledShaders/OceanPS.h"

using namespace GlareEngine;
using namespace DirectX;

namespace
{
	constexpr uint32_t Sectors = 1024;
	constexpr uint32_t Rings = 768;
	constexpr uint32_t Resolution = OceanResolution;
	constexpr uint32_t MipSeedResolution = Resolution >> 3;

	// Keep this layout in sync with OceanCommon.hlsli.
	struct alignas(16) OceanConstants
	{
		XMFLOAT4X4 viewProj, invViewProj, prevViewProj;
		XMFLOAT4 eye, wind, waves, simulation;
		XMFLOAT4 lengths{ 653, 97, 13, 0 };
		XMFLOAT4 sun, optics;
		XMFLOAT4 grid{ Sectors, Rings, 18000, 0 };
		XMFLOAT4 trailCenter;
		XMFLOAT4 spectrum;
		XMFLOAT4 appearance;
		XMFLOAT4 jitter;
		XMFLOAT4 skyZenith, skySunward, skyAntiSun, skyCross;
	};
	static_assert(sizeof(OceanConstants) == 448);
}

void Ocean::Initialize()
{
	auto initCompute = [](RootSignature& rs, const wchar_t* name, UINT inputs, UINT outputs)
	{
		rs.Reset(3);
		rs[0].InitAsConstantBuffer(0);
		rs[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, inputs);
		rs[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, outputs);
		rs.Finalize(name);
	};
	initCompute(mFftRS, L"Ocean FFT", 1, 1);
	initCompute(mSurfaceRS, L"Ocean Gradients and Moments", 2, 10);
	mRows.SetRootSignature(mFftRS);
	mRows.SetComputeShader(g_pOceanRowsCS, sizeof(g_pOceanRowsCS));
	mRows.Finalize();
	mColumns.SetRootSignature(mFftRS);
	mColumns.SetComputeShader(g_pOceanColumnsCS, sizeof(g_pOceanColumnsCS));
	mColumns.Finalize();
	mSurface.SetRootSignature(mSurfaceRS);
	mSurface.SetComputeShader(g_pOceanSurfaceCS, sizeof(g_pOceanSurfaceCS));
	mSurface.Finalize();

	mMipRS.Reset(2);
	mMipRS[0].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 1);
	mMipRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 6);
	mMipRS.Finalize(L"Ocean Mip Chain");
	mMipChain.SetRootSignature(mMipRS);
	mMipChain.SetComputeShader(g_pOceanMipChainCS, sizeof(g_pOceanMipChainCS));
	mMipChain.Finalize();

	mMip128RS.Reset(2);
	mMip128RS[0].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 1);
	mMip128RS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 7);
	mMip128RS.Finalize(L"Ocean Mip 128");
	mMip128.SetRootSignature(mMip128RS);
	mMip128.SetComputeShader(g_pOceanMip128CS, sizeof(g_pOceanMip128CS));
	mMip128.Finalize();

	mFoamBakeRS.Reset(1);
	mFoamBakeRS[0].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 5);
	mFoamBakeRS.Finalize(L"Ocean Foam Atlas Bake");
	mFoamBakePSO.SetRootSignature(mFoamBakeRS);
	mFoamBakePSO.SetComputeShader(g_pOceanFoamBakeCS, sizeof(g_pOceanFoamBakeCS));
	mFoamBakePSO.Finalize();

	mFoamNormalRS.Reset(2);
	mFoamNormalRS[0].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 1);
	mFoamNormalRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 5);
	mFoamNormalRS.Finalize(L"Ocean Foam Normal Bake");
	mFoamNormalPSO.SetRootSignature(mFoamNormalRS);
	mFoamNormalPSO.SetComputeShader(g_pOceanFoamNormalCS, sizeof(g_pOceanFoamNormalCS));
	mFoamNormalPSO.Finalize();

	mSkyEnvRS.Reset(3, 1);
	mSkyEnvRS[0].InitAsConstantBuffer(0);
	mSkyEnvRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 1);
	mSkyEnvRS[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 5);
	mSkyEnvRS.InitStaticSampler(0, SamplerLinearClampDesc);
	mSkyEnvRS.Finalize(L"Ocean Sky Environment");
	mSkyEnvPSO.SetRootSignature(mSkyEnvRS);
	mSkyEnvPSO.SetComputeShader(g_pOceanSkyEnvCS, sizeof(g_pOceanSkyEnvCS));
	mSkyEnvPSO.Finalize();

	initCompute(mSkySHRS, L"Ocean Sky SH", 1, 6);
	mSkySHPSO.SetRootSignature(mSkySHRS);
	mSkySHPSO.SetComputeShader(g_pOceanSkySHCS, sizeof(g_pOceanSkySHCS));
	mSkySHPSO.Finalize();

	mTrailRS.Reset(3, 2);
	mTrailRS[0].InitAsConstantBuffer(0);
	mTrailRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 4);
	mTrailRS[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 1);
	mTrailRS.InitStaticSampler(0, SamplerLinearWrapDesc);
	mTrailRS.InitStaticSampler(1, SamplerLinearBorderDesc);
	mTrailRS.Finalize(L"Ocean Foam Transport");
	mTrailPSO.SetRootSignature(mTrailRS);
	mTrailPSO.SetComputeShader(g_pOceanTrailCS, sizeof(g_pOceanTrailCS));
	mTrailPSO.Finalize();

	mDrawRS.Reset(2, 2);
	mDrawRS[0].InitAsConstantBuffer(0);
	mDrawRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 18);
	SamplerDesc oceanSampler = SamplerAnisoWrapDesc;
	oceanSampler.MaxAnisotropy = 8;
	mDrawRS.InitStaticSampler(0, oceanSampler);
	mDrawRS.InitStaticSampler(1, SamplerLinearClampDesc);
	mDrawRS.Finalize(L"Ocean Draw", D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);

	const DXGI_FORMAT rtvFormats[2] = {
		DefaultHDRColorFormat,
		Render::GBufferFormat[Render::GBUFFER_MotionVector]
	};
	for (GraphicsPSO* pso : { &mSky, &mWater, &mWire })
	{
		pso->SetRootSignature(mDrawRS);
		pso->SetBlendState(BlendDisable);
		pso->SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
		pso->SetRenderTargetFormats(2, rtvFormats, DXGI_FORMAT_D32_FLOAT);
		auto raster = RasterizerTwoSided;
		if (pso == &mWire)
			raster.FillMode = D3D12_FILL_MODE_WIREFRAME;
		pso->SetRasterizerState(raster);
		if (pso == &mSky)
		{
			pso->SetDepthStencilState(DepthStateDisabled);
			pso->SetVertexShader(g_pOceanSkyVS, sizeof(g_pOceanSkyVS));
			pso->SetPixelShader(g_pOceanSkyPS, sizeof(g_pOceanSkyPS));
		}
		else
		{
			pso->SetDepthStencilState(REVERSE_Z ? DepthStateReadWriteReversed : DepthStateReadWrite);
			pso->SetVertexShader(g_pOceanVS, sizeof(g_pOceanVS));
			pso->SetPixelShader(g_pOceanPS, sizeof(g_pOceanPS));
		}
		pso->Finalize();
	}

	// Share vertices across the angular seam. The VS reconstructs each ring from SV_VertexID.
	std::vector<uint32_t> indices;
	indices.reserve(Sectors * Rings * 6);
	for (uint32_t ring = 0; ring < Rings; ++ring)
		for (uint32_t sector = 0; sector < Sectors; ++sector)
		{
			uint32_t a = ring * Sectors + sector;
			uint32_t b = ring * Sectors + (sector + 1) % Sectors;
			indices.insert(indices.end(), { a, a + Sectors, b, b, a + Sectors, b + Sectors });
		}
	mIndices.Create(L"Ocean radial grid", static_cast<uint32_t>(indices.size()), sizeof(uint32_t), indices.data());

	mScratch.Create(L"Ocean FFT scratch", Resolution, Resolution, 1, DXGI_FORMAT_R32G32B32A32_FLOAT);
	mSurfaceSeed.Create(L"Ocean Surface Mip3 Seed", MipSeedResolution, MipSeedResolution, 1, DXGI_FORMAT_R16G16B16A16_FLOAT);
	mMomentsSeed.Create(L"Ocean Moments Mip3 Seed", MipSeedResolution, MipSeedResolution, 1, DXGI_FORMAT_R16G16B16A16_FLOAT);
	mFoamAtlas.Create(L"Ocean Foam Atlas", OceanFoamAtlasResolution, OceanFoamAtlasResolution, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
	mFoamNormal.Create(L"Ocean Foam Normal", OceanFoamAtlasResolution, OceanFoamAtlasResolution, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
	mFoamSeed128.Create(L"Ocean Foam Mip3 Seed", OceanFoamSeedResolution, OceanFoamSeedResolution, 1, DXGI_FORMAT_R16G16B16A16_FLOAT);
	mSkyEnv.Create(L"Ocean Sky Environment", OceanSkyEnvResolution, OceanSkyEnvResolution, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
	mSkyEnvSeed.Create(L"Ocean Sky Env Seed", OceanSkyEnvSeedResolution, OceanSkyEnvSeedResolution, 1, DXGI_FORMAT_R16G16B16A16_FLOAT);
	mSkySH.Create(L"Ocean Sky L2 SH", 16, 1, 1, DXGI_FORMAT_R32G32B32A32_FLOAT);
	mTrail[0].Create(L"Ocean Foam Trail A", OceanTrailResolution, OceanTrailResolution, 1, DXGI_FORMAT_R16G16_FLOAT);
	mTrail[1].Create(L"Ocean Foam Trail B", OceanTrailResolution, OceanTrailResolution, 1, DXGI_FORMAT_R16G16_FLOAT);
	for (uint32_t c = 0; c < 3; ++c)
	{
		const auto suffix = std::to_wstring(c);
		mDisplacement[0][c].Create(L"Ocean Displacement A " + suffix, Resolution, Resolution, 1, DXGI_FORMAT_R32G32B32A32_FLOAT);
		mDisplacement[1][c].Create(L"Ocean Displacement B " + suffix, Resolution, Resolution, 1, DXGI_FORMAT_R32G32B32A32_FLOAT);
		// NumMips = 0 creates the full 10-level mip chain (512..1) for hardware anisotropic LEAN filtering.
		mHistory[0][c].Create(L"Ocean Surface A " + suffix, Resolution, Resolution, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
		mHistory[1][c].Create(L"Ocean Surface B " + suffix, Resolution, Resolution, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
		mMoments[c].Create(L"Ocean LEAN Moments " + suffix, Resolution, Resolution, 0, DXGI_FORMAT_R16G16B16A16_FLOAT);
	}
}

void Ocean::BakeFoamAtlas(ComputeContext& compute)
{
	compute.PIXBeginEvent(L"Ocean bake multi-scale foam atlas");

	// 1. Synthesize 1024x1024 seamless Plateau web + packed micro-bubbles + erosion/relief (mips 0..3).
	compute.TransitionResource(mFoamAtlas, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	compute.TransitionResource(mFoamSeed128, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	compute.SetRootSignature(mFoamBakeRS);
	compute.SetPipelineState(mFoamBakePSO);
	D3D12_CPU_DESCRIPTOR_HANDLE atlasOut[] = {
		mFoamAtlas.GetUAV(0), mFoamAtlas.GetUAV(1), mFoamAtlas.GetUAV(2), mFoamAtlas.GetUAV(3),
		mFoamSeed128.GetUAV()
	};
	compute.SetDynamicDescriptors(0, 0, _countof(atlasOut), atlasOut);
	compute.Dispatch2D(OceanFoamAtlasResolution, OceanFoamAtlasResolution, 8, 8);

	// 2. Reduce FoamAtlas mip 3 (128x128) -> mips 4..10 (64..1).
	compute.TransitionResource(mFoamSeed128, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	compute.SetRootSignature(mMip128RS);
	compute.SetPipelineState(mMip128);
	D3D12_CPU_DESCRIPTOR_HANDLE atlasTail[] = {
		mFoamAtlas.GetUAV(4), mFoamAtlas.GetUAV(5), mFoamAtlas.GetUAV(6),
		mFoamAtlas.GetUAV(7), mFoamAtlas.GetUAV(8), mFoamAtlas.GetUAV(9), mFoamAtlas.GetUAV(10)
	};
	compute.SetDynamicDescriptor(0, 0, mFoamSeed128.GetSRV());
	compute.SetDynamicDescriptors(1, 0, _countof(atlasTail), atlasTail);
	compute.Dispatch(1, 1, 1);

	// 3. Derive 1024x1024 tangent-space bubble/web normals & cavity AO from FoamAtlas mip 0 (mips 0..3).
	compute.TransitionResource(mFoamAtlas, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
	compute.TransitionResource(mFoamNormal, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	compute.TransitionResource(mFoamSeed128, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	compute.SetRootSignature(mFoamNormalRS);
	compute.SetPipelineState(mFoamNormalPSO);
	compute.SetDynamicDescriptor(0, 0, mFoamAtlas.GetSRV());
	D3D12_CPU_DESCRIPTOR_HANDLE normOut[] = {
		mFoamNormal.GetUAV(0), mFoamNormal.GetUAV(1), mFoamNormal.GetUAV(2), mFoamNormal.GetUAV(3),
		mFoamSeed128.GetUAV()
	};
	compute.SetDynamicDescriptors(1, 0, _countof(normOut), normOut);
	compute.Dispatch2D(OceanFoamAtlasResolution, OceanFoamAtlasResolution, 8, 8);

	// 4. Reduce FoamNormal mip 3 (128x128) -> mips 4..10 (64..1).
	compute.TransitionResource(mFoamSeed128, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	compute.SetRootSignature(mMip128RS);
	compute.SetPipelineState(mMip128);
	D3D12_CPU_DESCRIPTOR_HANDLE normTail[] = {
		mFoamNormal.GetUAV(4), mFoamNormal.GetUAV(5), mFoamNormal.GetUAV(6),
		mFoamNormal.GetUAV(7), mFoamNormal.GetUAV(8), mFoamNormal.GetUAV(9), mFoamNormal.GetUAV(10)
	};
	compute.SetDynamicDescriptor(0, 0, mFoamSeed128.GetSRV());
	compute.SetDynamicDescriptors(1, 0, _countof(normTail), normTail);
	compute.Dispatch(1, 1, 1);

	compute.TransitionResource(mFoamNormal, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	compute.PIXEndEvent();
	mFoamBaked = true;
}

void Ocean::Render(GraphicsContext& context, const MainConstants& view, bool sky, bool wireframe, VolumetricClouds& clouds)
{
	if (!mIndices.GetElementCount())
		Initialize();

	const auto& s = mSettings;
	const float dt = mPaused ? 0.0f : std::clamp(view.DeltaTime, 0.0f, 0.1f);
	mTime += dt;

	const float dxEye = view.EyePosW.x - mPrevEye.x;
	const float dyEye = view.EyePosW.y - mPrevEye.y;
	const float dzEye = view.EyePosW.z - mPrevEye.z;
	const bool cameraCut = (dxEye * dxEye + dyEye * dyEye + dzEye * dzEye) > 2500.0f;
	const bool validPrev = mHasPrevFrame && !mReset && !cameraCut;

	const float wind = XMConvertToRadians(s.windAngle);
	const float az = XMConvertToRadians(s.azimuth);
	const float el = XMConvertToRadians(s.elevation);
	OceanConstants cb{};
	cb.viewProj = view.ViewProj;
	cb.invViewProj = view.InvViewProj;
	cb.prevViewProj = validPrev ? mPrevViewProj : view.ViewProj;
	cb.eye = { view.EyePosW.x, view.EyePosW.y, view.EyePosW.z, s.extinction };
	cb.lengths.w = s.sharpness;
	cb.grid.w = s.foamScale;
	cb.wind = { sinf(wind), cosf(wind), s.windSpeed, s.amplitude };
	cb.waves = { s.choppiness, s.threshold, s.decay, s.scattering };
	cb.simulation = { mTime, dt, 0, mReset ? 1.0f : 0.0f };
	cb.sun = { sinf(az) * cosf(el), sinf(el), cosf(az) * cosf(el), s.intensity };
	cb.optics = { s.foam, s.ripples, s.haze, sky ? 1.0f : 0.0f };
	cb.spectrum = { s.fetchKm, s.swell, s.crossSwell, XMConvertToRadians(s.crossSwellAngle) };
	cb.appearance = { s.glints, s.windGusts, s.waterType, s.asymmetry };
	cb.jitter = {
		view.gCurJitterOffset.x,
		view.gCurJitterOffset.y,
		validPrev ? mPrevJitter.x : view.gCurJitterOffset.x,
		validPrev ? mPrevJitter.y : view.gCurJitterOffset.y
	};

	// Scroll in whole texels so camera motion cannot blur the accumulated foam.
	const auto previousCenter = mTrailCenter;
	if (dt > 0.0f || mReset)
	{
		mTrailCenter.x = std::round(cb.eye.x / OceanTrailSpacing) * OceanTrailSpacing;
		mTrailCenter.y = std::round(cb.eye.z / OceanTrailSpacing) * OceanTrailSpacing;
	}
	cb.trailCenter = { mTrailCenter.x, mTrailCenter.y, previousCenter.x, previousCenter.y };

	const uint32_t cur = mFrame;
	const uint32_t prev = mFrame ^ 1;
	const bool usePrevDisp = validPrev && dt > 0.0f;

	auto& compute = context.GetComputeContext();
	if (!mFoamBaked)
		BakeFoamAtlas(compute);

	D3D12_CPU_DESCRIPTOR_HANDLE textures[18];
	context.PIXBeginEvent(L"Ocean FFT and LEAN moments");
	for (uint32_t c = 0; c < 3; ++c)
	{
		auto& displacement = mDisplacement[cur][c];
		auto& prevDisp = mDisplacement[usePrevDisp ? prev : cur][c];
		auto& history = mHistory[prev][c];
		auto& surface = mHistory[cur][c];
		auto& moments = mMoments[c];
		cb.simulation.z = static_cast<float>(c);

		compute.SetRootSignature(mFftRS);
		compute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		compute.TransitionResource(mScratch, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.SetPipelineState(mRows);
		compute.SetDynamicDescriptor(2, 0, mScratch.GetUAV());
		compute.Dispatch(Resolution);

		compute.TransitionResource(mScratch, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		compute.TransitionResource(displacement, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.SetPipelineState(mColumns);
		compute.SetDynamicDescriptor(1, 0, mScratch.GetSRV());
		compute.SetDynamicDescriptor(2, 0, displacement.GetUAV());
		compute.Dispatch(Resolution);

		compute.TransitionResource(displacement, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
		compute.TransitionResource(history, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		compute.TransitionResource(surface, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.TransitionResource(moments, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.TransitionResource(mSurfaceSeed, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.TransitionResource(mMomentsSeed, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);

		compute.SetRootSignature(mSurfaceRS);
		compute.SetPipelineState(mSurface);
		compute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		D3D12_CPU_DESCRIPTOR_HANDLE inputs[] = { displacement.GetSRV(), history.GetSRV() };
		D3D12_CPU_DESCRIPTOR_HANDLE outputs[] = {
			surface.GetUAV(0), surface.GetUAV(1), surface.GetUAV(2), surface.GetUAV(3),
			moments.GetUAV(0), moments.GetUAV(1), moments.GetUAV(2), moments.GetUAV(3),
			mSurfaceSeed.GetUAV(), mMomentsSeed.GetUAV()
		};
		compute.SetDynamicDescriptors(1, 0, _countof(inputs), inputs);
		compute.SetDynamicDescriptors(2, 0, _countof(outputs), outputs);
		compute.Dispatch2D(Resolution, Resolution, 8, 8);

		// Reduce mip 3 (64x64) seeds down to mip 9 (1x1) for both Surface and LEAN Moments.
		compute.TransitionResource(mSurfaceSeed, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		compute.TransitionResource(mMomentsSeed, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		compute.SetRootSignature(mMipRS);
		compute.SetPipelineState(mMipChain);

		D3D12_CPU_DESCRIPTOR_HANDLE surfTail[] = {
			surface.GetUAV(4), surface.GetUAV(5), surface.GetUAV(6),
			surface.GetUAV(7), surface.GetUAV(8), surface.GetUAV(9)
		};
		compute.SetDynamicDescriptor(0, 0, mSurfaceSeed.GetSRV());
		compute.SetDynamicDescriptors(1, 0, _countof(surfTail), surfTail);
		compute.Dispatch(1, 1, 1);

		D3D12_CPU_DESCRIPTOR_HANDLE momTail[] = {
			moments.GetUAV(4), moments.GetUAV(5), moments.GetUAV(6),
			moments.GetUAV(7), moments.GetUAV(8), moments.GetUAV(9)
		};
		compute.SetDynamicDescriptor(0, 0, mMomentsSeed.GetSRV());
		compute.SetDynamicDescriptors(1, 0, _countof(momTail), momTail);
		compute.Dispatch(1, 1, 1);

		compute.TransitionResource(surface, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
		compute.TransitionResource(moments, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		compute.TransitionResource(prevDisp, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);

		textures[c] = displacement.GetSRV();
		textures[3 + c] = surface.GetSRV();
		textures[6 + c] = moments.GetSRV();
		textures[9 + c] = prevDisp.GetSRV();
	}
	context.PIXEndEvent();

	context.PIXBeginEvent(L"Ocean foam transport");
	auto& previousTrail = mTrail[prev];
	auto& trail = mTrail[cur];
	compute.TransitionResource(previousTrail, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	compute.TransitionResource(trail, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	compute.SetRootSignature(mTrailRS);
	compute.SetPipelineState(mTrailPSO);
	compute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
	D3D12_CPU_DESCRIPTOR_HANDLE trailInputs[] = { textures[3], textures[4], textures[5], previousTrail.GetSRV() };
	compute.SetDynamicDescriptors(1, 0, 4, trailInputs);
	compute.SetDynamicDescriptor(2, 0, trail.GetUAV());
	compute.Dispatch2D(OceanTrailResolution, OceanTrailResolution, 8, 8);
	compute.TransitionResource(trail, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	textures[12] = trail.GetSRV();
	context.PIXEndEvent();

	const bool cloudy = sky && clouds.Enabled;
	auto drawOcean = [&]()
	{
		cb.simulation.z = cloudy ? 1.0f : 0.0f;

		// Build prefiltered sky + volumetric cloud hemisphere reflection mipmap and L2 SH irradiance.
		context.PIXBeginEvent(L"Ocean sky prefilter and SH");
		auto& envCompute = context.GetComputeContext();
		envCompute.TransitionResource(mSkyEnv, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		envCompute.TransitionResource(mSkyEnvSeed, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		envCompute.SetRootSignature(mSkyEnvRS);
		envCompute.SetPipelineState(mSkyEnvPSO);
		envCompute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		envCompute.SetDynamicDescriptor(1, 0, cloudy ? clouds.Reflection() : textures[3]);
		D3D12_CPU_DESCRIPTOR_HANDLE envOutputs[] = {
			mSkyEnv.GetUAV(0), mSkyEnv.GetUAV(1), mSkyEnv.GetUAV(2), mSkyEnv.GetUAV(3),
			mSkyEnvSeed.GetUAV()
		};
		envCompute.SetDynamicDescriptors(2, 0, _countof(envOutputs), envOutputs);
		envCompute.Dispatch2D(OceanSkyEnvResolution, OceanSkyEnvResolution, 8, 8);

		envCompute.TransitionResource(mSkyEnvSeed, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		envCompute.TransitionResource(mSkySH, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		envCompute.SetRootSignature(mSkySHRS);
		envCompute.SetPipelineState(mSkySHPSO);
		envCompute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		envCompute.SetDynamicDescriptor(1, 0, mSkyEnvSeed.GetSRV());
		D3D12_CPU_DESCRIPTOR_HANDLE shOutputs[] = {
			mSkyEnv.GetUAV(4), mSkyEnv.GetUAV(5), mSkyEnv.GetUAV(6),
			mSkyEnv.GetUAV(7), mSkyEnv.GetUAV(8), mSkySH.GetUAV()
		};
		envCompute.SetDynamicDescriptors(2, 0, _countof(shOutputs), shOutputs);
		envCompute.Dispatch(1, 1, 1);

		envCompute.TransitionResource(mSkyEnv, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		envCompute.TransitionResource(mSkySH, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		context.PIXEndEvent();

		textures[13] = mSkyEnv.GetSRV();
		textures[14] = mSkySH.GetSRV();
		textures[15] = cloudy ? clouds.Shadow() : textures[3];
		textures[16] = mFoamAtlas.GetSRV();
		textures[17] = mFoamNormal.GetSRV();

		context.PIXBeginEvent(L"Ocean sky and waves");
		auto& motionVectors = g_GBuffer[Render::GBUFFER_MotionVector];
		context.TransitionResource(mIndices, D3D12_RESOURCE_STATE_INDEX_BUFFER);
		context.TransitionResource(g_SceneColorBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET);
		context.TransitionResource(motionVectors, D3D12_RESOURCE_STATE_RENDER_TARGET);
		context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
		context.ClearDepth(g_SceneDepthBuffer, REVERSE_Z ? 0.0f : 1.0f);

		D3D12_CPU_DESCRIPTOR_HANDLE rtvs[2] = { g_SceneColorBuffer.GetRTV(), motionVectors.GetRTV() };
		context.SetRenderTargets(2, rtvs, g_SceneDepthBuffer.GetDSV());
		context.SetViewportAndScissor(0, 0, g_SceneColorBuffer.GetWidth(), g_SceneColorBuffer.GetHeight());

		context.SetRootSignature(mDrawRS);
		context.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		context.SetDynamicDescriptors(1, 0, _countof(textures), textures);
		context.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		// Always run the fullscreen sky pass so both background color and sky motion vectors are populated.
		context.SetPipelineState(mSky);
		context.Draw(3);

		context.SetPipelineState(wireframe ? mWire : mWater);
		context.SetIndexBuffer(mIndices.IndexBufferView());
		context.DrawIndexed(mIndices.GetElementCount());
		context.TransitionResource(motionVectors, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
		context.PIXEndEvent();
	};

	// Water samples the cloud environment and supplies the depth limit for the view rays.
	if (cloudy)
		clouds.Render(context, view, cb.sun, true, false, drawOcean);
	else
		drawOcean();

	mPrevViewProj = view.ViewProj;
	mPrevJitter = view.gCurJitterOffset;
	mPrevEye = view.EyePosW;
	mHasPrevFrame = true;
	mReset = false;
	mFrame ^= 1;
}

float Ocean::MinimumEyeHeight() const
{
	// Leave clearance for nonlinear JONSWAP crests at high wind speeds.
	const float speed = mSettings.windSpeed;
	return 1.0f + 0.028f * speed * speed * mSettings.amplitude * (1.0f + 0.45f * mSettings.sharpness);
}

void Ocean::DrawUI()
{
	if (!ImGui::CollapsingHeader("Ocean", ImGuiTreeNodeFlags_DefaultOpen))
		return;
	ImGui::PushID("Ocean");
	ImGui::Checkbox("Pause", &mPaused);
	ImGui::SameLine();
	if (ImGui::Button("Reset ocean"))
	{
		mSettings = {};
		mTime = 0;
		mReset = true;
		mHasPrevFrame = false;
		mPaused = false;
	}
	auto& s = mSettings;
	mReset |= ImGui::SliderFloat("Wind speed", &s.windSpeed, 2, 20, "%.1f m/s");
	mReset |= ImGui::SliderFloat("Wind bearing", &s.windAngle, -180, 180, "%.0f deg");
	mReset |= ImGui::SliderFloat("Fetch", &s.fetchKm, 10, 500, "%.0f km");
	mReset |= ImGui::SliderFloat("Swell alignment", &s.swell, 0, 1, "%.2f");
	mReset |= ImGui::SliderFloat("Cross-swell", &s.crossSwell, 0, 1, "%.2f");
	mReset |= ImGui::SliderFloat("Cross-swell angle", &s.crossSwellAngle, -80, 80, "%.0f deg");
	mReset |= ImGui::SliderFloat("Wave height", &s.amplitude, 0, 2, "%.2fx");
	mReset |= ImGui::SliderFloat("Choppiness", &s.choppiness, 0, 2);
	mReset |= ImGui::SliderFloat("Crest sharpness", &s.sharpness, 0, 0.85f);
	mReset |= ImGui::SliderFloat("Wave asymmetry", &s.asymmetry, 0, 1, "%.2f");

	struct WaterPreset { const char* name; float value; };
	static const WaterPreset waterPresets[] = {
		{ "Jerlov I (Open Ocean)", 0.0f },
		{ "Jerlov II (Temperate)", 1.0f },
		{ "Jerlov III (Coastal Emerald)", 2.0f },
		{ "North Sea (Turbid)", 3.0f },
	};
	const char* presetName = "Custom";
	for (const auto& p : waterPresets)
	{
		if (std::abs(s.waterType - p.value) < 0.05f)
			presetName = p.name;
	}
	if (ImGui::BeginCombo("Water type preset", presetName))
	{
		for (const auto& p : waterPresets)
		{
			if (ImGui::Selectable(p.name, std::abs(s.waterType - p.value) < 0.05f))
				s.waterType = p.value;
		}
		ImGui::EndCombo();
	}
	ImGui::SliderFloat("Water clarity type", &s.waterType, 0, 3, "%.2f");
	ImGui::SliderFloat("Extinction", &s.extinction, 0.3f, 2.5f);
	ImGui::SliderFloat("Subsurface", &s.scattering, 0, 3);
	ImGui::SliderFloat("Foam", &s.foam, 0, 2);
	ImGui::SliderFloat("Foam detail", &s.foamScale, 0.5f, 2.0f);
	mReset |= ImGui::SliderFloat("Breaking threshold", &s.threshold, 0, 0.8f);
	ImGui::SliderFloat("Foam decay", &s.decay, 0.2f, 4, "%.2f /s");
	ImGui::SliderFloat("Ripples", &s.ripples, 0, 2);
	ImGui::SliderFloat("Sun glints", &s.glints, 0, 2);
	ImGui::SliderFloat("Wind gusts (Cat's paws)", &s.windGusts, 0, 1.5f);
	ImGui::SliderFloat("Haze", &s.haze, 0, 3);
	ImGui::SliderFloat("Sun azimuth", &s.azimuth, -180, 180, "%.0f deg");
	ImGui::SliderFloat("Sun elevation", &s.elevation, 1, 85, "%.1f deg");
	ImGui::SliderFloat("Sun intensity", &s.intensity, 0, 3);
	ImGui::PopID();
}
