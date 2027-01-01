#pragma once
#include "Engine/EngineUtility.h"
#include "Graphics/CommandContext.h"
#include "Graphics/ColorBuffer.h"
#include "TimeOfDay.h"

struct MainConstants;

class Atmosphere
{
public:
	static void LoadCelestialTextures(ID3D12GraphicsCommandList* commandList);
	void Prepare(GlareEngine::ComputeContext& compute, const MainConstants& camera, bool oceanReflection = false);
	static void AddBindings(GlareEngine::RootSignature& signature, uint32_t start);

	template<class Context>
	void Bind(Context& context, uint32_t start, bool oceanReflection = false) const
	{
		const auto& view = oceanReflection && mSeparateReflection ? mSea : mCamera;
		const D3D12_CPU_DESCRIPTOR_HANDLE views[] = {
			mTransmission.GetSRV(), view.sky.GetSRV(), view.perspective.GetSRV(), sMilkyWay, sMoon
		};
		context.SetDynamicConstantBufferView(start, sizeof(Constants), &view.constants);
		context.SetDynamicDescriptors(start + 1, 0, _countof(views), views);
	}

private:
	inline static D3D12_CPU_DESCRIPTOR_HANDLE sMilkyWay{}, sMoon{};
	void Initialize();
	struct alignas(16) Constants
	{
		TimeOfDayState time;
		float eyeKm;
		float pixelAngle;
	};
	static_assert(sizeof(Constants) == 96);

	struct View
	{
		Constants constants{};
		GlareEngine::ColorBuffer sky, perspective;
	} mCamera, mSea;
	bool mSeparateReflection = false;
	GlareEngine::RootSignature mSignature;
	GlareEngine::ComputePSO mTransmissionPSO{ L"Air transmittance" };
	GlareEngine::ComputePSO mMultiplePSO{ L"Air multiple scattering" };
	GlareEngine::ComputePSO mSkyPSO{ L"Air sky view" };
	GlareEngine::ComputePSO mPerspectivePSO{ L"Air perspective" };
	GlareEngine::ColorBuffer mTransmission, mMultiple;
};
