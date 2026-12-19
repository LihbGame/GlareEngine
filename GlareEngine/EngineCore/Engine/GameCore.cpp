#include "Graphics/CommandContext.h"
#include "Graphics/GraphicsCore.h"
#include "GameCore.h"
#include "ModelViewer/ModelViewer.h"
#include <chrono>
#include <stdexcept>
#include "GameTimer.h"
#include "EngineInput.h"
#include "Graphics/BufferManager.h"
#include "EngineAdjust.h"
#include "EngineProfiling.h"
#include "EngineGUI.h"
#include "PostProcessing/PostProcessing.h"
#include "Engine/Tools/RuntimePSOManager.h"
#include "Engine/SystemTime.h"

#include <dwmapi.h>
#include <windowsx.h>
#include "resource.h"

#define CURSOR_NAME "../Resource/Textures/ICONS/Anime Cursor/AnimeCursor2.ani"
#define CURSOR_SIZENWSE "../Resource/Textures/ICONS/Cursor/dgn1.cur"
#define CURSOR_SIZENS "../Resource/Textures/ICONS/Cursor/vert.cur"
#define CURSOR_SIZEWE "../Resource/Textures/ICONS/Cursor/horz.cur"

#pragma comment(lib, "runtimeobject.lib")
#pragma comment(lib, "Dwmapi.lib")
namespace GlareEngine
{
	namespace DirectX12Graphics
	{
		//extern ColorBuffer g_GenMipsBuffer;
	}
}



namespace GlareEngine
{
	namespace GameCore
	{
		using namespace GlareEngine::Display;

		GameApp* GameApp::mGameApp = nullptr;
		HWND g_hWnd = nullptr;
		HCURSOR gCursor = nullptr;
		HCURSOR gCursorSizeNWSE = nullptr;
		HCURSOR gCursorSizeNS = nullptr;
		HCURSOR gCursorSizeWE = nullptr;


		static bool gExit = false;
		static std::exception_ptr s_WindowError;

		LRESULT CALLBACK MainWndProc(HWND hwnd, UINT msg, WPARAM wParam, LPARAM lParam)
		{
			try
			{
				return GameApp::GetApp()->MsgProc(hwnd, msg, wParam, lParam);
			}
			catch (...)
			{
				// Do not unwind through a Win32 callback during resize or presentation.
				s_WindowError = std::current_exception();
				gExit = true;
				return 0;
			}
		}

		LRESULT CALLBACK ViewerWndProc(HWND window, UINT msg, WPARAM key, LPARAM data)
		{
			if (msg == WM_CLOSE || (msg == WM_KEYDOWN && key == VK_ESCAPE))
			{
				PostQuitMessage(0);
				return 0;
			}
			return DefWindowProc(window, msg, key, data);
		}

		void InitializeWindow(HINSTANCE hand, const wchar_t* className, bool viewer)
		{
			HINSTANCE hInst = hand;

			gCursor = LoadCursorFromFileA(CURSOR_NAME);
			gCursorSizeNWSE = LoadCursorFromFileA(CURSOR_SIZENWSE);
			gCursorSizeNS = LoadCursorFromFileA(CURSOR_SIZENS);
			gCursorSizeWE = LoadCursorFromFileA(CURSOR_SIZEWE);

			// Register class
			WNDCLASSEX wcex;
			wcex.cbSize = sizeof(WNDCLASSEX);
			wcex.style = CS_HREDRAW | CS_VREDRAW;
			wcex.lpfnWndProc = viewer ? ViewerWndProc : MainWndProc;
			wcex.cbClsExtra = 0;
			wcex.cbWndExtra = 0;
			wcex.hInstance = hInst;
			wcex.hIcon = LoadIcon(hInst, MAKEINTRESOURCE(IDI_ICON5));
			wcex.hCursor = gCursor;// LoadCursor(hInst, MAKEINTRESOURCE(IDC_CURSOR1));
			wcex.hbrBackground = (HBRUSH)GetStockObject(BLACK_BRUSH);
			wcex.lpszMenuName = nullptr;
			wcex.lpszClassName = className;
			wcex.hIconSm = LoadIcon(hInst, MAKEINTRESOURCE(IDI_ICON6));
			if (!RegisterClassEx(&wcex))
			{
				DWORD dwerr = GetLastError();
				MessageBox(0, L"RegisterClass Failed.", 0, 0);
				return;
			}
			// Create window
			RECT rc = { 0, 0,(LONG)g_DisplayWidth, (LONG)g_DisplayHeight };
			const DWORD style = viewer ? WS_OVERLAPPEDWINDOW : WS_THICKFRAME | WS_MAXIMIZEBOX | WS_POPUPWINDOW;
			AdjustWindowRect(&rc, style, false);


			g_hWnd = CreateWindow(className, className, style, 100, 100,
				rc.right - rc.left, rc.bottom - rc.top, nullptr, nullptr, hInst, nullptr);

			assert(g_hWnd != 0);
		}

		void PreRender(GameApp& Game)
		{
			//Tone Mapping hdr or ldr
			Display::PreparePresent();
			//RenderUI
			Game.RenderUI();
			//Present
			Display::Present();
		}

		void InitializeApplication(GameApp& Game, bool vulkanPresent, bool& started)
		{
			//Core Initialize
			Display::Initialize(vulkanPresent);
			EngineInput::Initialize();
			EngineAdjust::Initialize();
			SystemTime::Initialize();
			GameTimer::Reset();
			
			//Game Initialize
			Game.Startup();
			started = true;
			Game.OnResize(Game.mClientWidth, Game.mClientHeight);
		}

		void TerminateApplication(GameApp& game, bool started)
		{
			if (!Display::IsInitialized())
				return;
#if USE_RUNTIME_PSO
			RuntimePSOManager::Get().SetStopRuntimePSOThread(true);
#endif
			// Scene loading can still be submitting texture uploads when the window closes.
			EngineThread::Get().Flush();
			g_CommandManager.IdleGPU();
			if (started)
				game.Cleanup();
			EngineInput::Shutdown();
			TextureManager::Shutdown();
			Display::Shutdown();
		}

		bool UpdateApplication(GameApp& Game)
		{
			GameTimer::Tick();
			float DeltaTime = Display::GetFrameTime();

			EngineProfiling::Update();
			EngineInput::Update(DeltaTime);
			EngineAdjust::Update(DeltaTime);

			//Update Game
			Game.Update(DeltaTime);
			//RenderScene
			Game.RenderScene();

			//ScreenProcessing::DrawBeforeToneMapping();

			//Tone Mapping hdr or ldr
			Display::PreparePresent();
			//RenderUI
			Game.RenderUI();
			//Present
			Display::Present();

			EngineProfiling::EndFrame();

			bool isDone = Game.IsDone();

#if USE_RUNTIME_PSO
			if (isDone)
			{
				RuntimePSOManager::Get().SetStopRuntimePSOThread(true);
			}
#endif
			return !isDone;
		}


		GameApp::GameApp()
		{
			// Only one GameApp can be constructed.
			assert(mGameApp == nullptr);
			mGameApp = this;
			//init MonitorInfo
			mMonitorInfo.cbSize = sizeof(MONITORINFO);
		}

		// Default implementation to be overridden by the application
		bool GameApp::IsDone(void)
		{
			return EngineInput::IsFirstPressed(EngineInput::kKey_Escape);
		}

		float GameApp::AspectRatio() const
		{
			return static_cast <float>(mClientWidth) / mClientHeight;
		}


		//void InitWindow(const wchar_t* className);
		LRESULT CALLBACK WndProc(HWND, UINT, WPARAM, LPARAM);

		static bool HasSwitch(const wchar_t* option)
		{
			for (int i = 1; i < __argc; ++i)
				if (_wcsicmp(__wargv[i], option) == 0)
					return true;
			return false;
		}

		static void RunViewer(RHI::Backend backend, bool smokeTest)
		{
			using Clock = std::chrono::steady_clock;
			auto device = RHI::Create(backend);
			uint32_t width = g_DisplayWidth;
			uint32_t height = g_DisplayHeight;
			device->Initialize({ g_hWnd, width, height, true });
			ModelViewer scene(*device);
			ShowWindow(g_hWnd, SW_SHOW);
			const auto start = Clock::now();
			uint32_t frames = 0;
			try
			{
				for (;;)
				{
					MSG msg{};
					while (PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
					{
						if (msg.message == WM_QUIT)
						{
							device->WaitIdle();
							return;
						}
						TranslateMessage(&msg);
						DispatchMessage(&msg);
					}
					RECT area{};
					GetClientRect(g_hWnd, &area);
					if (IsIconic(g_hWnd) || !area.right || !area.bottom)
					{
						WaitMessage();
						continue;
					}
					if (width != uint32_t(area.right) || height != uint32_t(area.bottom))
					{
						width = area.right;
						height = area.bottom;
						device->Resize(width, height);
					}
					const float clear[] = { 0.090f, 0.115f, 0.155f, 1.0f };
					if (auto* commands = device->BeginFrame(clear))
					{
						const float elapsed = std::chrono::duration<float>(Clock::now() - start).count();
						scene.Draw(*commands, float(width) / height, smokeTest ? -0.5f : elapsed * 0.35f - 0.5f);
						device->Present();
						if (smokeTest && ++frames == 8)
						{
							device->Resize(0, 0);
							if (device->BeginFrame(clear))
								throw std::runtime_error("Rendering continued on a suspended viewport");
							if (!SetWindowPos(g_hWnd, nullptr, 0, 0, 960, 640, SWP_NOMOVE | SWP_NOZORDER))
								throw std::runtime_error("Failed to resize the test window");
						}
						if (smokeTest && frames == 24)
							break;
					}
				}
			}
			catch (...)
			{
				device->WaitIdle();
				throw;
			}
			device->WaitIdle();
		}

		void RunApplication(GameApp& app, const wchar_t* className, HINSTANCE hand)
		{
			// Enable run-time memory check for debug builds.
#if defined(DEBUG) | defined(_DEBUG)
			_CrtSetDbgFlag(_CRTDBG_ALLOC_MEM_DF | _CRTDBG_LEAK_CHECK_DF);
#endif

			Microsoft::WRL::Wrappers::RoInitializeWrapper InitializeWinRT(RO_INIT_MULTITHREADED);
			ThrowIfFailed(InitializeWinRT);
			
			const bool vulkan = HasSwitch(L"-vulkan");
			const bool interop = HasSwitch(L"-vulkan-present");
			const bool smokeTest = HasSwitch(L"-rhi-test");
			const bool viewer = vulkan || smokeTest || HasSwitch(L"-rhi-viewer");
			if ((vulkan && HasSwitch(L"-dx12")) || (interop && viewer))
				throw std::invalid_argument("Conflicting renderer options");
			if (viewer)
			{
				InitializeWindow(hand, vulkan ? L"GlareEngine | Vulkan" : L"GlareEngine | D3D12", true);
				RunViewer(vulkan ? RHI::Backend::Vulkan : RHI::Backend::D3D12, smokeTest);
				DestroyWindow(g_hWnd);
				return;
			}

			InitializeWindow(hand, className, false);
			bool started = false;
			try
			{
				InitializeApplication(app, interop, started);
				PreRender(app);
				ShowWindow(g_hWnd, SW_SHOW);
				UpdateWindow(g_hWnd);
				do
				{
					MSG msg{};
					while (!gExit && PeekMessage(&msg, nullptr, 0, 0, PM_REMOVE))
					{
						TranslateMessage(&msg);
						DispatchMessage(&msg);
					}
				} while (!gExit && UpdateApplication(app));
			}
			catch (...)
			{
				TerminateApplication(app, started);
				throw;
			}
			TerminateApplication(app, started);
			if (s_WindowError)
				std::rethrow_exception(s_WindowError);
		}


		//Pretest  for windows 11
		enum DWMWINDOWATTRIBUTE
		{
			DWMWA_WINDOW_CORNER_PREFERENCE = 33
		};
		
		enum DWM_WINDOW_CORNER_PREFERENCE
		{
			DWMWCP_DEFAULT = 0,
			DWMWCP_DONOTROUND = 1,
			DWMWCP_ROUND = 2,
			DWMWCP_ROUNDSMALL = 3
		};


		//--------------------------------------------------------------------------------------
		// Called every time the application receives a message
		//--------------------------------------------------------------------------------------6
		LRESULT GameApp::MsgProc(HWND hWnd, UINT message, WPARAM wParam, LPARAM lParam)
		{
			switch (message)
			{
			case WM_NCCALCSIZE:
			{
				break;
			}

			//case WM_NCHITTEST:
			//{
			//	if (hWnd)
			//	{
			//		// Get the point in screen coordinates.
			//		// GET_X_LPARAM and GET_Y_LPARAM are defined in windowsx.h
			//		POINT point = { GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam) };
			//		// Map the point to client coordinates.
			//		::MapWindowPoints(nullptr, hWnd, &point, 1);
			//		// If the point is in your maximize button then return HTMAXBUTTON
			//		if (::PtInRect(&m_maximizeButtonRect, point))
			//		{
			//			return HTMAXBUTTON;
			//		}
			//	}
			//	break;
			//}

			case WM_CREATE:
			{
				//Apply rounded corners in desktop apps for Windows 11
				if (hWnd)
				{
					DWORD preference = DWMWCP_ROUND;
					DwmSetWindowAttribute(hWnd, DWMWA_WINDOW_CORNER_PREFERENCE, &preference, sizeof(preference));
				}
				break;
			}

			case WM_SIZE:
			{
				// Save the new client area dimensions.
				mClientWidth = LOWORD(lParam);
				mClientHeight = HIWORD(lParam);

				if (Display::IsInitialized())
				{
					if (wParam == SIZE_MINIMIZED)
					{
						mAppPaused = true;
						mMinimized = true;
						mMaximized = false;
						EngineGUI::mWindowMaxSize = false;
					}
					else if (wParam == SIZE_MAXIMIZED)
					{
						//monitor full screen
						//SetWindowPos(hWnd, NULL, 0, 0, GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN), 0);
						//SystemParametersInfo(SPI_GETWORKAREA, 0, &rect, 0);

						//Client area full screen
						RECT rect;
						DWORD flag = 0;
						GetMonitorInfo(MonitorFromWindow(hWnd, flag), &mMonitorInfo);
						rect = mMonitorInfo.rcWork;
						SetWindowPos(hWnd, NULL, rect.left, rect.top, rect.right- rect.left, rect.bottom- rect.top, 0);

						mAppPaused = false;
						mMinimized = false;
						EngineGUI::mWindowMaxSize = true;
						if (!mMaximized)
						{
							OnResize(mClientWidth, mClientHeight);
						}
						mMaximized = true;
					}
					else if (wParam == SIZE_RESTORED)
					{
						OnResize(mClientWidth, mClientHeight);
						UpdateApplication(*GameApp::GetApp());

						// Restoring from minimized state?
						if (mMinimized)
						{
							mAppPaused = false;
							mMinimized = false;
						}
						// Restoring from maximized state?
						else if (mMaximized)
						{
							mAppPaused = false;
							mMaximized = false;
							EngineGUI::mWindowMaxSize = false;
						}
						else if (mResizing)
						{
						}
						else // API call such as SetWindowPos or mSwapChain->SetFullscreenState.
						{
						}
					}
				}
				break;
			}

			case WM_ENTERSIZEMOVE:
				mAppPaused = true;
				mResizing = true;
				GameTimer::Stop();
				return 0;
			// WM_EXITSIZEMOVE is sent when the user releases the resize bars.
	        // Here we reset everything based on the new window dimensions.
			case WM_EXITSIZEMOVE:
				mAppPaused = false;
				mResizing = false;
				GameTimer::Start();
				break;
			case WM_LBUTTONDOWN:
			{
				OnMouseDown(wParam, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
				SystemParametersInfo(SPI_SETDRAGFULLWINDOWS, true, NULL, 0);
				//Drag-and-drop window implementation in the client area
				if (GET_Y_LPARAM(lParam) < 35 && GET_X_LPARAM(lParam) < (int)mClientWidth - 170)
				{
					ReleaseCapture();
					SendMessage(g_hWnd, WM_NCLBUTTONDOWN, HTCAPTION, NULL);
					SendMessage(g_hWnd, WM_LBUTTONUP, NULL, NULL);
				}
				//Drag to change window size
				if (!mMaximized)
				{
					if (mCursorType != CursorType::Count)
					{
						SendMessage(g_hWnd, WM_NCLBUTTONDOWN, HTCAPTION, NULL);
						SendMessage(g_hWnd, WM_LBUTTONUP, NULL, NULL);
						switch (mCursorType)
						{
						case CursorType::SIZENWSE:
							SetCursor(gCursorSizeNWSE);
							SendMessage(g_hWnd, WM_SYSCOMMAND, SC_SIZE | WMSZ_BOTTOMRIGHT, NULL);
							break;
						case CursorType::SIZENS:
							SetCursor(gCursorSizeNS);
							SendMessage(g_hWnd, WM_SYSCOMMAND, SC_SIZE | WMSZ_BOTTOM, NULL);
							break;
						case CursorType::SIZEWE:
							SetCursor(gCursorSizeWE);
							SendMessage(g_hWnd, WM_SYSCOMMAND, SC_SIZE | WMSZ_RIGHT, NULL);
							break;
						case CursorType::Count:
							break;
						default:
							break;
						}
					}
				}
				break;
			}
			case WM_MBUTTONDOWN:
			case WM_RBUTTONDOWN:
				OnMouseDown(wParam, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
				break;
			case WM_LBUTTONUP:
			case WM_MBUTTONUP:
			case WM_RBUTTONUP:
				OnMouseUp(wParam, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
				break;
			case WM_MOUSEMOVE:
				OnMouseMove(wParam, GET_X_LPARAM(lParam), GET_Y_LPARAM(lParam));
				break;
			case WM_KEYUP:
				if (wParam == VK_F1)
				{
					mIsHideUI = !mIsHideUI;
				}
				break;
			// Catch this message to prevent the window from becoming too small.
			case WM_GETMINMAXINFO:
				((MINMAXINFO*)lParam)->ptMinTrackSize.x = 800;
				((MINMAXINFO*)lParam)->ptMinTrackSize.y = 450;
				break;
			case WM_DESTROY:
			{
				PostQuitMessage(0); 
				gExit = true;
#if USE_RUNTIME_PSO
				RuntimePSOManager::Get().SetStopRuntimePSOThread(true);
#endif
				break;
			}
			default:
				return DefWindowProc(hWnd, message, wParam, lParam);
			}
			return 0;
		}
	}
}