// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Core/StartupWindow.h"

#include "Lux/Core/Version.h"
#include "Lux/ImGui/Colors.h"

#ifndef WIN32_LEAN_AND_MEAN
	#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
	#define NOMINMAX
#endif
#include <Windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <iterator>
#include <mutex>
#include <thread>

namespace Lux::StartupWindow {

	namespace {

		using namespace StartupCard;

		constexpr const wchar_t* k_WindowClass = L"LuxStudioStartup";
		constexpr UINT_PTR k_AnimationTimer = 1;
		constexpr UINT k_FrameMilliseconds = 33;
		constexpr UINT k_CloseMessage = WM_APP;
		constexpr int k_SecondsShownAfter = 3; // a step longer than this shows how long it has run
		// The two weights the card uses; private to this process while the window is up.
		constexpr const wchar_t* k_FontFiles[] = {
			L"Resources/Fonts/Bricolage_Grotesque/static/BricolageGrotesque-Bold.ttf",
			L"Resources/Fonts/IBMPlexSans/IBMPlexSans-Regular.ttf"};

		std::mutex s_StatusMutex;
		std::string s_Status = "Starting";
		float s_Progress = 0.0f;
		std::chrono::steady_clock::time_point s_StepStart;

		std::thread s_Thread;
		std::atomic<HWND> s_Window = nullptr;
		std::atomic<bool> s_Stop = false;

		// A std::thread still joinable at static destruction ends the process, so no exit path may skip Close.
		struct Guard
		{
			~Guard() { Close(); }
		} s_Guard;

		// Colors.h holds ImGui's packed RGBA, which is a COLORREF with an alpha byte.
		constexpr COLORREF ToColorRef(uint32_t color) { return color & 0x00FFFFFFu; }

		struct Card
		{
			int Dpi = 96;
			HDC Background = nullptr; // everything that does not change
			HDC Frame = nullptr;	  // what is copied to the window
			HFONT WordmarkFont = nullptr;
			HFONT TextFont = nullptr;

			int S(int value) const { return MulDiv(value, Dpi, 96); }

			static void Fill(HDC dc, int left, int top, int right, int bottom, uint32_t color)
			{
				const RECT rect{left, top, right, bottom};
				SetDCBrushColor(dc, ToColorRef(color));
				FillRect(dc, &rect, static_cast<HBRUSH>(GetStockObject(DC_BRUSH)));
			}

			static void Text(HDC dc, HFONT font, RECT rect, UINT format, uint32_t color, const std::string& text)
			{
				SelectObject(dc, font);
				SetBkMode(dc, TRANSPARENT);
				SetTextColor(dc, ToColorRef(color));
				wchar_t wide[256];
				const int length = MultiByteToWideChar(CP_UTF8, 0, text.data(), static_cast<int>(std::min<size_t>(text.size(), std::size(wide))), wide, static_cast<int>(std::size(wide)));
				DrawTextW(dc, wide, length, &rect, format | DT_SINGLELINE | DT_NOPREFIX);
			}

			void Create(int dpi)
			{
				Dpi = dpi;
				const auto font = [this](int size, int weight, const wchar_t* family)
				{
					return CreateFontW(-S(size), 0, 0, 0, weight, FALSE, FALSE, FALSE, DEFAULT_CHARSET, OUT_TT_PRECIS,
									   CLIP_DEFAULT_PRECIS, ANTIALIASED_QUALITY, DEFAULT_PITCH, family);
				};
				WordmarkFont = font(WordmarkSize, FW_BOLD, L"Bricolage Grotesque");
				TextFont = font(TextSize, FW_NORMAL, L"IBM Plex Sans");

				const auto surface = [this]
				{
					BITMAPINFO info = {};
					info.bmiHeader.biSize = sizeof(BITMAPINFOHEADER);
					info.bmiHeader.biWidth = S(Width);
					info.bmiHeader.biHeight = -S(Height); // top-down
					info.bmiHeader.biPlanes = 1;
					info.bmiHeader.biBitCount = 32;
					void* pixels = nullptr;
					HDC dc = CreateCompatibleDC(nullptr);
					if (HBITMAP bitmap = CreateDIBSection(dc, &info, DIB_RGB_COLORS, &pixels, nullptr, 0))
						DeleteObject(SelectObject(dc, bitmap)); // the stock bitmap ignores the delete
					return dc;
				};
				Background = surface();
				Frame = surface();

				Fill(Background, 0, 0, S(Width), S(Height), Colors::Brand::ground);
				const int pitch = S(DotPitch), dot = std::max(1, S(DotSize));
				for (int y = pitch / 2; y + dot < S(StatusY); y += pitch)
					for (int x = S(DotGridLeft) + pitch / 2; x < S(Width); x += pitch)
						Fill(Background, x, y, x + dot, y + dot, Colors::Theme::muted);

				const int cell = S(MarkSize) / 3, x = S(MarkX), y = S(MarkY), clear = S(MarkClearSpace);
				Fill(Background, x - clear, y - clear, x + cell * 3 + clear, y + cell * 3 + clear, Colors::Brand::ground);
				Fill(Background, x, y, x + cell, y + cell * 3, Colors::Brand::ink);
				Fill(Background, x + cell, y + cell * 2, x + cell * 3, y + cell * 3, Colors::Brand::ink);
				Fill(Background, x + cell * 2, y, x + cell * 3, y + cell, Colors::Brand::lux);

				const RECT wordmark{S(Margin), S(WordmarkY), S(MarkX), S(VersionY)};
				Text(Background, WordmarkFont, wordmark, DT_LEFT | DT_TOP, Colors::Brand::ink, LUX_EDITOR_NAME);
				const RECT version{S(Margin) + S(2), S(VersionY), S(MarkX), S(VersionY + TextSize * 2)};
				Text(Background, TextFont, version, DT_LEFT | DT_TOP, Colors::Brand::inkMuted, LUX_VERSION_DISPLAY);

				const auto border = [&](int left, int top, int right, int bottom)
				{ Fill(Background, left, top, right, bottom, Colors::Brand::line); };
				border(0, 0, S(Width), 1);
				border(0, 0, 1, S(Height));
				border(S(Width) - 1, 0, S(Width), S(Height));
				border(0, S(Height) - S(BarHeight), S(Width), S(Height));
			}

			// `phase` (0..1) is where the light passing over the finished part of the bar is.
			void Paint(float progress, const std::string& status, int seconds, float phase)
			{
				BitBlt(Frame, 0, 0, S(Width), S(Height), Background, 0, 0, SRCCOPY);

				const int top = S(StatusY), bottom = S(StatusY + TextSize * 2 - 6);
				RECT text{S(Margin) + S(2), top, S(Width - Margin), bottom};
				if (seconds >= k_SecondsShownAfter)
				{
					Text(Frame, TextFont, text, DT_RIGHT | DT_VCENTER, Colors::Brand::inkMuted, std::format("{} s", seconds));
					text.right -= S(48);
				}
				Text(Frame, TextFont, text, DT_LEFT | DT_VCENTER | DT_END_ELLIPSIS, Colors::Brand::ink, status);

				const int barTop = S(Height) - S(BarHeight);
				const int end = static_cast<int>(static_cast<float>(S(Width)) * progress);
				Fill(Frame, 0, barTop, end, S(Height), Colors::Brand::lux);
				const int light = S(72), start = static_cast<int>(static_cast<float>(S(Width) + light) * phase) - light;
				if (std::min(start + light, end) > std::max(start, 0))
					Fill(Frame, std::max(start, 0), barTop, std::min(start + light, end), S(Height), Colors::Brand::ink);
			}

			void Destroy()
			{
				for (HDC dc : {Background, Frame})
				{
					HGDIOBJ bitmap = GetCurrentObject(dc, OBJ_BITMAP);
					DeleteDC(dc);
					DeleteObject(bitmap);
				}
				DeleteObject(WordmarkFont);
				DeleteObject(TextFont);
			}
		};

		Card s_Card; // window thread only

		void PaintWindow(HDC dc)
		{
			using namespace std::chrono;
			const auto now = steady_clock::now();
			std::string status;
			float progress;
			int seconds;
			{
				std::scoped_lock lock(s_StatusMutex);
				status = s_Status;
				progress = s_Progress;
				seconds = static_cast<int>(duration_cast<std::chrono::seconds>(now - s_StepStart).count());
			}
			constexpr long long period = 1600;
			const long long time = duration_cast<milliseconds>(now.time_since_epoch()).count() % period;
			s_Card.Paint(progress, status, seconds, static_cast<float>(time) / static_cast<float>(period));
			BitBlt(dc, 0, 0, s_Card.S(Width), s_Card.S(Height), s_Card.Frame, 0, 0, SRCCOPY);
		}

		LRESULT CALLBACK Procedure(HWND window, UINT message, WPARAM wParam, LPARAM lParam)
		{
			switch (message)
			{
			case WM_PAINT:
			{
				PAINTSTRUCT paint;
				PaintWindow(BeginPaint(window, &paint));
				EndPaint(window, &paint);
				return 0;
			}
			case WM_TIMER:
				InvalidateRect(window, nullptr, FALSE);
				return 0;
			case WM_ERASEBKGND:
				return 1;
			case WM_NCHITTEST:
				return HTCAPTION; // drag it from anywhere
			case WM_CLOSE:
				return 0; // the application closes it; ending the load halfway is not supported
			case k_CloseMessage:
				DestroyWindow(window);
				return 0;
			case WM_DESTROY:
				PostQuitMessage(0);
				return 0;
			default:
				return DefWindowProcW(window, message, wParam, lParam);
			}
		}

		void Run()
		{
			for (const wchar_t* file : k_FontFiles)
				AddFontResourceExW(file, FR_PRIVATE, nullptr);
			s_Card.Create(static_cast<int>(GetDpiForSystem()));

			const HINSTANCE instance = GetModuleHandleW(nullptr);
			WNDCLASSW windowClass = {};
			windowClass.lpfnWndProc = Procedure;
			windowClass.hInstance = instance;
			windowClass.lpszClassName = k_WindowClass;
			windowClass.hCursor = LoadCursorW(nullptr, IDC_ARROW);
			windowClass.hIcon = LoadIconW(instance, L"GLFW_ICON"); // Editor.rc; the taskbar button's icon
			RegisterClassW(&windowClass);

			RECT area = {};
			SystemParametersInfoW(SPI_GETWORKAREA, 0, &area, 0);
			const int width = s_Card.S(Width), height = s_Card.S(Height);
			HWND window = CreateWindowExW(WS_EX_APPWINDOW, k_WindowClass, L"" LUX_EDITOR_NAME, WS_POPUP,
										  area.left + (area.right - area.left - width) / 2,
										  area.top + (area.bottom - area.top - height) / 2, width, height, nullptr,
										  nullptr, instance, nullptr);
			if (window)
			{
				SetTimer(window, k_AnimationTimer, k_FrameMilliseconds, nullptr);
				ShowWindow(window, SW_SHOWNORMAL);
				SetForegroundWindow(window);
				s_Window = window;
				if (s_Stop) // Close ran before there was a window to tell
					DestroyWindow(window);

				MSG message;
				while (GetMessageW(&message, nullptr, 0, 0) > 0)
					DispatchMessageW(&message);
				s_Window = nullptr;
			}

			UnregisterClassW(k_WindowClass, instance);
			s_Card.Destroy();
			for (const wchar_t* file : k_FontFiles)
				RemoveFontResourceExW(file, FR_PRIVATE, nullptr);
		}

	}

	void Open()
	{
		if (s_Thread.joinable())
			return;

		// Before any window exists. GLFW asks for the same later and finds it set.
		SetProcessDpiAwarenessContext(DPI_AWARENESS_CONTEXT_PER_MONITOR_AWARE_V2);
		s_StepStart = std::chrono::steady_clock::now();
		s_Stop = false;
		s_Thread = std::thread(Run);
	}

	bool IsOpen()
	{
		return s_Thread.joinable();
	}

	void SetStatus(float progress, std::string status)
	{
		if (!IsOpen())
			return;

		std::scoped_lock lock(s_StatusMutex);
		s_Progress = std::max(s_Progress, std::clamp(progress, 0.0f, 1.0f));
		if (s_Status != status)
			s_StepStart = std::chrono::steady_clock::now();
		s_Status = std::move(status);
	}

	void Close()
	{
		if (!IsOpen())
			return;

		s_Stop = true;
		if (HWND window = s_Window)
			PostMessageW(window, k_CloseMessage, 0, 0);
		s_Thread.join();
	}

}
