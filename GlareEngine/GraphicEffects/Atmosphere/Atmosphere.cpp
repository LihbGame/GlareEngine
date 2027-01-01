#include "Atmosphere.h"
#include "Graphics/GraphicsCore.h"
#include "Graphics/SamplerManager.h"
#include "Graphics/TextureManager.h"
#include "Misc/ConstantBuffer.h"
#include "CompiledShaders/AirTransmittanceCS.h"
#include "CompiledShaders/AirMultiScatterCS.h"
#include "CompiledShaders/AirSkyViewCS.h"
#include "CompiledShaders/AirPerspectiveCS.h"

using namespace GlareEngine;

namespace
{
	constexpr uint32_t PerspectiveSlices = 32;
	constexpr auto TableFormat = DXGI_FORMAT_R16G16B16A16_FLOAT;
}

void Atmosphere::LoadCelestialTextures(ID3D12GraphicsCommandList* commandList)
{
	// Use the startup upload batch. TextureManager owns the maps across scene changes.
	auto* manager = TextureManager::GetInstance(commandList);
	auto load = [&](const std::wstring& name, eDefaultTexture fallback)
	{
		if (!CheckFileExist(TextureManager::GetTextureRootFilePath() + name + L".dds"))
			return GetDefaultTexture(fallback);

		auto& texture = manager->GetTexture(name);
		texture->Resource->SetName(name.c_str());
		// The ocean environment samples the same maps in a compute shader.
		auto barrier = CD3DX12_RESOURCE_BARRIER::Transition(texture->Resource.Get(),
			D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
		commandList->ResourceBarrier(1, &barrier);
		return texture->GetSRV();
	};
	sMilkyWay = load(L"Atmosphere/MilkyWay", eBlackOpaque2D);
	sMoon = load(L"Atmosphere/Moon", eWhiteOpaque2D);
}

void Atmosphere::AddBindings(RootSignature& signature, uint32_t start)
{
	signature[start].InitAsConstantBuffer(2);
	signature[start + 1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 20, 5);
	signature.InitStaticSampler(4, SamplerLinearClampDesc);
	auto panorama = SamplerLinearClampDesc;
	panorama.AddressU = D3D12_TEXTURE_ADDRESS_MODE_WRAP;
	signature.InitStaticSampler(5, panorama);
}

void Atmosphere::Initialize()
{
	mSignature.Reset(3, 1);
	mSignature[0].InitAsConstantBuffer(2);
	mSignature[1].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 2);
	mSignature[2].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 1);
	mSignature.InitStaticSampler(4, SamplerLinearClampDesc);
	mSignature.Finalize(L"Atmosphere lookup tables");

	auto initialize = [this](ComputePSO& pso, const auto& code)
	{
		pso.SetRootSignature(mSignature);
		pso.SetComputeShader(code, sizeof(code));
		pso.Finalize();
	};
	initialize(mTransmissionPSO, g_pAirTransmittanceCS);
	initialize(mMultiplePSO, g_pAirMultiScatterCS);
	initialize(mSkyPSO, g_pAirSkyViewCS);
	initialize(mPerspectivePSO, g_pAirPerspectiveCS);

	mTransmission.Create(L"Air transmittance", 256, 64, 1, TableFormat);
	mMultiple.Create(L"Air multiple scattering", 32, 32, 1, TableFormat);
}

// At low altitude both views share the same tables. At flight altitude the
// water reflects the atmosphere at sea level, independent of camera height.
void Atmosphere::Prepare(ComputeContext& compute, const MainConstants& camera, bool oceanReflection)
{
	const float eyeMeters = camera.EyePosW.y;
	if (oceanReflection)
	{
		mSeparateReflection = eyeMeters > 40.0f;
		if (!mSeparateReflection)
			return;
	}
	auto& view = oceanReflection ? mSea : mCamera;
	const auto& time = TimeOfDay::Get().State();
	const float height = oceanReflection ? 0.001f : std::clamp(eyeMeters * 0.001f, 0.001f, 99.99f);
	const bool first = !mTransmission.GetWidth();
	// Azimuth is applied during lookup. Horizontal motion and camera rotation
	// never invalidate either table. Disc and star edits only affect compositing.
	const auto& prev = view.constants.time;
	const bool dirty = !view.sky.GetWidth() || height != view.constants.eyeKm || time.sun.y != prev.sun.y
		|| time.sun.w != prev.sun.w || time.moon.w != prev.moon.w || time.night.x != prev.night.x;
	view.constants.time = time;
	view.constants.eyeKm = height;
	view.constants.pixelAngle = 2.0f / (std::max)(1.0f, camera.RenderTargetSize.y * camera.Proj._22);
	if (!dirty)
		return;

	if (first)
		Initialize();

	if (!view.sky.GetWidth())
	{
		view.sky.Create(oceanReflection ? L"Sea sky view" : L"Air sky view", 192, 108, 1, TableFormat);
		view.perspective.Create(oceanReflection ? L"Sea perspective" : L"Air perspective",
			48, 48 * PerspectiveSlices, 1, TableFormat);
	}

	compute.PIXBeginEvent(L"Atmosphere LUTs");
	compute.SetRootSignature(mSignature);
	compute.SetDynamicConstantBufferView(0, sizeof(view.constants), &view.constants);
	auto generate = [&](ComputePSO& pso, ColorBuffer& output, uint32_t slices = 1)
	{
		compute.TransitionResource(output, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
		compute.SetPipelineState(pso);
		compute.SetDynamicDescriptor(2, 0, output.GetUAV());
		// Each direction integrates all depth slices in one thread.
		compute.Dispatch2D(output.GetWidth(), output.GetHeight() / slices, 8, 8);
		compute.TransitionResource(output, D3D12_RESOURCE_STATE_ALL_SHADER_RESOURCE);
	};

	if (first)
	{
		generate(mTransmissionPSO, mTransmission);
		// Only t0 is read while building the multiple scattering table.
		compute.SetDynamicDescriptor(1, 0, mTransmission.GetSRV());
		generate(mMultiplePSO, mMultiple);
	}
	const D3D12_CPU_DESCRIPTOR_HANDLE inputs[] = { mTransmission.GetSRV(), mMultiple.GetSRV() };
	compute.SetDynamicDescriptors(1, 0, _countof(inputs), inputs);
	generate(mSkyPSO, view.sky);
	generate(mPerspectivePSO, view.perspective, PerspectiveSlices);
	compute.PIXEndEvent();
}
