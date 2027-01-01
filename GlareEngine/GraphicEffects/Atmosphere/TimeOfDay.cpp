#include "TimeOfDay.h"
#include "imgui.h"
#include <algorithm>
#include <cmath>
#include <cstdlib>

using namespace DirectX;

namespace
{
	float SmoothStep(float low, float high, float x)
	{
		const float t = std::clamp((x - low) / (high - low), 0.0f, 1.0f);
		return t * t * (3.0f - 2.0f * t);
	}
}

TimeOfDay& TimeOfDay::Get()
{
	static TimeOfDay clock;
	return clock;
}

TimeOfDay::TimeOfDay()
{
	// Allow reproducible captures without changing the editor or camera.
	char value[32]{};
	size_t length = 0;
	if (getenv_s(&length, value, sizeof(value), "GLARE_TOD_HOUR") == 0 && length > 1)
	{
		char* end = nullptr;
		const double hour = std::strtod(value, &end);
		if (*end == '\0' && hour >= 0.0 && hour <= 24.0)
			mHour = hour;
	}
	Update(0.0f);
}

void TimeOfDay::Update(float deltaSeconds)
{
	if (!mPaused)
		mHour += deltaSeconds * mMinutesPerSecond / 60.0;
	mHour -= 24.0 * std::floor(mHour / 24.0);

	// Rotate a tilted great circle around Y. At 06:00 the sun rises along +Z
	// before applying the azimuth offset. The full moon follows half a day later.
	const float rotation = static_cast<float>(mHour / 24.0) * XM_2PI;
	const float phase = rotation - XM_PIDIV2;
	const float azimuth = XMConvertToRadians(mSunriseAzimuth);
	const float tilt = XMConvertToRadians(mNoonElevation);
	const float east = std::sin(phase) * std::cos(tilt);
	const float north = std::cos(phase);
	const float x = east * std::cos(azimuth) + north * std::sin(azimuth);
	const float y = std::sin(phase) * std::sin(tilt);
	const float z = north * std::cos(azimuth) - east * std::sin(azimuth);

	// Keep sunlight in the upper atmosphere after the ground enters shadow.
	const float night = SmoothStep(0.03f, 0.16f, -y);
	mState.sun = { x, y, z, mSunIntensity * (1.0f - SmoothStep(0.065f, 0.17f, -y)) };
	mState.moon = { -x, -y, -z, mMoonIntensity * SmoothStep(0.0f, 0.11f, -y) };
	mState.light = y >= 0.0f ? mState.sun : mState.moon;
	mState.light.w *= SmoothStep(0.0f, 0.14f, mState.light.y);
	mState.night = { night, mStars, mMilkyWay, rotation + XMConvertToRadians(mStarRotation) };
	mState.discs = mDiscs;

	// Convert normalized irradiance to the engine's directional light scale.
	const float strength = 3.5f * mState.light.w;
	const float white = SmoothStep(0.0f, 0.35f, y);
	mLightStrength = y >= 0.0f
		? XMFLOAT3(strength, strength * (0.55f + 0.45f * white), strength * (0.31f + 0.69f * white))
		: XMFLOAT3(0.60f * strength, 0.76f * strength, strength);

	// The alpha channel scales baked environment maps and foliage bounce.
	const float daylight = mSunIntensity * SmoothStep(-0.14f, 0.18f, y);
	const float moonlight = (0.008f + mMoonIntensity * 0.65f) * night;
	mAmbientLight = { 0.20f * daylight + 0.10f * moonlight, 0.24f * daylight + 0.17f * moonlight,
		0.31f * (daylight + moonlight), daylight + moonlight };
}

void TimeOfDay::DrawUI()
{
	if (!ImGui::CollapsingHeader("Time of Day", ImGuiTreeNodeFlags_DefaultOpen))
		return;
	ImGui::PushID("TimeOfDay");
	if (ImGui::Button("Dawn")) mHour = 5.8;
	ImGui::SameLine();
	if (ImGui::Button("Morning")) mHour = 6.8;
	ImGui::SameLine();
	if (ImGui::Button("Noon")) mHour = 12.0;
	if (ImGui::Button("Dusk")) mHour = 18.2;
	ImGui::SameLine();
	if (ImGui::Button("Night")) mHour = 18.8;
	ImGui::SameLine();
	ImGui::Checkbox("Paused", &mPaused);
	float hour = static_cast<float>(mHour);
	if (ImGui::SliderFloat("Hour", &hour, 0.0f, 24.0f, "%.2f"))
		mHour = hour;
	ImGui::SliderFloat("Minutes / sec", &mMinutesPerSecond, -60.0f, 60.0f, "%.2f");
	if (ImGui::TreeNode("Sun and moon"))
	{
		ImGui::SliderFloat("Sunrise azimuth", &mSunriseAzimuth, -180, 180, "%.1f deg");
		ImGui::SliderFloat("Noon elevation", &mNoonElevation, 15, 85, "%.1f deg");
		ImGui::SliderFloat("Sun intensity", &mSunIntensity, 0, 3);
		ImGui::SliderFloat("Moon intensity", &mMoonIntensity, 0, 0.15f);
		ImGui::SliderFloat("Sun radius", &mDiscs.x, 0.002f, 0.03f, "%.4f rad");
		ImGui::SliderFloat("Moon radius", &mDiscs.y, 0.002f, 0.05f, "%.4f rad");
		ImGui::SliderFloat("Sun disc", &mDiscs.w, 0, 3);
		ImGui::SliderFloat("Moon disc", &mDiscs.z, 0, 3);
		ImGui::TreePop();
	}
	if (ImGui::TreeNode("Night sky"))
	{
		ImGui::SliderFloat("Stars", &mStars, 0, 4);
		ImGui::SliderFloat("Milky Way", &mMilkyWay, 0, 4);
		ImGui::SliderFloat("Sky rotation", &mStarRotation, -180, 180, "%.1f deg");
		ImGui::TreePop();
	}
	ImGui::PopID();
}
