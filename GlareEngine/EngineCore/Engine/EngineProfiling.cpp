#include <vector>
#include <unordered_map>
#include <array>
#include <mutex>
#include "EngineProfiling.h"
#include "GameTimer.h"
#include "SystemTime.h"
#include "Graphics/GraphicsCore.h"
#include "EngineInput.h"
#include "Graphics/GPUTimeManager.h"
#include "Graphics/CommandContext.h"
#include "EngineAdjust.h"
#include "EngineLog.h"
#include "EngineUtility.h"

using namespace GlareEngine;
using namespace GlareEngine::Math;

namespace GlareEngine
{
	namespace EngineProfiling
	{
		bool Paused = false;
	};


	// Per-frame stat history
	class StatHistory
	{
	public:
		StatHistory()
		{
			for (uint32_t i = 0; i < kHistorySize; ++i)
				m_RecentHistory[i] = 0.0f;
			for (uint32_t i = 0; i < kExtendedHistorySize; ++i)
				m_ExtendedHistory[i] = 0.0f;
			m_Recent = 0.0f;
			m_Average = 0.0f;
			m_Minimum = 0.0f;
			m_Maximum = 0.0f;
			m_LastFrameIndex = 0;
			m_SampleCount = 0;
		}

		void RecordStat(uint32_t FrameIndex, float Value)
		{
			m_RecentHistory[FrameIndex % kHistorySize] = Value;
			m_ExtendedHistory[FrameIndex % kExtendedHistorySize] = Value;
			m_Recent = Value;
			m_LastFrameIndex = FrameIndex;
			if (m_SampleCount < kExtendedHistorySize)
				++m_SampleCount;

			uint32_t ValidCount = 0;
			m_Minimum = FLT_MAX;
			m_Maximum = 0.0f;
			m_Average = 0.0f;

			for (float val : m_RecentHistory)
			{
				if (val > 0.0f)
				{
					++ValidCount;
					m_Average += val;
					m_Minimum = min(val, m_Minimum);
					m_Maximum = max(val, m_Maximum);
				}
			}

			if (ValidCount > 0)
				m_Average /= (float)ValidCount;
			else
				m_Minimum = 0.0f;
		}

		float GetLast(void) const { return m_Recent; }
		float GetMax(void) const { return m_Maximum; }
		float GetMin(void) const { return m_Minimum; }
		float GetAvg(void) const { return m_Average; }

		const float* GetHistory(void) const { return m_ExtendedHistory; }
		uint32_t GetHistoryLength(void) const { return kExtendedHistorySize; }

		void CopyOrderedHistory(std::vector<float>& outHistory) const
		{
			outHistory.clear();
			if (m_SampleCount == 0)
				return;

			outHistory.reserve(m_SampleCount);
			uint32_t startIndex = (m_SampleCount < kExtendedHistorySize)
				? 0
				: ((m_LastFrameIndex + 1) % kExtendedHistorySize);
			for (uint32_t i = 0; i < m_SampleCount; ++i)
			{
				outHistory.push_back(m_ExtendedHistory[(startIndex + i) % kExtendedHistorySize]);
			}
		}

	private:
		static const uint32_t kHistorySize = 64;
		static const uint32_t kExtendedHistorySize = 256;
		float m_RecentHistory[kHistorySize];
		float m_ExtendedHistory[kExtendedHistorySize];
		float m_Recent;
		float m_Average;
		float m_Minimum;
		float m_Maximum;
		uint32_t m_LastFrameIndex;
		uint32_t m_SampleCount;
	};


	class GPUTimer
	{
	public:

		GPUTimer() : m_TimerIndex(kInvalidTimerIndex) {}

		void Start(CommandContext& Context)
		{
			if (m_TimerIndex == kInvalidTimerIndex)
				m_TimerIndex = GPUTimeManager::NewTimer();
			GPUTimeManager::StartTimer(Context, m_TimerIndex);
		}

		void Stop(CommandContext& Context)
		{
			if (m_TimerIndex == kInvalidTimerIndex)
				m_TimerIndex = GPUTimeManager::NewTimer();
			GPUTimeManager::StopTimer(Context, m_TimerIndex);
		}

		float GetTime(void)
		{
			if (m_TimerIndex == kInvalidTimerIndex)
				return 0.0f;
			return GPUTimeManager::GetTime(m_TimerIndex);
		}

		uint32_t GetTimerIndex(void)
		{
			return m_TimerIndex;
		}
	private:
		static const uint32_t kInvalidTimerIndex = UINT32_MAX;
		uint32_t m_TimerIndex;
	};

	// Hierarchical timing tree
	class NestedTimingTree
	{
	public:
		NestedTimingTree(const wstring& name, NestedTimingTree* parent = nullptr)
			: m_Name(name), m_Parent(parent), m_StartTick(0), m_EndTick(0), m_IsExpanded(false) {
		}

		~NestedTimingTree()
		{
			DeleteChildren();
		}

		NestedTimingTree* GetChild(const wstring& name)
		{
			auto iter = m_LUT.find(name);
			if (iter != m_LUT.end())
				return iter->second;

			NestedTimingTree* node = new NestedTimingTree(name, this);
			m_Children.push_back(node);
			m_LUT[name] = node;
			return node;
		}

		NestedTimingTree* NextScope(void)
		{
			if (m_IsExpanded && m_Children.size() > 0)
				return m_Children[0];

			return m_Parent->NextChild(this);
		}

		NestedTimingTree* PrevScope(void)
		{
			NestedTimingTree* prev = m_Parent->PrevChild(this);
			return prev == m_Parent ? prev : prev->LastChild();
		}

		NestedTimingTree* FirstChild(void)
		{
			return m_Children.size() == 0 ? nullptr : m_Children[0];
		}

		NestedTimingTree* LastChild(void)
		{
			if (!m_IsExpanded || m_Children.size() == 0)
				return this;

			return m_Children.back()->LastChild();
		}

		NestedTimingTree* NextChild(NestedTimingTree* curChild)
		{
			assert(curChild->m_Parent == this);

			for (auto iter = m_Children.begin(); iter != m_Children.end(); ++iter)
			{
				if (*iter == curChild)
				{
					auto nextChild = iter; ++nextChild;
					if (nextChild != m_Children.end())
						return *nextChild;
				}
			}

			if (m_Parent != nullptr)
				return m_Parent->NextChild(this);
			else
				return &sm_RootScope;
		}

		NestedTimingTree* PrevChild(NestedTimingTree* curChild)
		{
			assert(curChild->m_Parent == this);

			if (*m_Children.begin() == curChild)
			{
				if (this == &sm_RootScope)
					return sm_RootScope.LastChild();
				else
					return this;
			}

			for (auto iter = m_Children.begin(); iter != m_Children.end(); ++iter)
			{
				if (*iter == curChild)
				{
					auto prevChild = iter; --prevChild;
					return *prevChild;
				}
			}

			EngineLog::AddLog(L"Error: All attempts to find a previous timing sample failed");
			return nullptr;
		}

		void StartTiming(CommandContext* Context)
		{
			m_StartTick = SystemTime::GetCurrentTick();
			if (Context == nullptr)
				return;

			m_GPUTimer.Start(*Context);

			Context->PIXBeginEvent(m_Name.c_str());
		}

		void StopTiming(CommandContext* Context)
		{
			m_EndTick = SystemTime::GetCurrentTick();
			if (Context == nullptr)
				return;

			m_GPUTimer.Stop(*Context);

			Context->PIXEndEvent();
		}

		void GatherTimes(uint32_t FrameIndex)
		{
			if (EngineProfiling::Paused)
			{
				for (auto node : m_Children)
					node->GatherTimes(FrameIndex);
				return;
			}
			float cpuMs = (m_EndTick > m_StartTick)
				? static_cast<float>(SystemTime::TicksToMillisecs(m_EndTick - m_StartTick))
				: 0.0f;
			m_CPUTime.RecordStat(FrameIndex, cpuMs);
			m_GPUTime.RecordStat(FrameIndex, 1000.0f * m_GPUTimer.GetTime());

			for (auto node : m_Children)
				node->GatherTimes(FrameIndex);

			m_StartTick = 0;
			m_EndTick = 0;
		}

		EngineProfiling::TimingNodeSnapshot BuildSnapshot() const
		{
			EngineProfiling::TimingNodeSnapshot snap;
			snap.Name = WStringToString(m_Name);
			snap.CpuLastMs = m_CPUTime.GetLast();
			snap.CpuAvgMs = m_CPUTime.GetAvg();
			snap.CpuMinMs = m_CPUTime.GetMin();
			snap.CpuMaxMs = m_CPUTime.GetMax();
			snap.GpuLastMs = m_GPUTime.GetLast();
			snap.GpuAvgMs = m_GPUTime.GetAvg();
			snap.GpuMinMs = m_GPUTime.GetMin();
			snap.GpuMaxMs = m_GPUTime.GetMax();
			snap.Children.reserve(m_Children.size());
			for (const auto* child : m_Children)
			{
				snap.Children.push_back(child->BuildSnapshot());
			}
			return snap;
		}

		void SumInclusiveTimes(float& cpuTime, float& gpuTime)
		{
			cpuTime = 0.0f;
			gpuTime = 0.0f;
			for (auto iter = m_Children.begin(); iter != m_Children.end(); ++iter)
			{
				cpuTime += (*iter)->m_CPUTime.GetLast();
				gpuTime += (*iter)->m_GPUTime.GetLast();
			}
		}

		static void PushProfilingMarker(const wstring& name, CommandContext* Context);
		static void PopProfilingMarker(CommandContext* Context);
		static void Update(void);
		static void UpdateTimes(void)
		{
			std::lock_guard<std::mutex> Lock(sm_Mutex);

			uint32_t FrameIndex = (uint32_t)GlareEngine::Display::GetFrameCount();

			// Begin reading GPU Time Buffer
			GPUTimeManager::BeginReadBack();
			// Gather timing data across all profiling nodes
			sm_RootScope.GatherTimes(FrameIndex);
			// Record per-frame wall delta in milliseconds
			if (!EngineProfiling::Paused)
			{
				float frameMs = Display::GetFrameTime() * 1000.0f;
				if (frameMs > 0.0f)
				{
					s_FrameDelta.RecordStat(FrameIndex, frameMs);
				}
			}
			// Finish reading GPU Time Buffer
			GPUTimeManager::EndReadBack();

			if (!EngineProfiling::Paused)
			{
				float TotalCPUTime, TotalGPUTime;
				// Sum inclusive GPU and CPU times for the frame
				sm_RootScope.SumInclusiveTimes(TotalCPUTime, TotalGPUTime);
				// Record total CPU and GPU inclusive times
				s_TotalCPUTime.RecordStat(FrameIndex, TotalCPUTime);
				s_TotalGPUTime.RecordStat(FrameIndex, TotalGPUTime);
			}
		}

		static EngineProfiling::ProfilingSnapshot CaptureSnapshot()
		{
			std::lock_guard<std::mutex> Lock(sm_Mutex);
			EngineProfiling::ProfilingSnapshot snap;
			snap.Paused = EngineProfiling::Paused;
			snap.TotalCpuMs = s_TotalCPUTime.GetAvg();
			snap.TotalGpuMs = s_TotalGPUTime.GetAvg();
			snap.FrameTimeLastMs = s_FrameDelta.GetLast();
			snap.FrameTimeAvgMs = s_FrameDelta.GetAvg();
			snap.FrameTimeMinMs = s_FrameDelta.GetMin();
			snap.FrameTimeMaxMs = s_FrameDelta.GetMax();
			s_FrameDelta.CopyOrderedHistory(snap.FrameTimeHistoryMs);
			snap.Roots.reserve(sm_RootScope.m_Children.size());
			for (const auto* child : sm_RootScope.m_Children)
			{
				snap.Roots.push_back(child->BuildSnapshot());
			}
			return snap;
		}

		static float GetTotalCPUTime(void) { return s_TotalCPUTime.GetAvg(); }
		static float GetTotalGPUTime(void) { return s_TotalGPUTime.GetAvg(); }
		static float GetFrameDelta(void) { return s_FrameDelta.GetAvg(); }

	private:

		void DeleteChildren(void)
		{
			for (auto node : m_Children)
				delete node;
			m_Children.clear();
		}

		wstring m_Name;
		NestedTimingTree* m_Parent;
		vector<NestedTimingTree*> m_Children;
		map<wstring, NestedTimingTree*> m_LUT;
		int64_t m_StartTick;
		int64_t m_EndTick;
		StatHistory m_CPUTime;
		StatHistory m_GPUTime;
		bool m_IsExpanded;
		GPUTimer m_GPUTimer;
		static StatHistory s_TotalCPUTime;
		static StatHistory s_TotalGPUTime;
		static StatHistory s_FrameDelta;
		static NestedTimingTree sm_RootScope;
		static NestedTimingTree* sm_CurrentNode;
		static NestedTimingTree* sm_SelectedScope;
		static std::mutex sm_Mutex;

		static bool sm_CursorOnGraph;

	};



	StatHistory NestedTimingTree::s_TotalCPUTime;
	StatHistory NestedTimingTree::s_TotalGPUTime;
	StatHistory NestedTimingTree::s_FrameDelta;
	NestedTimingTree NestedTimingTree::sm_RootScope(L"");
	NestedTimingTree* NestedTimingTree::sm_CurrentNode = &NestedTimingTree::sm_RootScope;
	std::mutex NestedTimingTree::sm_Mutex;
	namespace EngineProfiling
	{
		BoolVar DrawFrameRate("Display Frame Rate", true);
		BoolVar DrawProfiler("Display Profiler", false);

		void Update(void)
		{
			if (EngineInput::IsFirstPressed(EngineInput::kStartButton))
			{
				Paused = !Paused;
			}
			NestedTimingTree::UpdateTimes();
		}

		void BeginBlock(const wstring& name, CommandContext* Context)
		{
			NestedTimingTree::PushProfilingMarker(name, Context);
		}

		void EndBlock(CommandContext* Context)
		{
			NestedTimingTree::PopProfilingMarker(Context);
		}

		void EndFrame()
		{
			GPUTimeManager::Resolve();
		}

		bool IsPaused()
		{
			return Paused;
		}

		void SetPaused(bool paused)
		{
			Paused = paused;
		}

		void TogglePaused()
		{
			Paused = !Paused;
		}

		ProfilingSnapshot GetSnapshot()
		{
			return NestedTimingTree::CaptureSnapshot();
		}
	} // EngineProfiling

	void NestedTimingTree::PushProfilingMarker(const wstring& name, CommandContext* Context)
	{
		std::lock_guard<std::mutex> Lock(sm_Mutex);
		sm_CurrentNode = sm_CurrentNode->GetChild(name);
		sm_CurrentNode->StartTiming(Context);
	}

	void NestedTimingTree::PopProfilingMarker(CommandContext* Context)
	{
		std::lock_guard<std::mutex> Lock(sm_Mutex);
		sm_CurrentNode->StopTiming(Context);
		sm_CurrentNode = sm_CurrentNode->m_Parent;
	}

	void NestedTimingTree::Update(void)
	{
	}
}