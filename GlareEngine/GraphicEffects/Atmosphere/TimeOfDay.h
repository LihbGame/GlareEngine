#pragma once

#include <DirectXMath.h>

// Matches the five float4 registers at the start of the atmosphere constants.
struct TimeOfDayState
{
	DirectX::XMFLOAT4 sun;    // Direction to the sun and incident irradiance.
	DirectX::XMFLOAT4 moon;   // Direction to the moon and incident irradiance.
	DirectX::XMFLOAT4 light;  // Above-horizon light and direct intensity.
	DirectX::XMFLOAT4 night;  // Visibility, stars, Milky Way, rotation in radians.
	DirectX::XMFLOAT4 discs;  // Angular radii in radians, moon and sun brightness.
};
static_assert(sizeof(TimeOfDayState) == 80);

class TimeOfDay
{
public:
	static TimeOfDay& Get();
	void Update(float deltaSeconds);
	void DrawUI();
	const TimeOfDayState& State() const { return mState; }
	DirectX::XMFLOAT4 DirectLight(bool enabled) const
	{
		auto light = mState.light;
		if (!enabled)
			light.w = 0.0f;
		return light;
	}
	DirectX::XMFLOAT3 LightStrength() const { return mLightStrength; }
	DirectX::XMFLOAT4 AmbientLight() const { return mAmbientLight; }

private:
	TimeOfDay();
	TimeOfDayState mState{};
	DirectX::XMFLOAT3 mLightStrength{};
	DirectX::XMFLOAT4 mAmbientLight{};
	double mHour = 6.8;
	bool mPaused = true;
	float mMinutesPerSecond = 1.0f;
	float mSunriseAzimuth = 10.0f;
	float mNoonElevation = 60.0f;
	float mSunIntensity = 1.0f;
	float mMoonIntensity = 0.035f;
	float mStars = 1.0f;
	float mMilkyWay = 1.65f;
	float mStarRotation = 0.0f;
	DirectX::XMFLOAT4 mDiscs{ 0.005f, 0.018f, 1.0f, 1.0f };
};
