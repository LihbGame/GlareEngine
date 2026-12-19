#pragma once
#include <string>
#include <vector>
#include "Graphics/CommandContext.h"

namespace GlareEngine
{
	namespace EngineProfiling
	{
		struct TimingNodeSnapshot
		{
			std::string Name;
			float CpuLastMs = 0.0f;
			float CpuAvgMs = 0.0f;
			float CpuMinMs = 0.0f;
			float CpuMaxMs = 0.0f;
			float GpuLastMs = 0.0f;
			float GpuAvgMs = 0.0f;
			float GpuMinMs = 0.0f;
			float GpuMaxMs = 0.0f;
			std::vector<TimingNodeSnapshot> Children;
		};

		struct ProfilingSnapshot
		{
			bool Paused = false;
			float TotalCpuMs = 0.0f;
			float TotalGpuMs = 0.0f;
			float FrameTimeLastMs = 0.0f;
			float FrameTimeAvgMs = 0.0f;
			float FrameTimeMinMs = 0.0f;
			float FrameTimeMaxMs = 0.0f;
			std::vector<float> FrameTimeHistoryMs;
			std::vector<TimingNodeSnapshot> Roots;
		};

		void Update();
		void EndFrame();

		void BeginBlock(const std::wstring& name, CommandContext* Context = nullptr);
		void EndBlock(CommandContext* Context = nullptr);

		bool IsPaused();
		void SetPaused(bool paused);
		void TogglePaused();
		ProfilingSnapshot GetSnapshot();
	};


#ifdef RELEASE
	class ScopedTimer
	{
	public:
		ScopedTimer(const std::wstring&) {}
		ScopedTimer(const std::wstring&, CommandContext&) {}
	};
#else
	class ScopedTimer
	{
	public:
		ScopedTimer(const std::wstring& name) : m_Context(nullptr)
		{
			EngineProfiling::BeginBlock(name);
		}
		ScopedTimer(const std::wstring& name, CommandContext& Context) : m_Context(&Context)
		{
			EngineProfiling::BeginBlock(name, m_Context);
		}
		~ScopedTimer()
		{
			EngineProfiling::EndBlock(m_Context);
		}

	private:
		CommandContext* m_Context;
	};
#endif

}
