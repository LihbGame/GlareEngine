#include <atomic>
#include "Engine/EngineUtility.h"
#include "Engine/GameCore.h"
#include "Graphics/GraphicsCore.h"
#include "Graphics/CommandContext.h"
#include "Graphics/TextureManager.h"
#include "Misc/ConstantBuffer.h"
#include "Engine/EngineInput.h"
#include "Graphics/BufferManager.h"
#include "Graphics/Display.h"
#include "Graphics/SamplerManager.h"
#include "EngineGUI.h"
#include "Engine/EngineLog.h"
#include "resource.h"

#include "Engine/Camera.h"
#include "Animation/ModelLoader.h"
#include "Engine/SceneManager.h"
#include "Sky/Sky.h"
#include "Shadow/ShadowMap.h"
#include "Terrain/Terrain.h"
#include "Ocean/Ocean.h"
#include "Terrain/ProceduralTerrain.h"
#include "Grass/ProceduralGrass.h"
#include "Graphics/Render.h"
#include "Model/Model.h"
#include "Model/glTFModelLoader.h"
#include "InstanceModel/glTFInstanceModel.h"
#include "Misc/LightManager.h"
#include "PostProcessing/PostProcessing.h"
#include "PostProcessing/TemporalAA.h"
#include "Engine/Tools/RuntimePSOManager.h"
#include "GI/PRTManager.h"

//lib
#pragma comment(lib, "dxgi.lib")
#pragma comment(lib, "comsuppw.lib")
#pragma comment(lib, "d3dcompiler.lib")
#pragma comment(lib, "D3D12.lib")
#pragma comment(lib, "dxguid.lib")

using namespace GlareEngine;
using namespace GlareEngine::GameCore;
using namespace GlareEngine::EngineInput;
using namespace GlareEngine::Render;


class App :public GameApp
{
public:
	virtual ~App() {}

	//This function can be used to initialize application state and will run after allocating the necessary hardware resources.
	//Some state that does not depend on these resources should still be initialized in the constructor, such as pointers and flags.
	virtual void Startup(void);// = 0;
	virtual void Cleanup(void);// = 0;

	//Decide if you want to exit the app. By default, the application continues to run until the "ESC" key is pressed.
	//virtual bool IsDone(void);

	//The update method will be called once per frame. Both state updates and scene rendering should be handled using this method.
	virtual void Update(float DeltaTime);

	//rendering pass
	virtual void RenderScene(void);// = 0;

	virtual void RenderUI();

	virtual void OnResize(uint32_t width, uint32_t height);

	//Msg 
	virtual LRESULT MsgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam);

public:
	void UpdateSceneState(float DeltaTime);

	void UpdateWindow(float DeltaTime);

	void UpdateCamera(float DeltaTime);

	void InitializeScene(ID3D12GraphicsCommandList* CommandList, GraphicsContext& InitializeContext);

	void CreateModelInstance(ID3D12GraphicsCommandList* CommandList, string ModelName, int Num_X, int Num_Y,float offset, bool RotX = false);

	void CreateSimpleModelInstance(ID3D12GraphicsCommandList* CommandList,string ModelName, SimpleModelType Type, string MaterialName, int Num_X, int Num_Y);

	void LoadGITFModel(wstring modelName, float SizeScale, bool IsNegetiveZForward = true);
protected:
	// Overloaded functions for handling mouse input
	virtual void OnMouseDown(WPARAM btnState, int x, int y);
	virtual void OnMouseUp(WPARAM btnState, int x, int y);
	virtual void OnMouseMove(WPARAM btnState, int x, int y);
private:
	//scene
	vector<Scene*> gScenes;
	std::atomic_bool mSharedResourcesReady{ false };
	//Scene data 
	vector<unique_ptr<InstanceModel>> mModels;
	vector<unique_ptr<glTFInstanceModel>> mGLTFModels;
	//Main Camera
	unique_ptr<Camera> mCamera;
	unique_ptr<Camera> mOceanCamera;
	//Sky
	unique_ptr<CSky> mSky;
	//Procedural Terrain
	unique_ptr<ProceduralTerrain> mProceduralTerrain;
	unique_ptr<ProceduralGrass> mProceduralGrass;
	// The demo starts in a non-terrain scene, so the saved setting initially belongs to Terrain.
	bool mInactiveTiledLighting = false;
	//Shadow map
	unique_ptr<ShadowMap> mShadowMap;
	//UI
	unique_ptr<EngineGUI> mEngineUI;
	
	float mCameraSpeed = CAMERA_SPEED;

	D3D12_RECT mClientRect = { 0 };
	//scene manager
	unique_ptr<SceneManager> mSceneManager;

	vector<vector<InstanceRenderConstants>> mIRC;

	//PSO Common Property
	//PSOCommonProperty mCommonProperty;

	//Root Signature
	//RootSignature mRootSignature;
};
//////////////////////////////////////////////////////////////

//Game App entry
CREATE_APPLICATION(App);


//////////////////////////////////////////////////////////////
void App::InitializeScene(ID3D12GraphicsCommandList* CommandList,GraphicsContext& InitializeContext)
{
	//Main Camera
	mCamera = make_unique<Camera>(REVERSE_Z);
	mCamera->LookAt(XMFLOAT3(300, 200, -30), XMFLOAT3(0, 200, 0), XMFLOAT3(0, 1, 0));
	mCamera->SetLens(0.25f * MathHelper::Pi, AspectRatio(), 1.0f, FAR_Z);
	mOceanCamera = make_unique<Camera>(REVERSE_Z);
	mOceanCamera->LookAt(XMFLOAT3(0, 7, 0), XMFLOAT3(0, 0, 50), XMFLOAT3(0, 1, 0));
	mOceanCamera->SetLens(0.25f * MathHelper::Pi, AspectRatio(), 0.1f, FAR_Z);
	mOceanCamera->UpdateViewMatrix();
	//Sky Initialize
	mSky = make_unique<CSky>(CommandList, 5.0f, 20, 20);
	//Shadow map Initialize
	mShadowMap = make_unique<ShadowMap>(XMFLOAT3(-0.57735f, -0.47735f, -0.57735f), SHADOWMAPSIZE, SHADOWMAPSIZE);
	//Create PBR Materials
	SimpleModelGenerator::GetInstance(CommandList)->CreatePBRMaterials();
	//Initialize Render
	Render::Initialize(CommandList, mCamera.get());

	//////Build Scene//////////
	assert(mSceneManager);
	auto InitScene = [&]()
	{
		DirectionalLight SceneLights[3];
		SceneLights[0].Direction = mShadowMap->GetShadowedLightDir();
		SceneLights[0].Strength = { 20.0f, 20.0f, 20.0f };

		SceneLights[1].Direction = XMFLOAT3(-0.57735f, -0.47735f, 0.57735f);
		SceneLights[1].Strength = { 0.5f, 0.5f, 0.5f };

		SceneLights[2].Direction = XMFLOAT3(0.57735f, -0.47735f, -0.57735f);
		SceneLights[2].Strength = { 0.5f, 0.5f, 0.5f };

		gScenes.push_back(mSceneManager->CreateScene("Sponza"));
		Scene* helmet = mSceneManager->CreateScene("SciFi Helmet");
		gScenes.push_back(helmet);
		gScenes.push_back(mSceneManager->CreateScene("Damaged Helmet"));
		gScenes.push_back(mSceneManager->CreateScene("Flight Helmet"));
		gScenes.push_back(mSceneManager->CreateScene("Blue Tree"));
		gScenes.push_back(mSceneManager->CreateScene("Terrain"));
	
		Scene* ocean = mSceneManager->CreateScene("Ocean");
		ocean->EnableOcean();
		ocean->EnableVolumetricClouds();
		gScenes.push_back(ocean);
		mEngineUI->SetScenes(gScenes);
		mEngineUI->SetSceneIndex(static_cast<int>(gScenes.size() - 1));
		mEngineUI->SetShowSky(true);

		//Initialize all material PSO
		Render::InitializePSO();

		for (auto& scene : gScenes)
		{
			//set Root Signature
			scene->SetRootSignature(&gRootSignature);
			//Set UI
			scene->SetSceneUI(mEngineUI.get());
			//set camera
			scene->SetCamera(scene->GetOcean() ? mOceanCamera.get() : mCamera.get());

			if (scene->GetName() == "Sponza")
			{
				SceneLights[0].Strength = { 20.0f, 20.0f, 20.0f };
				scene->SetSceneLights(SceneLights);
				scene->GetSceneView().mMainConstants.gIsIndoorScene = true;
			}
			else if (scene->GetName() == "Blue Tree")
			{
				SceneLights[0].Strength = { 5.0f,  5.0f,  5.0f };
				scene->SetSceneLights(SceneLights, sizeof(SceneLights) / sizeof(DirectionalLight));
			}
			else if (scene->GetName() == "Terrain")
			{
				scene->UseTerrainShadowProfile = true;
				scene->EnableVolumetricClouds();
				scene->EnableLake();
				SceneLights[0].Strength = { 3.5f, 3.5f, 3.5f };
				SceneLights[1].Strength = { 1.5f, 1.5f, 1.5f };
				SceneLights[2].Strength = { 1.5f, 1.5f, 1.5f };
				scene->SetSceneLights(SceneLights, sizeof(SceneLights) / sizeof(DirectionalLight));
				scene->GetSceneView().mMainConstants.gIsIndoorScene = true;
			}
			else
			{
				scene->SetSceneLights(SceneLights, sizeof(SceneLights) / sizeof(DirectionalLight));
			}

			//set Shadow map 
			scene->SetShadowMap(mShadowMap.get());
			//add hdr Sky
			if (!scene->GetOcean())
				scene->AddObjectToScene(mSky.get());
		}

		// The procedural ocean can render while the other scenes upload their assets.
		ocean->Finalize();
		EngineGlobal::gCurrentScene = ocean;

		InitializeContext.Flush(true);
		//Release Upload Temporary Textures (must flush GPU command wait for texture already load in GPU)
		TextureManager::GetInstance(CommandList)->ReleaseUploadTextures();

		//Load and Initialize Models in work threads
		EngineThread::Get().AddTask([this, helmet]() {
			GraphicsContext& InitializeContext = GraphicsContext::Begin(L"Load and Initialize Models");
			ID3D12GraphicsCommandList* CommandList = InitializeContext.GetCommandList();

			// Bake shared GI from the HDR sky. The ocean has its own procedural sky.
			helmet->BakingGIData(InitializeContext);

			//GLTF models
			LoadGITFModel(L"SciFiHelmet/glTF/SciFiHelmet.gltf",80);
			LoadGITFModel(L"DamagedHelmet/glTF/DamagedHelmet.gltf", 100);
			LoadGITFModel(L"FlightHelmet/glTF/FlightHelmet.gltf",200);
			LoadGITFModel(L"Sponza/pbr/sponza2.gltf", 30);

			//FBX Instance Models
			CreateSimpleModelInstance(CommandList, "Grid_01", SimpleModelType::Grid, "PBRGrass01", 1, 1);
			CreateModelInstance(CommandList, "BlueTree/Blue_Tree_02a.FBX", 8, 8, 0);
			CreateModelInstance(CommandList, "BlueTree/Blue_Tree_03a.FBX", 8, 8, 10.0f, true);
			CreateModelInstance(CommandList, "BlueTree/Blue_Tree_03d.FBX", 8, 8, -10.0f, true);
			//CreateSimpleModelInstance(CommandList,"Sphere_01", SimpleModelType::Sphere, "PBRrocky_shoreline1", 1, 1);
			//CreateSimpleModelInstance(CommandList,"Sphere_01", SimpleModelType::Sphere, "PBRRock046S", 1, 1);
			//CreateModelInstance(CommandList,"TraumaGuard/TraumaGuard.FBX", 5, 5);


			//add gltf models
			/*for (auto& model : mGLTFModels)
			{
				gScene->AddGLTFModelToScene(model.get());
			}*/

			// Scene 1  Sponza
			mGLTFModels[3]->SetMaskFlag(true);
			gScenes[0]->AddGLTFModelToScene(mGLTFModels[3].get());
			//Create random lights in Sponza
			Lighting::CreateRandomLights(mGLTFModels[3].get()->GetModel()->GetAxisAlignedBox().GetMin(), mGLTFModels[3].get()->GetModel()->GetAxisAlignedBox().GetMax(), Vector3(145, 60, 145));
			gScenes[0]->Finalize();

			// Scene 2
			helmet->AddGLTFModelToScene(mGLTFModels[0].get());
			helmet->Finalize();
			// Scene 3
			gScenes[2]->AddGLTFModelToScene(mGLTFModels[1].get()); gScenes[2]->Finalize();
			// Scene 4
			gScenes[3]->AddGLTFModelToScene(mGLTFModels[2].get()); gScenes[3]->Finalize();

			// Scene 5
			for (auto& model : mModels)
			{
				model->SetMaskFlag(true);
				gScenes[4]->AddObjectToScene(model.get());
			}
			gScenes[4]->Finalize();


			//Create Procedural Terrain
			ProceduralTerrainInitInfo terrainInfo;
			terrainInfo.LayerAssetPath = EngineGlobal::TerrainAssetPath;
			mProceduralTerrain = make_unique<ProceduralTerrain>(CommandList, terrainInfo);
			mProceduralTerrain->SetName(L"Procedural Terrain");
			//Terrain scene: dedicated scene with only terrain + sky
			gScenes[5]->AddObjectToScene(mProceduralTerrain.get());
			mProceduralGrass = make_unique<ProceduralGrass>(mProceduralTerrain.get());
			gScenes[5]->AddObjectToScene(mProceduralGrass.get());
			gScenes[5]->Finalize();

			InitializeContext.Finish(true);

			//Release Upload Temporary Textures (must flush GPU command wait for texture already load in GPU)
			TextureManager::GetInstance(CommandList)->ReleaseUploadTextures();

			//Create Model Materials Constant Buffer
			MaterialManager::GetMaterialInstance()->CreateMaterialsConstantBuffer();

			//Copy Descriptors Texture Heap
			Render::CopyTextureHeap();

			mSharedResourcesReady = true;
#if USE_RUNTIME_PSO
			// Start watching only after all scene pipelines have been registered.
			RuntimePSOManager::Get().StartRuntimePSOThread();
#endif
		});

		//Copy Descriptors Texture Heap
		Render::CopyTextureHeap();
		//Create all Materials Constant Buffer
		MaterialManager::GetMaterialInstance()->CreateMaterialsConstantBuffer();

	};

	InitScene();


}

void App::Startup(void)
{
	GraphicsContext& InitializeContext = GraphicsContext::Begin(L"Initialize");
	ID3D12GraphicsCommandList* CommandList = InitializeContext.GetCommandList();
	//UI Init
	mEngineUI = make_unique<EngineGUI>(CommandList);
	mEngineUI->RegisterConsoleCommand("hideui", "Toggle all debug UI visibility (same as F1)", [this](const std::string&)
	{
		mIsHideUI = !mIsHideUI;
	});
	mEngineUI->RegisterConsoleCommand("cloudcam", "Ocean cloud viewpoint [low|high|sea|tower]", [this](const std::string& view)
	{
		if (!EngineGlobal::gCurrentScene || !EngineGlobal::gCurrentScene->GetOcean())
		{
			EngineLog::AddLogUtf8(EngineLogLevel::Info, "Switch to Ocean to use cloudcam.");
			return;
		}
		const XMFLOAT3 up(0, 1, 0);
		if (view == "high")
			mOceanCamera->LookAt(XMFLOAT3(0, 5800, 0), XMFLOAT3(1000, 4700, -450), up);
		else if (view == "sea")
			mOceanCamera->LookAt(XMFLOAT3(0, 3000, 0), XMFLOAT3(1000, 2750, 0), up);
		else if (view == "tower")
			mOceanCamera->LookAt(XMFLOAT3(0, 4820, 0), XMFLOAT3(1000, 4510, -200), up);
		else if (view == "low")
			mOceanCamera->LookAt(XMFLOAT3(0, 7, 0), XMFLOAT3(1000, 300, 120), up);
		else
			EngineLog::AddLogUtf8(EngineLogLevel::Info, "Usage: cloudcam low|high|sea|tower");
	});
	mEngineUI->RegisterConsoleCommand("resetcam", "Reset camera position and orientation", [this](const std::string&)
	{
		if (EngineGlobal::gCurrentScene && EngineGlobal::gCurrentScene->GetOcean())
		{
			mOceanCamera->LookAt(XMFLOAT3(0, 7, 0), XMFLOAT3(0, 0, 50), XMFLOAT3(0, 1, 0));
			EngineLog::AddLogUtf8(EngineLogLevel::Info, "Camera reset to ocean view.");
		}
		else if (mCamera)
		{
			mCamera->LookAt(XMFLOAT3(300, 200, -30), XMFLOAT3(0, 200, 0), XMFLOAT3(0, 1, 0));
			EngineLog::AddLogUtf8(EngineLogLevel::Info, "Camera reset to default view.");
		}
	});
	//Scene Manager
	mSceneManager = make_unique<SceneManager>(CommandList);

	//Create scene
	InitializeScene(CommandList, InitializeContext);

	InitializeContext.Finish(true);
}

void App::Cleanup(void)
{
	Render::ShutDown();
	EngineLog::SaveLog();
	mEngineUI->ShutDown();
	MaterialManager::Release();
	ModelLoader::Release();
	SimpleModelGenerator::Release();
}

void App::Update(float DeltaTime)
{
	UpdateWindow(DeltaTime);
	UpdateSceneState(DeltaTime);
	UpdateCamera(DeltaTime);
	//update scene
	EngineGlobal::gCurrentScene->Update(DeltaTime);
}

void App::UpdateSceneState(float DeltaTime)
{
	Scene* selectedScene = gScenes[mEngineUI->GetSceneIndex()];
	// Finalize can precede the shared GPU upload. Keep the ocean visible until
	// the selected scene and its lighting resources are both ready.
	if (EngineGlobal::gCurrentScene != selectedScene && mSharedResourcesReady && selectedScene->LoadingFinish)
	{
		// Keep the terrain toggle independent of the shared setting for all other scenes.
		if ((EngineGlobal::gCurrentScene->GetName() == "Terrain") != (selectedScene->GetName() == "Terrain"))
			std::swap(Lighting::bEnableTiledBaseLight, mInactiveTiledLighting);

		if (EngineGlobal::gCurrentScene->GetOcean() || selectedScene->GetOcean())
		{
			GraphicsContext& context = GraphicsContext::Begin(L"Ocean camera cut");
			TemporalAA::ClearHistory(context);
			context.Finish();
		}
		EngineGlobal::gCurrentScene = selectedScene;
		EngineGlobal::gCurrentScene->ResizeViewport(Display::g_RenderWidth, Display::g_RenderHeight);
	}

	assert(EngineGlobal::gCurrentScene);
	EngineGlobal::gCurrentScene->VisibleUpdateForType();

	if (EngineGlobal::gCurrentScene->GetOcean())
	{
		EngineGlobal::gCurrentScene->IsWireFrame = mEngineUI->IsWireframe();
		return;
	}

	bool IsStateChange = false;
	if (mEngineUI->IsWireframe() != EngineGlobal::gCurrentScene->IsWireFrame ||
		mEngineUI->IsWireframe() != gCommonProperty.IsWireframe)
	{
		EngineGlobal::gCurrentScene->IsWireFrame = mEngineUI->IsWireframe();
		gCommonProperty.IsWireframe = EngineGlobal::gCurrentScene->IsWireFrame;
		IsStateChange = true;
	}
	if (ScreenProcessing::IsMSAA() != EngineGlobal::gCurrentScene->IsMSAA)
	{
		EngineGlobal::gCurrentScene->IsMSAA = ScreenProcessing::IsMSAA();
		gCommonProperty.IsMSAA = EngineGlobal::gCurrentScene->IsMSAA;
		if (EngineGlobal::gCurrentScene->IsMSAA)
		{
			gCommonProperty.MSAACount = MSAACOUNT;
		}
		else
		{
			gCommonProperty.MSAACount = 1;
		}
		IsStateChange = true;
	}
	if (IsStateChange)
	{
		Render::BuildPSOs();
	}
}

void App::UpdateWindow(float DeltaTime)
{
	if (EngineGUI::mWindowMaxSize && !mMaximized)
	{
		SendMessage(g_hWnd, WM_SYSCOMMAND, SC_MAXIMIZE, NULL);
	}
	if (!EngineGUI::mWindowMaxSize && mMaximized)
	{
		SendMessage(g_hWnd, WM_SYSCOMMAND, SC_RESTORE, NULL);
	}
}

void App::UpdateCamera(float DeltaTime)
{
	Camera* camera = EngineGlobal::gCurrentScene->GetCamera();
	mCameraSpeed = mEngineUI->GetCameraModeSpeed();
	if (camera == mOceanCamera.get())
		mCameraSpeed *= 10.0f * DeltaTime;

	const bool uiCapturesKeyboard = !mIsHideUI && mEngineUI && mEngineUI->WantCaptureKeyboard();
	if (!uiCapturesKeyboard)
	{
		if (EngineInput::IsPressed(GInput::kKey_W))
		{
			camera->Walk(mCameraSpeed);
		}

		if (EngineInput::IsPressed(GInput::kKey_S))
		{
			camera->Walk(-mCameraSpeed);
		}

		if (EngineInput::IsPressed(GInput::kKey_A))
		{
			camera->Strafe(-mCameraSpeed);
		}

		if (EngineInput::IsPressed(GInput::kKey_D))
		{
			camera->Strafe(mCameraSpeed);
		}

		if (EngineInput::IsPressed(GInput::kKey_Lcontrol))
		{
			camera->Down(mCameraSpeed);
		}

		if (EngineInput::IsPressed(GInput::kKey_Space))
		{
			camera->Up(mCameraSpeed);
		}
	}

	if (const Ocean* ocean = EngineGlobal::gCurrentScene->GetOcean())
	{
		const XMFLOAT3 eye = camera->GetPosition3f();
		const float minimum = ocean->MinimumEyeHeight();
		if (eye.y < minimum)
			camera->SetPosition(eye.x, minimum, eye.z);
	}
	mEngineUI->SetCameraPosition(camera->GetPosition3f());

	//update camera matrix
	camera->UpdateViewMatrix();

}


void App::RenderScene(void)
{
	if (EngineGlobal::gCurrentScene->GetName() == "Blue Tree")
	{
		EngineGlobal::gCurrentScene->RenderScene(RasterRenderPipelineType::FR);
	}
	else
	{
		EngineGlobal::gCurrentScene->RenderScene(Render::gRasterRenderPipelineType);
	}
}

void App::RenderUI()
{
	if (!mIsHideUI)
	{
		EngineGlobal::gCurrentScene->DrawUI();
	}
	else if (mEngineUI)
	{
		EngineGUI::SetRenderPassVisualizeEnabled(false);
	}
}

void App::OnResize(uint32_t width, uint32_t height)
{
	//resize Viewport and Scissor
	for (auto& scene : gScenes)
	{
		scene->ResizeViewport(width, height);
	}

	Display::Resize(width, height);

	//窗口调整大小，因此更新宽高比并重新计算投影矩阵;
	mCamera->SetLens(0.25f * MathHelper::Pi, AspectRatio(), 1.0f, FAR_Z);

	mOceanCamera->SetLens(0.25f * MathHelper::Pi, AspectRatio(), 0.1f, FAR_Z);

	//Client Rect
	mClientRect = { static_cast<LONG>(mClientWidth * CLIENT_FROMLEFT),
		static_cast<LONG>(MainMenuBarHeight),
		static_cast<LONG>(static_cast<float>(mClientWidth * (1 - CLIENT_FROMLEFT))),
		static_cast<LONG>(static_cast<float>(mClientHeight * CLIENT_HEIGHT))
	};
}


// Forward declare message handler from imgui_impl_win32.cpp
extern IMGUI_IMPL_API LRESULT ImGui_ImplWin32_WndProcHandler(HWND hWnd, UINT msg, WPARAM wParam, LPARAM lParam);

LRESULT App::MsgProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
{
	// UI MSG
	LRESULT uiResult = ImGui_ImplWin32_WndProcHandler(hwnd, msg, wParam, lParam);
	if (msg == WM_SETCURSOR && uiResult != 0 && mCursorType == CursorType::Count)
	{
		return TRUE;
	}
	return GameApp::MsgProc(hwnd, msg, wParam, lParam);
}


void App::OnMouseDown(WPARAM btnState, int x, int y)
{
	mLastMousePos.x = x;
	mLastMousePos.y = y;
	if (mIsHideUI || !mEngineUI || !mEngineUI->WantCaptureMouse())
	{
		SetCapture(g_hWnd);
	}
}

void App::OnMouseUp(WPARAM btnState, int x, int y)
{
	if (GetCapture() == g_hWnd)
	{
		ReleaseCapture();
	}
}

void App::OnMouseMove(WPARAM btnState, int x, int y)
{
	if ((btnState & MK_RBUTTON) != 0)
	{
		bool inViewport = mIsHideUI;
		if (!inViewport && mEngineUI && !mEngineUI->WantCaptureMouse())
		{
			const D3D12_RECT vp = mEngineUI->GetViewportRect();
			inViewport = (x >= vp.left && x <= vp.right && y >= vp.top && y <= vp.bottom);
		}

		if (inViewport)
		{
			float dx = XMConvertToRadians(0.25f * static_cast<float>(x - mLastMousePos.x));
			float dy = XMConvertToRadians(0.25f * static_cast<float>(y - mLastMousePos.y));
			Camera* camera = EngineGlobal::gCurrentScene->GetCamera();
			camera->Pitch(dy);
			camera->RotateY(dx);
		}
	}
	mLastMousePos.x = x;
	mLastMousePos.y = y;

	//Set zoom cursor
	if (!mMaximized)
	{
		RECT WindowRect;
		GetClientRect(g_hWnd, &WindowRect);
		mCursorType = CursorType::Count;
		if (mLastMousePos.y >= ((LONG)WindowRect.bottom - RESIZE_RANGE) &&
			mLastMousePos.x >= ((LONG)WindowRect.right - RESIZE_RANGE))
		{
			SetCursor(GameCore::gCursorSizeNWSE);
			mCursorType = CursorType::SIZENWSE;
			return;
		}
		if (mLastMousePos.y >= ((LONG)WindowRect.bottom - RESIZE_RANGE) &&
			mLastMousePos.y <= ((LONG)WindowRect.bottom))
		{
			SetCursor(GameCore::gCursorSizeNS);
			mCursorType = CursorType::SIZENS;
		}
		else if (mLastMousePos.x >= ((LONG)WindowRect.right - RESIZE_RANGE) &&
			mLastMousePos.x <= ((LONG)WindowRect.right))
		{
			SetCursor(GameCore::gCursorSizeWE);
			mCursorType = CursorType::SIZEWE;
		}
	}
}


void App::CreateModelInstance(ID3D12GraphicsCommandList* CommandList,string ModelName, int Num_X, int Num_Y,float offset, bool RotX)
{
	assert(CommandList);
	const ModelRenderData* ModelData = ModelLoader::GetModelLoader(CommandList)->GetModelRenderData(ModelName);

	InstanceRenderData InstanceData;
	InstanceData.mModelData = ModelData;
	InstanceData.mInstanceConstants.resize(ModelData->mSubModels.size());
	for (int SubMeshIndex = 0; SubMeshIndex < ModelData->mSubModels.size(); SubMeshIndex++)
	{
		vector<InstanceRenderConstants> InstanceRC;
		for (int i = 0; i < Num_X; ++i)
		{
			for (int y = 0; y < Num_Y; ++y)
			{
				InstanceRenderConstants IRC;
				IRC.mMaterialIndex = ModelData->mSubModels[SubMeshIndex].mMaterial->mMatCBIndex;
				float scale = MathHelper::RandF() * 0.3f;
				if (!RotX)
				{
					XMStoreFloat4x4(&IRC.mWorldTransform, XMMatrixTranspose(XMMatrixRotationY(MathHelper::RandF() * MathHelper::Pi) * XMMatrixScaling(scale, scale, scale) * XMMatrixTranslation((i - Num_X / 2.0f) * 50.0f + offset, 0, (y - Num_Y / 2.0f) * 50.0f + offset)));
				}
				else
				{
					XMStoreFloat4x4(&IRC.mWorldTransform, XMMatrixTranspose(XMMatrixRotationX(MathHelper::Pi/2) * XMMatrixRotationY(MathHelper::RandF() * MathHelper::Pi) * XMMatrixScaling(scale, scale, scale) * XMMatrixTranslation((i - Num_X / 2.0f) * 50.0f + offset, 0, (y - Num_Y / 2.0f) * 50.0f + offset)));
				}
				InstanceRC.push_back(IRC);
			}
		}
		mIRC.push_back(InstanceRC);
		InstanceConstants IC;
		IC.mDataPtr = mIRC.back().data();
		IC.mDataNum = mIRC.back().size();
		IC.mDataSize = sizeof(InstanceRenderConstants);
		InstanceData.mInstanceConstants[SubMeshIndex] = IC;
	}
	auto lModel = make_unique<InstanceModel>(StringToWString(ModelName), InstanceData);
	lModel->SetShadowFlag(true);
	mModels.push_back(std::move(lModel));
}

void App::CreateSimpleModelInstance(ID3D12GraphicsCommandList* CommandList, string ModelName, SimpleModelType Type, string MaterialName, int Num_X, int Num_Y)
{
	assert(CommandList);
	const ModelRenderData* ModelData = SimpleModelGenerator::GetInstance(CommandList)->CreateSimpleModelRanderData(ModelName, Type, MaterialName);
	InstanceRenderData InstanceData;
	InstanceData.mModelData = ModelData;
	InstanceData.mInstanceConstants.resize(ModelData->mSubModels.size());
	for (int SubMeshIndex = 0; SubMeshIndex < ModelData->mSubModels.size(); SubMeshIndex++)
	{
		vector<InstanceRenderConstants> InstanceRC;
		for (int i = 0; i < Num_X; ++i)
		{
			for (int y = 0; y < Num_Y; ++y)
			{
				InstanceRenderConstants IRC;
				IRC.mMaterialIndex = ModelData->mSubModels[SubMeshIndex].mMaterial->mMatCBIndex;
				XMStoreFloat4x4(&IRC.mWorldTransform, XMMatrixTranspose(XMMatrixScaling(5, 5, 5) * XMMatrixTranslation(i * 60.0f, 0, y * 60.0f)));
				XMStoreFloat4x4(&IRC.mTexTransform, XMMatrixTranspose(XMMatrixScaling(3, 3, 3)));
				InstanceRC.push_back(IRC);
			}
		}
		mIRC.push_back(InstanceRC);
		InstanceConstants IC;
		IC.mDataPtr = mIRC.back().data();
		IC.mDataNum = mIRC.back().size();
		IC.mDataSize = sizeof(InstanceRenderConstants);
		InstanceData.mInstanceConstants[SubMeshIndex] = IC;
	}
	auto lModel = make_unique<InstanceModel>(StringToWString(ModelName), InstanceData);
	lModel->SetShadowFlag(false);
	mModels.push_back(std::move(lModel));
}

void App::LoadGITFModel(wstring name, float SizeScale,bool IsNegetiveZForward)
{
	auto modelInstance = make_unique<ModelInstance>(GlareEngine::LoadModel(name), SizeScale, IsNegetiveZForward);
	auto GLTFModel = make_unique<glTFInstanceModel>(std::move(modelInstance));
	GLTFModel->SetShadowFlag(true);
	mGLTFModels.push_back(std::move(GLTFModel));
}
