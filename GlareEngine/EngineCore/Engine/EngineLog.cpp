#include "Engine/EngineLog.h"
#include "Engine/EngineUtility.h"
#include <algorithm>
#include <cwctype>
#include <cctype>

vector<wstring> EngineLog::DisplayLogs = {};
vector<wstring> EngineLog::FilterDisplayLogs = {};
wstring EngineLog::OldFilter;
vector<wstring> EngineLog::FilterLogs = {};
vector<EngineLogEntry> EngineLog::Entries = {};
std::mutex EngineLog::m_Mutex;
std::atomic<uint64_t> EngineLog::m_Version{ 0 };

#define MAX_LOG_SIZE 2048

namespace
{
	std::string ToLowerAscii(const std::string& input)
	{
		std::string out = input;
		std::transform(out.begin(), out.end(), out.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return out;
	}

	std::wstring ToLowerWide(const std::wstring& input)
	{
		std::wstring out = input;
		std::transform(out.begin(), out.end(), out.begin(),
			[](wchar_t c) { return static_cast<wchar_t>(std::towlower(c)); });
		return out;
	}
}

EngineLogLevel EngineLog::InferLogLevel(const std::string& lowerMsg)
{
	if (lowerMsg.find("error") != std::string::npos ||
		lowerMsg.find("failed") != std::string::npos ||
		lowerMsg.find("faild") != std::string::npos ||
		lowerMsg.find("fatal") != std::string::npos ||
		lowerMsg.find("crash") != std::string::npos)
	{
		return EngineLogLevel::Error;
	}
	if (lowerMsg.find("warn") != std::string::npos ||
		lowerMsg.find("not support") != std::string::npos ||
		lowerMsg.find("disabled") != std::string::npos ||
		lowerMsg.find("couldn't") != std::string::npos)
	{
		return EngineLogLevel::Warning;
	}
	return EngineLogLevel::Info;
}

vector<wstring>& EngineLog::GetLogs()
{
	return DisplayLogs;
}

void EngineLog::GetLogEntriesSnapshot(vector<EngineLogEntry>& outEntries)
{
	std::lock_guard<std::mutex> locker(m_Mutex);
	outEntries = Entries;
}

uint64_t EngineLog::GetVersion()
{
	return m_Version.load(std::memory_order_acquire);
}

void EngineLog::ClearLogs()
{
	std::lock_guard<std::mutex> locker(m_Mutex);
	DisplayLogs.clear();
	FilterLogs.clear();
	FilterDisplayLogs.clear();
	Entries.clear();
	OldFilter.clear();
	m_Version.fetch_add(1, std::memory_order_release);
}

int EngineLog::AddLogInternal(EngineLogLevel level, bool inferLevel, const wchar_t* format, va_list ap)
{
	wchar_t buffer[MAX_LOG_SIZE] = {};
	vswprintf(buffer, MAX_LOG_SIZE, format, ap);
	wstring log(buffer);
	std::string utf8 = WStringToString(log);
	std::string lowerUtf8 = ToLowerAscii(utf8);
	EngineLogLevel resolvedLevel = inferLevel ? InferLogLevel(lowerUtf8) : level;

	int newSize = 0;
	{
		std::lock_guard<std::mutex> locker(m_Mutex);
		DisplayLogs.push_back(log);
		FilterLogs.push_back(ToLowerWide(log));
		Entries.push_back(EngineLogEntry{ resolvedLevel, log, std::move(utf8), std::move(lowerUtf8) });
		OldFilter.clear();
		newSize = static_cast<int>(FilterLogs.size());
		m_Version.fetch_add(1, std::memory_order_release);
	}

	log += L'\n';
	::OutputDebugString(log.c_str());
	return newSize;
}

int EngineLog::AddLog(const wchar_t* format, ...)
{
	va_list ap;
	va_start(ap, format);
	int result = AddLogInternal(EngineLogLevel::Info, true, format, ap);
	va_end(ap);
	return result;
}

int EngineLog::AddLog(EngineLogLevel level, const wchar_t* format, ...)
{
	va_list ap;
	va_start(ap, format);
	int result = AddLogInternal(level, false, format, ap);
	va_end(ap);
	return result;
}

int EngineLog::AddLogUtf8(EngineLogLevel level, const std::string& message)
{
	std::wstring wide = StringToWString(message);
	std::string lowerUtf8 = ToLowerAscii(message);

	int newSize = 0;
	{
		std::lock_guard<std::mutex> locker(m_Mutex);
		DisplayLogs.push_back(wide);
		FilterLogs.push_back(ToLowerWide(wide));
		Entries.push_back(EngineLogEntry{ level, wide, message, std::move(lowerUtf8) });
		OldFilter.clear();
		newSize = static_cast<int>(FilterLogs.size());
		m_Version.fetch_add(1, std::memory_order_release);
	}

	wide += L'\n';
	::OutputDebugString(wide.c_str());
	return newSize;
}

void EngineLog::ReplaceLog(int location, const wchar_t* format, ...)
{
	if (location < 0)
		return;

	wchar_t buffer[MAX_LOG_SIZE] = {};
	va_list ap;
	va_start(ap, format);
	vswprintf(buffer, MAX_LOG_SIZE, format, ap);
	va_end(ap);

	wstring log(buffer);
	std::string utf8 = WStringToString(log);
	std::string lowerUtf8 = ToLowerAscii(utf8);
	EngineLogLevel resolvedLevel = InferLogLevel(lowerUtf8);

	std::lock_guard<std::mutex> locker(m_Mutex);
	if (static_cast<size_t>(location) < DisplayLogs.size())
	{
		DisplayLogs[location] = log;
		FilterLogs[location] = ToLowerWide(log);
		Entries[location] = EngineLogEntry{ resolvedLevel, std::move(log), std::move(utf8), std::move(lowerUtf8) };
		OldFilter.clear();
		m_Version.fetch_add(1, std::memory_order_release);
	}
}

void EngineLog::Filter(wstring Filter)
{
	std::lock_guard<std::mutex> locker(m_Mutex);
	if (Filter == OldFilter || Filter.empty())
		return;

	OldFilter = Filter;
	wstring lowerFilter = ToLowerWide(Filter);

	FilterDisplayLogs.clear();
	for (size_t i = 0; i < FilterLogs.size(); ++i)
	{
		if (FilterLogs[i].find(lowerFilter) != wstring::npos)
		{
			FilterDisplayLogs.push_back(DisplayLogs[i]);
		}
	}
}

void EngineLog::SaveLog()
{
	vector<wstring> snapshot;
	{
		std::lock_guard<std::mutex> locker(m_Mutex);
		snapshot = DisplayLogs;
	}

	wchar_t filePath[MAX_PATH + 1] = { 0 };
	GetModuleFileName(NULL, filePath, MAX_PATH);
	wstring OutputPath = GetBasePath(filePath);
	wofstream outfile;
	outfile.open(OutputPath + L"EngineLog.txt");
	for (const auto& log : snapshot)
	{
		outfile << log << endl;
	}
	outfile.close();
}

vector<wstring>& EngineLog::GetFilterLogs()
{
	return FilterDisplayLogs;
}
