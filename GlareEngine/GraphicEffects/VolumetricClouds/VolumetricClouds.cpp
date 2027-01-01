#include "VolumetricClouds.h"
#include "Graphics/BufferManager.h"
#include "Graphics/Display.h"
#include "Graphics/GraphicsCore.h"
#include "Graphics/SamplerManager.h"
#include "Graphics/TextureManager.h"
#include "EngineGUI.h"
#include <DirectXTex.h>
#include "CompiledShaders/CloudNoiseCS.h"
#include "CompiledShaders/CloudTraceCS.h"
#include "CompiledShaders/CloudEnvironmentCS.h"
#include "CompiledShaders/CloudSkyVS.h"
#include "CompiledShaders/CloudSkyPS.h"
#include "CompiledShaders/CloudSkyMSAAPS.h"

using namespace GlareEngine;
using namespace DirectX;

namespace
{
	constexpr uint32_t EnvironmentSize = 384;
	constexpr DXGI_FORMAT CloudFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;

	struct alignas(16) CloudConstants
	{
		XMFLOAT4X4 invViewProj, prevViewProj;
		XMFLOAT4 eye, sun, wind, simulation;
		XMFLOAT4 shape, control, frame, drift;
		XMFLOAT4 cloudAmounts, cloudLook;
	};
	static_assert(offsetof(CloudConstants, cloudAmounts) == 256);
	static_assert(offsetof(CloudConstants, cloudLook) == 272);
	static_assert(sizeof(CloudConstants) == 288);

	// Upload on the current command list so switching back from a custom seed
	// observes the same resource transitions as a procedural bake.
	bool LoadCloudTexture(ComputeContext& compute, ColorBuffer& target, const wchar_t* name)
	{
		const auto path = TextureManager::GetTextureRootFilePath() + L"VolumetricClouds/" + name;
		ScratchImage image;
		TexMetadata meta{};
		const auto desc = target.GetResource()->GetDesc();
		if (FAILED(LoadFromDDSFile(path.c_str(), DDS_FLAGS_NONE, &meta, image)) ||
			meta.dimension != TEX_DIMENSION_TEXTURE2D || meta.IsCubemap() || meta.mipLevels != 1 ||
			meta.format != DXGI_FORMAT_R8G8B8A8_UNORM || meta.width != desc.Width ||
			meta.height != desc.Height || meta.arraySize != desc.DepthOrArraySize)
			return false;

		std::vector<D3D12_SUBRESOURCE_DATA> slices;
		if (FAILED(PrepareUpload(g_Device, image.GetImages(), image.GetImageCount(), meta, slices)))
			return false;

		const UINT count = static_cast<UINT>(slices.size());
		const auto size = GetRequiredIntermediateSize(target.GetResource(), 0, count);
		constexpr UINT alignment = D3D12_TEXTURE_DATA_PLACEMENT_ALIGNMENT;
		auto upload = compute.ReserveUploadMemory(size + alignment - 1);
		compute.TransitionResource(target, D3D12_RESOURCE_STATE_COPY_DEST, true);
		return UpdateSubresources(compute.GetCommandList(), target.GetResource(), upload.Buffer.GetResource(),
			Math::AlignUp(upload.Offset, alignment), 0, count, slices.data()) != 0;
	}
}

void VolumetricClouds::Initialize()
{
	mNoiseRS.Reset(2);
	mNoiseRS[0].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 2);
	mNoiseRS[1].InitAsConstants(0, 2);
	mNoiseRS.Finalize(L"Cloud noise");
	mNoisePSO.SetRootSignature(mNoiseRS);
	mNoisePSO.SetComputeShader(g_pCloudNoiseCS, sizeof(g_pCloudNoiseCS));
	mNoisePSO.Finalize();

	mTraceRS.Reset(5, 4);
	mTraceRS[0].InitAsConstantBuffer(0);
	mTraceRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 4);
	mTraceRS[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 1);
	mTraceRS.InitStaticSampler(0, SamplerLinearWrapDesc);
	mTraceRS.InitStaticSampler(1, SamplerLinearClampDesc);
	Atmosphere::AddBindings(mTraceRS, 3);
	mTraceRS.Finalize(L"Cloud trace");
	mTracePSO.SetRootSignature(mTraceRS);
	mTracePSO.SetComputeShader(g_pCloudTraceCS, sizeof(g_pCloudTraceCS));
	mTracePSO.Finalize();

	mSkyRS.Reset(4, 2);
	mSkyRS[0].InitAsConstantBuffer(0);
	mSkyRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 2);
	Atmosphere::AddBindings(mSkyRS, 2);
	mSkyRS.Finalize(L"Cloud sky", D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
	auto initSky = [this](GraphicsPSO& pso, bool msaa)
	{
		pso.SetRootSignature(mSkyRS);
		pso.SetBlendState(BlendPreMultiplied);
		pso.SetRasterizerState(RasterizerTwoSided);
		pso.SetDepthStencilState(DepthStateDisabled);
		pso.SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
		pso.SetRenderTargetFormat(DefaultHDRColorFormat, DXGI_FORMAT_D32_FLOAT, msaa ? MSAACOUNT : 1);
		pso.SetVertexShader(g_pCloudSkyVS, sizeof(g_pCloudSkyVS));
		if (msaa)
			pso.SetPixelShader(g_pCloudSkyMSAAPS, sizeof(g_pCloudSkyMSAAPS));
		else
			pso.SetPixelShader(g_pCloudSkyPS, sizeof(g_pCloudSkyPS));
		pso.Finalize();
	};
	initSky(mSkyPSO, false);
	initSky(mSkyMSAA, true);

	mNoise.CreateArray(L"Cloud volume", 128, 128, 1, 128, DXGI_FORMAT_R8G8B8A8_UNORM);
	mWeather.Create(L"Cloud weather", 512, 512, 1, DXGI_FORMAT_R8G8B8A8_UNORM);
}

void VolumetricClouds::BakeNoise(ComputeContext& compute)
{
	compute.PIXBeginEvent(L"Cloud noise and weather");
	ColorBuffer* textures[] = { &mNoise, &mWeather };
	const bool loaded = mSettings.noiseSeed == 0 && mSettings.noiseProfile == OriginalNoiseProfile
		&& LoadCloudTexture(compute, mNoise, L"Shape.dds")
		&& LoadCloudTexture(compute, mWeather, L"Weather.dds");
	if (!loaded)
	{
		// Replace the entire set if any default texture is missing or incompatible.
		for (auto* texture : textures)
			compute.TransitionResource(*texture, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.SetRootSignature(mNoiseRS);
		compute.SetPipelineState(mNoisePSO);
		D3D12_CPU_DESCRIPTOR_HANDLE outputs[] = { mNoise.GetUAV(), mWeather.GetUAV() };
		compute.SetDynamicDescriptors(0, 0, _countof(outputs), outputs);
		compute.SetConstants(1, mSettings.noiseSeed, static_cast<uint32_t>(mSettings.noiseProfile));
		compute.Dispatch(16, 16, 128);
	}
	for (auto* texture : textures)
		compute.TransitionResource(*texture, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	compute.PIXEndEvent();
	mBakedSeed = mSettings.noiseSeed;
	mBakedProfile = mSettings.noiseProfile;
	mReset = true;
}

void VolumetricClouds::InitializeEnvironment()
{
	mEnvironmentRS.Reset(5, 3);
	mEnvironmentRS[0].InitAsConstantBuffer(0);
	mEnvironmentRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 2);
	mEnvironmentRS[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 2);
	mEnvironmentRS.InitStaticSampler(0, SamplerLinearWrapDesc);
	Atmosphere::AddBindings(mEnvironmentRS, 3);
	mEnvironmentRS.Finalize(L"Cloud environment");
	mEnvironmentPSO.SetRootSignature(mEnvironmentRS);
	mEnvironmentPSO.SetComputeShader(g_pCloudEnvironmentCS, sizeof(g_pCloudEnvironmentCS));
	mEnvironmentPSO.Finalize();
	mReflection.Create(L"Cloud reflection", EnvironmentSize, EnvironmentSize, 1, CloudFormat);
	mShadow.Create(L"Cloud shadow", EnvironmentSize, EnvironmentSize, 1, DXGI_FORMAT_R16_FLOAT);
}

void VolumetricClouds::Render(GraphicsContext& context, const MainConstants& view, const XMFLOAT4& sun,
	bool environment, bool msaa, const std::function<void()>& drawOcean)
{
	auto& compute = context.GetComputeContext();
	Sky.Prepare(compute, view);
	const bool firstBake = !mNoise.GetWidth();
	if (firstBake)
		Initialize();
	if (Enabled && (firstBake || mBakedSeed != mSettings.noiseSeed || mBakedProfile != mSettings.noiseProfile))
		BakeNoise(compute);

	const uint32_t width = g_SceneColorBuffer.GetWidth();
	const uint32_t height = g_SceneColorBuffer.GetHeight();
	if (Enabled && (width != mViewSize.x || height != mViewSize.y))
	{
		// The scene buffer resize has already drained the graphics queue.
		mHistory[0].Create(L"Cloud history A", width, height, 1, CloudFormat);
		mHistory[1].Create(L"Cloud history B", width, height, 1, CloudFormat);
		mViewSize = { width, height };
		mReset = true;
	}

	const auto& s = mSettings;
	const float dt = s.paused ? 0.0f : std::clamp(view.DeltaTime, 0.0f, 0.1f);
	mTime += dt;
	const float angle = XMConvertToRadians(s.windAngle);
	const uint64_t frame = Display::GetFrameCount();
	const bool valid = !mReset && frame == mNextFrame
		&& XMVectorGetX(XMVector3Dot(XMLoadFloat4(&sun), XMLoadFloat4(&mPrevSun))) > 0.9998f
		&& std::abs(sun.w - mPrevSun.w) < 0.05f;
	CloudConstants cb{};
	cb.invViewProj = view.InvViewProj;
	cb.prevViewProj = valid ? mPrevViewProj : view.ViewProj;
	cb.eye = { view.EyePosW.x, view.EyePosW.y, view.EyePosW.z, drawOcean ? 1.0f : 0.0f };
	cb.sun = sun;
	cb.wind = { sinf(angle), cosf(angle), s.windSpeed, static_cast<float>(s.noiseProfile) };
	mWindDistance += s.windSpeed * dt;
	mDrift.x += cb.wind.x * s.windSpeed * dt;
	mDrift.y += cb.wind.y * s.windSpeed * dt;
	// Turn the upper layer gradually instead of moving it instantaneously on wind edits.
	const float turn = mTime == dt ? 1.0f : 1.0f - std::exp(-dt * 0.4f);
	mDrift.z += (cb.wind.x - mDrift.z) * turn;
	mDrift.w += (cb.wind.y - mDrift.w) * turn;
	cb.drift = mDrift;
	cb.simulation = { mWindDistance, dt, REVERSE_Z ? 0.0f : 1.0f, s.haze };
	const float coverage = s.coverage * std::lerp(1.0f, s.nightCoverage, TimeOfDay::Get().State().night.x);
	cb.shape = { coverage, s.density, s.base, s.thickness };
	cb.control = { s.erosion, s.rain, Enabled ? static_cast<float>(s.steps) : 0.0f, msaa ? 0.0f : 1.0f };
	cb.frame = { static_cast<float>(frame % 1024), valid ? 1.0f : 0.0f, s.bodyDetail, s.edgeDetail };
	cb.cloudAmounts = s.cloudAmounts;
	cb.cloudLook = s.cloudLook;

	const auto depthSRV = msaa ? mWeather.GetSRV() : g_SceneDepthBuffer.GetDepthSRV();
	auto cloudSRV = mWeather.GetSRV();
	if (Enabled)
	{
		compute.TransitionResource(mWeather, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		auto& history = mHistory[(frame & 1) ^ 1];
		auto& current = mHistory[frame & 1];
		D3D12_CPU_DESCRIPTOR_HANDLE inputs[] = { mNoise.GetSRV(), mWeather.GetSRV(), history.GetSRV(), depthSRV };
		if (environment)
		{
			if (!mReflection.GetWidth())
				InitializeEnvironment();
			compute.PIXBeginEvent(L"Cloud reflection and shadow");
			compute.TransitionResource(mReflection, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			compute.TransitionResource(mShadow, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			compute.SetRootSignature(mEnvironmentRS);
			Sky.Bind(compute, 3, static_cast<bool>(drawOcean));
			compute.SetPipelineState(mEnvironmentPSO);
			// The ocean reflects the sky above the water, even when the camera
			// has climbed through the cloud deck. Keep the view CB unchanged.
			auto environmentCB = cb;
			if (drawOcean)
				environmentCB.eye.y = 0.0f;
			compute.SetDynamicConstantBufferView(0, sizeof(environmentCB), &environmentCB);
			compute.SetDynamicDescriptors(1, 0, 2, inputs);
			D3D12_CPU_DESCRIPTOR_HANDLE outputs[] = { mReflection.GetUAV(), mShadow.GetUAV() };
			compute.SetDynamicDescriptors(2, 0, 2, outputs);
			compute.Dispatch2D(EnvironmentSize, EnvironmentSize, 8, 8);
			compute.TransitionResource(mReflection, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
			compute.TransitionResource(mShadow, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
			compute.PIXEndEvent();
		}

		if (drawOcean)
			drawOcean();

		compute.PIXBeginEvent(L"Cloud ray march and reprojection");
		if (!msaa)
			compute.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		compute.TransitionResource(history, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
		compute.TransitionResource(current, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.SetRootSignature(mTraceRS);
		Sky.Bind(compute, 3);
		compute.SetPipelineState(mTracePSO);
		compute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		compute.SetDynamicDescriptors(1, 0, _countof(inputs), inputs);
		compute.SetDynamicDescriptor(2, 0, current.GetUAV());
		compute.Dispatch2D(current.GetWidth(), current.GetHeight(), 8, 8);
		compute.TransitionResource(current, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		compute.PIXEndEvent();
		cloudSRV = current.GetSRV();
	}
	else
	{
		context.TransitionResource(mWeather, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	}

	context.PIXBeginEvent(L"Cloud sky");
	context.SetRootSignature(mSkyRS);
	Sky.Bind(context, 2);
	context.SetPipelineState(msaa ? mSkyMSAA : mSkyPSO);
	context.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
	// The MSAA variant reads depth per sample to preserve terrain silhouettes.
	auto& target = msaa ? g_SceneMSAAColorBuffer : g_SceneColorBuffer;
	auto& depth = msaa ? g_SceneMSAADepthBuffer : g_SceneDepthBuffer;
	context.TransitionResource(target, D3D12_RESOURCE_STATE_RENDER_TARGET);
	context.TransitionResource(depth, D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, true);
	context.SetRenderTarget(target.GetRTV(), depth.GetDSV_DepthReadOnly());
	context.SetViewportAndScissor(0, 0, width, height);
	D3D12_CPU_DESCRIPTOR_HANDLE skyInputs[] = { cloudSRV, depth.GetDepthSRV() };
	context.SetDynamicDescriptors(1, 0, _countof(skyInputs), skyInputs);
	context.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context.Draw(3);
	context.PIXEndEvent();
	mPrevViewProj = view.ViewProj;
	mPrevSun = sun;
	mNextFrame = frame + 1;
	mReset = !Enabled;
}

void VolumetricClouds::DrawUI()
{
	if (!ImGui::CollapsingHeader("Volumetric clouds", ImGuiTreeNodeFlags_DefaultOpen))
		return;
	ImGui::PushID("VolumetricClouds");
	mReset |= ImGui::Checkbox("Enabled", &Enabled);
	if (Enabled)
	{
		auto& s = mSettings;
		ImGui::SameLine();
		mReset |= ImGui::Checkbox("Pause", &s.paused);
		ImGui::SameLine();
		if (ImGui::Button("Reset clouds"))
		{
			mSettings = {};
			mPendingSeed = s.noiseSeed;
			mTime = 0;
			mWindDistance = 0;
			mDrift = {};
			mReset = true;
		}
		auto cloudSlider = [this](const char* label, float& value, float minimum, float maximum, const char* format = "%.3f")
		{
			if (ImGui::SliderFloat(label, &value, minimum, maximum, format))
			{
				value = std::clamp(value, minimum, maximum);
				mReset = true;
			}
		};
		struct Weather
		{
			const char* name;
			float coverage, density, base, thickness, erosion;
			XMFLOAT4 amounts;
		};
		static const Settings defaults{};
		static const Weather weather[] = {
			{ "Fair weather", defaults.coverage, defaults.density, defaults.base, defaults.thickness, defaults.erosion, defaults.cloudAmounts },
			{ "Scattered cumulus", 0.399f, 1.1f, 1200, 2150, 1.12f, { 1, 0.42f, 0, 0 } },
			{ "Cloud sea", 0.642f, 1.22f, 1450, 1900, 0.84f, { 0.86f, 1, 0, 0 } },
			{ "Towering cumulus", 0.418f, 1.0f, 1100, 5700, 0.96f, { 1, 0.65f, 0, 0 } },
			{ "Valley mist", 0.66f, 0.82f, 300, 780, 0.78f, { 0.65f, 1, 0, 0 } },
		};
		auto& amounts = s.cloudAmounts;
		const Weather* current = nullptr;
		for (const auto& preset : weather)
		{
			if (s.coverage == preset.coverage && s.density == preset.density && s.base == preset.base &&
				s.thickness == preset.thickness && s.erosion == preset.erosion &&
				XMVector4Equal(XMLoadFloat4(&amounts), XMLoadFloat4(&preset.amounts)))
				current = &preset;
		}
		if (ImGui::BeginCombo("Weather", current ? current->name : "Custom"))
		{
			for (const auto& preset : weather)
			{
				if (ImGui::Selectable(preset.name, current == &preset))
				{
					s.coverage = preset.coverage;
					s.density = preset.density;
					s.base = preset.base;
					s.thickness = preset.thickness;
					s.erosion = preset.erosion;
					amounts = preset.amounts;
					mReset = true;
				}
			}
			ImGui::EndCombo();
		}
		cloudSlider("Coverage", s.coverage, 0, 1);
		cloudSlider("Night coverage scale", s.nightCoverage, 0, 1);
		cloudSlider("Density", s.density, 0, 3);

		struct Preset
		{
			const char* name;
			XMFLOAT4 values;
		};
		static const Preset cloudPresets[] = {
			{ "Low clouds", Settings{}.cloudAmounts },
			{ "Mixed", { 1.0f, 0.65f, 0.65f, 0.8f } },
			{ "Cumulus", { 1, 0, 0, 0 } },
			{ "Stratocumulus", { 0, 1, 0, 0 } },
			{ "Altocumulus", { 0, 0, 1, 0 } },
			{ "Cirrus", { 0, 0, 0, 1 } },
		};
		auto presetCombo = [this](const char* label, const auto& presets, XMFLOAT4& values)
		{
			const Preset* selected = nullptr;
			for (const auto& preset : presets)
			{
				const auto& p = preset.values;
				if (values.x == p.x && values.y == p.y && values.z == p.z && values.w == p.w)
					selected = &preset;
			}
			if (ImGui::BeginCombo(label, selected ? selected->name : "Custom"))
			{
				for (const auto& preset : presets)
				{
					if (ImGui::Selectable(preset.name, selected == &preset))
					{
						values = preset.values;
						mReset = true;
					}
				}
				ImGui::EndCombo();
			}
		};
		presetCombo("Cloud preset", cloudPresets, amounts);
		cloudSlider("Cumulus", amounts.x, 0, 1);
		cloudSlider("Stratocumulus", amounts.y, 0, 1);
		cloudSlider("Altocumulus", amounts.z, 0, 1);
		cloudSlider("Cirrus", amounts.w, 0, 1);

		// Keep the order in sync with NoiseProfile in CloudNoiseCS.
		static const char* noiseProfiles[] = { "Classic", "Billows", "Broken", "Original", "Cauliflower" };
		ImGui::Combo("3D noise", &s.noiseProfile, noiseProfiles, IM_ARRAYSIZE(noiseProfiles));
		ImGui::InputScalar("Noise seed", ImGuiDataType_U32, &mPendingSeed);
		if (ImGui::Button("Apply seed"))
			s.noiseSeed = mPendingSeed;
		ImGui::SameLine();
		if (ImGui::Button("New noise"))
			mPendingSeed = ++s.noiseSeed;

		static const Preset lightPresets[] = {
			{ "Natural", Settings{}.cloudLook },
			{ "Vivid sunset", { 1.0f, 1.65f, 1.25f, 1.15f } },
			{ "Pearlescent", { 0.85f, 0.40f, 2.0f, 0.65f } },
			{ "No tint", { 1.0f, 0.0f, 0.0f, 0.0f } },
		};
		presetCombo("Cloud lighting", lightPresets, s.cloudLook);
		cloudSlider("Powder effect", s.cloudLook.x, 0, 1);
		cloudSlider("Sunset color", s.cloudLook.y, 0, 2);
		cloudSlider("Iridescence", s.cloudLook.z, 0, 2);
		cloudSlider("Rim glow", s.cloudLook.w, 0, 2);

		cloudSlider("Base altitude", s.base, 300, 5000, "%.0f m");
		cloudSlider("Thickness", s.thickness, 500, 6500, "%.0f m");
		cloudSlider("Erosion", s.erosion, 0, 2);
		cloudSlider("Body detail", s.bodyDetail, 0, 2);
		cloudSlider("Edge detail", s.edgeDetail, 0, 4);
		cloudSlider("Rain", s.rain, 0, 1);
		cloudSlider("Haze", s.haze, 0, 3);
		cloudSlider("Wind speed", s.windSpeed, 0, 60, "%.1f m/s");
		cloudSlider("Wind bearing", s.windAngle, -180, 180, "%.0f deg");
		if (ImGui::SliderInt("Cloud steps", &s.steps, 64, 256))
		{
			s.steps = std::clamp(s.steps, 64, 256);
			mReset = true;
		}
	}
	ImGui::PopID();
}
