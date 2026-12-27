#include "EngineGUI.h"
#include <dxgi.h>
#include <algorithm>
#include <cctype>
#include <cmath>
#include <cstdio>
#include <sstream>
#include "Engine/EngineUtility.h"
#include "Engine/EngineLog.h"
#include "Engine/EngineAdjust.h"
#include "Graphics/GraphicsCore.h"
#include "Engine/GameCore.h"
#include "Graphics/TextureManager.h"
#include "Graphics/Render.h"
#include "Engine/Scene.h"
#include "Engine/EngineGlobal.h"
#include "Engine/EngineProfiling.h"

using Microsoft::WRL::ComPtr;
using namespace GlareEngine;
using namespace GlareEngine::GameCore;
using namespace GlareEngine::Render;

bool gFullSreenMode = false;
bool EngineGUI::mWindowMaxSize = false;

vector<RenderPassDebugGroup> EngineGUI::mRenderPassDebugGroups;
unordered_map<string, size_t> EngineGUI::mRenderPassGroupIndex;

DescriptorHeap EngineGUI::mGUISrvDescriptorHeap;
UINT EngineGUI::mCurrentDescriptorOffset = 0;
UINT EngineGUI::mUISystemDescriptorOffset = 5;
UINT EngineGUI::mDescriptorFrameSlot = 0;
UINT EngineGUI::mPerFrameDescriptorCapacity = 0;
UINT EngineGUI::mCurrentFrameDescriptorEnd = 0;
bool EngineGUI::mDescriptorOverflowWarned = false;
bool EngineGUI::mRenderPassVisualizeEnabled = true;

namespace
{
	std::string ToLowerCopy(const std::string& str)
	{
		std::string result = str;
		std::transform(result.begin(), result.end(), result.begin(),
			[](unsigned char c) { return static_cast<char>(std::tolower(c)); });
		return result;
	}

	std::string TrimCopy(const std::string& str)
	{
		size_t first = 0;
		while (first < str.size() && std::isspace(static_cast<unsigned char>(str[first])))
			++first;
		size_t last = str.size();
		while (last > first && std::isspace(static_cast<unsigned char>(str[last - 1])))
			--last;
		return str.substr(first, last - first);
	}

	bool ContainsCaseInsensitive(const std::string& haystack, const std::string& needleLower)
	{
		if (needleLower.empty())
			return true;
		return ToLowerCopy(haystack).find(needleLower) != std::string::npos;
	}

	ImVec4 GetTimingColor(float ms)
	{
		if (ms >= 16.0f)
			return ImVec4(0.82f, 0.50f, 0.48f, 1.0f);
		if (ms >= 4.0f)
			return ImVec4(0.84f, 0.74f, 0.50f, 1.0f);
		if (ms > 0.01f)
			return ImVec4(0.58f, 0.73f, 0.62f, 1.0f);
		return ImVec4(0.56f, 0.56f, 0.56f, 1.0f);
	}

	void DrawProfilerNodeRecursive(const EngineProfiling::TimingNodeSnapshot& node, int depth)
	{
		ImGui::PushID(node.Name.c_str());
		const bool hasChildren = !node.Children.empty();
		ImGuiTreeNodeFlags flags = ImGuiTreeNodeFlags_SpanFullWidth;
		if (!hasChildren)
		{
			flags |= ImGuiTreeNodeFlags_Leaf | ImGuiTreeNodeFlags_NoTreePushOnOpen;
		}
		else if (depth == 0)
		{
			flags |= ImGuiTreeNodeFlags_DefaultOpen;
		}

		bool open = ImGui::TreeNodeEx(node.Name.c_str(), flags);
		ImGui::NextColumn();

		ImGui::TextColored(GetTimingColor(node.CpuLastMs), "%.3f", node.CpuLastMs);
		ImGui::NextColumn();

		ImGui::TextColored(GetTimingColor(node.CpuAvgMs), "%.3f", node.CpuAvgMs);
		ImGui::NextColumn();

		ImGui::TextColored(GetTimingColor(node.GpuLastMs), "%.3f", node.GpuLastMs);
		ImGui::NextColumn();

		ImGui::TextColored(GetTimingColor(node.GpuAvgMs), "%.3f", node.GpuAvgMs);
		ImGui::NextColumn();

		if (hasChildren && open)
		{
			for (const auto& child : node.Children)
			{
				DrawProfilerNodeRecursive(child, depth + 1);
			}
			ImGui::TreePop();
		}
		ImGui::PopID();
	}
}

EngineGUI::EngineGUI(ID3D12GraphicsCommandList* d3dCommandList)
{
	CreateUIDescriptorHeap(d3dCommandList);
	InitGUI();
	RegisterBuiltInCommands();
}

EngineGUI::~EngineGUI()
{
	mRenderPassDebugGroups.clear();
	mRenderPassGroupIndex.clear();
	mCurrentDescriptorOffset = 0;
	mDescriptorFrameSlot = 0;
	mPerFrameDescriptorCapacity = 0;
	mCurrentFrameDescriptorEnd = 0;
	mDescriptorOverflowWarned = false;
	mGUISrvDescriptorHeap.Destroy();
}

XMFLOAT2 EngineGUI::GetEngineLogoSize()
{
	float displayX = (g != nullptr && g->IO.DisplaySize.x > 0.0f) ? g->IO.DisplaySize.x : 1600.0f;
	float IconSize = displayX * 0.075f;
	return XMFLOAT2(IconSize, IconSize * 1.15f);
}

void EngineGUI::SetScenes(vector<Scene*> scenes)
{
	mSceneName.clear();
	mSceneNames.clear();
	mSceneNames.reserve(scenes.size());
	for (auto& scene : scenes)
	{
		if (!scene)
			continue;
		mSceneNames.push_back(scene->GetName());
		mSceneName += scene->GetName() + '\0';
	}
	mSceneName += '\0';

	if (!mSceneNames.empty() && (mSceneIndex < 0 || mSceneIndex >= static_cast<int>(mSceneNames.size())))
	{
		mSceneIndex = 0;
	}
}

void EngineGUI::SetSceneIndex(int index)
{
	if (mSceneNames.empty())
		return;
	if (index >= 0 && index < static_cast<int>(mSceneNames.size()))
	{
		mSceneIndex = index;
	}
}

void EngineGUI::ClearRenderPassVisualizeTexture()
{
	mRenderPassDebugGroups.clear();
	mRenderPassGroupIndex.clear();
	mDescriptorOverflowWarned = false;

	if (mPerFrameDescriptorCapacity == 0)
	{
		mCurrentDescriptorOffset = mUISystemDescriptorOffset;
		mCurrentFrameDescriptorEnd = UI_DESCRIPTOR_HEAP_SIZE;
		return;
	}

	const UINT frameRingCount = static_cast<UINT>(Render::gNumFrameResources > 0 ? Render::gNumFrameResources : 1);
	mDescriptorFrameSlot = (mDescriptorFrameSlot + 1) % frameRingCount;
	mCurrentDescriptorOffset = mUISystemDescriptorOffset + mDescriptorFrameSlot * mPerFrameDescriptorCapacity;
	mCurrentFrameDescriptorEnd = mCurrentDescriptorOffset + mPerFrameDescriptorCapacity;
}

void EngineGUI::AddRenderPassVisualizeTexture(string FeatureGroup, string TextureName, float TextureHeight, float TextureWidth, D3D12_CPU_DESCRIPTOR_HANDLE TexDescriptor, Vector4 ColorScale)
{
	if (!mRenderPassVisualizeEnabled || !mGUISrvDescriptorHeap.GetHeapPointer() || TexDescriptor.ptr == 0)
		return;

	if (mCurrentDescriptorOffset >= mCurrentFrameDescriptorEnd || mCurrentDescriptorOffset >= UI_DESCRIPTOR_HEAP_SIZE)
	{
		if (!mDescriptorOverflowWarned)
		{
			mDescriptorOverflowWarned = true;
			EngineLog::AddLog(EngineLogLevel::Warning,
				L"EngineGUI: Render pass visualization descriptor budget (%u per frame) exceeded; skipping additional textures.",
				mPerFrameDescriptorCapacity);
		}
		return;
	}

	const float safeWidth = (TextureWidth > 0.0f) ? TextureWidth : 1.0f;
	const float safeHeight = (TextureHeight > 0.0f) ? TextureHeight : 1.0f;
	const float rate = safeHeight / safeWidth;

	UINT destCount = 1;
	D3D12_CPU_DESCRIPTOR_HANDLE destHandle = mGUISrvDescriptorHeap[mCurrentDescriptorOffset];
	g_Device->CopyDescriptors(1, &destHandle, &destCount,
		destCount, &TexDescriptor, &destCount, D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

	RenderPassDebugInfo renderInfo = RenderPassDebugInfo{
		std::move(TextureName),
		rate,
		safeWidth,
		safeHeight,
		ColorScale,
		CD3DX12_GPU_DESCRIPTOR_HANDLE(D3D12_GPU_DESCRIPTOR_HANDLE(mGUISrvDescriptorHeap[mCurrentDescriptorOffset]))
	};

	auto groupIt = mRenderPassGroupIndex.find(FeatureGroup);
	if (groupIt == mRenderPassGroupIndex.end())
	{
		size_t newIdx = mRenderPassDebugGroups.size();
		mRenderPassGroupIndex.emplace(FeatureGroup, newIdx);
		mRenderPassDebugGroups.push_back(RenderPassDebugGroup{ std::move(FeatureGroup), {} });
		mRenderPassDebugGroups.back().Textures.push_back(std::move(renderInfo));
	}
	else
	{
		mRenderPassDebugGroups[groupIt->second].Textures.push_back(std::move(renderInfo));
	}

	mCurrentDescriptorOffset++;
}

void EngineGUI::InitGUI()
{
	IMGUI_CHECKVERSION();
	ImGui::CreateContext();
	ImGuiIO& io = ImGui::GetIO();
	// Passive panel focus must not consume the camera keys.
	io.ConfigFlags |= ImGuiConfigFlags_NavEnableKeyboard | ImGuiConfigFlags_NavNoCaptureKeyboard;

	ID3D12DescriptorHeap* descriptorHeap = mGUISrvDescriptorHeap.GetHeapPointer();

	ImGui_ImplWin32_Init(g_hWnd);
	ImGui_ImplDX12_Init(g_Device, Render::gNumFrameResources,
		DXGI_FORMAT_R10G10B10A2_UNORM, descriptorHeap,
		descriptorHeap->GetCPUDescriptorHandleForHeapStart(),
		descriptorHeap->GetGPUDescriptorHandleForHeapStart());

	ImFont* loadedFont = io.Fonts->AddFontFromFileTTF("../Resource/UImisc/fonts/Roboto-Medium.ttf", 16.0f);
	if (!loadedFont)
	{
		io.Fonts->AddFontDefault();
		EngineLog::AddLog(EngineLogLevel::Warning, L"EngineGUI: Failed to load Roboto-Medium.ttf, falling back to default font.");
	}

	g = ImGui::GetCurrentContext();
	SetWindowStyles();
}

void EngineGUI::CreateUIDescriptorHeap(ID3D12GraphicsCommandList* d3dCommandList)
{
	mGUISrvDescriptorHeap.Create(L"UI Texture Descriptors", D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, UI_DESCRIPTOR_HEAP_SIZE);
	ID3D12DescriptorHeap* descriptorHeap = mGUISrvDescriptorHeap.GetHeapPointer();

	CD3DX12_CPU_DESCRIPTOR_HANDLE hDescriptor(descriptorHeap->GetCPUDescriptorHandleForHeapStart());
	const UINT srvIncrementSize = g_Device->GetDescriptorHandleIncrementSize(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV);

	// Slot 0 is reserved for the Dear ImGui font atlas texture.
	hDescriptor.Offset(1, srvIncrementSize);

	auto createIconSRV = [&](const wchar_t* textureName)
	{
		auto tex = TextureManager::GetInstance(d3dCommandList)->GetTexture(textureName, false)->Resource;
		D3D12_SHADER_RESOURCE_VIEW_DESC srvDesc = {};
		srvDesc.Shader4ComponentMapping = D3D12_DEFAULT_SHADER_4_COMPONENT_MAPPING;
		srvDesc.ViewDimension = D3D12_SRV_DIMENSION_TEXTURE2D;
		srvDesc.Format = tex->GetDesc().Format;
		srvDesc.Texture2D.MostDetailedMip = 0;
		srvDesc.Texture2D.MipLevels = tex->GetDesc().MipLevels;
		srvDesc.Texture2D.PlaneSlice = 0;
		srvDesc.Texture2D.ResourceMinLODClamp = 0.0f;
		g_Device->CreateShaderResourceView(tex.Get(), &srvDesc, hDescriptor);
		hDescriptor.Offset(1, srvIncrementSize);
	};

	createIconSRV(L"ICONS\\gamecontrolle");
	createIconSRV(L"ICONS\\max");
	createIconSRV(L"ICONS\\min");
	createIconSRV(L"ICONS\\close");

	mEngineIconTexDescriptor = descriptorHeap->GetGPUDescriptorHandleForHeapStart();
	mEngineIconTexDescriptor.Offset(1, srvIncrementSize);
	mEngineMaxTexDescriptor = mEngineIconTexDescriptor;
	mEngineMaxTexDescriptor.Offset(1, srvIncrementSize);
	mEngineMinTexDescriptor = mEngineMaxTexDescriptor;
	mEngineMinTexDescriptor.Offset(1, srvIncrementSize);
	mEngineCloseTexDescriptor = mEngineMinTexDescriptor;
	mEngineCloseTexDescriptor.Offset(1, srvIncrementSize);

	mUISystemDescriptorOffset = 5;
	const UINT frameRingCount = static_cast<UINT>(Render::gNumFrameResources > 0 ? Render::gNumFrameResources : 1);
	mPerFrameDescriptorCapacity = (UI_DESCRIPTOR_HEAP_SIZE - mUISystemDescriptorOffset) / frameRingCount;
	mDescriptorFrameSlot = 0;
	mCurrentDescriptorOffset = mUISystemDescriptorOffset;
	mCurrentFrameDescriptorEnd = mUISystemDescriptorOffset + mPerFrameDescriptorCapacity;
	mDescriptorOverflowWarned = false;
}

void EngineGUI::RegisterPanel(const std::string& name, std::function<void()> drawCallback, bool defaultOpen)
{
	for (auto& panel : mCustomPanels)
	{
		if (panel.Name == name)
		{
			panel.DrawCallback = std::move(drawCallback);
			return;
		}
	}
	mCustomPanels.push_back(CustomPanel{ name, std::move(drawCallback), defaultOpen });
}

void EngineGUI::UnregisterPanel(const std::string& name)
{
	mCustomPanels.erase(
		std::remove_if(mCustomPanels.begin(), mCustomPanels.end(),
			[&name](const CustomPanel& panel) { return panel.Name == name; }),
		mCustomPanels.end());
}

void EngineGUI::RegisterConsoleCommand(const std::string& name, const std::string& description, std::function<void(const std::string& args)> handler)
{
	const std::string lowerName = ToLowerCopy(name);
	for (auto& cmd : mConsoleCommands)
	{
		if (cmd.Name == lowerName)
		{
			cmd.Description = description;
			cmd.Handler = std::move(handler);
			return;
		}
	}
	mConsoleCommands.push_back(ConsoleCommand{ lowerName, description, std::move(handler) });
}

void EngineGUI::RegisterBuiltInCommands()
{
	RegisterConsoleCommand("help", "List all registered console commands", [this](const std::string&)
	{
		EngineLog::AddLogUtf8(EngineLogLevel::Info, "Available console commands:");
		for (const auto& cmd : mConsoleCommands)
		{
			EngineLog::AddLogUtf8(EngineLogLevel::Info, "  " + cmd.Name + " - " + cmd.Description);
		}
	});

	RegisterConsoleCommand("clear", "Clear console log history", [](const std::string&)
	{
		EngineLog::ClearLogs();
	});

	RegisterConsoleCommand("savelog", "Write current logs to EngineLog.txt", [](const std::string&)
	{
		EngineLog::SaveLog();
		EngineLog::AddLogUtf8(EngineLogLevel::Info, "Saved logs to EngineLog.txt");
	});

	RegisterConsoleCommand("wireframe", "Toggle or set wireframe mode: wireframe [0|1]", [this](const std::string& args)
	{
		const std::string trimmed = TrimCopy(args);
		if (trimmed.empty())
			mWireframe = !mWireframe;
		else
			mWireframe = (trimmed == "1" || ToLowerCopy(trimmed) == "true" || ToLowerCopy(trimmed) == "on");
		EngineLog::AddLogUtf8(EngineLogLevel::Info, std::string("Wireframe: ") + (mWireframe ? "ON" : "OFF"));
	});

	RegisterConsoleCommand("speed", "Set camera move speed: speed <value>", [this](const std::string& args)
	{
		try
		{
			float val = std::stof(TrimCopy(args));
			SetCameraMoveSpeed(val);
			char buf[64];
			sprintf_s(buf, "Camera speed set to %.2f", CameraMoveSpeed);
			EngineLog::AddLogUtf8(EngineLogLevel::Info, buf);
		}
		catch (...)
		{
			EngineLog::AddLogUtf8(EngineLogLevel::Warning, "Usage: speed <float>");
		}
	});

	RegisterConsoleCommand("scene", "Switch active scene by index or name: scene <index|name>", [this](const std::string& args)
	{
		const std::string trimmed = TrimCopy(args);
		if (trimmed.empty())
		{
			EngineLog::AddLogUtf8(EngineLogLevel::Info, "Scenes:");
			for (size_t i = 0; i < mSceneNames.size(); ++i)
			{
				EngineLog::AddLogUtf8(EngineLogLevel::Info, "  [" + std::to_string(i) + "] " + mSceneNames[i]);
			}
			return;
		}
		try
		{
			size_t parsed = 0;
			int idx = std::stoi(trimmed, &parsed);
			if (parsed == trimmed.size() && idx >= 0 && idx < static_cast<int>(mSceneNames.size()))
			{
				mSceneIndex = idx;
				EngineLog::AddLogUtf8(EngineLogLevel::Info, "Switched scene to: " + mSceneNames[idx]);
				return;
			}
		}
		catch (...) {}

		const std::string lowerArg = ToLowerCopy(trimmed);
		for (size_t i = 0; i < mSceneNames.size(); ++i)
		{
			if (ToLowerCopy(mSceneNames[i]).find(lowerArg) != std::string::npos)
			{
				mSceneIndex = static_cast<int>(i);
				EngineLog::AddLogUtf8(EngineLogLevel::Info, "Switched scene to: " + mSceneNames[i]);
				return;
			}
		}
		EngineLog::AddLogUtf8(EngineLogLevel::Warning, "Scene not found: " + trimmed);
	});

	RegisterConsoleCommand("pipeline", "Switch render pipeline: pipeline <raster|rt|hybrid|0|1|2>", [this](const std::string& args)
	{
		const std::string lower = ToLowerCopy(TrimCopy(args));
		if (lower == "0" || lower == "raster" || lower == "rasterization")
			mRenderPipelineIndex = RenderPipeline::Rasterization;
		else if (lower == "1" || lower == "rt" || lower == "raytracing")
			mRenderPipelineIndex = RenderPipeline::RayTracing;
		else if (lower == "2" || lower == "hybrid")
			mRenderPipelineIndex = RenderPipeline::Hybrid;
		else
		{
			EngineLog::AddLogUtf8(EngineLogLevel::Warning, "Usage: pipeline <raster|rt|hybrid|0|1|2>");
			return;
		}
		static const char* kNames[] = { "Rasterization", "RayTracing", "Hybrid" };
		EngineLog::AddLogUtf8(EngineLogLevel::Info, std::string("Render pipeline: ") + kNames[mRenderPipelineIndex]);
	});

	RegisterConsoleCommand("raster", "Switch raster pipeline: raster <tbfr|tbdr|cbdr|0|1|2>", [this](const std::string& args)
	{
		const std::string lower = ToLowerCopy(TrimCopy(args));
		if (lower == "0" || lower == "tbfr")
			mRasterRenderPipelineIndex = 0;
		else if (lower == "1" || lower == "tbdr")
			mRasterRenderPipelineIndex = 1;
		else if (lower == "2" || lower == "cbdr")
			mRasterRenderPipelineIndex = 2;
		else
		{
			EngineLog::AddLogUtf8(EngineLogLevel::Warning, "Usage: raster <tbfr|tbdr|cbdr|0|1|2>");
			return;
		}
		static const char* kNames[] = { "TBFR", "TBDR", "CBDR" };
		EngineLog::AddLogUtf8(EngineLogLevel::Info, std::string("Raster pipeline: ") + kNames[mRasterRenderPipelineIndex]);
	});

	RegisterConsoleCommand("profiler", "Control profiler sampling: profiler <pause|resume|toggle>", [](const std::string& args)
	{
		const std::string lower = ToLowerCopy(TrimCopy(args));
		if (lower == "pause")
			EngineProfiling::SetPaused(true);
		else if (lower == "resume")
			EngineProfiling::SetPaused(false);
		else
			EngineProfiling::TogglePaused();
		EngineLog::AddLogUtf8(EngineLogLevel::Info, std::string("Profiler ") + (EngineProfiling::IsPaused() ? "paused" : "running"));
	});

	RegisterConsoleCommand("panel", "Toggle editor panel: panel <left|right|bottom|overlay|demo>", [this](const std::string& args)
	{
		const std::string lower = ToLowerCopy(TrimCopy(args));
		if (lower == "left" || lower == "control")
			mShowControlPanel = !mShowControlPanel;
		else if (lower == "right" || lower == "textures" || lower == "rt")
			mShowRenderDebugWindow = !mShowRenderDebugWindow;
		else if (lower == "bottom" || lower == "console")
			mShowDebugWindow = !mShowDebugWindow;
		else if (lower == "overlay" || lower == "hud")
			mShowViewportOverlay = !mShowViewportOverlay;
		else if (lower == "demo")
			mShowDemoWindow = !mShowDemoWindow;
		else
			EngineLog::AddLogUtf8(EngineLogLevel::Warning, "Usage: panel <left|right|bottom|overlay|demo>");
	});

	RegisterConsoleCommand("resetlayout", "Reset all panel sizes and visibility to default", [this](const std::string&)
	{
		ResetLayout();
		EngineLog::AddLogUtf8(EngineLogLevel::Info, "Editor UI layout reset.");
	});
}

void EngineGUI::ExecuteConsoleCommand(const std::string& commandLine)
{
	const std::string trimmed = TrimCopy(commandLine);
	if (trimmed.empty())
		return;

	EngineLog::AddLogUtf8(EngineLogLevel::Info, "> " + trimmed);
	if (mCommandHistory.empty() || mCommandHistory.back() != trimmed)
	{
		mCommandHistory.push_back(trimmed);
		if (mCommandHistory.size() > 64)
			mCommandHistory.erase(mCommandHistory.begin());
	}
	mCommandHistoryPos = -1;

	size_t spacePos = trimmed.find(' ');
	std::string cmdName = ToLowerCopy(spacePos == std::string::npos ? trimmed : trimmed.substr(0, spacePos));
	std::string args = (spacePos == std::string::npos) ? "" : TrimCopy(trimmed.substr(spacePos + 1));

	for (const auto& cmd : mConsoleCommands)
	{
		if (cmd.Name == cmdName)
		{
			cmd.Handler(args);
			return;
		}
	}

	EngineLog::AddLogUtf8(EngineLogLevel::Warning, "Unknown command '" + cmdName + "'. Type 'help' for available commands.");
}

bool EngineGUI::WantCaptureMouse() const
{
	if (!ImGui::GetCurrentContext())
		return false;
	return ImGui::GetIO().WantCaptureMouse;
}

bool EngineGUI::WantCaptureKeyboard() const
{
	ImGuiContext* ctx = ImGui::GetCurrentContext();
	if (!ctx)
		return false;
	// Active widgets and open menus still own input even when navigation alone does not.
	return ctx->IO.WantCaptureKeyboard || ImGui::IsAnyItemActive() || ctx->OpenPopupStack.Size > 0;
}

D3D12_RECT EngineGUI::GetViewportRect() const
{
	return mViewportRect;
}

void EngineGUI::ResetLayout()
{
	mShowControlPanel = true;
	mShowRenderDebugWindow = true;
	mShowDebugWindow = true;
	mShowViewportOverlay = true;
	mLayoutInitialized = false;
	mThumbnailScale = 1.0f;
}

bool EngineGUI::CanDragTitleBar()
{
	ImGuiContext* ctx = ImGui::GetCurrentContext();
	if (!ctx)
		return true;
	if (ImGui::IsAnyItemHovered() || ImGui::IsAnyItemActive())
		return false;
	if (ctx->OpenPopupStack.Size > 0)
		return false;
	return true;
}

void EngineGUI::UpdateLayoutMetrics()
{
	const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	if (displaySize.x <= 0.0f || displaySize.y <= 0.0f)
		return;

	if (!mLayoutInitialized)
	{
		mLeftPanelWidth = std::clamp(displaySize.x * CLIENT_FROMLEFT, 250.0f, 420.0f);
		mRightPanelWidth = std::clamp(displaySize.x * CLIENT_FROMLEFT, 240.0f, 420.0f);
		mBottomPanelHeight = std::clamp(displaySize.y * (1.0f - CLIENT_HEIGHT), 160.0f, 320.0f);
		mLayoutInitialized = true;
	}

	const float maxSideWidth = (std::max)(220.0f, displaySize.x * 0.40f);
	mLeftPanelWidth = std::clamp(mLeftPanelWidth, 220.0f, maxSideWidth);
	mRightPanelWidth = std::clamp(mRightPanelWidth, 220.0f, maxSideWidth);

	const float maxBottomHeight = (std::max)(140.0f, (displaySize.y - MainMenuBarHeight) * 0.55f);
	mBottomPanelHeight = std::clamp(mBottomPanelHeight, 130.0f, maxBottomHeight);

	// Keep minimum unobstructed center viewport width
	const float minViewportWidth = 240.0f;
	if (mShowControlPanel && mShowRenderDebugWindow &&
		(mLeftPanelWidth + mRightPanelWidth + minViewportWidth > displaySize.x))
	{
		float available = (std::max)(440.0f, displaySize.x - minViewportWidth);
		float ratio = mLeftPanelWidth / (std::max)(1.0f, mLeftPanelWidth + mRightPanelWidth);
		mLeftPanelWidth = available * ratio;
		mRightPanelWidth = available - mLeftPanelWidth;
	}

	const float left = mShowControlPanel ? mLeftPanelWidth : 0.0f;
	const float right = mShowRenderDebugWindow ? (displaySize.x - mRightPanelWidth) : displaySize.x;
	const float top = MainMenuBarHeight;
	const float bottom = mShowDebugWindow ? (displaySize.y - mBottomPanelHeight) : displaySize.y;

	mViewportRect.left = static_cast<LONG>(left);
	mViewportRect.top = static_cast<LONG>(top);
	mViewportRect.right = static_cast<LONG>((std::max)(left + 1.0f, right));
	mViewportRect.bottom = static_cast<LONG>((std::max)(top + 1.0f, bottom));
}

void EngineGUI::BeginImGuiFrame(ID3D12GraphicsCommandList* d3dCommandList)
{
	ID3D12DescriptorHeap* descriptorHeaps[] = { mGUISrvDescriptorHeap.GetHeapPointer() };
	d3dCommandList->SetDescriptorHeaps(_countof(descriptorHeaps), descriptorHeaps);

	ImGui_ImplDX12_NewFrame();
	ImGui_ImplWin32_NewFrame();
	ImGui::NewFrame();

	g = ImGui::GetCurrentContext();
	UpdateLayoutMetrics();
}

void EngineGUI::EndImGuiFrame(ID3D12GraphicsCommandList* d3dCommandList)
{
	ImGui::Render();
	ImGui_ImplDX12_RenderDrawData(ImGui::GetDrawData(), d3dCommandList);
}

void EngineGUI::DrawUIFrame(ID3D12GraphicsCommandList* d3dCommandList, const EngineUIDrawCallbacks& callbacks)
{
	mRenderPassVisualizeEnabled = (mShowRenderDebugWindow || mTextureInspector.IsOpen);
	BeginImGuiFrame(d3dCommandList);

	DrawMainMenuBar(&mWindowMaxSize, gFullSreenMode);

	if (mShowControlPanel)
	{
		const float iconPanelHeight = GetIconPanelHeight();
		DrawEngineIcon(iconPanelHeight);
		DrawControlPanel(&callbacks);
	}

	if (mShowRenderDebugWindow)
	{
		DrawRenderDebugWindow();
	}

	if (mShowDebugWindow)
	{
		DrawBottomDebugWindow();
	}

	if (mShowViewportOverlay)
	{
		DrawViewportOverlay();
	}

	DrawLayoutSplitters();
	DrawTextureInspectorWindow();
	DrawRegisteredPanels();

	if (mShowDemoWindow)
	{
		ImGui::ShowDemoWindow(&mShowDemoWindow);
	}

	EndImGuiFrame(d3dCommandList);
}

void EngineGUI::BeginDraw(ID3D12GraphicsCommandList* d3dCommandList)
{
	mRenderPassVisualizeEnabled = (mShowRenderDebugWindow || mTextureInspector.IsOpen);
	BeginImGuiFrame(d3dCommandList);

	DrawMainMenuBar(&mWindowMaxSize, gFullSreenMode);

	if (mShowRenderDebugWindow)
	{
		DrawRenderDebugWindow();
	}

	if (mShowDebugWindow)
	{
		DrawBottomDebugWindow();
	}

	if (mShowViewportOverlay)
	{
		DrawViewportOverlay();
	}

	DrawLayoutSplitters();
	DrawTextureInspectorWindow();
	DrawRegisteredPanels();

	if (mShowDemoWindow)
	{
		ImGui::ShowDemoWindow(&mShowDemoWindow);
	}

	mLegacyControlPanelOpen = false;
	if (mShowControlPanel)
	{
		const float iconPanelHeight = GetIconPanelHeight();
		DrawEngineIcon(iconPanelHeight);

		const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
		const float panelHeight = (mShowDebugWindow ? (displaySize.y - mBottomPanelHeight) : displaySize.y) - iconPanelHeight;
		ImGui::SetNextWindowPos(ImVec2(0.0f, iconPanelHeight));
		ImGui::SetNextWindowSize(ImVec2(mLeftPanelWidth, (std::max)(100.0f, panelHeight)));
		ImGui::SetNextWindowBgAlpha(0.96f);
		ImGui::Begin("Control Panel", &isUIShow, ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
		mLegacyControlPanelOpen = true;
		DrawSceneControlsTab(nullptr);
	}
}

void EngineGUI::EndDraw(ID3D12GraphicsCommandList* d3dCommandList)
{
	if (mLegacyControlPanelOpen)
	{
		ImGui::End();
		mLegacyControlPanelOpen = false;
	}
	EndImGuiFrame(d3dCommandList);
}

void EngineGUI::ShutDown()
{
	ImGui_ImplDX12_Shutdown();
	ImGui_ImplWin32_Shutdown();
	ImGui::DestroyContext();
	g = nullptr;
}

void EngineGUI::SetWindowStyles()
{
	ImGuiStyle& style = ImGui::GetStyle();
	style.WindowRounding = 0.0f;
	style.ChildRounding = 3.0f;
	style.FrameRounding = 4.0f;
	style.PopupRounding = 4.0f;
	style.ScrollbarRounding = 5.0f;
	style.GrabRounding = 4.0f;
	style.TabRounding = 3.0f;

	style.WindowBorderSize = 1.0f;
	style.ChildBorderSize = 1.0f;
	style.PopupBorderSize = 1.0f;
	style.FrameBorderSize = 0.0f;
	style.TabBorderSize = 0.0f;

	style.WindowPadding = ImVec2(8.0f, 8.0f);
	style.FramePadding = ImVec2(6.0f, 4.0f);
	style.ItemSpacing = ImVec2(6.0f, 5.0f);
	style.ItemInnerSpacing = ImVec2(5.0f, 4.0f);
	style.IndentSpacing = 16.0f;
	style.ScrollbarSize = 12.0f;
	style.GrabMinSize = 10.0f;
	style.DisplaySafeAreaPadding = ImVec2(3.0f, 3.0f);

	// Calm matte charcoal-grey palette with understated slate-teal accents matching the classic editor theme
	ImVec4* colors = style.Colors;
	colors[ImGuiCol_Text]                   = ImVec4(0.82f, 0.82f, 0.82f, 1.00f);
	colors[ImGuiCol_TextDisabled]           = ImVec4(0.52f, 0.52f, 0.52f, 1.00f);
	colors[ImGuiCol_WindowBg]               = ImVec4(0.18f, 0.18f, 0.18f, 0.97f);
	colors[ImGuiCol_ChildBg]                = ImVec4(0.14f, 0.14f, 0.14f, 0.92f);
	colors[ImGuiCol_PopupBg]                = ImVec4(0.19f, 0.19f, 0.19f, 0.98f);
	colors[ImGuiCol_Border]                 = ImVec4(0.11f, 0.11f, 0.11f, 0.85f);
	colors[ImGuiCol_BorderShadow]           = ImVec4(0.00f, 0.00f, 0.00f, 0.00f);

	colors[ImGuiCol_FrameBg]                = ImVec4(0.24f, 0.24f, 0.24f, 0.90f);
	colors[ImGuiCol_FrameBgHovered]         = ImVec4(0.30f, 0.30f, 0.30f, 0.95f);
	colors[ImGuiCol_FrameBgActive]          = ImVec4(0.35f, 0.35f, 0.35f, 1.00f);

	colors[ImGuiCol_TitleBg]                = ImVec4(0.13f, 0.13f, 0.13f, 1.00f);
	colors[ImGuiCol_TitleBgActive]          = ImVec4(0.22f, 0.28f, 0.28f, 1.00f);
	colors[ImGuiCol_TitleBgCollapsed]       = ImVec4(0.15f, 0.15f, 0.15f, 0.75f);
	colors[ImGuiCol_MenuBarBg]              = ImVec4(0.13f, 0.13f, 0.13f, 1.00f);

	colors[ImGuiCol_ScrollbarBg]            = ImVec4(0.14f, 0.14f, 0.14f, 0.65f);
	colors[ImGuiCol_ScrollbarGrab]          = ImVec4(0.30f, 0.30f, 0.30f, 1.00f);
	colors[ImGuiCol_ScrollbarGrabHovered]   = ImVec4(0.38f, 0.38f, 0.38f, 1.00f);
	colors[ImGuiCol_ScrollbarGrabActive]    = ImVec4(0.45f, 0.45f, 0.45f, 1.00f);

	colors[ImGuiCol_CheckMark]              = ImVec4(0.58f, 0.69f, 0.69f, 1.00f);
	colors[ImGuiCol_SliderGrab]             = ImVec4(0.43f, 0.48f, 0.48f, 1.00f);
	colors[ImGuiCol_SliderGrabActive]       = ImVec4(0.54f, 0.63f, 0.63f, 1.00f);

	colors[ImGuiCol_Button]                 = ImVec4(0.24f, 0.24f, 0.24f, 0.92f);
	colors[ImGuiCol_ButtonHovered]          = ImVec4(0.31f, 0.35f, 0.35f, 1.00f);
	colors[ImGuiCol_ButtonActive]           = ImVec4(0.34f, 0.42f, 0.42f, 1.00f);

	colors[ImGuiCol_Header]                 = ImVec4(0.26f, 0.34f, 0.34f, 0.86f);
	colors[ImGuiCol_HeaderHovered]          = ImVec4(0.31f, 0.40f, 0.40f, 0.92f);
	colors[ImGuiCol_HeaderActive]           = ImVec4(0.35f, 0.45f, 0.45f, 1.00f);

	colors[ImGuiCol_Separator]              = ImVec4(0.27f, 0.27f, 0.27f, 0.75f);
	colors[ImGuiCol_SeparatorHovered]       = ImVec4(0.38f, 0.48f, 0.48f, 0.85f);
	colors[ImGuiCol_SeparatorActive]        = ImVec4(0.44f, 0.56f, 0.56f, 1.00f);

	colors[ImGuiCol_ResizeGrip]             = ImVec4(0.36f, 0.45f, 0.45f, 0.30f);
	colors[ImGuiCol_ResizeGripHovered]      = ImVec4(0.42f, 0.54f, 0.54f, 0.70f);
	colors[ImGuiCol_ResizeGripActive]       = ImVec4(0.48f, 0.62f, 0.62f, 0.95f);

	colors[ImGuiCol_Tab]                    = ImVec4(0.20f, 0.20f, 0.20f, 1.00f);
	colors[ImGuiCol_TabHovered]             = ImVec4(0.30f, 0.38f, 0.38f, 0.95f);
	colors[ImGuiCol_TabActive]              = ImVec4(0.26f, 0.34f, 0.34f, 1.00f);
	colors[ImGuiCol_TabUnfocused]           = ImVec4(0.17f, 0.17f, 0.17f, 1.00f);
	colors[ImGuiCol_TabUnfocusedActive]     = ImVec4(0.22f, 0.27f, 0.27f, 1.00f);

	colors[ImGuiCol_PlotLines]              = ImVec4(0.55f, 0.68f, 0.68f, 1.00f);
	colors[ImGuiCol_PlotLinesHovered]       = ImVec4(0.84f, 0.66f, 0.46f, 1.00f);
	colors[ImGuiCol_PlotHistogram]          = ImVec4(0.68f, 0.62f, 0.42f, 1.00f);
	colors[ImGuiCol_PlotHistogramHovered]   = ImVec4(0.78f, 0.70f, 0.48f, 1.00f);

	colors[ImGuiCol_TextSelectedBg]         = ImVec4(0.34f, 0.46f, 0.46f, 0.45f);
	colors[ImGuiCol_DragDropTarget]         = ImVec4(0.76f, 0.68f, 0.38f, 0.90f);
	colors[ImGuiCol_NavHighlight]           = ImVec4(0.46f, 0.58f, 0.58f, 1.00f);
	colors[ImGuiCol_NavWindowingHighlight]  = ImVec4(0.85f, 0.85f, 0.85f, 0.70f);
	colors[ImGuiCol_NavWindowingDimBg]      = ImVec4(0.80f, 0.80f, 0.80f, 0.20f);
	colors[ImGuiCol_ModalWindowDimBg]       = ImVec4(0.08f, 0.08f, 0.08f, 0.55f);
}

float EngineGUI::GetIconPanelHeight() const
{
	return std::clamp(mLeftPanelWidth * 0.48f, 118.0f, 152.0f);
}

void EngineGUI::DrawEngineIcon(float iconPanelHeight)
{
	ImGui::SetNextWindowPos(ImVec2(0.0f, 0.0f));
	ImGui::SetNextWindowSize(ImVec2(mLeftPanelWidth, iconPanelHeight));
	ImGui::SetNextWindowBgAlpha(0.98f);

	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.16f, 0.16f, 0.16f, 1.00f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	const ImGuiWindowFlags flags =
		ImGuiWindowFlags_NoTitleBar |
		ImGuiWindowFlags_NoResize |
		ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoScrollbar |
		ImGuiWindowFlags_NoScrollWithMouse |
		ImGuiWindowFlags_NoCollapse;

	if (ImGui::Begin("Engine Icon", &isUIShow, flags))
	{
		const float iconSize = (std::min)(iconPanelHeight * 0.78f, mLeftPanelWidth * 0.62f);
		const float offsetX = (mLeftPanelWidth - iconSize) * 0.5f;
		const float offsetY = (iconPanelHeight - iconSize) * 0.5f;
		ImGui::Image(
			(void*)(mEngineIconTexDescriptor.ptr),
			ImVec2(offsetX, offsetY),
			ImVec2(iconSize, iconSize),
			ImVec2(0.0f, 0.0f),
			ImVec2(1.0f, 1.0f),
			ImVec4(0.92f, 0.92f, 0.92f, 0.90f));

		if (ImGui::IsItemHovered())
		{
			ImGui::BeginTooltip();
			ImGui::TextUnformatted("GlareEngine Editor");
			ImGui::EndTooltip();
		}

		// Subtle bottom divider line
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		drawList->AddLine(
			ImVec2(0.0f, iconPanelHeight - 1.0f),
			ImVec2(mLeftPanelWidth, iconPanelHeight - 1.0f),
			ImGui::GetColorU32(ImVec4(0.30f, 0.30f, 0.30f, 0.95f)),
			1.0f);
	}
	ImGui::End();
	ImGui::PopStyleVar();
	ImGui::PopStyleColor();
}

void EngineGUI::DrawMainMenuBar(bool* IsMax, bool IsFullScreenMode)
{
	const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	const float menuStartX = mShowControlPanel ? mLeftPanelWidth : 0.0f;
	const float menuWidth = (std::max)(200.0f, displaySize.x - menuStartX);

	ImGui::SetNextWindowPos(ImVec2(menuStartX, 0.0f));
	ImGui::SetNextWindowSize(ImVec2(menuWidth, MainMenuBarHeight));
	ImGui::SetNextWindowBgAlpha(1.0f);

	const ImGuiWindowFlags barFlags =
		ImGuiWindowFlags_NoTitleBar |
		ImGuiWindowFlags_NoResize |
		ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoScrollbar |
		ImGuiWindowFlags_NoScrollWithMouse |
		ImGuiWindowFlags_NoCollapse |
		ImGuiWindowFlags_NoSavedSettings |
		ImGuiWindowFlags_NoBringToFrontOnFocus;

	ImGui::PushStyleColor(ImGuiCol_WindowBg, ImVec4(0.16f, 0.16f, 0.16f, 1.00f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(12.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

	if (ImGui::Begin("##TopMainMenuBar", nullptr, barFlags))
	{
		const ImVec2 winPos = ImGui::GetWindowPos();
		ImDrawList* drawList = ImGui::GetWindowDrawList();
		const float itemH = 38.0f;
		const float itemY = (MainMenuBarHeight - itemH) * 0.5f;

		// When left panel is hidden, display a compact app icon on the left edge of the top bar
		if (!mShowControlPanel)
		{
			const float miniIcon = 36.0f;
			ImGui::SetCursorPos(ImVec2(14.0f, (MainMenuBarHeight - miniIcon) * 0.5f));
			ImGui::Image(
				(void*)(mEngineIconTexDescriptor.ptr),
				ImVec2(0.0f, 0.0f),
				ImVec2(miniIcon, miniIcon),
				ImVec2(0.0f, 0.0f),
				ImVec2(1.0f, 1.0f),
				ImVec4(0.92f, 0.92f, 0.92f, 0.92f));
			ImGui::SameLine(0.0f, 12.0f);
		}
		else
		{
			ImGui::SetCursorPosX(16.0f);
		}

		// Engine title label
		ImGui::SetCursorPosY((MainMenuBarHeight - ImGui::GetTextLineHeight()) * 0.5f);
		ImGui::TextColored(ImVec4(0.90f, 0.91f, 0.91f, 1.00f), "GlareEngine");
		ImGui::SameLine(0.0f, 18.0f);

		// Clean menu buttons opening anchored dropdown popups
		ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.22f, 0.22f, 0.22f, 0.85f));
		ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.36f, 0.36f, 0.95f));
		ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.33f, 0.42f, 0.42f, 1.00f));
		ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.90f, 0.90f, 0.90f, 1.00f));

		ImGui::SetCursorPosY(itemY);
		if (ImGui::Button("View##TopMenu", ImVec2(72.0f, itemH)))
		{
			ImGui::OpenPopup("##ViewMenuPopup");
		}
		ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, MainMenuBarHeight));
		if (ImGui::BeginPopup("##ViewMenuPopup"))
		{
			ImGui::MenuItem("Control Panel (Left)", nullptr, &mShowControlPanel);
			ImGui::MenuItem("Render Targets (Right)", nullptr, &mShowRenderDebugWindow);
			ImGui::MenuItem("Console & Profiler (Bottom)", nullptr, &mShowDebugWindow);
			ImGui::MenuItem("Viewport HUD Overlay", nullptr, &mShowViewportOverlay);
			ImGui::Separator();
			if (!mCustomPanels.empty())
			{
				for (auto& panel : mCustomPanels)
				{
					ImGui::MenuItem(panel.Name.c_str(), nullptr, &panel.IsOpen);
				}
				ImGui::Separator();
			}
			ImGui::MenuItem("ImGui Demo Window", nullptr, &mShowDemoWindow);
			ImGui::Separator();
			if (ImGui::MenuItem("Reset Layout"))
			{
				ResetLayout();
			}
			ImGui::TextDisabled("Press F1 to toggle all UI");
			ImGui::EndPopup();
		}

		ImGui::SameLine(0.0f, 8.0f);
		ImGui::SetCursorPosY(itemY);
		if (ImGui::Button("Debug##TopMenu", ImVec2(78.0f, itemH)))
		{
			ImGui::OpenPopup("##DebugMenuPopup");
		}
		ImGui::SetNextWindowPos(ImVec2(ImGui::GetItemRectMin().x, MainMenuBarHeight));
		if (ImGui::BeginPopup("##DebugMenuPopup"))
		{
			ImGui::MenuItem("Wireframe Mode", nullptr, &mWireframe);
			bool paused = EngineProfiling::IsPaused();
			if (ImGui::MenuItem(paused ? "Resume Profiler" : "Pause Profiler"))
			{
				EngineProfiling::TogglePaused();
			}
			ImGui::Separator();
			if (ImGui::MenuItem("Clear Console Logs"))
			{
				EngineLog::ClearLogs();
			}
			if (ImGui::MenuItem("Save Logs to File"))
			{
				EngineLog::SaveLog();
				EngineLog::AddLogUtf8(EngineLogLevel::Info, "Saved logs to EngineLog.txt");
			}
			ImGui::EndPopup();
		}
		ImGui::PopStyleColor(4);

		float leftContentRightX = ImGui::GetItemRectMax().x - winPos.x;

		// Subtle vertical separator before quick toggle pills
		if (menuWidth > 720.0f)
		{
			ImGui::SameLine(0.0f, 12.0f);
			{
				ImVec2 p = ImGui::GetCursorScreenPos();
				drawList->AddLine(
					ImVec2(p.x, 11.0f),
					ImVec2(p.x, MainMenuBarHeight - 11.0f),
					ImGui::GetColorU32(ImVec4(0.32f, 0.32f, 0.32f, 0.90f)), 1.0f);
				ImGui::Dummy(ImVec2(10.0f, itemH));
			}

			auto drawTogglePill = [&](const char* label, bool& flag)
			{
				ImGui::SameLine(0.0f, 6.0f);
				ImGui::SetCursorPosY(itemY);
				const ImVec4 activeBg(0.28f, 0.37f, 0.37f, 0.98f);
				const ImVec4 inactiveBg(0.21f, 0.21f, 0.21f, 0.92f);
				ImGui::PushStyleColor(ImGuiCol_Button, flag ? activeBg : inactiveBg);
				ImGui::PushStyleColor(ImGuiCol_ButtonHovered, flag ? ImVec4(0.33f, 0.43f, 0.43f, 1.00f) : ImVec4(0.28f, 0.28f, 0.28f, 1.00f));
				ImGui::PushStyleColor(ImGuiCol_Text, flag ? ImVec4(0.92f, 0.93f, 0.93f, 1.00f) : ImVec4(0.66f, 0.66f, 0.66f, 1.00f));
				if (ImGui::Button(label, ImVec2(0.0f, itemH)))
				{
					flag = !flag;
				}
				leftContentRightX = ImGui::GetItemRectMax().x - winPos.x;
				ImGui::PopStyleColor(3);
			};

			drawTogglePill("Inspector", mShowControlPanel);
			drawTogglePill("Targets", mShowRenderDebugWindow);
			drawTogglePill("Console", mShowDebugWindow);
			drawTogglePill("Wireframe", mWireframe);
		}

		// Right-aligned live telemetry badge
		const ImGuiIO& io = ImGui::GetIO();
		const float fps = io.Framerate;
		const float frameMs = (fps > 0.001f) ? (1000.0f / fps) : 0.0f;
		const char* activeSceneName = (mSceneIndex >= 0 && mSceneIndex < static_cast<int>(mSceneNames.size()))
			? mSceneNames[mSceneIndex].c_str()
			: "None";

		char statusBuf[160];
		sprintf_s(statusBuf, "%.1f FPS  |  %.2f ms  |  %s", fps, frameMs, activeSceneName);
		const ImVec2 textSize = ImGui::CalcTextSize(statusBuf);
		const float pillPadX = 16.0f;
		const float pillW = textSize.x + pillPadX * 2.0f;
		const float controlsReserve = IsFullScreenMode ? 104.0f : 176.0f;
		const float pillX = menuWidth - controlsReserve - pillW - 14.0f;
		if (pillX > leftContentRightX + 18.0f)
		{
			drawList->AddRectFilled(
				ImVec2(winPos.x + pillX, itemY),
				ImVec2(winPos.x + pillX + pillW, itemY + itemH),
				ImGui::GetColorU32(ImVec4(0.21f, 0.21f, 0.21f, 1.00f)),
				4.0f);
			drawList->AddRect(
				ImVec2(winPos.x + pillX, itemY),
				ImVec2(winPos.x + pillX + pillW, itemY + itemH),
				ImGui::GetColorU32(ImVec4(0.32f, 0.32f, 0.32f, 0.90f)),
				4.0f);

			ImGui::SetCursorPos(ImVec2(pillX + pillPadX, (MainMenuBarHeight - textSize.y) * 0.5f));
			ImGui::TextColored(ImVec4(0.88f, 0.89f, 0.89f, 1.00f), "%s", statusBuf);
		}

		// Crisp high-contrast vector system window buttons (Minimize / Maximize / Close)
		if (!IsFullScreenMode)
		{
			const float btnW = 52.0f;
			const float btnH = 38.0f;
			const float btnY = (MainMenuBarHeight - btnH) * 0.5f;
			const float btnGap = 3.0f;
			const float startX = menuWidth - (btnW * 3.0f + btnGap * 2.0f) - 10.0f;
			const ImU32 glyphColor = ImGui::GetColorU32(ImVec4(0.90f, 0.90f, 0.90f, 1.00f));

			ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.20f, 0.20f, 0.20f, 0.55f));
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.30f, 0.34f, 0.34f, 0.95f));
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.35f, 0.42f, 0.42f, 1.00f));

			// Minimize
			ImGui::SetCursorPos(ImVec2(startX, btnY));
			if (ImGui::Button("##WinMin", ImVec2(btnW, btnH)))
			{
				SendMessage((HWND)io.ImeWindowHandle, WM_SYSCOMMAND, SC_MINIMIZE, NULL);
			}
			{
				ImVec2 bMin = ImGui::GetItemRectMin();
				ImVec2 bMax = ImGui::GetItemRectMax();
				float cx = (bMin.x + bMax.x) * 0.5f;
				float cy = (bMin.y + bMax.y) * 0.5f;
				drawList->AddLine(ImVec2(cx - 6.0f, cy + 1.0f), ImVec2(cx + 6.0f, cy + 1.0f), glyphColor, 1.8f);
			}

			// Maximize / Restore
			ImGui::SetCursorPos(ImVec2(startX + btnW + btnGap, btnY));
			if (ImGui::Button("##WinMax", ImVec2(btnW, btnH)))
			{
				*IsMax = !(*IsMax);
			}
			{
				ImVec2 bMin = ImGui::GetItemRectMin();
				ImVec2 bMax = ImGui::GetItemRectMax();
				float cx = (bMin.x + bMax.x) * 0.5f;
				float cy = (bMin.y + bMax.y) * 0.5f;
				if (*IsMax)
				{
					drawList->AddRect(ImVec2(cx - 4.0f, cy - 6.0f), ImVec2(cx + 6.0f, cy + 4.0f), glyphColor, 0.0f, 0, 1.5f);
					drawList->AddRectFilled(ImVec2(cx - 6.0f, cy - 3.0f), ImVec2(cx + 3.0f, cy + 6.0f), ImGui::GetColorU32(ImVec4(0.16f, 0.16f, 0.16f, 1.00f)));
					drawList->AddRect(ImVec2(cx - 6.0f, cy - 3.0f), ImVec2(cx + 3.0f, cy + 6.0f), glyphColor, 0.0f, 0, 1.5f);
				}
				else
				{
					drawList->AddRect(ImVec2(cx - 6.0f, cy - 5.0f), ImVec2(cx + 6.0f, cy + 5.0f), glyphColor, 0.0f, 0, 1.6f);
				}
			}

			// Close
			ImGui::PopStyleColor(2);
			ImGui::PushStyleColor(ImGuiCol_ButtonHovered, ImVec4(0.68f, 0.24f, 0.24f, 0.95f));
			ImGui::PushStyleColor(ImGuiCol_ButtonActive, ImVec4(0.78f, 0.28f, 0.28f, 1.00f));

			ImGui::SetCursorPos(ImVec2(startX + (btnW + btnGap) * 2.0f, btnY));
			if (ImGui::Button("##WinClose", ImVec2(btnW, btnH)))
			{
				SendMessage((HWND)io.ImeWindowHandle, WM_CLOSE, NULL, NULL);
			}
			{
				ImVec2 bMin = ImGui::GetItemRectMin();
				ImVec2 bMax = ImGui::GetItemRectMax();
				float cx = (bMin.x + bMax.x) * 0.5f;
				float cy = (bMin.y + bMax.y) * 0.5f;
				drawList->AddLine(ImVec2(cx - 5.5f, cy - 5.5f), ImVec2(cx + 5.5f, cy + 5.5f), glyphColor, 1.8f);
				drawList->AddLine(ImVec2(cx + 5.5f, cy - 5.5f), ImVec2(cx - 5.5f, cy + 5.5f), glyphColor, 1.8f);
			}
			ImGui::PopStyleColor(3);
		}
		else
		{
			ImGui::SetCursorPos(ImVec2(menuWidth - 84.0f, itemY));
			if (ImGui::Button("Close", ImVec2(72.0f, itemH)))
			{
				SendMessage((HWND)io.ImeWindowHandle, WM_CLOSE, NULL, NULL);
			}
		}

		// Crisp bottom border line across the top bar
		drawList->AddLine(
			ImVec2(winPos.x, MainMenuBarHeight - 1.0f),
			ImVec2(winPos.x + menuWidth, MainMenuBarHeight - 1.0f),
			ImGui::GetColorU32(ImVec4(0.30f, 0.30f, 0.30f, 0.95f)),
			1.0f);
	}
	ImGui::End();
	ImGui::PopStyleVar(3);
	ImGui::PopStyleColor();
}

void EngineGUI::DrawControlPanel(const EngineUIDrawCallbacks* callbacks)
{
	const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	const float iconPanelHeight = GetIconPanelHeight();
	const float panelHeight = (mShowDebugWindow ? (displaySize.y - mBottomPanelHeight) : displaySize.y) - iconPanelHeight;

	ImGui::SetNextWindowPos(ImVec2(0.0f, iconPanelHeight));
	ImGui::SetNextWindowSize(ImVec2(mLeftPanelWidth, (std::max)(100.0f, panelHeight)));
	ImGui::SetNextWindowBgAlpha(0.97f);

	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
	if (!ImGui::Begin("Control Panel", &isUIShow, flags))
	{
		ImGui::End();
		return;
	}

	if (ImGui::BeginTabBar("##ControlPanelTabs", ImGuiTabBarFlags_None))
	{
		if (ImGui::BeginTabItem("Scene"))
		{
			DrawSceneControlsTab(callbacks);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Render"))
		{
			DrawRenderingSystemsTab(callbacks);
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Vars"))
		{
			DrawEngineVarsTab();
			ImGui::EndTabItem();
		}

		ImGui::EndTabBar();
	}

	ImGui::End();
}

void EngineGUI::DrawSceneControlsTab(const EngineUIDrawCallbacks* callbacks)
{
	ImGui::PushItemWidth(-1.0f);

	ImGui::TextDisabled("Active Scene");
	if (!mSceneName.empty())
	{
		ImGui::Combo("##ChooseScene", &mSceneIndex, mSceneName.c_str());
	}

	ImGui::Spacing();
	ImGui::TextDisabled("Render Pipeline");
	const bool ocean = EngineGlobal::gCurrentScene && EngineGlobal::gCurrentScene->GetOcean();
	if (ocean)
		ImGui::TextUnformatted("Ocean (FFT / Forward)");
	else
		ImGui::Combo("##RenderPipeline", &mRenderPipelineIndex, "Rasterization\0RayTracing\0Hybrid\0");

	if (!ocean && (mRenderPipelineIndex == RenderPipeline::Rasterization ||
		mRenderPipelineIndex == RenderPipeline::Hybrid))
	{
		ImGui::TextDisabled("Rasterization Path");
		ImGui::Combo("##RasterPipeline", &mRasterRenderPipelineIndex, "TBFR\0TBDR\0CBDR\0");
	}

	ImGui::Spacing();
	ImGui::TextDisabled("Camera Move Speed");
	ImGui::SliderFloat("##CameraMoveSpeed", &CameraMoveSpeed, 0.0f, 10.0f, "%.2f");

	ImGui::PopItemWidth();

	ImGui::TextDisabled("Cam: (%.1f, %.1f, %.1f)", mCameraPosition.x, mCameraPosition.y, mCameraPosition.z);
	ImGui::Checkbox("Wireframe", &mWireframe);

	ImGui::Separator();

	if (ocean)
		ImGui::Checkbox("Sky", &show_sky);
	else if (mRenderPipelineIndex == RenderPipeline::Rasterization ||
		mRenderPipelineIndex == RenderPipeline::Hybrid)
	{
		if (ImGui::CollapsingHeader("Scene Visibility", ImGuiTreeNodeFlags_DefaultOpen))
		{
			ImGui::Checkbox("Shadow", &show_shadow);
			ImGui::SameLine(120.0f);
			ImGui::Checkbox("Model", &show_model);

			ImGui::Checkbox("Sky", &show_sky);
			ImGui::SameLine(120.0f);
			ImGui::Checkbox("Terrain", &show_HeightMapTerrain);

			ImGui::Checkbox("Grass", &show_Grass);
			ImGui::SameLine(120.0f);
			ImGui::Checkbox("Debug Mesh", &show_DebugMesh);
		}
	}

	if (callbacks && callbacks->DrawSceneObjects)
	{
		ImGui::Separator();
		callbacks->DrawSceneObjects();
	}
}

void EngineGUI::DrawRenderingSystemsTab(const EngineUIDrawCallbacks* callbacks)
{
	if (mRenderPipelineIndex == RenderPipeline::RayTracing &&
		!(EngineGlobal::gCurrentScene && EngineGlobal::gCurrentScene->GetOcean()))
	{
		ImGui::TextColored(ImVec4(0.66f, 0.76f, 0.76f, 1.0f), "RayTracing Pipeline Active");
		ImGui::TextWrapped("Rasterization lighting and post-processing controls are hidden while in pure RayTracing mode.");
		return;
	}

	if (callbacks && callbacks->DrawRenderingSystems)
	{
		callbacks->DrawRenderingSystems();
	}
	else
	{
		ImGui::TextDisabled("No rendering system callbacks registered.");
	}
}

void EngineGUI::DrawEngineVarsTab()
{
	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##VarFilter", "Filter engine vars...", mVarFilterBuffer, IM_ARRAYSIZE(mVarFilterBuffer));
	ImGui::Separator();

	const std::string filterLower = ToLowerCopy(mVarFilterBuffer);

	EngineAdjust::VariableVisitor visitor;
	visitor.BeginGroup = [&](const std::string& groupName) -> bool
	{
		ImGuiTreeNodeFlags flags = filterLower.empty() ? ImGuiTreeNodeFlags_None : ImGuiTreeNodeFlags_DefaultOpen;
		return ImGui::TreeNodeEx(groupName.c_str(), flags);
	};
	visitor.EndGroup = []()
	{
		ImGui::TreePop();
	};
	visitor.VisitVar = [&](const std::string& name, EngineVar* var)
	{
		if (!var || !ContainsCaseInsensitive(name, filterLower))
			return;

		ImGui::PushID(var);
		if (auto* boolVar = dynamic_cast<BoolVar*>(var))
		{
			ImGui::Checkbox(name.c_str(), &boolVar->GetValue());
		}
		else if (auto* expVar = dynamic_cast<ExpVar*>(var))
		{
			float val = static_cast<float>(*expVar);
			ImGui::SetNextItemWidth(110.0f);
			if (ImGui::DragFloat(name.c_str(), &val, 0.05f, 0.0001f, 100000.0f, "%.4g"))
			{
				if (val > 0.0f)
					*expVar = val;
			}
		}
		else if (auto* numVar = dynamic_cast<NumVar*>(var))
		{
			float minV = numVar->GetMinValue();
			float maxV = numVar->GetMaxValue();
			ImGui::SetNextItemWidth(110.0f);
			if (minV > -1e9f && maxV < 1e9f && maxV > minV)
			{
				ImGui::SliderFloat(name.c_str(), &numVar->GetValue(), minV, maxV);
			}
			else
			{
				ImGui::DragFloat(name.c_str(), &numVar->GetValue(), (std::max)(0.01f, numVar->GetStepSize()));
			}
		}
		else if (auto* intVar = dynamic_cast<IntVar*>(var))
		{
			int32_t minV = intVar->GetMinValue();
			int32_t maxV = intVar->GetMaxValue();
			ImGui::SetNextItemWidth(110.0f);
			if (maxV - minV <= 4096 && maxV > minV)
			{
				ImGui::SliderInt(name.c_str(), &intVar->GetValue(), minV, maxV);
			}
			else
			{
				ImGui::DragInt(name.c_str(), &intVar->GetValue(), static_cast<float>((std::max)(1, intVar->GetStepSize())), minV, maxV);
			}
		}
		else if (auto* enumVar = dynamic_cast<EnumVar*>(var))
		{
			if (enumVar->GetLabels() && enumVar->GetListLength() > 0)
			{
				ImGui::SetNextItemWidth(110.0f);
				ImGui::Combo(name.c_str(), &enumVar->GetValue(), enumVar->GetLabels(), enumVar->GetListLength());
			}
		}
		else if (auto* trigger = dynamic_cast<CallbackTrigger*>(var))
		{
			if (ImGui::Button(name.c_str()))
			{
				trigger->Bang();
			}
		}
		ImGui::PopID();
	};

	ImGui::BeginChild("##EngineVarsScroll", ImVec2(0.0f, 0.0f), false);
	EngineAdjust::TraverseVariables(visitor);
	ImGui::EndChild();
}

void EngineGUI::DrawRenderDebugWindow()
{
	const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	const float panelHeight = (mShowDebugWindow ? (displaySize.y - mBottomPanelHeight) : displaySize.y) - MainMenuBarHeight;

	ImGui::SetNextWindowPos(ImVec2(displaySize.x - mRightPanelWidth, MainMenuBarHeight));
	ImGui::SetNextWindowSize(ImVec2(mRightPanelWidth, (std::max)(100.0f, panelHeight)));
	ImGui::SetNextWindowBgAlpha(0.96f);

	const ImGuiWindowFlags windowFlags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoCollapse;
	if (!ImGui::Begin("Render Debug Window", nullptr, windowFlags))
	{
		ImGui::End();
		return;
	}

	// Header & filter toolbar
	ImGui::TextColored(ImVec4(0.72f, 0.78f, 0.78f, 1.0f), "Render Targets");
	ImGui::SameLine();
	if (ImGui::SmallButton("All+"))
		mForceTextureGroupExpand = 1;
	ImGui::SameLine();
	if (ImGui::SmallButton("All-"))
		mForceTextureGroupExpand = 0;

	ImGui::SetNextItemWidth(-1.0f);
	ImGui::InputTextWithHint("##RTFilter", "Filter render targets...", mTextureFilterBuffer, IM_ARRAYSIZE(mTextureFilterBuffer));
	ImGui::SetNextItemWidth(-1.0f);
	ImGui::SliderFloat("##RTThumbScale", &mThumbnailScale, 0.4f, 1.0f, "Preview Scale: %.2fx");
	ImGui::Separator();

	const std::string filterLower = ToLowerCopy(mTextureFilterBuffer);
	const float availWidth = (std::max)(64.0f, ImGui::GetContentRegionAvail().x - 10.0f);
	const float textureWidth = availWidth * mThumbnailScale;

	ImGui::BeginChild("##RenderTargetsScroll", ImVec2(0.0f, 0.0f), false);
	if (mRenderPassDebugGroups.empty())
	{
		ImGui::TextDisabled("No render targets registered this frame.");
	}
	else
	{
		for (const auto& group : mRenderPassDebugGroups)
		{
			bool groupMatches = ContainsCaseInsensitive(group.GroupName, filterLower);
			bool anyTextureMatches = groupMatches;
			if (!anyTextureMatches)
			{
				for (const auto& tex : group.Textures)
				{
					if (ContainsCaseInsensitive(tex.TextureName, filterLower))
					{
						anyTextureMatches = true;
						break;
					}
				}
			}
			if (!anyTextureMatches)
				continue;

			if (mForceTextureGroupExpand == 1)
				ImGui::SetNextItemOpen(true, ImGuiCond_Always);
			else if (mForceTextureGroupExpand == 0)
				ImGui::SetNextItemOpen(false, ImGuiCond_Always);

			if (ImGui::CollapsingHeader(group.GroupName.c_str(), ImGuiTreeNodeFlags_DefaultOpen))
			{
				ImGui::PushID(group.GroupName.c_str());
				for (size_t i = 0; i < group.Textures.size(); ++i)
				{
					const auto& tex = group.Textures[i];
					if (!groupMatches && !ContainsCaseInsensitive(tex.TextureName, filterLower))
						continue;

					ImGui::PushID(static_cast<int>(i));
					ImGui::TextUnformatted(tex.TextureName.c_str());
					ImGui::SameLine();
					ImGui::TextDisabled("%.0fx%.0f", tex.TextureWidth, tex.TextureHeight);

					const float textureHeight = (std::max)(24.0f, textureWidth * tex.Rate);
					const ImVec4 colorScale(
						tex.TextureColorScale.GetX(),
						tex.TextureColorScale.GetY(),
						tex.TextureColorScale.GetZ(),
						tex.TextureColorScale.GetW());

					ImGui::Image(
						(void*)(tex.TexDescriptor.ptr),
						ImVec2(0.0f, 0.0f),
						ImVec2(textureWidth, textureHeight),
						ImVec2(0.0f, 0.0f),
						ImVec2(1.0f, 1.0f),
						colorScale,
						ImVec4(0.28f, 0.30f, 0.30f, 0.90f));

					if (ImGui::IsItemHovered())
					{
						ImGui::SetMouseCursor(ImGuiMouseCursor_Hand);
						ImGui::BeginTooltip();
						ImGui::TextUnformatted(tex.TextureName.c_str());
						ImGui::TextDisabled("Group: %s | %.0f x %.0f | Click to inspect",
							group.GroupName.c_str(), tex.TextureWidth, tex.TextureHeight);
						ImGui::EndTooltip();
					}

					if (ImGui::IsItemClicked())
					{
						mTextureInspector.IsOpen = true;
						mTextureInspector.GroupName = group.GroupName;
						mTextureInspector.TextureName = tex.TextureName;
						mTextureInspector.Zoom = 1.0f;
						mTextureInspector.UseCustomScale = false;
						mTextureInspector.ColorScale[0] = tex.TextureColorScale.GetX();
						mTextureInspector.ColorScale[1] = tex.TextureColorScale.GetY();
						mTextureInspector.ColorScale[2] = tex.TextureColorScale.GetZ();
						mTextureInspector.ColorScale[3] = tex.TextureColorScale.GetW();
					}

					ImGui::Separator();
					ImGui::PopID();
				}
				ImGui::PopID();
			}
		}
	}
	mForceTextureGroupExpand = -1;
	ImGui::EndChild();
	ImGui::End();
}

void EngineGUI::DrawTextureInspectorWindow()
{
	if (!mTextureInspector.IsOpen)
		return;

	const RenderPassDebugInfo* activeTex = nullptr;
	for (const auto& group : mRenderPassDebugGroups)
	{
		if (group.GroupName != mTextureInspector.GroupName)
			continue;
		for (const auto& tex : group.Textures)
		{
			if (tex.TextureName == mTextureInspector.TextureName)
			{
				activeTex = &tex;
				break;
			}
		}
		if (activeTex)
			break;
	}

	const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	ImGui::SetNextWindowSize(ImVec2(displaySize.x * 0.55f, displaySize.y * 0.62f), ImGuiCond_FirstUseEver);
	ImGui::SetNextWindowPos(ImVec2(displaySize.x * 0.5f, displaySize.y * 0.45f), ImGuiCond_FirstUseEver, ImVec2(0.5f, 0.5f));

	if (ImGui::Begin("Render Target Inspector", &mTextureInspector.IsOpen))
	{
		if (!activeTex)
		{
			ImGui::TextDisabled("Texture '%s' (%s) is not active in the current frame.",
				mTextureInspector.TextureName.c_str(), mTextureInspector.GroupName.c_str());
		}
		else
		{
			ImGui::Text("%s  [%s]  (%.0f x %.0f)",
				activeTex->TextureName.c_str(),
				mTextureInspector.GroupName.c_str(),
				activeTex->TextureWidth,
				activeTex->TextureHeight);

			ImGui::SetNextItemWidth(160.0f);
			ImGui::SliderFloat("Zoom", &mTextureInspector.Zoom, 0.25f, 4.0f, "%.2fx");
			ImGui::SameLine();
			if (ImGui::Button("Fit"))
			{
				mTextureInspector.Zoom = 1.0f;
			}
			ImGui::SameLine();
			if (ImGui::Button("RGB"))
			{
				mTextureInspector.UseCustomScale = true;
				mTextureInspector.ColorScale[0] = 1.0f;
				mTextureInspector.ColorScale[1] = 1.0f;
				mTextureInspector.ColorScale[2] = 1.0f;
				mTextureInspector.ColorScale[3] = 1.0f;
			}
			ImGui::SameLine();
			if (ImGui::Button("R"))
			{
				mTextureInspector.UseCustomScale = true;
				mTextureInspector.ColorScale[0] = 1.0f;
				mTextureInspector.ColorScale[1] = 0.0f;
				mTextureInspector.ColorScale[2] = 0.0f;
				mTextureInspector.ColorScale[3] = 1.0f;
			}
			ImGui::SameLine();
			if (ImGui::Button("G"))
			{
				mTextureInspector.UseCustomScale = true;
				mTextureInspector.ColorScale[0] = 0.0f;
				mTextureInspector.ColorScale[1] = 1.0f;
				mTextureInspector.ColorScale[2] = 0.0f;
				mTextureInspector.ColorScale[3] = 1.0f;
			}
			ImGui::SameLine();
			if (ImGui::Button("B"))
			{
				mTextureInspector.UseCustomScale = true;
				mTextureInspector.ColorScale[0] = 0.0f;
				mTextureInspector.ColorScale[1] = 0.0f;
				mTextureInspector.ColorScale[2] = 1.0f;
				mTextureInspector.ColorScale[3] = 1.0f;
			}
			ImGui::SameLine();
			if (ImGui::Button("Reset Tint"))
			{
				mTextureInspector.UseCustomScale = false;
				mTextureInspector.ColorScale[0] = activeTex->TextureColorScale.GetX();
				mTextureInspector.ColorScale[1] = activeTex->TextureColorScale.GetY();
				mTextureInspector.ColorScale[2] = activeTex->TextureColorScale.GetZ();
				mTextureInspector.ColorScale[3] = activeTex->TextureColorScale.GetW();
			}

			ImGui::SetNextItemWidth(260.0f);
			if (ImGui::DragFloat4("Channel Scale", mTextureInspector.ColorScale, 0.05f, 0.0f, 10.0f))
			{
				mTextureInspector.UseCustomScale = true;
			}

			ImGui::Separator();

			const ImVec2 avail = ImGui::GetContentRegionAvail();
			float baseWidth = avail.x - 16.0f;
			float baseHeight = baseWidth * activeTex->Rate;
			if (baseHeight > avail.y - 16.0f && avail.y > 64.0f)
			{
				baseHeight = avail.y - 16.0f;
				baseWidth = baseHeight / (std::max)(0.001f, activeTex->Rate);
			}
			const ImVec2 previewSize(
				(std::max)(32.0f, baseWidth * mTextureInspector.Zoom),
				(std::max)(32.0f, baseHeight * mTextureInspector.Zoom));

			const ImVec4 tint = mTextureInspector.UseCustomScale
				? ImVec4(mTextureInspector.ColorScale[0], mTextureInspector.ColorScale[1], mTextureInspector.ColorScale[2], mTextureInspector.ColorScale[3])
				: ImVec4(activeTex->TextureColorScale.GetX(), activeTex->TextureColorScale.GetY(), activeTex->TextureColorScale.GetZ(), activeTex->TextureColorScale.GetW());

			ImGui::BeginChild("##InspectorImageCanvas", ImVec2(0.0f, 0.0f), true, ImGuiWindowFlags_HorizontalScrollbar);
			ImGui::Image(
				(void*)(activeTex->TexDescriptor.ptr),
				ImVec2(0.0f, 0.0f),
				previewSize,
				ImVec2(0.0f, 0.0f),
				ImVec2(1.0f, 1.0f),
				tint,
				ImVec4(0.32f, 0.38f, 0.38f, 1.0f));
			ImGui::EndChild();
		}
	}
	ImGui::End();
}

void EngineGUI::RefreshFilteredLogsIfNeeded()
{
	const uint64_t currentVersion = EngineLog::GetVersion();
	const std::string currentFilter = ToLowerCopy(mLogFilterBuffer);
	if (currentVersion == mCachedLogVersion && currentFilter == mCachedLogFilter)
		return;

	if (currentVersion != mCachedLogVersion)
	{
		EngineLog::GetLogEntriesSnapshot(mLogSnapshot);
		mCachedLogVersion = currentVersion;
	}
	mCachedLogFilter = currentFilter;

	mFilteredLogIndices.clear();
	mInfoLogCount = 0;
	mWarnLogCount = 0;
	mErrorLogCount = 0;

	for (size_t i = 0; i < mLogSnapshot.size(); ++i)
	{
		const auto& entry = mLogSnapshot[i];
		switch (entry.Level)
		{
		case EngineLogLevel::Info:    ++mInfoLogCount; break;
		case EngineLogLevel::Warning: ++mWarnLogCount; break;
		case EngineLogLevel::Error:   ++mErrorLogCount; break;
		}

		if (entry.Level == EngineLogLevel::Info && !mFilterShowInfo) continue;
		if (entry.Level == EngineLogLevel::Warning && !mFilterShowWarn) continue;
		if (entry.Level == EngineLogLevel::Error && !mFilterShowError) continue;

		if (!mCachedLogFilter.empty() && entry.LowercaseUtf8.find(mCachedLogFilter) == std::string::npos)
			continue;

		mFilteredLogIndices.push_back(i);
	}
}

int EngineGUI::ConsoleInputCallback(ImGuiInputTextCallbackData* data)
{
	EngineGUI* gui = static_cast<EngineGUI*>(data->UserData);
	if (!gui || data->EventFlag != ImGuiInputTextFlags_CallbackHistory)
		return 0;

	if (gui->mCommandHistory.empty())
		return 0;

	const int prevPos = gui->mCommandHistoryPos;
	if (data->EventKey == ImGuiKey_UpArrow)
	{
		if (gui->mCommandHistoryPos == -1)
			gui->mCommandHistoryPos = static_cast<int>(gui->mCommandHistory.size()) - 1;
		else if (gui->mCommandHistoryPos > 0)
			--gui->mCommandHistoryPos;
	}
	else if (data->EventKey == ImGuiKey_DownArrow)
	{
		if (gui->mCommandHistoryPos != -1)
		{
			++gui->mCommandHistoryPos;
			if (gui->mCommandHistoryPos >= static_cast<int>(gui->mCommandHistory.size()))
				gui->mCommandHistoryPos = -1;
		}
	}

	if (prevPos != gui->mCommandHistoryPos)
	{
		const char* historyStr = (gui->mCommandHistoryPos >= 0)
			? gui->mCommandHistory[gui->mCommandHistoryPos].c_str()
			: "";
		data->DeleteChars(0, data->BufTextLen);
		data->InsertChars(0, historyStr);
	}
	return 0;
}

void EngineGUI::DrawBottomDebugWindow()
{
	const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	ImGui::SetNextWindowPos(ImVec2(0.0f, displaySize.y - mBottomPanelHeight));
	ImGui::SetNextWindowSize(ImVec2(displaySize.x, mBottomPanelHeight));
	ImGui::SetNextWindowBgAlpha(0.96f);

	const ImGuiWindowFlags flags = ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove;
	if (!ImGui::Begin("Debug Window", &mShowDebugWindow, flags))
	{
		ImGui::End();
		return;
	}

	if (ImGui::BeginTabBar("##BottomDebugTabs"))
	{
		if (ImGui::BeginTabItem("Console"))
		{
			DrawConsoleTab();
			ImGui::EndTabItem();
		}

		if (ImGui::BeginTabItem("Profiler"))
		{
			DrawProfilerTab();
			ImGui::EndTabItem();
		}

		ImGui::EndTabBar();
	}

	ImGui::End();
}

void EngineGUI::DrawConsoleTab()
{
	// Toolbar
	if (ImGui::Button("Clear"))
	{
		EngineLog::ClearLogs();
	}
	ImGui::SameLine();
	if (ImGui::Button("Copy"))
	{
		RefreshFilteredLogsIfNeeded();
		std::string allLogs;
		for (size_t idx : mFilteredLogIndices)
		{
			allLogs += mLogSnapshot[idx].MessageUtf8;
			allLogs += '\n';
		}
		ImGui::SetClipboardText(allLogs.c_str());
	}
	ImGui::SameLine();
	if (ImGui::Button("Save"))
	{
		EngineLog::SaveLog();
		EngineLog::AddLogUtf8(EngineLogLevel::Info, "Saved logs to EngineLog.txt");
	}
	ImGui::SameLine();

	bool filterToggled = false;
	char labelBuf[32];
	sprintf_s(labelBuf, "Info (%d)", mInfoLogCount);
	filterToggled |= ImGui::Checkbox(labelBuf, &mFilterShowInfo);
	ImGui::SameLine();

	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.84f, 0.74f, 0.50f, 1.0f));
	sprintf_s(labelBuf, "Warn (%d)", mWarnLogCount);
	filterToggled |= ImGui::Checkbox(labelBuf, &mFilterShowWarn);
	ImGui::PopStyleColor();
	ImGui::SameLine();

	ImGui::PushStyleColor(ImGuiCol_Text, ImVec4(0.82f, 0.50f, 0.48f, 1.0f));
	sprintf_s(labelBuf, "Err (%d)", mErrorLogCount);
	filterToggled |= ImGui::Checkbox(labelBuf, &mFilterShowError);
	ImGui::PopStyleColor();
	ImGui::SameLine();

	if (filterToggled)
	{
		mCachedLogFilter = "\x01"; // force refresh
	}

	ImGui::Checkbox("Auto-scroll", &mAutoScrollConsole);
	ImGui::SameLine();

	ImGui::SetNextItemWidth(200.0f);
	ImGui::InputTextWithHint("##LogFilter", "Filter logs...", mLogFilterBuffer, IM_ARRAYSIZE(mLogFilterBuffer));
	ImGui::SameLine();
	ImGui::TextDisabled("|  Cam (%.1f, %.1f, %.1f)", mCameraPosition.x, mCameraPosition.y, mCameraPosition.z);

	ImGui::Separator();

	RefreshFilteredLogsIfNeeded();

	const float footerHeight = ImGui::GetStyle().ItemSpacing.y + ImGui::GetFrameHeightWithSpacing();
	ImGui::BeginChild("ScrollingRegion", ImVec2(0.0f, -footerHeight), false, ImGuiWindowFlags_HorizontalScrollbar);

	ImGuiListClipper clipper;
	clipper.Begin(static_cast<int>(mFilteredLogIndices.size()));
	while (clipper.Step())
	{
		for (int row = clipper.DisplayStart; row < clipper.DisplayEnd; ++row)
		{
			const auto& entry = mLogSnapshot[mFilteredLogIndices[row]];
			ImVec4 color(0.78f, 0.78f, 0.78f, 1.0f);
			const char* prefix = "[INFO] ";
			if (entry.Level == EngineLogLevel::Warning)
			{
				color = ImVec4(0.84f, 0.74f, 0.50f, 1.0f);
				prefix = "[WARN] ";
			}
			else if (entry.Level == EngineLogLevel::Error)
			{
				color = ImVec4(0.82f, 0.50f, 0.48f, 1.0f);
				prefix = "[ERR ] ";
			}

			ImGui::PushStyleColor(ImGuiCol_Text, color);
			ImGui::TextUnformatted(prefix);
			ImGui::SameLine(0.0f, 0.0f);
			ImGui::TextUnformatted(entry.MessageUtf8.c_str());
			ImGui::PopStyleColor();
		}
	}

	if (mScrollConsoleToBottom || (mAutoScrollConsole && mFilteredLogIndices.size() != mLastDisplayedLogCount))
	{
		ImGui::SetScrollHereY(1.0f);
		mScrollConsoleToBottom = false;
	}
	mLastDisplayedLogCount = mFilteredLogIndices.size();

	ImGui::EndChild();

	ImGui::Separator();
	bool reclaimFocus = false;
	ImGui::TextColored(ImVec4(0.64f, 0.74f, 0.74f, 1.0f), ">");
	ImGui::SameLine();
	ImGui::SetNextItemWidth((std::min)(480.0f, (std::max)(200.0f, ImGui::GetContentRegionAvail().x - 160.0f)));
	const ImGuiInputTextFlags inputFlags = ImGuiInputTextFlags_EnterReturnsTrue | ImGuiInputTextFlags_CallbackHistory;
	if (ImGui::InputTextWithHint("##ConsoleCommand", "Enter command (type 'help')...", mConsoleInputBuffer, IM_ARRAYSIZE(mConsoleInputBuffer), inputFlags, &EngineGUI::ConsoleInputCallback, this))
	{
		ExecuteConsoleCommand(mConsoleInputBuffer);
		mConsoleInputBuffer[0] = '\0';
		mScrollConsoleToBottom = true;
		reclaimFocus = true;
	}
	ImGui::SameLine();
	if (ImGui::Button("Run"))
	{
		ExecuteConsoleCommand(mConsoleInputBuffer);
		mConsoleInputBuffer[0] = '\0';
		mScrollConsoleToBottom = true;
		reclaimFocus = true;
	}
	ImGui::SameLine();
	ImGui::TextDisabled("Type 'help' for commands");

	if (reclaimFocus)
	{
		ImGui::SetKeyboardFocusHere(-1);
	}
}

void EngineGUI::DrawProfilerTab()
{
	EngineProfiling::ProfilingSnapshot snap = EngineProfiling::GetSnapshot();

	if (ImGui::Button(snap.Paused ? "Resume" : "Pause"))
	{
		EngineProfiling::TogglePaused();
	}
	ImGui::SameLine();
	const float avgFps = (snap.FrameTimeAvgMs > 0.001f) ? (1000.0f / snap.FrameTimeAvgMs) : ImGui::GetIO().Framerate;
	ImGui::Text("Frame: %.2f ms (Avg %.2f | Min %.2f | Max %.2f)  |  %.1f FPS  |  CPU: %.2f ms  |  GPU: %.2f ms",
		snap.FrameTimeLastMs,
		snap.FrameTimeAvgMs,
		snap.FrameTimeMinMs,
		snap.FrameTimeMaxMs,
		avgFps,
		snap.TotalCpuMs,
		snap.TotalGpuMs);

	// Frame time sparkline
	const float graphWidth = (std::max)(160.0f, ImGui::GetContentRegionAvail().x);
	if (!snap.FrameTimeHistoryMs.empty())
	{
		float maxScale = (std::max)(33.3f, snap.FrameTimeMaxMs * 1.15f);
		char overlay[64];
		sprintf_s(overlay, "Frame Time (ms)  |  Last: %.2f ms  Avg: %.2f ms", snap.FrameTimeLastMs, snap.FrameTimeAvgMs);
		ImGui::PlotLines(
			"##FrameTimeGraph",
			snap.FrameTimeHistoryMs.data(),
			static_cast<int>(snap.FrameTimeHistoryMs.size()),
			0,
			overlay,
			0.0f,
			maxScale,
			ImVec2(graphWidth, 54.0f));
	}

	ImGui::Separator();

	// Hierarchical CPU/GPU timing table
	ImGui::BeginChild("##ProfilerTreeRegion", ImVec2(0.0f, 0.0f), false);
	if (snap.Roots.empty())
	{
		ImGui::TextDisabled("No profiling scopes recorded yet.");
	}
	else
	{
		ImGui::Columns(5, "##ProfilerColumns", true);
		const float totalW = (std::max)(360.0f, ImGui::GetWindowWidth());
		const float numColW = 90.0f;
		ImGui::SetColumnWidth(0, (std::max)(140.0f, totalW - numColW * 4.0f));
		ImGui::SetColumnWidth(1, numColW);
		ImGui::SetColumnWidth(2, numColW);
		ImGui::SetColumnWidth(3, numColW);
		ImGui::SetColumnWidth(4, numColW);

		ImGui::TextDisabled("Scope"); ImGui::NextColumn();
		ImGui::TextDisabled("CPU Last (ms)"); ImGui::NextColumn();
		ImGui::TextDisabled("CPU Avg (ms)"); ImGui::NextColumn();
		ImGui::TextDisabled("GPU Last (ms)"); ImGui::NextColumn();
		ImGui::TextDisabled("GPU Avg (ms)"); ImGui::NextColumn();
		ImGui::Separator();

		for (const auto& root : snap.Roots)
		{
			DrawProfilerNodeRecursive(root, 0);
		}
		ImGui::Columns(1);
	}
	ImGui::EndChild();
}

void EngineGUI::DrawViewportOverlay()
{
	const float posX = static_cast<float>(mViewportRect.left) + 10.0f;
	const float posY = static_cast<float>(mViewportRect.top) + 10.0f;

	ImGui::SetNextWindowPos(ImVec2(posX, posY), ImGuiCond_Always);
	ImGui::SetNextWindowBgAlpha(0.68f);

	const ImGuiWindowFlags flags =
		ImGuiWindowFlags_NoTitleBar |
		ImGuiWindowFlags_NoResize |
		ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_AlwaysAutoResize |
		ImGuiWindowFlags_NoSavedSettings |
		ImGuiWindowFlags_NoFocusOnAppearing;

	ImGui::PushStyleVar(ImGuiStyleVar_WindowRounding, 5.0f);
	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(8.0f, 5.0f));
	if (ImGui::Begin("##ViewportHUD", nullptr, flags))
	{
		const ImGuiIO& io = ImGui::GetIO();
		const float fps = io.Framerate;
		const float ms = (fps > 0.001f) ? (1000.0f / fps) : 0.0f;
		ImGui::TextColored(GetTimingColor(ms), "%.1f FPS", fps);
		ImGui::SameLine();
		ImGui::TextDisabled("(%.2f ms)", ms);
		ImGui::SameLine();
		ImGui::Checkbox("Wireframe", &mWireframe);
	}
	ImGui::End();
	ImGui::PopStyleVar(2);
}

void EngineGUI::DrawLayoutSplitters()
{
	const ImVec2 displaySize = ImGui::GetIO().DisplaySize;
	const float centerHeight = (mShowDebugWindow ? (displaySize.y - mBottomPanelHeight) : displaySize.y) - MainMenuBarHeight;
	const float thickness = 6.0f;

	const ImGuiWindowFlags splitterWindowFlags =
		ImGuiWindowFlags_NoTitleBar |
		ImGuiWindowFlags_NoResize |
		ImGuiWindowFlags_NoMove |
		ImGuiWindowFlags_NoScrollbar |
		ImGuiWindowFlags_NoScrollWithMouse |
		ImGuiWindowFlags_NoCollapse |
		ImGuiWindowFlags_NoBackground |
		ImGuiWindowFlags_NoSavedSettings |
		ImGuiWindowFlags_NoFocusOnAppearing |
		ImGuiWindowFlags_NoBringToFrontOnFocus;

	ImGui::PushStyleVar(ImGuiStyleVar_WindowPadding, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowMinSize, ImVec2(0.0f, 0.0f));
	ImGui::PushStyleVar(ImGuiStyleVar_WindowBorderSize, 0.0f);

	const float leftSidebarHeight = mShowDebugWindow ? (displaySize.y - mBottomPanelHeight) : displaySize.y;
	if (mShowControlPanel && leftSidebarHeight > 20.0f)
	{
		ImGui::SetNextWindowPos(ImVec2(mLeftPanelWidth - thickness * 0.5f, 0.0f));
		ImGui::SetNextWindowSize(ImVec2(thickness, leftSidebarHeight));
		if (ImGui::Begin("##LeftSplitterWin", nullptr, splitterWindowFlags))
		{
			ImGui::InvisibleButton("##LeftSplitterBtn", ImVec2(thickness, leftSidebarHeight));
			const bool hovered = ImGui::IsItemHovered();
			const bool active = ImGui::IsItemActive();
			if (hovered || active)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
				ImU32 lineCol = ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered);
				ImGui::GetWindowDrawList()->AddLine(
					ImVec2(mLeftPanelWidth, 0.0f),
					ImVec2(mLeftPanelWidth, leftSidebarHeight),
					lineCol, 2.0f);
			}
			if (active)
			{
				mLeftPanelWidth += ImGui::GetIO().MouseDelta.x;
			}
		}
		ImGui::End();
	}

	if (mShowRenderDebugWindow && centerHeight > 20.0f)
	{
		const float splitX = displaySize.x - mRightPanelWidth;
		ImGui::SetNextWindowPos(ImVec2(splitX - thickness * 0.5f, MainMenuBarHeight));
		ImGui::SetNextWindowSize(ImVec2(thickness, centerHeight));
		if (ImGui::Begin("##RightSplitterWin", nullptr, splitterWindowFlags))
		{
			ImGui::InvisibleButton("##RightSplitterBtn", ImVec2(thickness, centerHeight));
			const bool hovered = ImGui::IsItemHovered();
			const bool active = ImGui::IsItemActive();
			if (hovered || active)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeEW);
				ImU32 lineCol = ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered);
				ImGui::GetWindowDrawList()->AddLine(
					ImVec2(splitX, MainMenuBarHeight),
					ImVec2(splitX, MainMenuBarHeight + centerHeight),
					lineCol, 2.0f);
			}
			if (active)
			{
				mRightPanelWidth -= ImGui::GetIO().MouseDelta.x;
			}
		}
		ImGui::End();
	}

	if (mShowDebugWindow && displaySize.x > 20.0f)
	{
		const float splitY = displaySize.y - mBottomPanelHeight;
		ImGui::SetNextWindowPos(ImVec2(0.0f, splitY - thickness * 0.5f));
		ImGui::SetNextWindowSize(ImVec2(displaySize.x, thickness));
		if (ImGui::Begin("##BottomSplitterWin", nullptr, splitterWindowFlags))
		{
			ImGui::InvisibleButton("##BottomSplitterBtn", ImVec2(displaySize.x, thickness));
			const bool hovered = ImGui::IsItemHovered();
			const bool active = ImGui::IsItemActive();
			if (hovered || active)
			{
				ImGui::SetMouseCursor(ImGuiMouseCursor_ResizeNS);
				ImU32 lineCol = ImGui::GetColorU32(active ? ImGuiCol_SeparatorActive : ImGuiCol_SeparatorHovered);
				ImGui::GetWindowDrawList()->AddLine(
					ImVec2(0.0f, splitY),
					ImVec2(displaySize.x, splitY),
					lineCol, 2.0f);
			}
			if (active)
			{
				mBottomPanelHeight -= ImGui::GetIO().MouseDelta.y;
			}
		}
		ImGui::End();
	}

	ImGui::PopStyleVar(3);
}

void EngineGUI::DrawRegisteredPanels()
{
	for (auto& panel : mCustomPanels)
	{
		if (!panel.IsOpen || !panel.DrawCallback)
			continue;

		ImGui::SetNextWindowSize(ImVec2(360.0f, 280.0f), ImGuiCond_FirstUseEver);
		if (ImGui::Begin(panel.Name.c_str(), &panel.IsOpen))
		{
			panel.DrawCallback();
		}
		ImGui::End();
	}
}
