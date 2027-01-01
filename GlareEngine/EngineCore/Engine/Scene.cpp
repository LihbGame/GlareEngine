#include "Scene.h"
#include "Animation/ModelLoader.h"
#include "Shadow/ShadowMap.h"
#include "EngineGUI.h"
#include "Graphics/Render.h"
#include "Model/Model.h"
#include "InstanceModel/glTFInstanceModel.h"
#include "Model/MeshRenderPass.h"
#include "Engine/EngineProfiling.h"
#include "Misc/LightManager.h"
#include "Terrain/ProceduralTerrain.h"
#include "Ocean/Ocean.h"
#include "Ocean/Lake.h"
#include "Atmosphere/TimeOfDay.h"
#include "VolumetricClouds/VolumetricClouds.h"
#include "PostProcessing/PostProcessing.h"
#include "PostProcessing/SSAO.h"
#include "PostProcessing/TemporalAA.h"
#include "PostProcessing/MotionBlur.h"
#include "Graphics/DLSS.h"

/// Scene/////////////////////////////////////////////
using namespace GlareEngine::Render;


Scene::Scene(string name, ID3D12GraphicsCommandList* pCommandList)
	:mName(name),
	m_pCommandList(pCommandList)
{
	mSceneView.m_pScene = this;
	mClouds = make_unique<VolumetricClouds>();

	m_pFSR = FSR::GetInstance();
}

Scene::~Scene() = default;

void Scene::EnableOcean()
{
	mOcean = make_unique<Ocean>();
}

void Scene::EnableVolumetricClouds(bool enabled)
{
	mClouds->Enabled = enabled;
}

void Scene::EnableLake(bool enabled)
{
	if (!mLake)
		mLake = make_unique<Lake>();
	mLake->Enabled = enabled;
}

void Scene::RenderClouds(GraphicsContext& context, bool msaa)
{
	if (!UsesTimeOfDay() || !m_pGUI->IsShowSky())
		return;

	const auto& view = mSceneView.mMainConstants;

	// Composite after opaque lighting, before transparent geometry.
	const bool needEnv = (mLake && mLake->IsEnabled());
	mClouds->Render(context, view, TimeOfDay::Get().DirectLight(view.bEnableDirectionalLight != 0), needEnv, msaa);

	// The following mesh passes use the global descriptor tables.
	context.SetRootSignature(*m_pRootSignature);
	context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());
	context.SetDescriptorTable((int)RootSignatureType::eCommonSRVs, gTextureHeap[0]);
	context.SetDescriptorTable((int)RootSignatureType::eCubeTextures, gTextureHeap[COMMONSRVSIZE + COMMONUAVSIZE]);
	context.SetDescriptorTable((int)RootSignatureType::ePBRTextures, gTextureHeap[MAXCUBESRVSIZE + COMMONSRVSIZE + COMMONUAVSIZE]);
}

void Scene::RenderLake(GraphicsContext& context)
{
	if (!mLake || !mLake->IsEnabled())
		return;

	mLake->Render(context, mSceneView.mMainConstants, m_pGUI->IsShowSky(), IsWireFrame, *mClouds);

	// Restore global root signature and descriptor tables for subsequent scene passes.
	context.SetRootSignature(*m_pRootSignature);
	context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());
	context.SetDescriptorTable((int)RootSignatureType::eCommonSRVs, gTextureHeap[0]);
	context.SetDescriptorTable((int)RootSignatureType::eCubeTextures, gTextureHeap[COMMONSRVSIZE + COMMONUAVSIZE]);
	context.SetDescriptorTable((int)RootSignatureType::ePBRTextures, gTextureHeap[MAXCUBESRVSIZE + COMMONSRVSIZE + COMMONUAVSIZE]);
}

bool Scene::UsesTimeOfDay() const
{
	return mOcean || UseTerrainShadowProfile || mClouds->Enabled;
}

void Scene::UpdateLighting(float deltaSeconds)
{
	auto& view = mSceneView.mMainConstants;
	if (UsesTimeOfDay())
	{
		auto& time = TimeOfDay::Get();
		time.Update(deltaSeconds);
		const auto& light = time.State().light;
		view.gAmbientLight = time.AmbientLight();
		view.gDirectionalLightsCount = 1;
		view.Lights[0].Direction = { -light.x, -light.y, -light.z };
		view.Lights[0].Strength = time.LightStrength();
		// Legacy forward materials iterate a fixed number of light slots.
		view.Lights[1].Strength = view.Lights[2].Strength = { 0.0f, 0.0f, 0.0f };
	}
	else
	{
		view.gAmbientLight = { 0.05f, 0.05f, 0.05f, 1.0f };
		view.gDirectionalLightsCount = mSceneLightCount;
		std::copy_n(mSceneLights, (std::max)(3, mSceneLightCount), view.Lights);
	}

	// The shadow map is shared across scenes. Always use this frame's light.
	m_pShadowMap->Update(deltaSeconds, mSceneView.m_pCamera, UseTerrainShadowProfile, view.Lights[0].Direction);
}

void Scene::Update(float DeltaTime)
{
	mDeltaTime = DeltaTime;

	//Clear visible buffer for debug
	EngineGUI::ClearRenderPassVisualizeTexture();

	if (FSR::GetInstance()->UpscalerEnabled())
	{
		if (Display::g_bFSRUpscale)
		{
			g_CommandManager.IdleGPU();
			Display::g_RenderWidth = Display::g_DisplayWidth / Display::g_FSRUpscaleRatio;
			Display::g_RenderHeight = Display::g_DisplayHeight / Display::g_FSRUpscaleRatio;
			ResizeDisplayDependentBuffers(Display::g_RenderWidth, Display::g_RenderHeight);
			Display::g_bFSRUpscale = false;
		}
	}
	else if(DLSS::GetInstance()->IsDLSSEnabled())
	{
		if (Display::g_bDLSSUpscale)
		{
			g_CommandManager.IdleGPU();
			Display::g_RenderWidth = Display::g_DisplayWidth / DLSS::GetInstance()->GetUpscaleRatio();
			Display::g_RenderHeight = Display::g_DisplayHeight / DLSS::GetInstance()->GetUpscaleRatio();
			ResizeDisplayDependentBuffers(Display::g_RenderWidth, Display::g_RenderHeight);
			Display::g_bDLSSUpscale = false;
		}
	}
	else
	{
		if (Display::g_RenderWidth != Display::g_DisplayWidth ||
			Display::g_RenderHeight != Display::g_DisplayHeight)
		{
			g_CommandManager.IdleGPU();
			Display::g_RenderWidth = Display::g_DisplayWidth;
			Display::g_RenderHeight = Display::g_DisplayHeight;
			EngineGlobal::gCurrentScene->ResizeViewport(Display::g_RenderWidth, Display::g_RenderHeight);
			ResizeDisplayDependentBuffers(Display::g_RenderWidth, Display::g_RenderHeight);
			Display::g_bFSRUpscale = true;
			Display::g_bDLSSUpscale = true;
		}
	}

	UpdateLighting(DeltaTime);

	//Update Main Constant Buffer
	UpdateMainConstantBuffer(DeltaTime);
	if (mOcean)
	{
		ScreenProcessing::Update(DeltaTime, mSceneView.mMainConstants, *GetCamera());
		return;
	}

	//update Render Pipeline Type
	if (LoadingFinish)
	{
		GraphicsContext& Context = GraphicsContext::Begin(L"Scene Update");

		// Sync lake shoreline wetness to terrain before terrain updates its constant buffers.
		if (mLake)
		{
			for (auto& terrainObj : m_pRenderObjectsType[(int)ObjectType::Terrain])
			{
				static_cast<ProceduralTerrain*>(terrainObj)->SetLakeWetnessParams(
					mLake->GetWaterLevel(),
					mLake->GetWetBandHeight(),
					mLake->GetWetStrength(),
					mLake->IsEnabled(),
					mLake->GetTime(),
					mLake->GetWaveAmplitude());
			}
		}

		//Update Objects (with GraphicsContext for compute dispatch)
		for (auto& object : m_pRenderObjects)
		{
			object->Update(DeltaTime, &Context);
		}

		//Update GLTF Objects
		for (auto& object : m_pGLTFRenderObjects)
		{
			object->Update(DeltaTime, &Context);
		}

		RasterRenderPipelineType NewRasterRenderPipelineType = static_cast<RasterRenderPipelineType>(m_pGUI->GetRasterRenderPipelineIndex());

		if (NewRasterRenderPipelineType != Render::gRasterRenderPipelineType && !gCommonProperty.IsWireframe)
		{
			Render::gRasterRenderPipelineType = NewRasterRenderPipelineType;
			Render::BuildPSOs();
		}
		Context.Finish();
	}

	if (gCommonProperty.IsWireframe)
	{
		if (Render::gRasterRenderPipelineType != RasterRenderPipelineType::TBFR)
		{
			Render::gRasterRenderPipelineType = RasterRenderPipelineType::TBFR;
			Render::BuildPSOs();
		}
	}

	//Update Screen Processing
	ScreenProcessing::Update(DeltaTime, mSceneView.mMainConstants, *mSceneView.m_pCamera);

	//lighting update
	Lighting::Update(mSceneView.mMainConstants, *mSceneView.m_pCamera);

	//Update DXR Renderer
	mDXRRenderer.Update(DeltaTime);

	// Lazy init DXR renderer when switching to ray tracing mode at runtime
	if (LoadingFinish && m_pGUI && m_pGUI->GetRenderPipelineIndex() == RenderPipeline::RayTracing)
	{
		mDXRRenderer.Initialize();
	}
}

void Scene::VisibleUpdateForType()
{
	unordered_map<ObjectType, bool> TypeVisible;
	TypeVisible[ObjectType::Sky]		= m_pGUI->IsShowSky();
	TypeVisible[ObjectType::Model]		= m_pGUI->IsShowModel();
	TypeVisible[ObjectType::Shadow]		= m_pGUI->IsShowShadow();
	TypeVisible[ObjectType::Terrain]	= m_pGUI->IsShowTerrain();
	TypeVisible[ObjectType::Grass]		= m_pGUI->IsShowGrass();

	bool ShadowVisible = TypeVisible[ObjectType::Shadow];

	for (auto& object : m_pRenderObjects)
	{
		//update Model/Terrain shadow visible
		if (object->mObjectType == ObjectType::Model || object->mObjectType == ObjectType::Terrain || object->mObjectType == ObjectType::Grass)
		{
			object->SetShadowRenderFlag(ShadowVisible && object->GetShadowFlag());
		}

		if (TypeVisible[object->mObjectType] != object->GetVisible())  //update visible
		{
			object->SetVisible(TypeVisible[object->mObjectType]);
		}
	}

	for (auto& object : m_pGLTFRenderObjects)
	{
		//update Model shadow visible
		if (object->mObjectType == ObjectType::Model)
		{
			object->SetShadowRenderFlag(ShadowVisible && object->GetShadowFlag());
		}

		if (TypeVisible[object->mObjectType] != object->GetVisible())  //update visible
		{
			object->SetVisible(TypeVisible[object->mObjectType]);
		}
	}
}

void Scene::BakingGIData(GraphicsContext& Context)
{
	mIBLGI.PreBakeGIData(Context, m_pRenderObjectsType[(int)ObjectType::Sky].front());
}

void Scene::SetSceneLights(DirectionalLight* light, int DirectionalLightsCount)
{
	mSceneLightCount = std::clamp(DirectionalLightsCount, 0, MAX_DIRECTIONAL_LIGHTS);
	mSceneView.mMainConstants.gDirectionalLightsCount = mSceneLightCount;
	std::copy_n(light, mSceneLightCount, mSceneLights);
}

void Scene::SetRootSignature(RootSignature* rootSignature)
{
	m_pRootSignature = rootSignature;
}

void Scene::Finalize()
{
	if (mOcean)
	{
		LoadingFinish = true;
		return;
	}

	mPRTManager.Initialize(mSceneAABB, PROBE_CELL_SIZE);

	if (m_pGUI && m_pGUI->GetRenderPipelineIndex() == RenderPipeline::RayTracing)
	{
		mDXRRenderer.Initialize();
	}
	LoadingFinish = true;
}


void Scene::AddObjectToScene(RenderObject* Object)
{
	switch (Object->mObjectType)
	{
	case ObjectType::Sky: {
		m_pRenderObjectsType[(int)ObjectType::Sky].push_back(Object);
		m_pRenderObjects.push_back(Object);
		break;
	}
	case ObjectType::Model:{
		m_pRenderObjects.push_back(Object);
		break;
	}
	case ObjectType::Terrain: {
		m_pRenderObjectsType[(int)ObjectType::Terrain].push_back(Object);
		m_pRenderObjects.push_back(Object);
		break;
	}
	case ObjectType::Grass: {
		m_pRenderObjectsType[(int)ObjectType::Grass].push_back(Object);
		m_pRenderObjects.push_back(Object);
		break;
	}
	default:{
		m_pRenderObjects.push_back(Object);
		break;
	}
	}
}

void Scene::AddGLTFModelToScene(RenderObject* Object)
{
	ModelInstance* model = dynamic_cast<glTFInstanceModel*>(Object)->GetModel();
	model->LoopAllAnimations();
	m_pGLTFRenderObjects.push_back(Object);
	mSceneAABB.AddBoundingBox(model->GetAxisAlignedBox());
}

void Scene::RenderScene(RasterRenderPipelineType Type)
{
	if (LoadingFinish)
	{
		//mPRTManager.GenerateSHProbes(*this);
		//Update(Display::GetFrameTime());

	}

	if (mOcean)
	{
		GraphicsContext& context = GraphicsContext::Begin(L"Ocean");
		mOcean->Render(context, mSceneView.mMainConstants, m_pGUI->IsShowSky(), IsWireFrame, *mClouds);
		ScreenProcessing::LinearizeZ(context.GetComputeContext(), *GetCamera(), TemporalAA::GetFrameIndexMod2());
		context.Finish();
		ScreenProcessing::Render(*GetCamera());
		return;
	}

	// RayTracing mode: skip rasterization entirely
	if (m_pGUI->GetRenderPipelineIndex() == RenderPipeline::RayTracing)
	{
		GraphicsContext& context = GraphicsContext::Begin(L"DXR Render");

		mDXRRenderer.Render(context);

		context.Finish();

		EngineGUI::AddRenderPassVisualizeTexture("DXR", WStringToString(g_SceneFullScreenBuffer.GetName()),
			g_SceneFullScreenBuffer.GetHeight(), g_SceneFullScreenBuffer.GetWidth(), g_SceneFullScreenBuffer.GetSRV());

		// Ensure present uses the scene color buffer that DXR just wrote to
		//ScreenProcessing::SetLastPostprocessRT(&g_SceneColorBuffer);
		return;
	}

	// Rasterization paths
	switch (Type)
	{
	case RasterRenderPipelineType::FR:
	{
		ForwardRendering(RasterRenderPipelineType::FR);
		break;
	}
	case RasterRenderPipelineType::TBFR:
	{
		ForwardRendering(RasterRenderPipelineType::TBFR);
		break;
	}
	case RasterRenderPipelineType::CBFR:
	{
		ForwardRendering(RasterRenderPipelineType::CBFR);
		break;
	}
	case RasterRenderPipelineType::TBDR:
	{
		DeferredRendering(RasterRenderPipelineType::TBDR);
		break;
	}
	case RasterRenderPipelineType::CBDR:
	{
		DeferredRendering(RasterRenderPipelineType::CBDR);
		break;
	}
	default:
		break;
	}

	// Post Processing
	ScreenProcessing::Render(*mSceneView.m_pCamera);
}

void Scene::DrawUI()
{
	GraphicsContext& RenderContext = GraphicsContext::Begin(L"Render UI");
	//Draw UI
	RenderContext.SetRenderTarget(Display::GetCurrentBuffer().GetRTV());
	RenderContext.TransitionResource(Display::GetCurrentBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET, true);
	EngineUIDrawCallbacks callbacks;
	callbacks.DrawSceneObjects = [this]()
	{
		if (UsesTimeOfDay())
			TimeOfDay::Get().DrawUI();
		if (mOcean)
		{
			mOcean->DrawUI();
			mClouds->DrawUI();
			if (mLake)
				mLake->DrawUI();
			return;
		}
		if (m_pGUI->GetRenderPipelineIndex() == RenderPipeline::Rasterization ||
			m_pGUI->GetRenderPipelineIndex() == RenderPipeline::Hybrid)
		{
			mClouds->DrawUI();
			if (mLake)
				mLake->DrawUI();
			for (auto& RenderObject : m_pRenderObjects)
			{
				if (RenderObject->GetVisible())
				{
					RenderObject->DrawUI();
				}
			}
		}
	};
	callbacks.DrawRenderingSystems = [this]()
	{
		if (mOcean)
		{
			ScreenProcessing::DrawUI();
			return;
		}
		Lighting::DrawUI();
		if (UseTerrainShadowProfile)
			m_pShadowMap->DrawUI();
		mPRTManager.DrawUI();
		ScreenProcessing::DrawUI();
	};

	m_pGUI->DrawUIFrame(RenderContext.GetCommandList(), callbacks);

	RenderContext.TransitionResource(Display::GetCurrentBuffer(), D3D12_RESOURCE_STATE_PRESENT, true);
	RenderContext.Finish();
}

void Scene::ReleaseScene()
{
}

void Scene::ResizeViewport(uint32_t width, uint32_t height)
{
	mSceneView.m_MainViewport.Width = (float)width;
	mSceneView.m_MainViewport.Height = (float)height;
	mSceneView.m_MainViewport.MinDepth = 0.0f;
	mSceneView.m_MainViewport.MaxDepth = 1.0f;

	mSceneView.m_MainScissor.left = 0;
	mSceneView.m_MainScissor.top = 0;
	mSceneView.m_MainScissor.right = (LONG)width;
	mSceneView.m_MainScissor.bottom = (LONG)height;
}


void Scene::UpdateMainConstantBuffer(float DeltaTime)
{
	XMFLOAT4X4 TempFloat4x4 = mSceneView.m_pCamera->GetView4x4f();
	XMMATRIX View = XMLoadFloat4x4(&TempFloat4x4);
	TempFloat4x4 = mSceneView.m_pCamera->GetProj4x4f();
	XMMATRIX Proj = XMLoadFloat4x4(&TempFloat4x4);

	XMMATRIX ViewProj = XMMatrixMultiply(View, Proj);
	XMVECTOR Determinant = XMMatrixDeterminant(View);
	XMMATRIX InvView = XMMatrixInverse(&Determinant, View);
	Determinant = XMMatrixDeterminant(Proj);
	XMMATRIX InvProj = XMMatrixInverse(&Determinant, Proj);
	Determinant = XMMatrixDeterminant(ViewProj);
	XMMATRIX InvViewProj = XMMatrixInverse(&Determinant, ViewProj);

	XMStoreFloat4x4(&mSceneView.mMainConstants.View, XMMatrixTranspose(View));
	XMStoreFloat4x4(&mSceneView.mMainConstants.InvView, XMMatrixTranspose(InvView));
	XMStoreFloat4x4(&mSceneView.mMainConstants.Proj, XMMatrixTranspose(Proj));
	XMStoreFloat4x4(&mSceneView.mMainConstants.InvProj, XMMatrixTranspose(InvProj));
	XMStoreFloat4x4(&mSceneView.mMainConstants.ViewProj, XMMatrixTranspose(ViewProj));
	XMStoreFloat4x4(&mSceneView.mMainConstants.InvViewProj, XMMatrixTranspose(InvViewProj));
	XMFLOAT4X4 ShadowTransform = m_pShadowMap->GetShadowTransform(0);
	XMStoreFloat4x4(&mSceneView.mMainConstants.ShadowTransform, XMMatrixTranspose(XMLoadFloat4x4(&ShadowTransform)));
	XMStoreFloat4x4(&mSceneView.mMainConstants.PreViewProjMatrix, XMMatrixTranspose(mSceneView.m_pCamera->GetPreViewProj()));
	for (UINT cascadeIndex = 0; cascadeIndex < m_pShadowMap->GetCascadeCount(); ++cascadeIndex)
	{
		XMFLOAT4X4 cascadeTransform = m_pShadowMap->GetShadowTransform(cascadeIndex);
		XMStoreFloat4x4(&mSceneView.mMainConstants.CSMShadowTransform[cascadeIndex], XMMatrixTranspose(XMLoadFloat4x4(&cascadeTransform)));
	}
	mSceneView.mMainConstants.CSMCascadeSplits = m_pShadowMap->GetCascadeSplits();
	const auto& shadowMapIndices = m_pShadowMap->GetShadowMapIndices();
	mSceneView.mMainConstants.CSMShadowMapIndices = XMINT4(
		shadowMapIndices[0],
		shadowMapIndices[1],
		shadowMapIndices[2],
		shadowMapIndices[3]);
	mSceneView.mMainConstants.CSMCascadeCount = static_cast<int>(m_pShadowMap->GetCascadeCount());
	mSceneView.mMainConstants.CSMBlendFraction = m_pShadowMap->GetCascadeBlendFraction();
	mSceneView.mMainConstants.TerrainCSMEnabled = m_pShadowMap->IsTerrainCSMActive();
	mSceneView.mMainConstants.CSMDebugMode = UseTerrainShadowProfile ? m_pShadowMap->GetDebugMode() : 0;

	mSceneView.mMainConstants.EyePosW = mSceneView.m_pCamera->GetPosition3f();
	mSceneView.mMainConstants.PrevEyePosW = mSceneView.m_pCamera->GetPreviousPosition3f();
	mSceneView.mMainConstants.RenderTargetSize = XMFLOAT2((float)g_SceneColorBuffer.GetWidth(), (float)g_SceneColorBuffer.GetHeight());
	mSceneView.mMainConstants.InvRenderTargetSize = XMFLOAT2(1.0f / g_SceneColorBuffer.GetWidth(), 1.0f / g_SceneColorBuffer.GetHeight());
	mSceneView.mMainConstants.NearZ = mSceneView.m_pCamera->GetNearZ();
	mSceneView.mMainConstants.FarZ = mSceneView.m_pCamera->GetFarZ();
	mSceneView.mMainConstants.TotalTime = GameTimer::TotalTime();
	mSceneView.mMainConstants.DeltaTime = DeltaTime;
	mSceneView.mMainConstants.gIsClusterBaseLighting = (gRasterRenderPipelineType == RasterRenderPipelineType::CBDR || gRasterRenderPipelineType == RasterRenderPipelineType::CBFR) ? 1 : 0;

	mSceneView.mMainConstants.gTemporalJitter = TemporalAA::GetJitterOffset();
	mSceneView.mMainConstants.ZMagic= (mSceneView.mMainConstants.FarZ - mSceneView.mMainConstants.NearZ) / mSceneView.mMainConstants.NearZ;

	//Tiled light data
	mSceneView.mMainConstants.InvTileDim[0] = 1.0f / Lighting::LightGridDimension;
	mSceneView.mMainConstants.InvTileDim[1] = 1.0f / Lighting::LightGridDimension;
	mSceneView.mMainConstants.TileCount[0] = Math::DivideByMultiple(g_SceneColorBuffer.GetWidth(), Lighting::LightGridDimension);
	mSceneView.mMainConstants.TileCount[1] = Math::DivideByMultiple(g_SceneColorBuffer.GetHeight(), Lighting::LightGridDimension);

	mSceneView.mMainConstants.bEnableAreaLight=Lighting::bEnableAreaLight;
	mSceneView.mMainConstants.bEnableConeLight=Lighting::bEnableConeLight;
	mSceneView.mMainConstants.bEnablePointLight=Lighting::bEnablePointLight;
	mSceneView.mMainConstants.bEnableDirectionalLight=Lighting::bEnableDirectionalLight;

	mSceneView.mMainConstants.gAreaLightLTC1SRVIndex=Lighting::AreaLightLTC1SRVIndex;
	mSceneView.mMainConstants.gAreaLightLTC2SRVIndex=Lighting::AreaLightLTC2SRVIndex;
	
	//Shadow Map 
	mSceneView.mMainConstants.mShadowMapIndex = m_pShadowMap->GetShadowMapIndex();
	mSceneView.mMainConstants.gShadowIntensity = Lighting::gShadowIntensity;

	assert(GlobleSRVIndex::gSkyCubeSRVIndex >= 0);
	assert(GlobleSRVIndex::gBakingDiffuseCubeIndex >= 0);
	assert(GlobleSRVIndex::gBakingPreFilteredEnvIndex >= 0);
	assert(GlobleSRVIndex::gBakingIntegrationBRDFIndex >= 0);
	//GI DATA
	mSceneView.mMainConstants.mSkyCubeIndex = GlobleSRVIndex::gSkyCubeSRVIndex;
	mSceneView.mMainConstants.mBakingDiffuseCubeIndex = GlobleSRVIndex::gBakingDiffuseCubeIndex;
	mSceneView.mMainConstants.gBakingPreFilteredEnvIndex = GlobleSRVIndex::gBakingPreFilteredEnvIndex;
	mSceneView.mMainConstants.gBakingIntegrationBRDFIndex = GlobleSRVIndex::gBakingIntegrationBRDFIndex;
	mSceneView.mMainConstants.IsRenderTiledBaseLighting = Lighting::bEnableTiledBaseLight;
	mSceneView.mMainConstants.gAreaLightTwoSide = Lighting::bEnableAreaLightTwoSide;

	if (Render::GetAntiAliasingType() == Render::AntiAliasingType::DLSS)
	{
		mSceneView.mMainConstants.gMipLODBias = m_pFSR->GetMipLODBias();
	}
	else if(Render::GetAntiAliasingType() == Render::AntiAliasingType::FSR)
	{
		mSceneView.mMainConstants.gMipLODBias = DLSS::GetInstance()->GetMipBias();
	}
	else
	{
		mSceneView.mMainConstants.gMipLODBias = 0;
	}

	mSceneView.mMainConstants.gPreJitterOffset = mSceneView.m_pCamera->GetPreJitter();
	mSceneView.mMainConstants.gCurJitterOffset = mSceneView.m_pCamera->GetCurJitter();
}


void Scene::CreateShadowMap(GraphicsContext& Context,vector<RenderObject*> RenderObjects)
{
	assert(m_pShadowMap);
	m_pShadowMap->Draw(Context,RenderObjects);
}

void Scene::CreateSunShadowMap(GraphicsContext& Context)
{
	ScopedTimer SunShadowScope(L"Shadow Map", Context);

	for (UINT cascadeIndex = 0; cascadeIndex < m_pShadowMap->GetCascadeCount(); ++cascadeIndex)
	{
		m_pShadowMap->SetActiveCascadeIndex(cascadeIndex);
		CreateGLTFShadowMap(Context, cascadeIndex);
		CreateTerrainShadowMap(Context, cascadeIndex);
	}
}

void Scene::CreateShadowMapForGLTF(GraphicsContext& Context)
{
	ScopedTimer SunShadowScope(L"Shadow Map", Context);

	for (UINT cascadeIndex = 0; cascadeIndex < m_pShadowMap->GetCascadeCount(); ++cascadeIndex)
	{
		m_pShadowMap->SetActiveCascadeIndex(cascadeIndex);
		CreateGLTFShadowMap(Context, cascadeIndex);
	}
}

void Scene::CreateGLTFShadowMap(GraphicsContext& Context, UINT cascadeIndex)
{
	MeshRenderPass ShadowMeshPass(MeshRenderPass::eShadows);
	ShadowMeshPass.SetCamera(*m_pSunShadowCamera.get());
	ShadowMeshPass.SetDepthStencilTarget(m_pSunShadowCamera->GetShadowMap()->GetShadowBuffer(cascadeIndex));

	for (auto& model : m_pGLTFRenderObjects)
	{
		if (model->GetVisible() && model->GetShadowRenderFlag())
		{
			dynamic_cast<glTFInstanceModel*>(model)->GetModel()->AddToRender(ShadowMeshPass);
		}
	}
	ShadowMeshPass.Sort();
	ShadowMeshPass.RenderMeshes(MeshRenderPass::eZPass, Context, mSceneView.mMainConstants);
}

void Scene::CreateTerrainShadowMap(GraphicsContext& Context, UINT cascadeIndex)
{
	auto& shadowBuf = m_pShadowMap->GetShadowBuffer(cascadeIndex);
	Context.TransitionResource(shadowBuf, D3D12_RESOURCE_STATE_DEPTH_WRITE);
	Context.SetDepthStencilTarget(shadowBuf.GetDSV());
	Context.SetViewportAndScissor(m_pShadowMap->Viewport(), m_pShadowMap->ScissorRect());

	for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Terrain])
	{
		if (obj->GetVisible() && obj->GetShadowRenderFlag())
		{
			obj->CacheShadowVP(m_pShadowMap->GetViewProjNoTranspose(cascadeIndex));
			obj->DrawShadow(Context);
		}
	}

	for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Grass])
	{
		if (obj->GetVisible() && obj->GetShadowRenderFlag())
		{
			obj->CacheShadowVP(m_pShadowMap->GetViewProjNoTranspose(cascadeIndex));
			obj->DrawShadow(Context);
		}
	}

	// Restore scene root signature because terrain shadow rendering owns its own signature.
	Context.SetRootSignature(*m_pRootSignature);
	Context.TransitionResource(shadowBuf,
		D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE | D3D12_RESOURCE_STATE_NON_PIXEL_SHADER_RESOURCE,
		true);
}

void Scene::ForwardRendering()
{
	GraphicsContext& Context = GraphicsContext::Begin(L"RenderScene");
#pragma region Scene
	Context.TransitionResource(g_SceneColorBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, true);
	Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);

	Context.ClearDepthAndStencil(g_SceneDepthBuffer, REVERSE_Z ? 0.0f : 1.0f);

	Context.ClearRenderTarget(g_SceneColorBuffer);

	Context.SetRootSignature(*m_pRootSignature);

	Context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());

	//set main constant buffer
	Context.SetDynamicConstantBufferView((int)RootSignatureType::eMainConstantBuffer, sizeof(mSceneView.mMainConstants), &mSceneView.mMainConstants);
	//Set Cube SRV
	Context.SetDescriptorTable((int)RootSignatureType::eCubeTextures, gTextureHeap[COMMONSRVSIZE+ COMMONUAVSIZE]);
	//Set Textures SRV
	Context.SetDescriptorTable((int)RootSignatureType::ePBRTextures, gTextureHeap[MAXCUBESRVSIZE+ COMMONSRVSIZE+ COMMONUAVSIZE]);
	//Set Material Data
	const vector<MaterialConstant>& MaterialData = MaterialManager::GetMaterialInstance()->GetMaterialsConstantBuffer();
	Context.SetDynamicSRV((int)RootSignatureType::eMaterialConstantData, sizeof(MaterialConstant) * MaterialData.size(), MaterialData.data());

	// Cache shadow VP for terrain before shadow pass
	for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Terrain])
		if (obj->GetVisible())
			static_cast<ProceduralTerrain*>(obj)->CacheShadowVP(m_pShadowMap->GetViewProjNoTranspose());
	for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Grass])
		if (obj->GetVisible())
			obj->CacheShadowVP(m_pShadowMap->GetViewProjNoTranspose());

	Context.PIXBeginEvent(L"Shadow Pass");
	CreateShadowMap(Context,m_pRenderObjects);
	Context.PIXEndEvent();

	//set Viewport And Scissor
	Context.SetViewportAndScissor(mSceneView.m_MainViewport, mSceneView.m_MainScissor);
	


	//MSAA
	if (IsMSAA)
	{
		Context.TransitionResource(g_SceneMSAAColorBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, true);
		Context.TransitionResource(g_SceneMSAADepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
		Context.ClearDepth(g_SceneMSAADepthBuffer, REVERSE_Z ? 0.0f : 1.0f);
		Context.ClearRenderTarget(g_SceneMSAAColorBuffer);
		//set scene render target & Depth Stencil target
		Context.SetRenderTarget(g_SceneMSAAColorBuffer.GetRTV(), g_SceneMSAADepthBuffer.GetDSV());
	}
	else
	{
		//set scene render target & Depth Stencil target
		Context.SetRenderTarget(g_SceneColorBuffer.GetRTV(), g_SceneDepthBuffer.GetDSV());
	}

	// Terrain pass
	Context.PIXBeginEvent(L"Terrain");
	for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Terrain])
	{
		if (obj->GetVisible())
		{
			static_cast<ProceduralTerrain*>(obj)->CacheMainCBData(
				&mSceneView.mMainConstants, sizeof(mSceneView.mMainConstants));
			obj->Draw(Context);
		}
	}
	Context.PIXEndEvent();

	Context.PIXBeginEvent(L"Grass");
	for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Grass])
	{
		if (obj->GetVisible())
		{
			obj->Draw(Context);
		}
	}
	Context.PIXEndEvent();

	Context.PIXBeginEvent(L"Main Pass");
	Context.SetRootSignature(*m_pRootSignature);
	Context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());
	Context.SetDynamicConstantBufferView((int)RootSignatureType::eMainConstantBuffer, sizeof(mSceneView.mMainConstants), &mSceneView.mMainConstants);
	Context.SetDescriptorTable((int)RootSignatureType::ePBRTextures, gTextureHeap[MAXCUBESRVSIZE+ COMMONSRVSIZE+ COMMONUAVSIZE]);
	for (auto& RenderObject : m_pRenderObjects)
	{
		if (RenderObject->GetVisible() && RenderObject->mObjectType != ObjectType::Terrain && RenderObject->mObjectType != ObjectType::Grass
			&& (RenderObject->mObjectType != ObjectType::Sky || !UsesTimeOfDay()))
		{
			Context.PIXBeginEvent(RenderObject->GetName().c_str());
			RenderObject->Draw(Context);
			Context.PIXEndEvent();
		}
	}
	
	Context.PIXEndEvent();

	//MSAA
	if (IsMSAA)
	{
		Context.TransitionResource(g_SceneMSAAColorBuffer, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
		Context.TransitionResource(g_SceneColorBuffer, D3D12_RESOURCE_STATE_RESOLVE_DEST, true);
		Context.TransitionResource(g_SceneMSAADepthBuffer, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
		Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_RESOLVE_DEST, true);
		Context.GetCommandList()->ResolveSubresource(g_SceneColorBuffer.GetResource(), 0, g_SceneMSAAColorBuffer.GetResource(), 0, DefaultHDRColorFormat);
		Context.GetCommandList()->ResolveSubresource(g_SceneDepthBuffer.GetResource(), 0, g_SceneMSAADepthBuffer.GetResource(), 0, DXGI_FORMAT_R32_FLOAT);
	}

	RenderClouds(Context, false);
	RenderLake(Context);

	//Linear Z
	{
		ScopedTimer LinearZScope(L"Linear Z", Context);

		ComputeContext& computeContext = Context.GetComputeContext();

		uint32_t frameIndex = 0; //change it when add TAA

		ScreenProcessing::LinearizeZ(computeContext, *mSceneView.m_pCamera, frameIndex);
	}

	//SSAO
	{
		SSAO::Render(Context, mSceneView.mMainConstants);
	}

#pragma endregion
	Context.Finish();
}

void Scene::ForwardRendering(RasterRenderPipelineType ForwardRenderPipeline)
{
	if (LoadingFinish)
	{
		//Flush pso after loading
		static bool flushPSO = true;
		if (flushPSO)
		{
			Render::BuildPSOs();
			Render::BuildRuntimePSOs();
			flushPSO = false;
		}

		Render::SetCommonSRVHeapOffset(GBUFFER_TEXTURE_REGISTER_COUNT);

		if (ForwardRenderPipeline == RasterRenderPipelineType::FR)
		{
			ForwardRendering();
		}
		else
		{
			GraphicsContext& Context = GraphicsContext::Begin(L"Scene Render");

			{
				ScopedTimer ClearScope(L"Clear FSR UAV", Context);
				//Clear FSR Mask
				Context.TransitionResource(g_TransparentMaskBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
				Context.TransitionResource(g_ReactiveMaskBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
				Context.ClearUAV(g_TransparentMaskBuffer);
				Context.ClearUAV(g_ReactiveMaskBuffer);
			}


			//default batch
			MeshRenderPass DefaultMeshPass(MeshRenderPass::eDefault);
			DefaultMeshPass.SetCamera(*mSceneView.m_pCamera);
			DefaultMeshPass.SetViewport(mSceneView.m_MainViewport);
			DefaultMeshPass.SetScissor(mSceneView.m_MainScissor);

			if (IsMSAA)
			{
				DefaultMeshPass.SetDepthStencilTarget(g_SceneMSAADepthBuffer);
				DefaultMeshPass.AddRenderTarget(g_SceneMSAAColorBuffer);
			}
			else
			{
				DefaultMeshPass.SetDepthStencilTarget(g_SceneDepthBuffer);
				DefaultMeshPass.AddRenderTarget(g_SceneColorBuffer);
			}

			//Culling and add  Render Objects
			for (auto& model : m_pGLTFRenderObjects)
			{
				if (model->GetVisible())
				{
					dynamic_cast<glTFInstanceModel*>(model)->GetModel()->AddToRender(DefaultMeshPass);
				}
			}

			//Sort Visible objects
			DefaultMeshPass.Sort();

			//Depth PrePass
			{
				ScopedTimer PrePassScope(L"Depth PrePass", Context);

				//Clear Depth And Stencil
				if (IsMSAA)
				{
					Context.TransitionResource(g_SceneMSAADepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
					Context.ClearDepthAndStencil(g_SceneMSAADepthBuffer, REVERSE_Z ? 0.0f : 1.0f);
				}
				else
				{
					Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
					Context.ClearDepthAndStencil(g_SceneDepthBuffer, REVERSE_Z ? 0.0f : 1.0f);
				}

				DefaultMeshPass.RenderMeshes(MeshRenderPass::eZPass, Context, mSceneView.mMainConstants);

				// Terrain depth prepass
				Context.PIXBeginEvent(L"Terrain Depth PrePass");
				for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Terrain])
					obj->DrawDepthOnly(Context);
				for (auto& grassObj : m_pRenderObjectsType[(int)ObjectType::Grass])
					grassObj->DrawDepthOnly(Context);
				Context.PIXEndEvent();

				//Resolve Depth Buffer if MSAA
				if (IsMSAA)
				{
					Context.TransitionResource(g_SceneMSAADepthBuffer, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
					Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_RESOLVE_DEST, true);
					Context.GetCommandList()->ResolveSubresource(g_SceneDepthBuffer.GetResource(), 0, g_SceneMSAADepthBuffer.GetResource(), 0, DXGI_FORMAT_R32_FLOAT);
				}
			}

			//Linear Z
			{
				ScopedTimer LinearZScope(L"Linear Z", Context);

				ComputeContext& computeContext = Context.GetComputeContext();

				uint32_t frameIndex = TemporalAA::GetFrameIndexMod2();

				ScreenProcessing::LinearizeZ(computeContext, *mSceneView.m_pCamera, frameIndex);
			}

			//SSAO
			{
				SSAO::Render(Context, mSceneView.mMainConstants);

				CopyBufferDescriptors(&g_SSAOFullScreen.GetSRV(), 1, &gTextureHeap[Render::GetCommonSRVHeapOffset()]);
				Render::SetCommonSRVHeapOffset(Render::GetCommonSRVHeapOffset() + 1);
			}

			if (ForwardRenderPipeline == RasterRenderPipelineType::TBFR)
			{
				//Light Culling
				Lighting::FillLightGrid(Context, *mSceneView.m_pCamera);
			}
			else if (ForwardRenderPipeline == RasterRenderPipelineType::CBFR)
			{
				//Light Culling
				Lighting::BuildCluster(Context, mSceneView.mMainConstants);
				Lighting::MaskUnUsedCluster(Context, mSceneView.mMainConstants);
				Lighting::ClusterLightingCulling(Context);
			}

			//Copy PBR SRV
			D3D12_CPU_DESCRIPTOR_HANDLE PBR_SRV[] =
			{
				Lighting::m_LightGrid.GetSRV(),
				Lighting::m_LightBuffer.GetSRV(),
				Lighting::m_LightShadowArray.GetSRV(),
				Lighting::m_ClusterLightGrid.GetSRV(),
				Lighting::m_GlobalLightIndexList.GetSRV(),
				Lighting::m_GlobalRectAreaLightData.GetSRV()
			};

			CopyBufferDescriptors(PBR_SRV, ArraySize(PBR_SRV), &gTextureHeap[Render::GetCommonSRVHeapOffset()]);
			Render::SetCommonSRVHeapOffset(Render::GetCommonSRVHeapOffset() + ArraySize(PBR_SRV));

			//set descriptor heap 
			Context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());
			//Set Common SRV
			Context.SetDescriptorTable((int)RootSignatureType::eCommonSRVs, gTextureHeap[0]);

			{
				ScopedTimer MainRenderScope(L"Main Render", Context);

				if (LoadingFinish)
				{
					CreateTileConeShadowMap(Context);
				}


				//Sun Shadow Map
				CreateSunShadowMap(Context);

				//Base Pass
				{
					ScopedTimer RenderColorScope(L"Render Color", Context);

					//Clear Render Target
					if (IsMSAA)
					{
						Context.TransitionResource(g_SceneMSAAColorBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, true);
						Context.ClearRenderTarget(g_SceneMSAAColorBuffer);
					}
					else
					{
						Context.TransitionResource(g_SceneColorBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, true);
						Context.ClearRenderTarget(g_SceneColorBuffer);
					}

					//Set Cube SRV
					Context.SetDescriptorTable((int)RootSignatureType::eCubeTextures, gTextureHeap[COMMONSRVSIZE + COMMONUAVSIZE]);
					//Set Textures SRV
					Context.SetDescriptorTable((int)RootSignatureType::ePBRTextures, gTextureHeap[MAXCUBESRVSIZE + COMMONSRVSIZE + COMMONUAVSIZE]);

					if (IsMSAA)
					{
						Context.TransitionResource(g_SceneMSAADepthBuffer, D3D12_RESOURCE_STATE_DEPTH_READ);
						Context.SetRenderTarget(g_SceneMSAAColorBuffer.GetRTV(), g_SceneMSAADepthBuffer.GetDSV_DepthReadOnly());
					}
					else
					{
						Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_READ);
						Context.SetRenderTarget(g_SceneColorBuffer.GetRTV(), g_SceneDepthBuffer.GetDSV_DepthReadOnly());
					}
					Context.SetViewportAndScissor(mSceneView.m_MainViewport, mSceneView.m_MainScissor);

					//Sky
					if (!UsesTimeOfDay() && m_pRenderObjectsType[(int)ObjectType::Sky].front()->GetVisible())
					{
						Context.SetRootSignature(*m_pRootSignature);
						Context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());
						Context.SetDynamicConstantBufferView((int)RootSignatureType::eMainConstantBuffer, sizeof(MainConstants), &mSceneView.mMainConstants);
						m_pRenderObjectsType[(int)ObjectType::Sky].front()->Draw(Context);
					}

					
				// Terrain pass
				Context.PIXBeginEvent(L"Terrain");
				if (gRasterRenderPipelineType == RasterRenderPipelineType::TBDR ||
					gRasterRenderPipelineType == RasterRenderPipelineType::CBDR)
				{
						Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE);
					Context.SetRenderTargets(GBUFFER_Count, GetGBufferRTV(Context), g_SceneDepthBuffer.GetDSV());
				}
					else
				{
					// Forward path: render to color buffer with depth-read-only (prepass wrote depth)
					Context.SetRenderTarget(g_SceneColorBuffer.GetRTV(), g_SceneDepthBuffer.GetDSV_DepthReadOnly());
				}
				for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Terrain])
				{
					if (obj->GetVisible())
					{
						static_cast<ProceduralTerrain*>(obj)->CacheMainCBData(
							&mSceneView.mMainConstants, sizeof(mSceneView.mMainConstants));
						obj->Draw(Context);
					}
				}
				Context.PIXEndEvent();

				Context.PIXBeginEvent(L"Grass");
				for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Grass])
				{
					if (obj->GetVisible())
					{
						obj->Draw(Context);
					}
				}
				Context.PIXEndEvent();
				Context.SetRootSignature(*m_pRootSignature);

				DefaultMeshPass.RenderMeshes(MeshRenderPass::eOpaque, Context, mSceneView.mMainConstants);

				}

				RenderClouds(Context, IsMSAA);

				//Transparent Pass
				{
					D3D12_CPU_DESCRIPTOR_HANDLE FSRMask_UAV[] =
					{
						g_TransparentMaskBuffer.GetUAV(),
						g_ReactiveMaskBuffer.GetUAV()
					};
					CopyBufferDescriptors(FSRMask_UAV, ArraySize(FSRMask_UAV), &gTextureHeap[COMMONSRVSIZE]);

					Context.SetDescriptorTable((int)RootSignatureType::eCommonUAVs, gTextureHeap[COMMONSRVSIZE]);
					DefaultMeshPass.RenderMeshes(MeshRenderPass::eTransparent, Context, mSceneView.mMainConstants);
				}

				//Resolve MSAA
				if (IsMSAA)
				{
					Context.TransitionResource(g_SceneMSAAColorBuffer, D3D12_RESOURCE_STATE_RESOLVE_SOURCE);
					Context.TransitionResource(g_SceneColorBuffer, D3D12_RESOURCE_STATE_RESOLVE_DEST, true);
					Context.GetCommandList()->ResolveSubresource(g_SceneColorBuffer.GetResource(), 0, g_SceneMSAAColorBuffer.GetResource(), 0, DefaultHDRColorFormat);
				}
			}

			//After Lighting Pass
			RenderLake(Context);

			if (m_pGUI->IsShowDebugMesh())
			{
				mPRTManager.DebugVisual(Context);
				Lighting::RenderAreaLightMesh(Context);
			}

			Context.Finish();

			if (EngineGUI::IsRenderPassVisualizeEnabled())
			{
				EngineGUI::AddRenderPassVisualizeTexture("FSR Buffer", WStringToString(g_TransparentMaskBuffer.GetName()), g_TransparentMaskBuffer.GetHeight(), g_TransparentMaskBuffer.GetWidth(), g_TransparentMaskBuffer.GetSRV());
			}
		}
	}
}


void Scene::DeferredRendering(RasterRenderPipelineType DeferredRenderPipeline)
{
	if (LoadingFinish)
	{
		//Flush pso after loading
		static bool flushPSO = true;
		if (flushPSO)
		{
			Render::BuildPSOs();
			Render::BuildRuntimePSOs();
			flushPSO = false;
		}

		GraphicsContext& Context = GraphicsContext::Begin(L"Scene Render");

		Render::SetCommonSRVHeapOffset(GBUFFER_TEXTURE_REGISTER_COUNT);

		{
			ScopedTimer ClearGBufferScope(L"Clear GBuffer", Context);
			Render::ClearGBuffer(Context);
			//Clear FSR Mask
			Context.TransitionResource(g_TransparentMaskBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			Context.TransitionResource(g_ReactiveMaskBuffer, D3D12_RESOURCE_STATE_UNORDERED_ACCESS);
			Context.ClearUAV(g_TransparentMaskBuffer);
			Context.ClearUAV(g_ReactiveMaskBuffer);
		}

		//default batch
		MeshRenderPass DefaultMeshPass(MeshRenderPass::eDefault);
		DefaultMeshPass.SetCamera(*mSceneView.m_pCamera);
		DefaultMeshPass.SetViewport(mSceneView.m_MainViewport);
		DefaultMeshPass.SetScissor(mSceneView.m_MainScissor);

		DefaultMeshPass.SetDepthStencilTarget(g_SceneDepthBuffer);
		DefaultMeshPass.AddRenderTarget(g_SceneColorBuffer);

		//Culling and add  Render Objects
		for (auto& model : m_pGLTFRenderObjects)
		{
			if (model->GetVisible())
			{
				dynamic_cast<glTFInstanceModel*>(model)->GetModel()->AddToRender(DefaultMeshPass);
			}
		}

		//Sort Visible objects
		DefaultMeshPass.Sort();

		//Depth PrePass
		{
			ScopedTimer PrePassScope(L"Depth PrePass", Context);

			//Clear Depth And Stencil
			Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE, true);
			Context.ClearDepthAndStencil(g_SceneDepthBuffer, REVERSE_Z ? 0.0f : 1.0f);

			DefaultMeshPass.RenderMeshes(MeshRenderPass::eZPass, Context, mSceneView.mMainConstants);

			// Terrain depth prepass
			Context.PIXBeginEvent(L"Terrain Depth PrePass");
			for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Terrain])
				obj->DrawDepthOnly(Context);
				for (auto& grassObj : m_pRenderObjectsType[(int)ObjectType::Grass])
					grassObj->DrawDepthOnly(Context);
			Context.PIXEndEvent();

			if (!UsesTimeOfDay() && m_pRenderObjectsType[(int)ObjectType::Sky].front()->GetVisible())
			{
				Context.SetRootSignature(*m_pRootSignature);
				Context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());
				Context.SetDynamicConstantBufferView((int)RootSignatureType::eMainConstantBuffer, sizeof(MainConstants), &mSceneView.mMainConstants);
				m_pRenderObjectsType[(int)ObjectType::Sky].front()->Draw(Context);
			}
		}

		//Linear Z
		{
			ScopedTimer LinearZScope(L"Linear Z", Context);

			ComputeContext& computeContext = Context.GetComputeContext();

			uint32_t frameIndex = TemporalAA::GetFrameIndexMod2();

			ScreenProcessing::LinearizeZ(computeContext, *mSceneView.m_pCamera, frameIndex);
		}

		//SSAO
		{
			SSAO::Render(Context, mSceneView.mMainConstants);

			CopyBufferDescriptors(&g_SSAOFullScreen.GetSRV(), 1, &gTextureHeap[Render::GetCommonSRVHeapOffset()]);
			Render::SetCommonSRVHeapOffset(Render::GetCommonSRVHeapOffset() + 1);
		}

		if (DeferredRenderPipeline == RasterRenderPipelineType::TBDR)
		{
			//Light Culling
			Lighting::FillLightGrid(Context, *mSceneView.m_pCamera);
		}
		else if (DeferredRenderPipeline == RasterRenderPipelineType::CBDR)
		{
			ScopedTimer _prof(L"Fill Cluster Grid", Context);
			//Light Culling
			Lighting::BuildCluster(Context, mSceneView.mMainConstants);
			Lighting::MaskUnUsedCluster(Context, mSceneView.mMainConstants);
			Lighting::ClusterLightingCulling(Context);
		}

		//Copy PBR SRV
		D3D12_CPU_DESCRIPTOR_HANDLE PBR_SRV[] =
		{
			Lighting::m_LightGrid.GetSRV(),
			Lighting::m_LightBuffer.GetSRV(),
			Lighting::m_LightShadowArray.GetSRV(),
			Lighting::m_ClusterLightGrid.GetSRV(),
			Lighting::m_GlobalLightIndexList.GetSRV(),
			Lighting::m_GlobalRectAreaLightData.GetSRV()
		};

		CopyBufferDescriptors(PBR_SRV, ArraySize(PBR_SRV), &gTextureHeap[Render::GetCommonSRVHeapOffset()]);
		Render::SetCommonSRVHeapOffset(Render::GetCommonSRVHeapOffset() + ArraySize(PBR_SRV));


		//set descriptor heap 
		Context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());
		//Set Common SRV
		Context.SetDescriptorTable((int)RootSignatureType::eCommonSRVs, gTextureHeap[0]);

		{
			ScopedTimer MainRenderScope(L"Main Render", Context);

			if (LoadingFinish)
			{
				ScopedTimer MainRenderScope(L"TileConeShadowMap", Context);
				CreateTileConeShadowMap(Context);
			}

			//Sun Shadow Map
			CreateSunShadowMap(Context);

			//Base Pass
			{
				ScopedTimer BasePassScope(L"Base Pass", Context);

				//Set Cube SRV
				Context.SetDescriptorTable((int)RootSignatureType::eCubeTextures, gTextureHeap[COMMONSRVSIZE + COMMONUAVSIZE]);
				//Set Textures SRV
				Context.SetDescriptorTable((int)RootSignatureType::ePBRTextures, gTextureHeap[MAXCUBESRVSIZE + COMMONSRVSIZE + COMMONUAVSIZE]);

				//Clear Render Target
				Context.TransitionResource(g_SceneColorBuffer, D3D12_RESOURCE_STATE_RENDER_TARGET, true);
				Context.ClearRenderTarget(g_SceneColorBuffer);

				//Sky
				{
					ScopedTimer SkyPassScope(L"Sky", Context);
					Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_READ);
					Context.SetRenderTarget(g_SceneColorBuffer.GetRTV(), g_SceneDepthBuffer.GetDSV_DepthReadOnly());
					Context.SetViewportAndScissor(mSceneView.m_MainViewport, mSceneView.m_MainScissor);
					if (!UsesTimeOfDay() && m_pRenderObjectsType[(int)ObjectType::Sky].front()->GetVisible())
					{
						Context.SetRootSignature(*m_pRootSignature);
						Context.SetDescriptorHeap(D3D12_DESCRIPTOR_HEAP_TYPE_CBV_SRV_UAV, gTextureHeap.GetHeapPointer());
						Context.SetDynamicConstantBufferView((int)RootSignatureType::eMainConstantBuffer, sizeof(MainConstants), &mSceneView.mMainConstants);
						m_pRenderObjectsType[(int)ObjectType::Sky].front()->Draw(Context);
					}
				}

				
				// Terrain pass
				Context.PIXBeginEvent(L"Terrain");
				if (gRasterRenderPipelineType == RasterRenderPipelineType::TBDR ||
					gRasterRenderPipelineType == RasterRenderPipelineType::CBDR)
				{
						Context.TransitionResource(g_SceneDepthBuffer, D3D12_RESOURCE_STATE_DEPTH_WRITE);
					Context.SetRenderTargets(GBUFFER_Count, GetGBufferRTV(Context), g_SceneDepthBuffer.GetDSV());
				}
				for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Terrain])
				{
					if (obj->GetVisible())
					{
						static_cast<ProceduralTerrain*>(obj)->CacheMainCBData(
							&mSceneView.mMainConstants, sizeof(mSceneView.mMainConstants));
						obj->Draw(Context);
					}
				}
				Context.PIXEndEvent();

				Context.PIXBeginEvent(L"Grass");
				for (auto& obj : m_pRenderObjectsType[(int)ObjectType::Grass])
				{
					if (obj->GetVisible())
					{
						obj->Draw(Context);
					}
				}
				Context.PIXEndEvent();
				Context.SetRootSignature(*m_pRootSignature);

				DefaultMeshPass.RenderMeshes(MeshRenderPass::eOpaque, Context, mSceneView.mMainConstants);

			}

			//Lighting Pass
			if (LoadingFinish)
			{
				Render::RenderDeferredLighting(Context, mSceneView.mMainConstants);
			}

			//After Lighting Pass
			if(m_pGUI->IsShowDebugMesh())
			{
				mPRTManager.DebugVisual(Context);
				Lighting::RenderAreaLightMesh(Context);
			}

			RenderClouds(Context, false);
	RenderLake(Context);

			//Transparent Pass
			{
				ScopedTimer TransparentPassScope(L"Transparent Pass", Context);
				D3D12_CPU_DESCRIPTOR_HANDLE FSRMask_UAV[] =
				{
					g_TransparentMaskBuffer.GetUAV(),
					g_ReactiveMaskBuffer.GetUAV()
				};
				CopyBufferDescriptors(FSRMask_UAV, ArraySize(FSRMask_UAV), &gTextureHeap[COMMONSRVSIZE + 1]);
				Context.SetDescriptorTable((int)RootSignatureType::eCommonUAVs, gTextureHeap[COMMONSRVSIZE + 1]);
				DefaultMeshPass.RenderMeshes(MeshRenderPass::eTransparent, Context, mSceneView.mMainConstants);
			}

		}
		Context.Finish();

		if (EngineGUI::IsRenderPassVisualizeEnabled())
		{
			EngineGUI::AddRenderPassVisualizeTexture("GBuffer", WStringToString(g_GBuffer[0].GetName()), g_GBuffer[0].GetHeight(), g_GBuffer[0].GetWidth(), g_GBuffer[0].GetSRV());
			EngineGUI::AddRenderPassVisualizeTexture("GBuffer", WStringToString(g_GBuffer[1].GetName()), g_GBuffer[1].GetHeight(), g_GBuffer[1].GetWidth(), g_GBuffer[1].GetSRV());
			EngineGUI::AddRenderPassVisualizeTexture("GBuffer", WStringToString(g_GBuffer[2].GetName()), g_GBuffer[2].GetHeight(), g_GBuffer[2].GetWidth(), g_GBuffer[2].GetSRV());
			EngineGUI::AddRenderPassVisualizeTexture("GBuffer", WStringToString(g_GBuffer[3].GetName()), g_GBuffer[3].GetHeight(), g_GBuffer[3].GetWidth(), g_GBuffer[3].GetSRV());
			EngineGUI::AddRenderPassVisualizeTexture("GBuffer", WStringToString(g_GBuffer[4].GetName()), g_GBuffer[4].GetHeight(), g_GBuffer[4].GetWidth(), g_GBuffer[4].GetSRV());
			EngineGUI::AddRenderPassVisualizeTexture("FSR Buffer", WStringToString(g_TransparentMaskBuffer.GetName()), g_TransparentMaskBuffer.GetHeight(), g_TransparentMaskBuffer.GetWidth(), g_TransparentMaskBuffer.GetSRV());
		}
	}
}

void Scene::CreateTileConeShadowMap(GraphicsContext& Context)
{
	//Update a light's shadow every frame
	static UINT shadowIndex = 0;

	if (shadowIndex >= Lighting::MaxShadowedLights)
		return;

	ScopedTimer _prof(L"Tile Cone lighting Shadow Map", Context);

	MeshRenderPass shadowSorter(MeshRenderPass::eShadows);
	shadowSorter.SetCamera(Lighting::ConeShadowCamera[shadowIndex]);
	shadowSorter.SetDepthStencilTarget(*dynamic_cast<DepthBuffer*>(&Lighting::m_LightShadowTempBuffer));

	for (auto& model : m_pGLTFRenderObjects)
	{
		if (model->GetVisible() && model->GetShadowRenderFlag())
		{
			dynamic_cast<glTFInstanceModel*>(model)->GetModel()->AddToRender(shadowSorter);
		}
	}
	shadowSorter.Sort();
	shadowSorter.RenderMeshes(MeshRenderPass::eZPass, Context, mSceneView.mMainConstants);

	Context.TransitionResource(Lighting::m_LightShadowTempBuffer, D3D12_RESOURCE_STATE_COPY_SOURCE);
	Context.TransitionResource(Lighting::m_LightShadowArray, D3D12_RESOURCE_STATE_COPY_DEST);
	Context.CopySubresource(Lighting::m_LightShadowArray, shadowIndex, Lighting::m_LightShadowTempBuffer, 0);
	Context.TransitionResource(Lighting::m_LightShadowArray, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

	++shadowIndex;
}

void Scene::BuildRTAccelerationStructure()
{



}





