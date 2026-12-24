// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Core/StartupWindow.h"

#include "Lux/Core/Version.h"
#include "Lux/ImGui/Colors.h"

// ImGui's copy, private to this file (imgui_draw.cpp compiles its own, also static).
#define STBTT_STATIC
#define STB_TRUETYPE_IMPLEMENTATION
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wunused-function"
#include <imstb_truetype.h>
#pragma GCC diagnostic pop

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <fstream>
#include <iterator>
#include <mutex>
#include <thread>
#include <vector>

// Last: the X11 headers define macros (None, Bool, Status, Always, ...) that break other headers.
#include <X11/Xatom.h>
#include <X11/Xlib.h>
#include <X11/Xresource.h>
#include <X11/Xutil.h>

// The card of WindowsStartupWindow, drawn into a buffer and put on an X11 splash window (XWayland under
// Wayland) by a thread of its own.
namespace Lux::StartupWindow {

	namespace {

		using namespace StartupCard;

		constexpr int k_SecondsShownAfter = 3; // a step longer than this shows how long it has run

		std::mutex s_StatusMutex;
		std::string s_Status = "Starting";
		float s_Progress = 0.0f;
		std::chrono::steady_clock::time_point s_StepStart;

		std::thread s_Thread;
		std::atomic<bool> s_Stop = false;

		// A std::thread still joinable at static destruction ends the process, so no exit path may skip Close.
		struct Guard
		{
			~Guard() { Close(); }
		} s_Guard;

		struct Font
		{
			std::vector<unsigned char> Data;
			stbtt_fontinfo Info = {};
			bool Loaded = false;

			// A missing font leaves its text out; the card still shows.
			void Load(const char* path)
			{
				std::ifstream file(path, std::ios::binary);
				Data.assign(std::istreambuf_iterator<char>(file), {});
				Loaded = !Data.empty() && stbtt_InitFont(&Info, Data.data(), 0);
			}
		};

		// Written by Open before the thread starts, then by the window thread only.
		struct Card
		{
			Display* Connection = nullptr;
			::Window Handle = 0;
			GC Context = nullptr;
			XImage* Image = nullptr;
			float Scale = 1.0f;
			Font Wordmark, Regular;
			std::vector<uint32_t> Background, Frame; // 0x00RRGGBB

			int S(int value) const { return static_cast<int>(static_cast<float>(value) * Scale + 0.5f); }

			// Colors.h holds ImGui's packed RGBA; the window wants RGB.
			static uint32_t Rgb(uint32_t color) { return ((color & 0xFFu) << 16) | (color & 0xFF00u) | ((color >> 16) & 0xFFu); }

			void Fill(std::vector<uint32_t>& pixels, int left, int top, int right, int bottom, uint32_t color) const
			{
				const int width = S(Width);
				left = std::max(left, 0), right = std::min(right, width);
				for (int y = std::max(top, 0); y < std::min(bottom, S(Height)); y++)
					if (left < right)
						std::fill(pixels.begin() + y * width + left, pixels.begin() + y * width + right, Rgb(color));
			}

			// One line from `left`, ending at `right` at the latest. Returns where it ended.
			int Text(std::vector<uint32_t>& pixels, const Font& font, int size, int left, int top, int right, uint32_t color, const std::string& text) const
			{
				if (!font.Loaded)
					return left;

				const float scale = stbtt_ScaleForMappingEmToPixels(&font.Info, static_cast<float>(S(size)));
				int ascent = 0, descent = 0, gap = 0;
				stbtt_GetFontVMetrics(&font.Info, &ascent, &descent, &gap);
				const int baseline = top + static_cast<int>(static_cast<float>(ascent) * scale + 0.5f);
				const uint32_t ink = Rgb(color);

				float x = static_cast<float>(left);
				for (size_t i = 0; i < text.size();)
				{
					// UTF-8; a broken sequence draws as whatever it decodes to.
					const unsigned char lead = static_cast<unsigned char>(text[i++]);
					const int extra = lead >= 0xF0 ? 3 : lead >= 0xE0 ? 2 : lead >= 0xC0 ? 1 : 0;
					int code = extra ? lead & (0x3F >> extra) : lead;
					for (int k = 0; k < extra && i < text.size(); k++)
						code = (code << 6) | (static_cast<unsigned char>(text[i++]) & 0x3F);

					int advance = 0, bearing = 0;
					stbtt_GetCodepointHMetrics(&font.Info, code, &advance, &bearing);
					if (x + static_cast<float>(advance) * scale > static_cast<float>(right))
						break;

					int width = 0, height = 0, offsetX = 0, offsetY = 0;
					unsigned char* glyph = stbtt_GetCodepointBitmap(&font.Info, scale, scale, code, &width, &height, &offsetX, &offsetY);
					for (int gy = 0; gy < height; gy++)
					{
						for (int gx = 0; gx < width; gx++)
						{
							const int px = static_cast<int>(x) + offsetX + gx, py = baseline + offsetY + gy;
							if (px < 0 || py < 0 || px >= S(Width) || py >= S(Height))
								continue;
							uint32_t& pixel = pixels[static_cast<size_t>(py) * S(Width) + px];
							const uint32_t a = glyph[gy * width + gx];
							const auto mix = [&](int shift)
							{ return ((((ink >> shift) & 0xFFu) * a + ((pixel >> shift) & 0xFFu) * (255u - a)) / 255u) << shift; };
							pixel = mix(16) | mix(8) | mix(0);
						}
					}
					stbtt_FreeBitmap(glyph, nullptr);
					x += static_cast<float>(advance) * scale;
				}
				return static_cast<int>(x);
			}

			void DrawBackground()
			{
				Background.assign(static_cast<size_t>(S(Width)) * S(Height), Rgb(Colors::Brand::ground));
				Frame = Background;

				const int pitch = S(DotPitch), dot = std::max(1, S(DotSize));
				for (int y = pitch / 2; y + dot < S(StatusY); y += pitch)
					for (int x = S(DotGridLeft) + pitch / 2; x < S(Width); x += pitch)
						Fill(Background, x, y, x + dot, y + dot, Colors::Theme::muted);

				const int cell = S(MarkSize) / 3, x = S(MarkX), y = S(MarkY), clear = S(MarkClearSpace);
				Fill(Background, x - clear, y - clear, x + cell * 3 + clear, y + cell * 3 + clear, Colors::Brand::ground);
				Fill(Background, x, y, x + cell, y + cell * 3, Colors::Brand::ink);
				Fill(Background, x + cell, y + cell * 2, x + cell * 3, y + cell * 3, Colors::Brand::ink);
				Fill(Background, x + cell * 2, y, x + cell * 3, y + cell, Colors::Brand::lux);

				Text(Background, Wordmark, WordmarkSize, S(Margin), S(WordmarkY), S(MarkX), Colors::Brand::ink, LUX_EDITOR_NAME);
				Text(Background, Regular, TextSize, S(Margin) + S(2), S(VersionY), S(MarkX), Colors::Brand::inkMuted, LUX_VERSION_DISPLAY);

				Fill(Background, 0, 0, S(Width), 1, Colors::Brand::line);
				Fill(Background, 0, 0, 1, S(Height), Colors::Brand::line);
				Fill(Background, S(Width) - 1, 0, S(Width), S(Height), Colors::Brand::line);
				Fill(Background, 0, S(Height) - S(BarHeight), S(Width), S(Height), Colors::Brand::line);
			}

			void Paint()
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
				const float phase = static_cast<float>(duration_cast<milliseconds>(now.time_since_epoch()).count() % period) / static_cast<float>(period);

				Frame = Background;
				const int top = S(StatusY) + S(2);
				int right = S(Width - Margin);
				if (seconds >= k_SecondsShownAfter)
				{
					right -= S(48);
					Text(Frame, Regular, TextSize, right + S(12), top, S(Width - Margin), Colors::Brand::inkMuted, std::format("{} s", seconds));
				}
				Text(Frame, Regular, TextSize, S(Margin) + S(2), top, right, Colors::Brand::ink, status);

				const int barTop = S(Height) - S(BarHeight);
				const int end = static_cast<int>(static_cast<float>(S(Width)) * progress);
				Fill(Frame, 0, barTop, end, S(Height), Colors::Brand::lux);
				const int light = S(72), start = static_cast<int>(static_cast<float>(S(Width) + light) * phase) - light;
				Fill(Frame, std::max(start, 0), barTop, std::min(start + light, end), S(Height), Colors::Brand::ink);

				Image->data = reinterpret_cast<char*>(Frame.data());
				XPutImage(Connection, Handle, Context, Image, 0, 0, 0, 0, S(Width), S(Height));
				XFlush(Connection);
			}

			// False where there is no X display, or not a 24-bit one; the card is then drawn with ImGui only.
			bool Create()
			{
				XInitThreads(); // before this process's first Xlib call, GLFW's included
				Connection = XOpenDisplay(nullptr);
				if (!Connection)
					return false;

				const int screen = DefaultScreen(Connection);
				Visual* visual = DefaultVisual(Connection, screen);
				const int depth = DefaultDepth(Connection, screen);
				if (depth != 24 || visual->red_mask != 0xFF0000)
				{
					XCloseDisplay(Connection);
					return false;
				}

				// The scale GLFW uses on X11.
				XrmInitialize();
				if (const char* resources = XResourceManagerString(Connection))
				{
					XrmDatabase database = XrmGetStringDatabase(resources);
					char* type = nullptr;
					XrmValue value = {};
					if (XrmGetResource(database, "Xft.dpi", "Xft.Dpi", &type, &value) && value.addr)
						Scale = std::clamp(static_cast<float>(std::atof(value.addr)) / 96.0f, 1.0f, 4.0f);
					XrmDestroyDatabase(database);
				}

				const int width = S(Width), height = S(Height);
				const int x = (DisplayWidth(Connection, screen) - width) / 2, y = (DisplayHeight(Connection, screen) - height) / 2;
				Handle = XCreateSimpleWindow(Connection, RootWindow(Connection, screen), x, y, width, height, 0, 0, Rgb(Colors::Brand::ground));

				// A splash window: the window manager leaves it undecorated and above the application.
				const Atom type = XInternAtom(Connection, "_NET_WM_WINDOW_TYPE", False);
				const Atom splash = XInternAtom(Connection, "_NET_WM_WINDOW_TYPE_SPLASH", False);
				XChangeProperty(Connection, Handle, type, XA_ATOM, 32, PropModeReplace, reinterpret_cast<const unsigned char*>(&splash), 1);
				XStoreName(Connection, Handle, LUX_EDITOR_NAME);
				XSizeHints hints = {};
				hints.flags = PPosition | PSize | PMinSize | PMaxSize;
				hints.min_width = hints.max_width = width;
				hints.min_height = hints.max_height = height;
				XSetWMNormalHints(Connection, Handle, &hints);

				Context = XCreateGC(Connection, Handle, 0, nullptr);
				Image = XCreateImage(Connection, visual, depth, ZPixmap, 0, nullptr, width, height, 32, 0);
				const uint16_t endian = 1;
				Image->byte_order = *reinterpret_cast<const uint8_t*>(&endian) ? LSBFirst : MSBFirst;

				// Run from the folder that holds Resources/, which the caller does now.
				Wordmark.Load("Resources/Fonts/Bricolage_Grotesque/static/BricolageGrotesque-Bold.ttf");
				Regular.Load("Resources/Fonts/IBMPlexSans/IBMPlexSans-Regular.ttf");
				DrawBackground();

				XMapRaised(Connection, Handle);
				XFlush(Connection);
				return true;
			}

			void Destroy()
			{
				Image->data = nullptr; // Frame owns the pixels
				XDestroyImage(Image);
				XFreeGC(Connection, Context);
				XDestroyWindow(Connection, Handle);
				XCloseDisplay(Connection);
				Connection = nullptr;
			}
		};

		Card s_Card;

		void Run()
		{
			// The whole card is repainted every frame, so no event needs reading.
			while (!s_Stop)
			{
				s_Card.Paint();
				std::this_thread::sleep_for(std::chrono::milliseconds(33));
			}
			s_Card.Destroy();
		}

	}

	void Open()
	{
		if (s_Thread.joinable() || !s_Card.Create())
			return;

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
		s_Thread.join();
	}

}
