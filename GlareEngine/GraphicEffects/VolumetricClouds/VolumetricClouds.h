#pragma once
#include <functional>
#include "Atmosphere/Atmosphere.h"
#include "Engine/EngineUtility.h"
#include "Graphics/CommandContext.h"
#include "Graphics/ColorBuffer.h"
#include "Misc/ConstantBuffer.h"

class VolumetricClouds
{
public:
	Atmosphere Sky;
	bool Enabled = false;
	void DrawUI();

	// Render into the active HDR scene buffers. Sun.xyz points toward the light.
	// When enabled, drawOcean runs after environment preparation and before depth sampling.
	void Render(GlareEngine::GraphicsContext& context, const MainConstants& view,
		const DirectX::XMFLOAT4& sun, bool environment = false, bool msaa = false,
		const std::function<void()>& drawOcean = {});

	// Available from drawOcean onward when environment is enabled.
	bool HasEnvironment() const { return mReflection.GetWidth() != 0; }
	D3D12_CPU_DESCRIPTOR_HANDLE Reflection() const { return mReflection.GetSRV(); }
	D3D12_CPU_DESCRIPTOR_HANDLE Shadow() const { return mShadow.GetSRV(); }

private:
	void Initialize();
	void BakeNoise(GlareEngine::ComputeContext& compute);
	void InitializeEnvironment();

	GlareEngine::RootSignature mNoiseRS, mTraceRS, mEnvironmentRS, mSkyRS;
	GlareEngine::ComputePSO mNoisePSO{ L"Cloud noise" }, mTracePSO{ L"Cloud trace" };
	GlareEngine::ComputePSO mEnvironmentPSO{ L"Cloud environment" };
	GlareEngine::GraphicsPSO mSkyPSO{ L"Cloud sky" }, mSkyMSAA{ L"Cloud sky MSAA" };
	GlareEngine::ColorBuffer mNoise, mWeather, mHistory[2], mReflection, mShadow;
	uint32_t mPendingSeed = 0;
	uint32_t mBakedSeed = 0;
	int mBakedProfile = -1;
	DirectX::XMFLOAT4X4 mPrevViewProj{};
	DirectX::XMFLOAT4 mPrevSun{};
	DirectX::XMUINT2 mViewSize{};
	uint64_t mNextFrame = 0;
	DirectX::XMFLOAT4 mDrift{};
	float mTime = 0;
	float mWindDistance = 0;
	bool mReset = true;

	static constexpr int OriginalNoiseProfile = 3;

	struct Settings
	{
		bool paused = false;
		float windAngle = 145.0f;
		float windSpeed = 12.0f;
		float coverage = 0.48f;
		float nightCoverage = 0.57f;
		float density = 1.0f;
		float base = 1500.0f;
		float thickness = 3000.0f;
		float erosion = 1.0f;
		float bodyDetail = 1.0f;
		float edgeDetail = 1.0f;
		float rain = 0.0f;
		float haze = 1.0f;
		int steps = 160;
		uint32_t noiseSeed = 0;
		int noiseProfile = OriginalNoiseProfile;
		DirectX::XMFLOAT4 cloudAmounts{ 1.0f, 0.65f, 0.0f, 0.0f };
		DirectX::XMFLOAT4 cloudLook{ 1.0f, 0.22f, 0.10f, 0.52f };
	} mSettings;
};
