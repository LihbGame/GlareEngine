#include "VolumetricClouds.h"
#include "Graphics/BufferManager.h"
#include "Graphics/Display.h"
#include "Graphics/SamplerManager.h"
#include "EngineGUI.h"
#include "CompiledShaders/CloudNoiseCS.h"
#include "CompiledShaders/CloudTraceCS.h"
#include "CompiledShaders/CloudEnvironmentCS.h"
#include "CompiledShaders/CloudSkyVS.h"
#include "CompiledShaders/CloudSkyPS.h"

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
	};
	static_assert(sizeof(CloudConstants) == 256);
}

void VolumetricClouds::Initialize(ComputeContext& compute)
{
	mNoiseRS.Reset(1);
	mNoiseRS[0].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 2);
	mNoiseRS.Finalize(L"Cloud noise");
	mNoisePSO.SetRootSignature(mNoiseRS);
	mNoisePSO.SetComputeShader(g_pCloudNoiseCS, sizeof(g_pCloudNoiseCS));
	mNoisePSO.Finalize();

	mTraceRS.Reset(3, 2);
	mTraceRS[0].InitAsConstantBuffer(0);
	mTraceRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 4);
	mTraceRS[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 1);
	mTraceRS.InitStaticSampler(0, SamplerLinearWrapDesc);
	mTraceRS.InitStaticSampler(1, SamplerLinearClampDesc);
	mTraceRS.Finalize(L"Cloud trace");
	mTracePSO.SetRootSignature(mTraceRS);
	mTracePSO.SetComputeShader(g_pCloudTraceCS, sizeof(g_pCloudTraceCS));
	mTracePSO.Finalize();

	mSkyRS.Reset(2);
	mSkyRS[0].InitAsConstantBuffer(0);
	mSkyRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 2);
	mSkyRS.Finalize(L"Cloud sky", D3D12_ROOT_SIGNATURE_FLAG_ALLOW_INPUT_ASSEMBLER_INPUT_LAYOUT);
	auto initSky = [this](GraphicsPSO& pso, bool msaa)
	{
		pso.SetRootSignature(mSkyRS);
		pso.SetBlendState(BlendPreMultiplied);
		pso.SetRasterizerState(RasterizerTwoSided);
		pso.SetDepthStencilState(msaa ? DepthStateTestEqual : DepthStateDisabled);
		pso.SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
		pso.SetRenderTargetFormat(DefaultHDRColorFormat, DXGI_FORMAT_D32_FLOAT, msaa ? MSAACOUNT : 1);
		pso.SetVertexShader(g_pCloudSkyVS, sizeof(g_pCloudSkyVS));
		pso.SetPixelShader(g_pCloudSkyPS, sizeof(g_pCloudSkyPS));
		pso.Finalize();
	};
	initSky(mSkyPSO, false);
	initSky(mSkyMSAA, true);

	compute.PIXBeginEvent(L"Cloud noise and weather");
	mNoise.CreateArray(L"Cloud volume", 128, 128, 1, 128, DXGI_FORMAT_R8G8B8A8_UNORM);
	mWeather.Create(L"Cloud weather", 512, 512, 1, DXGI_FORMAT_R8G8B8A8_UNORM);
	compute.TransitionResource(mNoise, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	compute.TransitionResource(mWeather, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	compute.SetRootSignature(mNoiseRS);
	compute.SetPipelineState(mNoisePSO);
	D3D12_CPU_DESCRIPTOR_HANDLE outputs[] = { mNoise.GetUAV(), mWeather.GetUAV() };
	compute.SetDynamicDescriptors(0, 0, 2, outputs);
	compute.Dispatch(16, 16, 128);
	compute.TransitionResource(mNoise, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	compute.TransitionResource(mWeather, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	compute.PIXEndEvent();
}

void VolumetricClouds::InitializeEnvironment()
{
	mEnvironmentRS.Reset(3, 1);
	mEnvironmentRS[0].InitAsConstantBuffer(0);
	mEnvironmentRS[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 2);
	mEnvironmentRS[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 2);
	mEnvironmentRS.InitStaticSampler(0, SamplerLinearWrapDesc);
	mEnvironmentRS.Finalize(L"Cloud environment");
	mEnvironmentPSO.SetRootSignature(mEnvironmentRS);
	mEnvironmentPSO.SetComputeShader(g_pCloudEnvironmentCS, sizeof(g_pCloudEnvironmentCS));
	mEnvironmentPSO.Finalize();
	mReflection.Create(L"Cloud reflection", EnvironmentSize, EnvironmentSize, 1, CloudFormat);
	mShadow.Create(L"Cloud shadow", EnvironmentSize, EnvironmentSize, 1, DXGI_FORMAT_R16_FLOAT);
}

void VolumetricClouds::Render(GraphicsContext& context, const MainConstants& view, const XMFLOAT4& sun, bool environment, bool msaa)
{
	if (!Enabled)
		return;

	auto& compute = context.GetComputeContext();
	if (!mNoise.GetWidth())
		Initialize(compute);

	const uint32_t width = g_SceneColorBuffer.GetWidth();
	const uint32_t height = g_SceneColorBuffer.GetHeight();
	if (width != mViewSize.x || height != mViewSize.y)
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
	cb.eye = { view.EyePosW.x, view.EyePosW.y, view.EyePosW.z, 0 };
	cb.sun = sun;
	cb.wind = { sinf(angle), cosf(angle), s.windSpeed, 0 };
	mDrift.x += cb.wind.x * s.windSpeed * dt;
	mDrift.y += cb.wind.y * s.windSpeed * dt;
	// Turn the upper layer gradually instead of moving it instantaneously on wind edits.
	const float turn = mTime == dt ? 1.0f : 1.0f - std::exp(-dt * 0.4f);
	mDrift.z += (cb.wind.x - mDrift.z) * turn;
	mDrift.w += (cb.wind.y - mDrift.w) * turn;
	cb.drift = mDrift;
	cb.simulation = { mTime, dt, REVERSE_Z ? 0.0f : 1.0f, s.haze };
	cb.shape = { s.coverage, s.density, s.base, s.thickness };
	cb.control = { s.erosion, s.rain, static_cast<float>(s.steps), msaa ? 0.0f : 1.0f };
	cb.frame = { static_cast<float>(frame % 1024), valid ? 1.0f : 0.0f, 1.0f / width, 1.0f / height };

	auto& history = mHistory[(frame & 1) ^ 1];
	auto& current = mHistory[frame & 1];
	const auto depthSRV = msaa ? mWeather.GetSRV() : g_SceneDepthBuffer.GetDepthSRV();
	D3D12_CPU_DESCRIPTOR_HANDLE inputs[] = { mNoise.GetSRV(), mWeather.GetSRV(), history.GetSRV(), depthSRV };
	if (environment)
	{
		if (!mReflection.GetWidth())
			InitializeEnvironment();
		compute.PIXBeginEvent(L"Cloud reflection and shadow");
		compute.TransitionResource(mReflection, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.TransitionResource(mShadow, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.SetRootSignature(mEnvironmentRS);
		compute.SetPipelineState(mEnvironmentPSO);
		compute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
		compute.SetDynamicDescriptors(1, 0, 2, inputs);
		D3D12_CPU_DESCRIPTOR_HANDLE outputs[] = { mReflection.GetUAV(), mShadow.GetUAV() };
		compute.SetDynamicDescriptors(2, 0, 2, outputs);
		compute.Dispatch2D(EnvironmentSize, EnvironmentSize, 8, 8);
		compute.TransitionResource(mReflection, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		compute.TransitionResource(mShadow, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		compute.PIXEndEvent();
	}

	compute.PIXBeginEvent(L"Cloud ray march and reprojection");
	if (!msaa)
		compute.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	compute.TransitionResource(history, D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE);
	compute.TransitionResource(current, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
	compute.SetRootSignature(mTraceRS);
	compute.SetPipelineState(mTracePSO);
	compute.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
	compute.SetDynamicDescriptors(1, 0, _countof(inputs), inputs);
	compute.SetDynamicDescriptor(2, 0, current.GetUAV());
	compute.Dispatch2D(current.GetWidth(), current.GetHeight(), 8, 8);
	compute.TransitionResource(current, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
	compute.PIXEndEvent();

	context.PIXBeginEvent(L"Cloud sky");
	context.SetRootSignature(mSkyRS);
	context.SetPipelineState(msaa ? mSkyMSAA : mSkyPSO);
	context.SetDynamicConstantBufferView(0, sizeof(cb), &cb);
	// Single-sample geometry can cut through the volume. MSAA tests each
	// background sample against the far plane using the hardware DSV.
	auto& target = msaa ? g_SceneMSAAColorBuffer : g_SceneColorBuffer;
	auto& depth = msaa ? g_SceneMSAADepthBuffer : g_SceneDepthBuffer;
	context.TransitionResource(target, D3D12_RESOURCE_STATE_RENDER_TARGET);
	context.TransitionResource(depth, msaa ? D3D12_RESOURCE_STATE_DEPTH_READ :
		D3D12_RESOURCE_STATE_DEPTH_READ | D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, true);
	context.SetRenderTarget(target.GetRTV(), depth.GetDSV_DepthReadOnly());
	context.SetViewportAndScissor(0, 0, width, height);
	D3D12_CPU_DESCRIPTOR_HANDLE skyInputs[] = { current.GetSRV(), msaa ? current.GetSRV() : depthSRV };
	context.SetDynamicDescriptors(1, 0, _countof(skyInputs), skyInputs);
	context.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);
	context.Draw(3);
	context.PIXEndEvent();
	mPrevViewProj = view.ViewProj;
	mPrevSun = sun;
	mNextFrame = frame + 1;
	mReset = false;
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
		ImGui::Checkbox("Pause", &s.paused);
		ImGui::SameLine();
		if (ImGui::Button("Reset clouds"))
		{
			mSettings = {};
			mTime = 0;
			mDrift = {};
			mReset = true;
		}
		mReset |= ImGui::SliderFloat("Coverage", &s.coverage, 0, 1);
		mReset |= ImGui::SliderFloat("Density", &s.density, 0, 3);
		mReset |= ImGui::SliderFloat("Base altitude", &s.base, 300, 5000, "%.0f m");
		mReset |= ImGui::SliderFloat("Thickness", &s.thickness, 500, 6500, "%.0f m");
		mReset |= ImGui::SliderFloat("Erosion", &s.erosion, 0, 2);
		mReset |= ImGui::SliderFloat("Rain", &s.rain, 0, 1);
		mReset |= ImGui::SliderFloat("Haze", &s.haze, 0, 3);
		mReset |= ImGui::SliderFloat("Wind speed", &s.windSpeed, 0, 60, "%.1f m/s");
		mReset |= ImGui::SliderFloat("Wind bearing", &s.windAngle, -180, 180, "%.0f deg");
		mReset |= ImGui::SliderInt("Cloud steps", &s.steps, 64, 256);
	}
	ImGui::PopID();
}
