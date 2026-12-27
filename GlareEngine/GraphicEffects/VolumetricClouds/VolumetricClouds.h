#pragma once
#include "Engine/EngineUtility.h"
#include "Graphics/CommandContext.h"
#include "Graphics/ColorBuffer.h"
#include "Misc/ConstantBuffer.h"

class VolumetricClouds
{
public:
	bool Enabled = false;
	void DrawUI();

	// Render into the active HDR scene buffers. Sun.xyz points toward the light.
	void Render(GlareEngine::GraphicsContext& context, const MainConstants& view,
		const DirectX::XMFLOAT4& sun, bool environment = false, bool msaa = false);

	// Available after rendering with environment enabled.
	bool HasEnvironment() const { return mReflection.GetWidth() != 0; }
	D3D12_CPU_DESCRIPTOR_HANDLE Reflection() const { return mReflection.GetSRV(); }
	D3D12_CPU_DESCRIPTOR_HANDLE Shadow() const { return mShadow.GetSRV(); }

private:
	void Initialize(GlareEngine::ComputeContext& compute);
	void InitializeEnvironment();

	GlareEngine::RootSignature mNoiseRS, mTraceRS, mEnvironmentRS, mSkyRS;
	GlareEngine::ComputePSO mNoisePSO{ L"Cloud noise" }, mTracePSO{ L"Cloud trace" };
	GlareEngine::ComputePSO mEnvironmentPSO{ L"Cloud environment" };
	GlareEngine::GraphicsPSO mSkyPSO{ L"Cloud sky" }, mSkyMSAA{ L"Cloud sky MSAA" };
	GlareEngine::ColorBuffer mNoise, mWeather, mHistory[2], mReflection, mShadow;
	DirectX::XMFLOAT4X4 mPrevViewProj{};
	DirectX::XMFLOAT4 mPrevSun{};
	DirectX::XMUINT2 mViewSize{};
	uint64_t mNextFrame = 0;
	DirectX::XMFLOAT4 mDrift{};
	float mTime = 0;
	bool mReset = true;

	struct Settings
	{
		bool paused = false;
		float windAngle = 145.0f;
		float windSpeed = 12.0f;
		float coverage = 0.5f;
		float density = 1.0f;
		float base = 1500.0f;
		float thickness = 3000.0f;
		float erosion = 1.0f;
		float rain = 0.0f;
		float haze = 1.0f;
		int steps = 160;
	} mSettings;
};
