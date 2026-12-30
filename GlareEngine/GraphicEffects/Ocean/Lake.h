#pragma once
#include "Engine/EngineUtility.h"
#include "Graphics/CommandContext.h"
#include "Graphics/ColorBuffer.h"
#include "Misc/ConstantBuffer.h"

class VolumetricClouds;

class Lake
{
public:
	bool Enabled = true;

	void Render(GlareEngine::GraphicsContext& context, const MainConstants& view,
		bool sky, bool wireframe, VolumetricClouds& clouds);
	void DrawUI();

	bool IsEnabled() const { return Enabled; }
	float GetWaterLevel() const { return mSettings.waterLevel; }
	float GetWetBandHeight() const { return mSettings.wetBandHeight; }
	float GetWetStrength() const { return mSettings.wetStrength; }
	float GetTime() const { return mTime; }
	float GetWaveAmplitude() const { return 0.12f * mSettings.amplitude * (mSettings.windSpeed / 6.0f); }

private:
	void Initialize();

	GlareEngine::RootSignature mFftRS, mSurfaceRS, mDrawRS;
	GlareEngine::ComputePSO mRows{ L"Lake Rows" }, mColumns{ L"Lake Columns" }, mSurface{ L"Lake Surface" };
	GlareEngine::GraphicsPSO mWater{ L"Lake Water" }, mWire{ L"Lake Wireframe" };
	GlareEngine::TypedBuffer mIndices{ DXGI_FORMAT_R32_UINT };
	GlareEngine::ColorBuffer mScratch, mDisplacement[3], mHistory[2][3], mMoments[3];
	GlareEngine::ColorBuffer mSurfaceSeed, mMomentsSeed;
	GlareEngine::ColorBuffer mSceneColorCopy;
	DirectX::XMUINT2 mCopySize{};

	struct Settings
	{
		float waterLevel = 115.0f;
		float windAngle = 125.0f;
		float windSpeed = 5.8f;
		float amplitude = 0.28f;
		float choppiness = 0.85f;
		float ripples = 1.0f;
		float clarity = 0.72f;
		float refraction = 1.0f;
		float caustics = 0.85f;
		float ssrStrength = 0.85f;
		float shoreFoam = 1.0f;
		float shoreFoamWidth = 2.8f;
		float foamScale = 1.25f;
		float threshold = 0.42f;
		float decay = 4.0f;
		float scattering = 0.9f;
		float haze = 0.85f;
		float wetBandHeight = 3.5f;
		float wetStrength = 1.0f;
	} mSettings;

	float mTime = 0.0f;
	uint32_t mFrame = 0;
	bool mReset = true;
	bool mPaused = false;
};
