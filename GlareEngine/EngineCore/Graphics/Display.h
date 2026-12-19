#pragma once

#include <cstdint>
#include <dxgi1_5.h>
#include "ColorBuffer.h"

namespace GlareEngine
{
    namespace Display
    {
        extern uint32_t g_DisplayWidth;
        extern uint32_t g_DisplayHeight;
		extern uint32_t g_RenderWidth;
		extern uint32_t g_RenderHeight;

		extern float g_FSRUpscaleRatio;
        extern bool  g_bFSRUpscale;
        extern bool  g_bDLSSUpscale;

        extern bool g_bEnableHDROutput;
        IDXGISwapChain4* GetSwapChain();
        bool IsInitialized();
        extern NumVar g_HDRPaperWhite;
        extern NumVar g_MaxDisplayLuminance;
        extern DXGI_FORMAT g_SwapChainFormat;

        // Returns the number of elapsed frames since application start
        uint64_t GetFrameCount(void);

        void CheckHDRSupport();

        // The amount of time elapsed during the last completed frame.The CPU and/or
        // GPU may be idle during parts of the frame.The frame time measures the time
        // between calls to present each frame.
        float GetFrameTime(void);

        // The total number of frames per second
        float GetFrameRate(void);
 
        void Initialize(bool vulkanPresent = false);
        void Shutdown(void);
        void Present(void);
        void Resize(uint32_t width, uint32_t height);
        void PreparePresent();

        ColorBuffer& GetCurrentBuffer();
        ColorBuffer& GetCurrentSceneColorBufferBuffer();
    };

}