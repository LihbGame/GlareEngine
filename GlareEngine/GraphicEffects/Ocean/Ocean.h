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
	void BakeFoamAtlas(GlareEngine::ComputeContext& compute);

	GlareEngine::RootSignature mFftRS, mSurfaceRS, mMipRS, mMip128RS, mFoamBakeRS, mFoamNormalRS;
	GlareEngine::RootSignature mSkyEnvRS, mSkySHRS, mTrailRS, mDrawRS;
	GlareEngine::ComputePSO mRows{ L"Ocean Rows" }, mColumns{ L"Ocean Columns" }, mSurface{ L"Ocean Surface" };
	GlareEngine::ComputePSO mMipChain{ L"Ocean Mip Chain" }, mMip128{ L"Ocean Mip 128" };
	GlareEngine::ComputePSO mFoamBakePSO{ L"Ocean Foam Atlas Bake" }, mFoamNormalPSO{ L"Ocean Foam Normal Bake" };
	GlareEngine::ComputePSO mSkyEnvPSO{ L"Ocean Sky Environment" }, mSkySHPSO{ L"Ocean Sky SH" };
	GlareEngine::ComputePSO mTrailPSO{ L"Ocean Foam Transport" };
	GlareEngine::GraphicsPSO mSky{ L"Ocean Sky" }, mWater{ L"Ocean Water" }, mWire{ L"Ocean Wireframe" };
	GlareEngine::TypedBuffer mIndices{ DXGI_FORMAT_R32_UINT };
	GlareEngine::ColorBuffer mScratch, mDisplacement[2][3], mHistory[2][3], mMoments[3];
	GlareEngine::ColorBuffer mSurfaceSeed, mMomentsSeed;
	GlareEngine::ColorBuffer mFoamAtlas, mFoamNormal, mFoamSeed128;
	GlareEngine::ColorBuffer mSkyEnv, mSkyEnvSeed, mSkySH;
	GlareEngine::ColorBuffer mTrail[2];
	DirectX::XMFLOAT2 mTrailCenter{};
	DirectX::XMFLOAT4X4 mPrevViewProj{};
	DirectX::XMFLOAT2 mPrevJitter{};
	DirectX::XMFLOAT3 mPrevEye{};

	struct Settings
	{
		float windAngle = 145.0f;
		float windSpeed = 12.0f;
		float amplitude = 1.0f;
		float choppiness = 1.58f;
		float sharpness = 0.53f;
		float asymmetry = 0.55f;
		float fetchKm = 180.0f;
		float swell = 0.45f;
		float crossSwell = 0.24f;
		float crossSwellAngle = 32.0f;
		float foamScale = 1.0f;
		float extinction = 1.0f;
		float waterType = 0.65f;
		float threshold = 0.34f;
		float decay = 2.55f;
		float foam = 1.0f;
		float scattering = 1.0f;
		float ripples = 1.0f;
		float glints = 1.0f;
		float windGusts = 0.75f;
		float haze = 1.0f;
		float azimuth = 16.0f;
		float elevation = 10.5f;
		float intensity = 1.0f;
	} mSettings;

	float mTime = 0;
	uint32_t mFrame = 0;
	bool mReset = true;
	bool mFoamBaked = false;
	bool mHasPrevFrame = false;
	bool mPaused = false;
};
