#pragma once
// GUI
#include "imgui.h"
#include "imgui_impl_win32.h"
#include "imgui_impl_dx12.h"
#include <imgui_internal.h>
#include "Engine/EngineUtility.h"
#include "Engine/EngineLog.h"
#include "Graphics/DescriptorHeap.h"
#include <functional>
#include <string>
#include <vector>
#include <unordered_map>

#define MainMenuBarHeight				60.0f

#define CLIENT_FROMLEFT					0.166667f

#define CLIENT_HEIGHT					0.75f

// Ring-buffered SRV descriptor heap capacity:
// 5 fixed system descriptors (font + 4 icons) + 3 frames in flight * 83 dynamic visualize descriptors
#define UI_DESCRIPTOR_HEAP_SIZE			256

extern bool gFullSreenMode;

struct RenderPassDebugInfo
{
	string							TextureName;
	float							Rate;
	float							TextureWidth;
	float							TextureHeight;
	Vector4							TextureColorScale;
	CD3DX12_GPU_DESCRIPTOR_HANDLE	TexDescriptor;
};

struct RenderPassDebugGroup
{
	string							GroupName;
	vector<RenderPassDebugInfo>		Textures;
};

struct EngineUIDrawCallbacks
{
	std::function<void()> DrawSceneObjects;
	std::function<void()> DrawRenderingSystems;
};

class EngineGUI
{
public:
	EngineGUI(ID3D12GraphicsCommandList* d3dCommandList);
	~EngineGUI();

public:
	// Structured frame entry point (preferred)
	void DrawUIFrame(ID3D12GraphicsCommandList* d3dCommandList, const EngineUIDrawCallbacks& callbacks);

	// Legacy begin/end entry points (maintained for compatibility)
	void BeginDraw(ID3D12GraphicsCommandList* d3dCommandList);
	void EndDraw(ID3D12GraphicsCommandList* d3dCommandList);
	void ShutDown();

	// Extensibility: custom debug windows & console commands
	void RegisterPanel(const std::string& name, std::function<void()> drawCallback, bool defaultOpen = false);
	void UnregisterPanel(const std::string& name);
	void RegisterConsoleCommand(const std::string& name, const std::string& description, std::function<void(const std::string& args)> handler);
	void ExecuteConsoleCommand(const std::string& commandLine);

	// Input & viewport helpers
	bool		WantCaptureMouse() const;
	bool		WantCaptureKeyboard() const;
	D3D12_RECT	GetViewportRect() const;
	void		ResetLayout();
	static bool	CanDragTitleBar();

	// Scene / render state accessors
	bool	IsShowShadow() const { return show_shadow; }
	bool	IsShowModel() const { return show_model; }
	bool	IsShowWater() const { return show_water; }
	bool	IsShowSky() const { return show_sky; }
	void	SetShowSky(bool val) { show_sky = val; }
	bool	IsShowFog() const { return FogEnabled; }
	bool	IsShowTerrain() const { return show_HeightMapTerrain; }
	bool	IsShowDebugMesh() const { return show_DebugMesh; }
	float	GetCameraModeSpeed() const { return CameraMoveSpeed; }
	void	SetCameraMoveSpeed(float speed) { CameraMoveSpeed = (speed < 0.0f) ? 0.0f : (speed > 20.0f ? 20.0f : speed); }
	float	GetFogStart() const { return FogStart; }
	float	GetFogRange() const { return FogRange; }
	bool	IsShowGrass() const { return show_Grass; }

	float	GetGrassMinWind() const { return GrassMinWind; }
	float	GetGrassMaxWind() const { return GrassMaxWind; }
	int		GetSceneIndex() const { return mSceneIndex; }
	void	SetSceneIndex(int index);
	int		GetRasterRenderPipelineIndex() const { return mRasterRenderPipelineIndex; }
	int		GetRenderPipelineIndex() const { return mRenderPipelineIndex; }
	void	SetRenderPipelineIndex(int NewRenderPipelineIndex) { mRasterRenderPipelineIndex = NewRenderPipelineIndex; }

	XMFLOAT2 GetEngineLogoSize();

	void	SetCameraPosition(const XMFLOAT3& position) { mCameraPosition = position; }
	void	SetScenes(vector<Scene*> scene);

	XMFLOAT3 GetGrassColor() const { return XMFLOAT3(mGrassColor); }
	float	GetPerGrassHeight() const { return mPerGrassHeight; }
	float	GetPerGrassWidth() const { return mPerGrassWidth; }
	bool	IsGrassRandom() const { return mIsGrassRandom; }
	float	GetWaterTransparent() const { return mWaterTransparent; }

	bool	IsWireframe() const { return mWireframe; }
	void	SetWireframe(bool wireframe) { mWireframe = wireframe; }

	static bool mWindowMaxSize;

	static bool IsRenderPassVisualizeEnabled() { return mRenderPassVisualizeEnabled; }
	static void SetRenderPassVisualizeEnabled(bool enabled) { mRenderPassVisualizeEnabled = enabled; }
	static void AddRenderPassVisualizeTexture(string FeatureGroup, string TextureName, float TextureHeight, float TextureWidth, D3D12_CPU_DESCRIPTOR_HANDLE TexDescriptor, Vector4 ColorScale = Vector4(1.0f, 1.0f, 1.0f, 1.0f));
	static void ClearRenderPassVisualizeTexture();

private:
	struct CustomPanel
	{
		std::string Name;
		std::function<void()> DrawCallback;
		bool IsOpen = false;
	};

	struct ConsoleCommand
	{
		std::string Name;
		std::string Description;
		std::function<void(const std::string& args)> Handler;
	};

	struct TextureInspectorState
	{
		bool IsOpen = false;
		std::string GroupName;
		std::string TextureName;
		float Zoom = 1.0f;
		float ColorScale[4] = { 1.0f, 1.0f, 1.0f, 1.0f };
		bool UseCustomScale = false;
	};

	void InitGUI();
	void RegisterBuiltInCommands();
	void CreateUIDescriptorHeap(ID3D12GraphicsCommandList* d3dCommandList);
	void SetWindowStyles();
	void UpdateLayoutMetrics();

	void BeginImGuiFrame(ID3D12GraphicsCommandList* d3dCommandList);
	void EndImGuiFrame(ID3D12GraphicsCommandList* d3dCommandList);

	void DrawMainMenuBar(bool* IsMax, bool IsFullScreenMode);
	void DrawEngineIcon(float iconPanelHeight);
	float GetIconPanelHeight() const;
	void DrawControlPanel(const EngineUIDrawCallbacks* callbacks);
	void DrawSceneControlsTab(const EngineUIDrawCallbacks* callbacks);
	void DrawRenderingSystemsTab(const EngineUIDrawCallbacks* callbacks);
	void DrawEngineVarsTab();
	void DrawRenderDebugWindow();
	void DrawTextureInspectorWindow();
	void DrawBottomDebugWindow();
	void DrawConsoleTab();
	void DrawProfilerTab();
	void DrawViewportOverlay();
	void DrawLayoutSplitters();
	void DrawRegisteredPanels();

	void RefreshFilteredLogsIfNeeded();
	static int ConsoleInputCallback(ImGuiInputTextCallbackData* data);

private:
	// Panel visibility & layout
	bool	mShowControlPanel		= true;
	bool	mShowRenderDebugWindow	= true;
	bool	mShowDebugWindow		= true;
	bool	mShowViewportOverlay	= true;
	bool	mShowDemoWindow			= false;

	bool	mLayoutInitialized		= false;
	float	mLeftPanelWidth			= 300.0f;
	float	mRightPanelWidth		= 300.0f;
	float	mBottomPanelHeight		= 220.0f;
	D3D12_RECT mViewportRect		= { 0, 0, 1, 1 };

	bool	mLegacyControlPanelOpen	= false;

	// Scene / render toggles
	bool	show_shadow				= true;
	bool	show_model				= true;
	bool	show_water				= false;
	bool	show_sky				= false;
	bool	show_HeightMapTerrain	= true;
	bool	show_DebugMesh			= true;
	bool	show_Grass				= false;
	float	CameraMoveSpeed			= 1.0f;

	bool	FogEnabled				= false;
	float	FogStart				= 300.0f;
	float	FogRange				= 600.0f;

	float	GrassMinWind			= 0.5f;
	float	GrassMaxWind			= 2.5f;

	float	mPerGrassHeight			= 10.0f;
	float	mPerGrassWidth			= 0.5f;
	bool	mIsGrassRandom			= true;
	float	mWaterTransparent		= 100.0f;

	bool	mWireframe				= false;

	int		mSceneIndex				= 5;
	int		mRenderPipelineIndex	= 0;
	int		mRasterRenderPipelineIndex = 1;
	string	mSceneName;
	vector<string> mSceneNames;

	float	mGrassColor[3]			= { 0.39f, 0.196f, 0.0f };
	XMFLOAT3 mCameraPosition		= { 0.0f, 0.0f, 0.0f };

	// Console state
	char	mLogFilterBuffer[256]	= {};
	char	mConsoleInputBuffer[256] = {};
	string	mCachedLogFilter;
	uint64_t mCachedLogVersion		= UINT64_MAX;
	bool	mFilterShowInfo			= true;
	bool	mFilterShowWarn			= true;
	bool	mFilterShowError		= true;
	bool	mAutoScrollConsole		= true;
	bool	mScrollConsoleToBottom	= false;
	size_t	mLastDisplayedLogCount	= 0;
	int		mInfoLogCount			= 0;
	int		mWarnLogCount			= 0;
	int		mErrorLogCount			= 0;
	vector<EngineLogEntry> mLogSnapshot;
	vector<size_t> mFilteredLogIndices;
	vector<string> mCommandHistory;
	int		mCommandHistoryPos		= -1;

	// Render Target Viewer & EngineVar filter state
	char	mTextureFilterBuffer[128] = {};
	char	mVarFilterBuffer[128]	= {};
	float	mThumbnailScale			= 1.0f;
	int		mForceTextureGroupExpand = -1; // -1: none, 0: collapse all, 1: expand all
	TextureInspectorState mTextureInspector;

	// Registries
	vector<CustomPanel> mCustomPanels;
	vector<ConsoleCommand> mConsoleCommands;

private:
	static DescriptorHeap	mGUISrvDescriptorHeap;
	static UINT				mCurrentDescriptorOffset;
	static UINT				mUISystemDescriptorOffset;
	static UINT				mDescriptorFrameSlot;
	static UINT				mPerFrameDescriptorCapacity;
	static UINT				mCurrentFrameDescriptorEnd;
	static bool				mDescriptorOverflowWarned;
	static bool				mRenderPassVisualizeEnabled;

	CD3DX12_GPU_DESCRIPTOR_HANDLE mEngineIconTexDescriptor = {};
	CD3DX12_GPU_DESCRIPTOR_HANDLE mEngineMaxTexDescriptor = {};
	CD3DX12_GPU_DESCRIPTOR_HANDLE mEngineMinTexDescriptor = {};
	CD3DX12_GPU_DESCRIPTOR_HANDLE mEngineCloseTexDescriptor = {};

	static vector<RenderPassDebugGroup> mRenderPassDebugGroups;
	static unordered_map<string, size_t> mRenderPassGroupIndex;

	ImGuiContext* g = nullptr;
	bool isUIShow = true;
};
