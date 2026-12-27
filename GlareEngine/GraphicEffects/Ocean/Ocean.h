#pragma once
#include "Engine/EngineUtility.h"
#include "Graphics/CommandContext.h"
#include "Graphics/ColorBuffer.h"
#include "Misc/ConstantBuffer.h"

class VolumetricClouds;

class Ocean
{
public:
	void Render(GlareEngine::GraphicsContext& context, const MainConstants& view, bool sky, bool wireframe, VolumetricClouds& clouds);
	void DrawUI();
	float MinimumEyeHeight() const;

private:
	void Initialize();

	GlareEngine::RootSignature mFftRS, mSurfaceRS, mTrailRS, mDrawRS;
	GlareEngine::ComputePSO mRows{ L"Ocean Rows" }, mColumns{ L"Ocean Columns" }, mSurface{ L"Ocean Surface" };
	GlareEngine::ComputePSO mTrailPSO{ L"Ocean Foam Transport" };
	GlareEngine::GraphicsPSO mSky{ L"Ocean Sky" }, mWater{ L"Ocean Water" }, mWire{ L"Ocean Wireframe" };
	GlareEngine::TypedBuffer mIndices{ DXGI_FORMAT_R32_UINT };
	GlareEngine::ColorBuffer mScratch, mDisplacement[3], mHistory[2][3];
	GlareEngine::ColorBuffer mTrail[2];
	DirectX::XMFLOAT2 mTrailCenter{};

	struct Settings
	{
		float windAngle = 145.0f;
		float windSpeed = 12.0f;
		float amplitude = 1.0f;
		float choppiness = 1.58f;
		float sharpness = 0.53f;
		float foamScale = 1.0f;
		float extinction = 1.0f;
		float threshold = 0.34f;
		float decay = 4.0f;
		float foam = 1.0f;
		float scattering = 1.0f;
		float ripples = 1.0f;
		float haze = 1.0f;
		float azimuth = 16.0f;
		float elevation = 10.5f;
		float intensity = 1.0f;
	} mSettings;

	float mTime = 0;
	uint32_t mFrame = 0;
	bool mReset = true;
	bool mPaused = false;
};
