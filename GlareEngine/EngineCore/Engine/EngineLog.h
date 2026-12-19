#pragma once
#include <vector>
#include <string>
#include <stdarg.h>
#include <atomic>
#include <cstdint>
#include <mutex>

using namespace std;

enum class EngineLogLevel : uint8_t
{
	Info = 0,
	Warning,
	Error
};

struct EngineLogEntry
{
	EngineLogLevel Level = EngineLogLevel::Info;
	std::wstring Message;
	std::string MessageUtf8;
	std::string LowercaseUtf8;
};

class EngineLog
{
public:
	EngineLog() {}
	~EngineLog() {}

	static vector<wstring>& GetLogs();
	static vector<wstring>& GetFilterLogs();
	static void GetLogEntriesSnapshot(vector<EngineLogEntry>& outEntries);
	static uint64_t GetVersion();

	static void ClearLogs();
	static int AddLog(const wchar_t* format, ...);
	static int AddLog(EngineLogLevel level, const wchar_t* format, ...);
	static int AddLogUtf8(EngineLogLevel level, const std::string& message);
	static void ReplaceLog(int location, const wchar_t* format, ...);
	static void Filter(wstring Filter);
	static void SaveLog();

private:
	static EngineLogLevel InferLogLevel(const std::string& lowerMsg);
	static int AddLogInternal(EngineLogLevel level, bool inferLevel, const wchar_t* format, va_list ap);

	static std::mutex m_Mutex;
	static std::atomic<uint64_t> m_Version;

	static vector<wstring> DisplayLogs;
	static vector<wstring> FilterLogs;
	static vector<wstring> FilterDisplayLogs;
	static vector<EngineLogEntry> Entries;
	static wstring OldFilter;
};


