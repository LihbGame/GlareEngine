#include "Display.h"
#include "RHI/D3D12/D3D12RHI.h"
#include "Engine/EngineUtility.h"
#include "GraphicsCore.h"
#include "BufferManager.h"
#include "ColorBuffer.h"
#include "CommandContext.h"
#include "RootSignature.h"
#include "Engine/EngineLog.h"
#include "DirectXTK12/Inc/ScreenGrab.h"
#include "SamplerManager.h"
#include "CommandListManager.h"
#include "CommandSignature.h"
#include "Engine/EngineAdjust.h"
#include "GPUTimeManager.h"
#include "TextureManager.h"
#include "PostProcessing/PostProcessing.h"

//Shaders
#include "CompiledShaders/PresentSDRPS.h"
#include "CompiledShaders/ScreenQuadVS.h"
#include "CompiledShaders/BufferCopyPS.h"
#include "CompiledShaders/PresentHDRPS.h"

// 该宏决定是否检测是否有 HDR 显示并启用 HDR10 输出。
// 目前，在启用 HDR 显示的情况下，像素放大功能被破坏。
#define CONDITIONALLY_ENABLE_HDR_OUTPUT 1


#if defined(NTDDI_WIN10_RS2) && (NTDDI_VERSION >= NTDDI_WIN10_RS2)
#include <dxgi1_6.h>
#else
#include <dxgi1_4.h>    // For WARP
#endif
#include <winreg.h>        // To read the registry
#include <imgui.h>
#include "FSR.h"
#include <dxgidebug.h>
#include "DLSS.h"

namespace GlareEngine
{
	using namespace GlareEngine::Math;

	namespace GameCore
	{
		extern HWND g_hWnd;
	}

	bool s_LimitTo30Hz = false;

	namespace
	{
		float s_FrameTime = 0.0f;
		uint64_t s_FrameIndex = 0;
		float s_FrameStartTick = 0;
	}

	namespace Display
	{
		void InitializePersentPSO();

		void PreparePresentLDR();
		void PreparePresentHDR();

		ColorBuffer* CurrentSceneColorBuffer = nullptr;

		const uint32_t MaxNativeWidth = 3840;
		const uint32_t MaxNativeHeight = 2160;
		const uint32_t NumPredefinedResolutions = 6;

		enum eResolution { E720p, E900p, E1080p, E1440p, E1800p, E2160p };

		const char* ResolutionLabels[] = { "1280x720", "1600x900", "1920x1080", "2560x1440", "3200x1800", "3840x2160" };
		//Use 900P
		EnumVar TargetResolution(E900p, NumPredefinedResolutions, ResolutionLabels);

		bool s_EnableVSync = false;

		bool g_bEnableHDROutput = false;

		//Color range
		NumVar g_HDRPaperWhite(200.0f, 100.0f, 500.0f, 50.0f);
		NumVar g_MaxDisplayLuminance(1000.0f, 500.0f, 10000.0f, 100.0f);

		const char* HDRModeLabels[] = { "HDR", "SDR", "Side-by-Side" };
		EnumVar HDRDebugMode(0, 3, HDRModeLabels);

		uint32_t g_NativeWidth = 0;
		uint32_t g_NativeHeight = 0;
		uint32_t g_DisplayWidth = DEAFAULT_DISPLAY_SIZE_X;
		uint32_t g_DisplayHeight = DEAFAULT_DISPLAY_SIZE_Y;
		uint32_t g_RenderWidth;
		uint32_t g_RenderHeight;

		float g_FSRUpscaleRatio = 1.0f;
		bool  g_bFSRUpscale = true;
		bool  g_bDLSSUpscale = true;

		ColorBuffer g_PreDisplayBuffer;

		static std::unique_ptr<RHI::D3D12RHI> s_Device;

		void ResolutionToUINT(eResolution res, uint32_t& NativeWidth, uint32_t& NativeHeight)
		{
			switch (res)
			{
			default:
			case E720p:
				NativeWidth = 1280;
				NativeHeight = 720;
				break;
			case E900p:
				NativeWidth = 1600;
				NativeHeight = 900;
				break;
			case E1080p:
				NativeWidth = 1920;
				NativeHeight = 1080;
				break;
			case E1440p:
				NativeWidth = 2560;
				NativeHeight = 1440;
				break;
			case E1800p:
				NativeWidth = 3200;
				NativeHeight = 1800;
				break;
			case E2160p:
				NativeWidth = 3840;
				NativeHeight = 2160;
				break;
			}
		}

		void SetNativeResolution(void)
		{
			uint32_t NativeWidth, NativeHeight;

			ResolutionToUINT(eResolution((int)TargetResolution), NativeWidth, NativeHeight);

			if (g_NativeWidth == NativeWidth && g_NativeHeight == NativeHeight)
				return;

			//EngineLog::AddLog(L"Changing native resolution to %ux%u", NativeWidth, NativeHeight);

			g_NativeWidth = NativeWidth;
			g_NativeHeight = NativeHeight;

			s_Device->WaitIdle();

			//Resize Render Buffer
			InitializeRenderingBuffers(NativeWidth, NativeHeight);
		}

		//SwapChainFormat
		DXGI_FORMAT g_SwapChainFormat = DXGI_FORMAT_R10G10B10A2_UNORM;

		RootSignature s_PresentRS;
		GraphicsPSO s_PresentPSO;
		GraphicsPSO PresentSDRPS;
		GraphicsPSO PresentHDRPS;
	}


	ColorBuffer& Display::GetCurrentBuffer()
	{
		return s_Device->BackBuffer();
	}

	ColorBuffer& Display::GetCurrentSceneColorBufferBuffer()
	{
		return *CurrentSceneColorBuffer;
	}
	

	void Display::CheckHDRSupport()
	{
		//检查是否支持HDR
#if CONDITIONALLY_ENABLE_HDR_OUTPUT && defined(NTDDI_WIN10_RS2) && (NTDDI_VERSION >= NTDDI_WIN10_RS2)
		{
			IDXGISwapChain4* swapChain = GetSwapChain();
			if (!swapChain)
				return;
			ComPtr<IDXGIOutput> output;
			ComPtr<IDXGIOutput6> output6;
			DXGI_OUTPUT_DESC1 outputDesc;
			UINT colorSpaceSupport;

			// Query support for ST.2084 on the display and set the color space accordingly
			if (SUCCEEDED(swapChain->GetContainingOutput(&output)) &&
				SUCCEEDED(output.As(&output6)) &&
				SUCCEEDED(output6->GetDesc1(&outputDesc)) &&
				outputDesc.ColorSpace == DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020 &&
				SUCCEEDED(swapChain->CheckColorSpaceSupport(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020, &colorSpaceSupport)) &&
				(colorSpaceSupport & DXGI_SWAP_CHAIN_COLOR_SPACE_SUPPORT_FLAG_PRESENT) &&
				SUCCEEDED(swapChain->SetColorSpace1(DXGI_COLOR_SPACE_RGB_FULL_G2084_NONE_P2020)))
			{
				g_bEnableHDROutput = true;
				EngineLog::AddLog(L"HDR Output is Support!");
			}
			else
			{
				EngineLog::AddLog(L"HDR Output is not Support!");
			}
		}
#endif
	}

	void Display::InitializePersentPSO()
	{
		s_PresentRS.Reset(4, 2);
		s_PresentRS[0].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_SRV, 0, 2);
		s_PresentRS[1].InitAsConstants(0, 6, D3D12_SHADER_VISIBILITY_ALL);
		s_PresentRS[2].InitAsBufferSRV(2, D3D12_SHADER_VISIBILITY_PIXEL);
		s_PresentRS[3].InitAsDescriptorRange(D3D12_DESCRIPTOR_RANGE_TYPE_UAV, 0, 1);
		s_PresentRS.InitStaticSampler(0, SamplerLinearWrapDesc);
		s_PresentRS.InitStaticSampler(1, SamplerPointClampDesc);
		s_PresentRS.Finalize(L"Present");

		// Initialize Present PSOs
		s_PresentPSO.SetRootSignature(s_PresentRS);
		s_PresentPSO.SetRasterizerState(RasterizerTwoSided);
		s_PresentPSO.SetBlendState(BlendPreMultiplied);
		s_PresentPSO.SetDepthStencilState(DepthStateDisabled);
		s_PresentPSO.SetSampleMask(0xFFFFFFFF);
		s_PresentPSO.SetInputLayout(0, nullptr);
		s_PresentPSO.SetPrimitiveTopologyType(D3D12_PRIMITIVE_TOPOLOGY_TYPE_TRIANGLE);
		s_PresentPSO.SetVertexShader(g_pScreenQuadVS, sizeof(g_pScreenQuadVS));
		s_PresentPSO.SetPixelShader(g_pBufferCopyPS, sizeof(g_pBufferCopyPS));
		s_PresentPSO.SetRenderTargetFormat(g_SwapChainFormat, DXGI_FORMAT_UNKNOWN);
		s_PresentPSO.Finalize();

		//Create SDR PSO
		PresentSDRPS.RuntimePSOCopy(s_PresentPSO);
		PresentSDRPS.SetBlendState(BlendDisable);
		PresentSDRPS.SetPixelShader(g_pPresentSDRPS, sizeof(g_pPresentSDRPS));
		PresentSDRPS.Finalize();

		//Create HDR PSO
		PresentHDRPS.RuntimePSOCopy(PresentSDRPS);
		PresentHDRPS.SetPixelShader(g_pPresentHDRPS, sizeof(g_pPresentHDRPS));
		DXGI_FORMAT SwapChainFormats[2] = { DXGI_FORMAT_R10G10B10A2_UNORM, DXGI_FORMAT_R10G10B10A2_UNORM };
		PresentHDRPS.SetRenderTargetFormats(2, SwapChainFormats, DXGI_FORMAT_UNKNOWN);
		PresentHDRPS.Finalize();

#if	USE_RUNTIME_PSO
		RuntimePSOManager::Get().RegisterPSO(&s_PresentPSO, GET_SHADER_PATH("Misc/ScreenQuadVS.hlsl"), D3D12_SHVER_VERTEX_SHADER);
		RuntimePSOManager::Get().RegisterPSO(&s_PresentPSO, GET_SHADER_PATH("Present/BufferCopyPS.hlsl"), D3D12_SHVER_PIXEL_SHADER);
		RuntimePSOManager::Get().RegisterPSO(&PresentSDRPS, GET_SHADER_PATH("Misc/ScreenQuadVS.hlsl"), D3D12_SHVER_VERTEX_SHADER);
		RuntimePSOManager::Get().RegisterPSO(&PresentSDRPS, GET_SHADER_PATH("Present/PresentSDRPS.hlsl"), D3D12_SHVER_PIXEL_SHADER);
		RuntimePSOManager::Get().RegisterPSO(&PresentHDRPS, GET_SHADER_PATH("Misc/ScreenQuadVS.hlsl"), D3D12_SHVER_VERTEX_SHADER);
		RuntimePSOManager::Get().RegisterPSO(&PresentHDRPS, GET_SHADER_PATH("Present/PresentHDRPS.hlsl"), D3D12_SHVER_PIXEL_SHADER);
#endif
	}

	void Display::PreparePresent()
	{
		bool fsrReady = Render::GetAntiAliasingType() == Render::AntiAliasingType::FSR &&
		                FSR::GetInstance()->IsReady();
		bool dlssReady = Render::GetAntiAliasingType() == Render::AntiAliasingType::DLSS &&
		                 DLSS::GetInstance()->IsDLSSInitialized();

		if (fsrReady || dlssReady)
		{
			CurrentSceneColorBuffer = &g_SceneFullScreenBuffer;
		}
		else
		{
			CurrentSceneColorBuffer = ScreenProcessing::GetLastPostprocessRT();
			CurrentSceneColorBuffer = CurrentSceneColorBuffer ? CurrentSceneColorBuffer : &g_SceneColorBuffer;
		}

		if (g_bEnableHDROutput)
			PreparePresentHDR();
		else
			PreparePresentLDR();
	}

	void Display::PreparePresentLDR()
	{
		GraphicsContext& Context = GraphicsContext::Begin(L"Prepare Present LDR");

		// We're going to be reading these buffers to write to the swap chain buffer(s)
		Context.TransitionResource(*CurrentSceneColorBuffer, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);

		Context.SetRootSignature(s_PresentRS);
		Context.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		// Copy (and convert) the LDR buffer to the back buffer
		Context.SetDynamicDescriptor(0, 0, CurrentSceneColorBuffer->GetSRV());;

		Context.SetPipelineState(GET_PSO(PresentSDRPS));
		Context.TransitionResource(GetCurrentBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET);
		Context.SetRenderTarget(GetCurrentBuffer().GetRTV());
		Context.SetViewportAndScissor(0, 0, g_DisplayWidth, g_DisplayHeight);
		Context.Draw(3);
		// Close the final context to be executed before frame present.
		Context.TransitionResource(GetCurrentBuffer(), D3D12_RESOURCE_STATE_PRESENT);
		Context.Finish();
	}

	void Display::PreparePresentHDR()
	{
		GraphicsContext& Context = GraphicsContext::Begin(L"Prepare Present HDR");
		// We're going to be reading these buffers to write to the swap chain buffer(s)
		Context.TransitionResource(*CurrentSceneColorBuffer, D3D12_RESOURCE_STATE_PIXEL_SHADER_RESOURCE);
		Context.TransitionResource(GetCurrentBuffer(), D3D12_RESOURCE_STATE_RENDER_TARGET);

		Context.SetRootSignature(s_PresentRS);
		Context.SetPrimitiveTopology(D3D_PRIMITIVE_TOPOLOGY_TRIANGLELIST);

		Context.SetDynamicDescriptor(0, 0, CurrentSceneColorBuffer->GetSRV());

		D3D12_CPU_DESCRIPTOR_HANDLE RTVs[] =
		{
			GetCurrentBuffer().GetRTV()
		};

		Context.SetPipelineState(GET_PSO(PresentHDRPS));
		Context.SetRenderTargets(_countof(RTVs), RTVs);
		Context.SetViewportAndScissor(0, 0, g_DisplayWidth, g_DisplayHeight);
		struct Constants
		{
			float RcpDstWidth;
			float RcpDstHeight;
			float PaperWhite;
			float MaxBrightness;
			int32_t DebugMode;
		};
		Constants consts = { 1.0f / g_NativeWidth, 1.0f / g_NativeHeight,
			(float)g_HDRPaperWhite, (float)g_MaxDisplayLuminance, (int32_t)HDRDebugMode };
		Context.SetConstantArray(1, sizeof(Constants) / 4, (float*)&consts);
		Context.Draw(3);
		// Close the final context to be executed before frame present.
		Context.Finish();
	}

	uint64_t Display::GetFrameCount(void)
	{
		return s_FrameIndex;
	}

	float Display::GetFrameTime(void)
	{
		return s_FrameTime;
	}

	float Display::GetFrameRate(void)
	{
		return  s_FrameTime == 0.0f ? 0.0f : 1.0f / s_FrameTime;
	}

	bool Display::IsInitialized()
	{
		return s_Device != nullptr;
	}

	IDXGISwapChain4* Display::GetSwapChain()
	{
		return s_Device ? s_Device->SwapChain() : nullptr;
	}

	void Display::Initialize(bool vulkanPresent)
	{
		auto device = RHI::CreateD3D12RHI(true, vulkanPresent);
		device->Initialize({ GameCore::g_hWnd, g_DisplayWidth, g_DisplayHeight, s_EnableVSync });
		s_Device = std::move(device);
		g_bEnableHDROutput = false;
		CheckHDRSupport();
		SetNativeResolution();
		InitializePersentPSO();
	}

	void Display::Shutdown(void)
	{
		g_PreDisplayBuffer.Destroy();
		s_Device.reset();
	}

	void Display::Present(void)
	{
		s_Device->Present();

		float CurrentTick = GameTimer::TotalTime();

		if (s_EnableVSync)
		{
			// 启用 VSync 后，帧之间的时间步长变为 16.666 ms 的倍数。 
			//我们需要添加逻辑以在 1 和 2（或 3 个字段）之间变化。 
			//这个增量时间还决定了前一帧应该显示多长时间（即当前间隔）。
			s_FrameTime = (s_LimitTo30Hz ? 2.0f : 1.0f) / 60.0f;
		}
		else
		{
			//自由运行时，保留最近的总帧时间作为下一帧模拟的时间步长。 
			//这不是非常准确，但假设帧时间平滑变化，它应该足够接近。
			s_FrameTime = CurrentTick - s_FrameStartTick;
		}

		s_FrameStartTick = CurrentTick;

		++s_FrameIndex;

		SetNativeResolution();
	}

	void Display::Resize(uint32_t width, uint32_t height)
	{
		assert(IsInitialized());

		// Check for invalid window dimensions
		if (width == 0 || height == 0)
			return;

		// Check for an unneeded resize
		if (width == g_DisplayWidth && height == g_DisplayHeight)
			return;

		if (Render::GetAntiAliasingType() == Render::AntiAliasingType::FSR)
		{
			g_RenderWidth = width / g_FSRUpscaleRatio;
			g_RenderHeight = height / g_FSRUpscaleRatio;
		}
		else if (Render::GetAntiAliasingType() == Render::AntiAliasingType::DLSS)
		{
			g_RenderWidth = width / DLSS::GetInstance()->GetUpscaleRatio();
			g_RenderHeight = height / DLSS::GetInstance()->GetUpscaleRatio();
		}
		else
		{
			g_RenderWidth = width;
			g_RenderHeight = height;
		}

		g_DisplayWidth = width;
		g_DisplayHeight = height;

		static int logIndex = EngineLog::AddLog(L"Changing Display resolution to %ux%u", g_DisplayWidth, g_DisplayHeight);

		static int logRenderResolutionIndex = EngineLog::AddLog(L"Changing Render resolution to %ux%u", g_RenderWidth, g_RenderHeight);

		EngineLog::ReplaceLog(logRenderResolutionIndex - 1, (wchar_t*)L"Changing Render resolution to %ux%u", g_RenderWidth, g_RenderHeight);

		EngineLog::ReplaceLog(logIndex - 1, (wchar_t*)L"Changing Display resolution to %ux%u", g_DisplayWidth, g_DisplayHeight);

		//g_PreDisplayBuffer.Create(L"PreDisplay Buffer", width, height, 1, g_SwapChainFormat);

		s_Device->Resize(width, height);

		ResizeDisplayDependentBuffers(g_RenderWidth, g_RenderHeight);
	}
}