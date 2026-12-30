#include "Lake.h"
#include "VolumetricClouds/VolumetricClouds.h"
#include "Ocean/OceanConfig.hlsli"
#include "Graphics/BufferManager.h"
#include "Graphics/SamplerManager.h"
#include "EngineGUI.h"
#include "CompiledShaders/OceanRowsCS.h"
#include "CompiledShaders/OceanColumnsCS.h"
#include "CompiledShaders/OceanSurfaceCS.h"
#include "CompiledShaders/LakeVS.h"
#include "CompiledShaders/LakePS.h"

#include <algorithm>
#include <cmath>

using namespace GlareEngine;
using namespace DirectX;

namespace
{
	constexpr uint32_t LakeSectors = 256;
	constexpr uint32_t LakeRings = 256;
	constexpr uint32_t LakeResolution = OceanResolution;
	constexpr float LakeSkyRingY = 0.22f;
	constexpr float LakeSkyRingCos = 0.97549987f;

	// Match CloudAtmosphere.hlsli so lake ambient stays consistent with sky and clouds.
	XMFLOAT4 IntegrateLakeClearSky(float rayY, float mu, float eyeKm, const XMFLOAT4& sun)
	{
		constexpr float RayleighBeta[3] = { 0.005802f, 0.013558f, 0.033100f };
		constexpr float AerosolScale = 0.42f;
		constexpr float MieBeta = 0.003996f * AerosolScale;
		constexpr float MieExtinction = MieBeta + 0.000444f * AerosolScale;
		constexpr float ScaleHeight[2] = { 8.0f, 1.2f };
		constexpr float EarthKm = 6360.0f;
		constexpr float DiffuseFill[3] = { 0.004f, 0.010f, 0.027f };

		const float y = (std::max)(rayY, 0.0f);
		const float b = (EarthKm + eyeKm) * y;
		const float c = (std::max)(0.0f, (60.0f - eyeKm) * (2.0f * EarthKm + 60.0f + eyeKm));
		const float span = (std::min)(1000.0f, c / (std::max)(0.001f, sqrtf(b * b + c) + b));
		constexpr float g = 0.78f;
		const float d = (std::max)(0.001f, 1.0f + g * g - 2.0f * g * mu);
		const float phaseR = 0.0596831f * (1.0f + mu * mu);
		const float phaseM = phaseR * (2.0f * (1.0f - g * g) / (2.0f + g * g)) / (d * sqrtf(d));

		float radiance[3] = { 0.0f, 0.0f, 0.0f };
		float transmittance[3] = { 1.0f, 1.0f, 1.0f };
		float last = 0.0f;
		constexpr int Steps = 12;
		for (int i = 0; i < Steps; ++i)
		{
			const float u = static_cast<float>(i + 1) / Steps;
			const float end = span * u * u;
			const float t = 0.5f * (last + end);
			const float h = (std::max)(0.0f, eyeKm + t * (rayY + t * (1.0f - y * y) / (2.0f * EarthKm)));
			const float densityR = expf(-h / ScaleHeight[0]);
			const float densityM = expf(-h / ScaleHeight[1]);
			const float localSunY = (std::max)(0.0f, sun.y + t * (mu - y * sun.y) / EarthKm);
			const float colR = densityR * ScaleHeight[0] / sqrtf(localSunY * localSunY + 0.63662f * ScaleHeight[0] / EarthKm);
			const float colM = densityM * ScaleHeight[1] / sqrtf(localSunY * localSunY + 0.63662f * ScaleHeight[1] / EarthKm);
			const float stepLen = end - last;
			for (int k = 0; k < 3; ++k)
			{
				const float sunLight = expf(-RayleighBeta[k] * colR - MieExtinction * colM);
				const float rayleigh = RayleighBeta[k] * densityR;
				const float extinction = rayleigh + MieExtinction * densityM;
				const float scatter = rayleigh * phaseR + MieBeta * densityM * phaseM;
				const float segment = expf(-extinction * stepLen);
				float source = sunLight * scatter / (std::max)(extinction, 1e-8f) * sun.w;
				source += DiffuseFill[k] * (0.28f + 0.72f * sun.w);
				radiance[k] += transmittance[k] * (1.0f - segment) * source;
				transmittance[k] *= segment;
			}
			last = end;
		}
		return { radiance[0] * 10.5f, radiance[1] * 10.5f, radiance[2] * 10.5f, 0.0f };
	}

	// Keep in sync with OceanCommon.hlsli so FFT compute shaders can be shared directly.
	struct alignas(16) LakeOceanConstants
	{
		XMFLOAT4X4 viewProj, invViewProj, prevViewProj;
		XMFLOAT4 eye, wind, waves, simulation;
		XMFLOAT4 lengths{ 89.0f, 19.0f, 3.7f, 0.0f };
		XMFLOAT4 sun, optics;
		XMFLOAT4 grid{ LakeSectors, LakeRings, 12000.0f, 0.0f };
		XMFLOAT4 trailCenter;
		XMFLOAT4 spectrum;
		XMFLOAT4 appearance;
		XMFLOAT4 jitter;
		XMFLOAT4 skyZenith, skySunward, skyAntiSun, skyCross;
	};
	static_assert(sizeof(LakeOceanConstants) == 448);

	// Keep in sync with LakeVS.hlsl and LakePS.hlsl (register b1).
	struct alignas(16) LakeExtraConstants
	{
		XMFLOAT4 lakePlane;  // x = waterLevel, y = refractionStrength, z = causticsStrength, w = ssrStrength
		XMFLOAT4 lakeShore;  // x = shoreFoamStrength, y = shoreFoamWidth, z = wetBandHeight, w = reverseZ
		XMFLOAT4 lakeScreen; // xy = invRenderTargetSize, z = nearZ, w = farZ
		XMFLOAT4 lakeOptics; // rgb = water scatter tint, w = waveDampDepth
	};
	static_assert(sizeof(LakeExtraConstants) == 64);
}

void Lake::Initialize()
{
	auto initCompute = [](RootSignature& rs, const wchar_t* name, UINT inputs, UINT outputs)
	{
		rs.Reset(3);
		rs[0].InitAsConstantBuffer(0);
		rs[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, inputs);
		rs[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, outputs);
		rs.Finalize(name);
	};
	initCompute(mFftRS, L"Lake FFT", 1, 1);
	initCompute(mSurfaceRS, L"Lake Gradients", 2, 10);

	mRows.SetRootSignature(mFftRS);
	mRows.SetComputeShader(g_pOceanRowsCS, sizeof(g_pOceanRowsCS));
	mRows.Finalize();
	mColumns.SetRootSignature(mFftRS);
	mColumns.SetComputeShader(g_pOceanColumnsCS, sizeof(g_pOceanColumnsCS));
	mColumns.Finalize();
	mSurface.SetRootSignature(mSurfaceRS);
	mSurface.SetComputeShader(g_pOceanSurfaceCS, sizeof(g_pOceanSurfaceCS));
	mSurface.Finalize();

	mDrawRS.Reset(3, 3);
	mDrawRS[0].InitAsConstantBuffer(0);
	mDrawRS[1].InitAsConstantBuffer(1);
	mDrawRS[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 10);
	SamplerDesc lakeSampler = SamplerAnisoWrapDesc;
	lakeSampler.MaxAnisotropy = 8;
	mDrawRS.InitStaticSampler(0, lakeSampler);
	mDrawRS.InitStaticSampler(1, SamplerLinearClampDesc);
	mDrawRS.InitStaticSampler(2, SamplerPointClampDesc);
	mDrawRS.Finalize(L"Lake Draw", D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);

	for (GraphicsPSO* pso : { &mWater, &mWire })
	{
		pso->SetRootSignature(mDrawRS);
		pso->SetBlendState(BlendDisable);
		pso->SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
		pso->SetRenderTargetFormat(DefaultHDRColorFormat, DXGI_FORMAT_D32_FLOAT);
		auto raster = RasterizerTwoSided;
		if (pso == &mWire)
			raster.FillMode = D3D12_FILL_MODE_WIREFRAME;
		pso->SetRasterizerState(raster);
		pso->SetDepthStencilState(REVERSE_Z ? DepthStateReadOnlyReversed : DepthStateReadOnly);
		pso->SetVertexShader(g_pLakeVS, sizeof(g_pLakeVS));
		pso->SetPixelShader(g_pLakePS, sizeof(g_pLakePS));
		pso->Finalize();
	}

	std::vector<uint32_t> indices;
	indices.reserve(LakeSectors * LakeRings * 6);
	for (uint32_t ring = 0; ring < LakeRings; ++ring)
	{
		for (uint32_t sector = 0; sector < LakeSectors; ++sector)
		{
			const uint32_t a = ring * LakeSectors + sector;
			const uint32_t b = ring * LakeSectors + (sector + 1) % LakeSectors;
			indices.insert(indices.end(), { a, a + LakeSectors, b, b, a + LakeSectors, b + LakeSectors });
		}
	}
	mIndices.Create(L"Lake radial grid", static_cast<uint32_t>(indices.size()), sizeof(uint32_t), indices.data());

	mScratch.Create(L"Lake FFT scratch", LakeResolution, LakeResolution, 1, DXGI_FORMAT_R32G32B32A32_FLOAT);
	mSurfaceSeed.Create(L"Lake Surface Mip3 Seed", LakeResolution >> 3, LakeResolution >> 3, 1, DXGI_FORMAT_R16G16B16A16_FLOAT);
	mMomentsSeed.Create(L"Lake Moments Mip3 Seed", LakeResolution >> 3, LakeResolution >> 3, 1, DXGI_FORMAT_R16G16B16A16_FLOAT);
	for (uint32_t c = 0; c < 3; ++c)
	{
		const auto suffix = std::to_wstring(c);
		mDisplacement[c].Create(L"Lake Displacement " + suffix, LakeResolution, LakeResolution, 1, DXGI_FORMAT_R32G32B32A32_FLOAT);
		mHistory[0][c].Create(L"Lake Surface A " + suffix, LakeResolution, LakeResolution, 4, DXGI_FORMAT_R16G16B16A16_FLOAT);
		mHistory[1][c].Create(L"Lake Surface B " + suffix, LakeResolution, LakeResolution, 4, DXGI_FORMAT_R16G16B16A16_FLOAT);
		mMoments[c].Create(L"Lake Moments " + suffix, LakeResolution, LakeResolution, 4, DXGI_FORMAT_R16G16B16A16_FLOAT);
	}
}

void Lake::Render(GraphicsContext& context, const MainConstants& view,
	bool sky, bool wireframe, VolumetricClouds& clouds)
{
	if (!Enabled)
		return;

	if (!mIndices.GetElementCount())
		Initialize();

	const uint32_t width = g_SceneColorBuffer.GetWidth();
	const uint32_t height = g_SceneColorBuffer.GetHeight();
	if (width == 0 || height == 0)
		return;

	if (mCopySize.x != width || mCopySize.y != height)
	{
		mSceneColorCopy.Create(L"Lake Scene Color Copy", width, height, 1, DefaultHDRColorFormat);
		mCopySize = { width, height };
	}

	const auto& s = mSettings;
	const float dt = mPaused ? 0.0f : std::clamp(view.DeltaTime, 0.0f, 0.1f);
	mTime += dt;

	// Sync directional sun with the terrain scene's primary directional light.
	XMFLOAT4 sun{ 0.57735f, 0.47735f, 0.57735f, 1.0f };
	if (view.gDirectionalLightsCount > 0)
	{
		const auto& light = view.Lights[0];
		XMStoreFloat4(&sun, XMVector3Normalize(-XMLoadFloat3(&light.Direction)));
		const float intensity = (light.Strength.x + light.Strength.y + light.Strength.z) / 9.0f;
		sun.w = (sun.y > 0.0f && view.bEnableDirectionalLight) ? std::clamp(intensity, 0.0f, 3.0f) : 0.0f;
	}

	const float wind = XMConvertToRadians(s.windAngle);
	LakeOceanConstants cb{};
	cb.viewProj = view.ViewProj;
	cb.invViewProj = view.InvViewProj;
	cb.prevViewProj = view.PreViewProjMatrix;
	cb.eye = { view.EyePosW.x, view.EyePosW.y, view.EyePosW.z, s.clarity };
	cb.lengths.w = 0.0f; // Keep zero-mean water elevation so shoreline depth stays exact.
	cb.grid.w = s.foamScale;
	cb.wind = { sinf(wind), cosf(wind), s.windSpeed, s.amplitude };
	cb.waves = { s.choppiness, s.threshold, s.decay, s.scattering };
	cb.simulation = { mTime, dt, 0.0f, mReset ? 1.0f : 0.0f };
	cb.sun = sun;
	cb.optics = { 1.0f, s.ripples, s.haze, sky ? 1.0f : 0.0f };
	cb.spectrum = { 8.0f, 0.25f, 0.12f, 0.35f };
	cb.appearance = { 0.0f, 0.0f, 0.0f, 0.0f };
	cb.jitter = { view.gCurJitterOffset.x, view.gCurJitterOffset.y, view.gPreJitterOffset.x, view.gPreJitterOffset.y };

	const float eyeKm = (std::max)(0.0f, cb.eye.y * 0.001f);
	const float sunHoriz = sqrtf((std::max)(0.0f, 1.0f - cb.sun.y * cb.sun.y));
	cb.skyZenith = IntegrateLakeClearSky(1.0f, cb.sun.y, eyeKm, cb.sun);
	cb.skySunward = IntegrateLakeClearSky(LakeSkyRingY, LakeSkyRingY * cb.sun.y + LakeSkyRingCos * sunHoriz, eyeKm, cb.sun);
	cb.skyAntiSun = IntegrateLakeClearSky(LakeSkyRingY, LakeSkyRingY * cb.sun.y - LakeSkyRingCos * sunHoriz, eyeKm, cb.sun);
	cb.skyCross = IntegrateLakeClearSky(LakeSkyRingY, LakeSkyRingY * cb.sun.y, eyeKm, cb.sun);

	LakeExtraConstants lakeCB{};
	lakeCB.lakePlane = { s.waterLevel, s.refraction, s.caustics, s.ssrStrength };
	lakeCB.lakeShore = { s.shoreFoam, s.shoreFoamWidth, s.wetBandHeight, REVERSE_Z ? 1.0f : 0.0f };
	lakeCB.lakeScreen = { 1.0f / static_cast<float>(width), 1.0f / static_cast<float>(height), view.NearZ, view.FarZ };
	lakeCB.lakeOptics = { 0.85f, 1.15f, 1.05f, 1.6f };

	auto& compute = context.GetComputeContext();
	D3D12_CPU_DESCRIPTOR_HANDLE textures[10];
	context.PIXBeginEvent(L"Lake FFT");
	for (uint32_t c = 0; c < 3; ++c)
	{
		auto& displacement = mDisplacement[c];
		auto& history = mHistory[mFrame ^ 1][c];
		auto& surface = mHistory[mFrame][c];
		auto& moments = mMoments[c];
		cb.simulation.z = static_cast<float>(c);

		compute.SetRootSignature(mFftRS);
		compute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		compute.TransitionResource(mScratch, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.SetPipelineState(mRows);
		compute.SetDynamicDescriptor(2, 0, mScratch.GetUAV());
		compute.Dispatch(LakeResolution);

		compute.TransitionResource(mScratch, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		compute.TransitionResource(displacement, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.SetPipelineState(mColumns);
		compute.SetDynamicDescriptor(1, 0, mScratch.GetSRV());
		compute.SetDynamicDescriptor(2, 0, displacement.GetUAV());
		compute.Dispatch(LakeResolution);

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
		compute.Dispatch2D(LakeResolution, LakeResolution, 8, 8);
		compute.TransitionResource(surface, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);

		textures[c] = displacement.GetSRV();
		textures[3 + c] = surface.GetSRV();
	}
	context.PIXEndEvent();
	mReset = false;
	mFrame ^= 1;

	context.PIXBeginEvent(L"Lake Surface");
	// Snapshot the opaque lit scene (terrain + sky + clouds) for underwater refraction and SSR.
	context.CopyBuffer(mSceneColorCopy, g_SceneColorBuffer);
	context.TransitionResource(mSceneColorCopy, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	context.TransitionResource(g_SceneColorBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET);
	context.TransitionResource(g_SceneDepthBuffer,
		D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, true);

	const bool cloudy = sky && clouds.Enabled && clouds.HasEnvironment();
	cb.simulation.z = cloudy ? 1.0f : 0.0f;
	textures[6] = mSceneColorCopy.GetSRV();
	textures[7] = g_SceneDepthBuffer.GetDepthSRV();
	textures[8] = cloudy ? clouds.Reflection() : textures[3];
	textures[9] = cloudy ? clouds.Shadow() : textures[3];

	context.TransitionResource(mIndices, D3D12_RESOURCE_STATE_INDEX_BUFFER);
	context.SetRenderTarget(g_SceneColorBuffer.GetRTV(), g_SceneDepthBuffer.GetDSV_DepthReadOnly());
	context.SetViewportAndScissor(0, 0, width, height);
	context.SetRootSignature(mDrawRS);
	context.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
	context.SetDynamicConstantBufferView(1, sizeof(lakeCB), &lakeCB);
	context.SetDynamicDescriptors(2, 0, _countof(textures), textures);
	context.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context.SetPipelineState(wireframe ? mWire : mWater);
	context.SetIndexBuffer(mIndices.IndexBufferView());
	context.DrawIndexed(mIndices.GetElementCount());
	context.PIXEndEvent();
}

void Lake::DrawUI()
{
	if (!ImGui::CollapsingHeader("Lake", ImGuiTreeNodeFlags_DefaultOpen))
		return;
	ImGui::PushID("Lake");
	ImGui::Checkbox("Enabled", &Enabled);
	if (Enabled)
	{
		ImGui::SameLine();
		ImGui::Checkbox("Pause", &mPaused);
		ImGui::SameLine();
		if (ImGui::Button("Reset lake"))
		{
			mSettings = {};
			mTime = 0.0f;
			mReset = true;
			mPaused = false;
		}
		auto& s = mSettings;
		ImGui::SliderFloat("Water level", &s.waterLevel, -200.0f, 350.0f, "%.1f m");
		mReset |= ImGui::SliderFloat("Wind speed", &s.windSpeed, 1.0f, 16.0f, "%.1f m/s");
		mReset |= ImGui::SliderFloat("Wind bearing", &s.windAngle, -180.0f, 180.0f, "%.0f deg");
		mReset |= ImGui::SliderFloat("Wave height", &s.amplitude, 0.0f, 1.5f, "%.2fx");
		mReset |= ImGui::SliderFloat("Choppiness", &s.choppiness, 0.0f, 1.5f);
		ImGui::SliderFloat("Ripples", &s.ripples, 0.0f, 2.0f);
		ImGui::SliderFloat("Extinction / Clarity", &s.clarity, 0.2f, 2.5f);
		ImGui::SliderFloat("Refraction", &s.refraction, 0.0f, 2.0f);
		ImGui::SliderFloat("Underwater caustics", &s.caustics, 0.0f, 2.0f);
		ImGui::SliderFloat("Mountain reflections", &s.ssrStrength, 0.0f, 1.0f);
		ImGui::SliderFloat("Shore foam", &s.shoreFoam, 0.0f, 2.0f);
		ImGui::SliderFloat("Shore foam depth", &s.shoreFoamWidth, 0.4f, 8.0f, "%.1f m");
		ImGui::SliderFloat("Foam detail", &s.foamScale, 0.5f, 2.5f);
		ImGui::SliderFloat("Wet shore height", &s.wetBandHeight, 0.2f, 12.0f, "%.1f m");
		ImGui::SliderFloat("Wet shore strength", &s.wetStrength, 0.0f, 1.0f);
		ImGui::SliderFloat("Subsurface", &s.scattering, 0.0f, 2.5f);
		ImGui::SliderFloat("Haze", &s.haze, 0.0f, 2.5f);
	}
	ImGui::PopID();
}
