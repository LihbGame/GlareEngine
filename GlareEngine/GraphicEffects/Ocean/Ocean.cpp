#include "Ocean.h"
#include "VolumetricClouds/VolumetricClouds.h"
#include "Ocean/OceanConfig.hlsli"
#include "Graphics/BufferManager.h"
#include "Graphics/SamplerManager.h"
#include "EngineGUI.h"
#include "CompiledShaders/OceanRowsCS.h"
#include "CompiledShaders/OceanColumnsCS.h"
#include "CompiledShaders/OceanSurfaceCS.h"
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
	constexpr float SkyRingY = 0.22f;
	constexpr float SkyRingCos = 0.97549987f;

	// Match CloudAtmosphere.hlsli so diffuse ambient stays locked to the sky dome.
	XMFLOAT4 IntegrateClearSky(float rayY, float mu, float eyeKm, const XMFLOAT4& sun)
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

	// Keep this layout in sync with OceanCommon.hlsli.
	struct alignas(16) OceanConstants
	{
		XMFLOAT4X4 viewProj, invViewProj;
		XMFLOAT4 eye, wind, waves, simulation;
		XMFLOAT4 lengths{ 653, 97, 13, 0 };
		XMFLOAT4 sun, optics;
		XMFLOAT4 grid{ Sectors, Rings, 18000, 0 };
		XMFLOAT4 trailCenter;
		XMFLOAT4 skyZenith, skySunward, skyAntiSun, skyCross;
	};
	static_assert(sizeof(OceanConstants) == 336);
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
	initCompute(mSurfaceRS, L"Ocean Gradients", 2, 4);
	mRows.SetRootSignature(mFftRS);
	mRows.SetComputeShader(g_pOceanRowsCS, sizeof(g_pOceanRowsCS));
	mRows.Finalize();
	mColumns.SetRootSignature(mFftRS);
	mColumns.SetComputeShader(g_pOceanColumnsCS, sizeof(g_pOceanColumnsCS));
	mColumns.Finalize();
	mSurface.SetRootSignature(mSurfaceRS);
	mSurface.SetComputeShader(g_pOceanSurfaceCS, sizeof(g_pOceanSurfaceCS));
	mSurface.Finalize();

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
	mDrawRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 9);
	SamplerDesc oceanSampler = SamplerAnisoWrapDesc;
	oceanSampler.MaxAnisotropy = 8;
	mDrawRS.InitStaticSampler(0, oceanSampler);
	mDrawRS.InitStaticSampler(1, SamplerLinearClampDesc);
	mDrawRS.Finalize(L"Ocean Draw", D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
	for (GraphicsPSO* pso : { &mSky, &mWater, &mWire })
	{
		pso->SetRootSignature(mDrawRS);
		pso->SetBlendState(BlendDisable);
		pso->SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
		pso->SetRenderTargetFormat(DefaultHDRColorFormat, DXGI_FORMAT_D32_FLOAT);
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
	mTrail[0].Create(L"Ocean Foam Trail A", OceanTrailResolution, OceanTrailResolution, 1, DXGI_FORMAT_R16G16_FLOAT);
	mTrail[1].Create(L"Ocean Foam Trail B", OceanTrailResolution, OceanTrailResolution, 1, DXGI_FORMAT_R16G16_FLOAT);
	for (uint32_t c = 0; c < 3; ++c)
	{
		const auto suffix = std::to_wstring(c);
		mDisplacement[c].Create(L"Ocean Displacement " + suffix, Resolution, Resolution, 1, DXGI_FORMAT_R32G32B32A32_FLOAT);
		mHistory[0][c].Create(L"Ocean Surface A " + suffix, Resolution, Resolution, 4, DXGI_FORMAT_R16G16B16A16_FLOAT);
		mHistory[1][c].Create(L"Ocean Surface B " + suffix, Resolution, Resolution, 4, DXGI_FORMAT_R16G16B16A16_FLOAT);
	}
}

void Ocean::Render(GraphicsContext& context, const MainConstants& view, bool sky, bool wireframe, VolumetricClouds& clouds)
{
	if (!mIndices.GetElementCount())
		Initialize();

	const auto& s = mSettings;
	const float dt = mPaused ? 0.0f : std::clamp(view.DeltaTime, 0.0f, 0.1f);
	mTime += dt;
	const float wind = XMConvertToRadians(s.windAngle);
	const float az = XMConvertToRadians(s.azimuth);
	const float el = XMConvertToRadians(s.elevation);
	OceanConstants cb{};
	cb.viewProj = view.ViewProj;
	cb.invViewProj = view.InvViewProj;
	cb.eye = { view.EyePosW.x, view.EyePosW.y, view.EyePosW.z, s.extinction };
	cb.lengths.w = s.sharpness;
	cb.grid.w = s.foamScale;
	cb.wind = { sinf(wind), cosf(wind), s.windSpeed, s.amplitude };
	cb.waves = { s.choppiness, s.threshold, s.decay, s.scattering };
	cb.simulation = { mTime, dt, 0, mReset ? 1.0f : 0.0f };
	cb.sun = { sinf(az) * cosf(el), sinf(el), cosf(az) * cosf(el), s.intensity };
	cb.optics = { s.foam, s.ripples, s.haze, sky ? 1.0f : 0.0f };

	// Scroll in whole texels so camera motion cannot blur the accumulated foam.
	const auto previousCenter = mTrailCenter;
	if (dt > 0.0f || mReset)
	{
		mTrailCenter.x = std::round(cb.eye.x / OceanTrailSpacing) * OceanTrailSpacing;
		mTrailCenter.y = std::round(cb.eye.z / OceanTrailSpacing) * OceanTrailSpacing;
	}
	cb.trailCenter = { mTrailCenter.x, mTrailCenter.y, previousCenter.x, previousCenter.y };

	const float eyeKm = (std::max)(0.0f, cb.eye.y * 0.001f);
	const float sunHoriz = sqrtf((std::max)(0.0f, 1.0f - cb.sun.y * cb.sun.y));
	cb.skyZenith = IntegrateClearSky(1.0f, cb.sun.y, eyeKm, cb.sun);
	cb.skySunward = IntegrateClearSky(SkyRingY, SkyRingY * cb.sun.y + SkyRingCos * sunHoriz, eyeKm, cb.sun);
	cb.skyAntiSun = IntegrateClearSky(SkyRingY, SkyRingY * cb.sun.y - SkyRingCos * sunHoriz, eyeKm, cb.sun);
	cb.skyCross = IntegrateClearSky(SkyRingY, SkyRingY * cb.sun.y, eyeKm, cb.sun);

	auto& compute = context.GetComputeContext();
	D3D12_CPU_DESCRIPTOR_HANDLE textures[9];
	context.PIXBeginEvent(L"Ocean FFT and foam");
	for (uint32_t c = 0; c < 3; ++c)
	{
		auto& displacement = mDisplacement[c];
		auto& history = mHistory[mFrame ^ 1][c];
		auto& surface = mHistory[mFrame][c];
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
		compute.SetRootSignature(mSurfaceRS);
		compute.SetPipelineState(mSurface);
		compute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		D3D12_CPU_DESCRIPTOR_HANDLE inputs[] = { displacement.GetSRV(), history.GetSRV() };
		D3D12_CPU_DESCRIPTOR_HANDLE outputs[] = { surface.GetUAV(), surface.GetUAV(1), surface.GetUAV(2), surface.GetUAV(3) };
		compute.SetDynamicDescriptors(1, 0, 2, inputs);
		compute.SetDynamicDescriptors(2, 0, 4, outputs);
		compute.Dispatch2D(Resolution, Resolution, 8, 8);
		compute.TransitionResource(surface, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
		textures[c] = displacement.GetSRV();
		textures[3 + c] = surface.GetSRV();
	}
	context.PIXEndEvent();

	context.PIXBeginEvent(L"Ocean foam transport");
	auto& previousTrail = mTrail[mFrame ^ 1];
	auto& trail = mTrail[mFrame];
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
	textures[6] = trail.GetSRV();
	context.PIXEndEvent();
	mReset = false;
	mFrame ^= 1;

	context.PIXBeginEvent(L"Ocean sky and waves");
	context.TransitionResource(mIndices, D3D12_RESOURCE_STATE_INDEX_BUFFER);
	context.TransitionResource(g_SceneColorBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET);
	context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
	context.ClearDepth(g_SceneDepthBuffer, REVERSE_Z ? 0.0f : 1.0f);
	context.SetRenderTarget(g_SceneColorBuffer.GetRTV(), g_SceneDepthBuffer.GetDSV());
	context.SetViewportAndScissor(0, 0, g_SceneColorBuffer.GetWidth(), g_SceneColorBuffer.GetHeight());
	// The cloud pass draws the sky and optionally supplies lighting for the water.
	const bool cloudy = sky && clouds.Enabled;
	if (cloudy)
	{
		clouds.Render(context, view, cb.sun, true);
		context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
		context.SetRenderTarget(g_SceneColorBuffer.GetRTV(), g_SceneDepthBuffer.GetDSV());
	}
	cb.simulation.z = cloudy ? 1.0f : 0.0f;
	textures[7] = cloudy ? clouds.Reflection() : textures[3];
	textures[8] = cloudy ? clouds.Shadow() : textures[3];

	context.SetRootSignature(mDrawRS);
	context.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
	context.SetDynamicDescriptors(1, 0, _countof(textures), textures);
	context.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	if (sky && !cloudy)
	{
		context.SetPipelineState(mSky);
		context.Draw(3);
	}
	else if (!sky)
	{
		float black[] = { 0, 0, 0, 1 };
		context.ClearColor(g_SceneColorBuffer, black);
	}
	context.SetPipelineState(wireframe ? mWire : mWater);
	context.SetIndexBuffer(mIndices.IndexBufferView());
	context.DrawIndexed(mIndices.GetElementCount());
	context.PIXEndEvent();
}

float Ocean::MinimumEyeHeight() const
{
	// Leave clearance for nonlinear crests at high wind speeds.
	const float speed = mSettings.windSpeed;
	return 1.0f + 0.026f * speed * speed * mSettings.amplitude * (1.0f + 0.45f * mSettings.sharpness);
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
		mPaused = false;
	}
	auto& s = mSettings;
	mReset |= ImGui::SliderFloat("Wind speed", &s.windSpeed, 2, 20, "%.1f m/s");
	mReset |= ImGui::SliderFloat("Wind bearing", &s.windAngle, -180, 180, "%.0f deg");
	mReset |= ImGui::SliderFloat("Wave height", &s.amplitude, 0, 2, "%.2fx");
	mReset |= ImGui::SliderFloat("Choppiness", &s.choppiness, 0, 2);
	mReset |= ImGui::SliderFloat("Crest sharpness", &s.sharpness, 0, 0.85f);
	ImGui::SliderFloat("Foam", &s.foam, 0, 2);
	ImGui::SliderFloat("Foam detail", &s.foamScale, 0.5f, 2.0f);
	mReset |= ImGui::SliderFloat("Breaking threshold", &s.threshold, 0, 0.8f);
	ImGui::SliderFloat("Foam decay", &s.decay, 0.2f, 4, "%.2f /s");
	ImGui::SliderFloat("Subsurface", &s.scattering, 0, 3);
	ImGui::SliderFloat("Extinction", &s.extinction, 0.3f, 2.5f);
	ImGui::SliderFloat("Ripples", &s.ripples, 0, 2);
	ImGui::SliderFloat("Haze", &s.haze, 0, 3);
	ImGui::SliderFloat("Sun azimuth", &s.azimuth, -180, 180, "%.0f deg");
	ImGui::SliderFloat("Sun elevation", &s.elevation, 1, 85, "%.1f deg");
	ImGui::SliderFloat("Sun intensity", &s.intensity, 0, 3);
	ImGui::PopID();
}
