// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "RuntimeLayer.h"

#include "Lux/Core/PlayerSettings.h"
#include "RuntimeSplash.h"
#include "Lux/ImGui/AudioAccessibilityWidgets.h"
#include "Lux/ImGui/ImGuiLayer.h"
#include "Lux/Audio/AudioAccessibility.h"
#include <imgui.h>

#include "Lux/Asset/AssetManager.h"
#include "Lux/Core/Application.h"
#include "Lux/Core/Input.h"
#include "Lux/Project/Project.h"
#include "Lux/Project/ProjectSerializer.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/UI/Font.h"
#include "Lux/Scripting/ScriptEngine.h"
#include "Lux/Utilities/StringUtils.h"
#include "Lux/Renderer/RHI/RHIDevice.h"
#include "Lux/Renderer/RHI/RHISwapChain.h"

#include "Lux/Scene/SceneAudioVerification.h"
#include "Lux/Core/Events/ApplicationEvent.h"
#include "Lux/Utilities/FileSystem.h"
#include <atomic>
#include <fstream>
#include <format>

namespace Lux
{
	namespace
	{
		constexpr const char* s_RuntimeProjectFile = "Project.luxruntime";
		constexpr const char* s_RuntimeAssetPackFile = "AssetPack.lap";
		constexpr uint32_t k_AudioVerificationWarmupFrames = 120;
		constexpr uint32_t k_AudioVerificationTimeoutFrames = 6000;

		std::filesystem::path ResolveRuntimeProjectFile(const std::filesystem::path& projectPath)
		{
			std::error_code ec;
			if (std::filesystem::is_regular_file(projectPath, ec))
				return projectPath;

			const std::filesystem::path assetDirectoryPath = projectPath / "Assets" / s_RuntimeProjectFile;
			if (std::filesystem::exists(assetDirectoryPath, ec))
				return assetDirectoryPath;

			// The export folder itself: its files are in Data/ (see RuntimeApplication.cpp).
			const std::filesystem::path dataDirectoryPath = projectPath / "Data" / "Assets" / s_RuntimeProjectFile;
			if (std::filesystem::exists(dataDirectoryPath, ec))
				return dataDirectoryPath;

			return projectPath / s_RuntimeProjectFile;
		}
	}

	RuntimeLayer::RuntimeLayer(std::filesystem::path projectPath, bool enableVR)
		: m_ProjectPath(std::move(projectPath)), m_EnableVR(enableVR)
	{
	}

	void RuntimeLayer::OnAttach()
	{
		if (FileSystem::HasEnvironmentVariable("LUX_RUNTIME_AUDIO_REPORT"))
			m_AudioVerificationPath = FileSystem::GetEnvironmentVariable("LUX_RUNTIME_AUDIO_REPORT");
		if (FileSystem::HasEnvironmentVariable("LUX_RUNTIME_CAPTURE"))
		{
			m_CapturePath = FileSystem::GetEnvironmentVariable("LUX_RUNTIME_CAPTURE");
			if (FileSystem::HasEnvironmentVariable("LUX_RUNTIME_CAPTURE_FRAME"))
				m_CaptureFrame = (uint32_t)std::max(1, std::atoi(FileSystem::GetEnvironmentVariable("LUX_RUNTIME_CAPTURE_FRAME").c_str()));
			m_CaptureState = std::make_shared<std::atomic<int>>(0);
		}
		if (!OpenProject())
		{
			RuntimeSplash::Hide();
			Application::Get().Close();
			return;
		}

		// Before forcing background compiles: the loading frames need the swapchain pass's own pipeline.
		CreateSwapChainResources();
		// The renderer's pipelines take seconds on a first launch. Compiled on workers, the window keeps
		// answering; OnUpdate holds the game until they are done.
		RHIDevice::ForceAsyncPipelineCreation();

		SceneRendererSpecification rendererSpec;
		rendererSpec.ViewportWidth = Application::Get().GetWindow().GetWidth();
		rendererSpec.ViewportHeight = Application::Get().GetWindow().GetHeight();
		// No selection/debug views in the shipped game — skip their render targets.
		rendererSpec.EnableEditorRenderTargets = false;

		m_SceneRenderer = Ref<SceneRenderer>::Create(m_RuntimeScene, rendererSpec);
		m_SceneRenderer->ApplyProjectSettings(m_RuntimeProject->GetConfig().SceneRenderer);
		m_SceneRenderer->GetOptions().ShowGrid = false;
		m_SceneRenderer->SetDebugViewMode(SceneRenderer::DebugViewMode::Final);
		ApplyPlayerSettings(); // the window already opened with the player's choices; this adds quality and frame rate

		m_Renderer2D = Ref<Renderer2D>::Create();
		m_Renderer2D->SetLineWidth(2.0f);

		// The accessibility overlay draws through ImGui on top of the game frame this layer has
		// already put in the swapchain; ImGui's default clear would wipe it.
		if (ImGuiLayer* imguiLayer = Application::Get().GetImGuiLayer())
			imguiLayer->SetClearMainViewport(false);

		if (m_EnableVR)
			m_VRSession = Ref<VRSession>::Create();

		OnScenePlay();
	}

	void RuntimeLayer::OnApplicationQuit()
	{
		RuntimeSplash::Hide();
		OnSceneStop();
	}

	void RuntimeLayer::OnDetach()
	{
		// Stops the tracker thread.
		m_VRSession = nullptr;

		OnSceneStop();

		if (m_SceneRenderer)
			m_SceneRenderer->SetScene(nullptr);

		m_RuntimeScene = nullptr;
		m_RuntimeProject = nullptr;
		m_AssetPack = nullptr;
		Project::SetActiveRuntime(nullptr, nullptr);
		InputActions::Close();
	}

	bool RuntimeLayer::OpenProject()
	{
		const std::filesystem::path runtimeProjectFile = ResolveRuntimeProjectFile(m_ProjectPath);
		const std::filesystem::path assetPackFile = runtimeProjectFile.parent_path() / s_RuntimeAssetPackFile;

		std::error_code ec;
		if (!std::filesystem::exists(runtimeProjectFile, ec))
		{
			LUX_CORE_ERROR("Runtime project file not found: {}", runtimeProjectFile.string());
			return false;
		}

		if (!std::filesystem::exists(assetPackFile, ec))
		{
			LUX_CORE_ERROR("Runtime asset pack not found: {}", assetPackFile.string());
			return false;
		}

		m_AssetPack = AssetPack::Load(assetPackFile);
		if (!m_AssetPack)
			return false;

		m_RuntimeProject = Project::LoadRuntime(runtimeProjectFile, m_AssetPack);
		if (!m_RuntimeProject)
			return false;

		InputActions::Open(InputActions::FilePath(m_RuntimeProject->GetConfig().Name));

		if (!LoadScene(m_RuntimeProject->GetConfig().StartSceneHandle))
			return false;

		const std::string scriptModuleName = m_RuntimeProject->GetConfig().ScriptModulePath.filename().string();
		const bool startupSceneUsesScripts = m_RuntimeScene && m_RuntimeScene->HasScripts();

		ScriptEngine& scriptEngine = ScriptEngine::GetMutable();
		scriptEngine.InitializeHost();
		scriptEngine.Initialize(m_RuntimeProject);

		if (m_AssetPack->HasAppBinary())
		{
			Buffer appBinary = m_AssetPack->ReadAppBinary();
			if (appBinary)
				scriptEngine.LoadProjectAssemblyRuntime(appBinary);
			appBinary.Release();
		}
		else
		{
			scriptEngine.LoadProjectAssembly();
		}

		if (!scriptEngine.IsAppAssemblyLoaded() && startupSceneUsesScripts)
		{
			LUX_CORE_ERROR("Failed to load game scripts: {}", scriptModuleName.empty() ? "App.dll" : scriptModuleName);
			return false;
		}

		return true;
	}

	bool RuntimeLayer::LoadScene(AssetHandle sceneHandle)
	{
		if (!sceneHandle)
		{
			LUX_CORE_ERROR("Runtime project does not have a start scene.");
			return false;
		}

		Ref<Scene> scene = Project::GetRuntimeAssetManager()->LoadScene(sceneHandle);
		if (!scene)
		{
			LUX_CORE_ERROR("Failed to load runtime scene {}", (uint64_t)sceneHandle);
			return false;
		}

		m_RuntimeScene = scene;
		if (m_SceneRenderer)
			m_SceneRenderer->SetScene(m_RuntimeScene);

		const std::string& applicationName = Application::Get().GetSpecification().Name;
		Application::Get().GetWindow().SetTitle(applicationName.empty() ? "Lux Runtime" : applicationName);
		return true;
	}

	void RuntimeLayer::ApplyRequestedScene()
	{
		const AssetHandle requested = m_RuntimeScene->TakeSceneLoadRequest();
		if (!requested || !m_SceneRunning)
			return;

		// Loaded first: on failure (logged) the current scene keeps running.
		Ref<Scene> next = Scene::LoadForPlay(requested);
		if (!next)
			return;

		// What outlives the old scene moves before it stops, because stopping destroys the scripts it still owns.
		m_RuntimeScene->HandOverTo(*next);
		OnSceneStop();
		m_RuntimeScene = next;
		if (m_SceneRenderer)
			m_SceneRenderer->SetScene(m_RuntimeScene);
		OnScenePlay();
		LUX_CORE_INFO_TAG("Scene", "Loaded scene {}", static_cast<uint64_t>(requested));
	}

	void RuntimeLayer::OnScenePlay()
	{
		if (!m_RuntimeScene || m_SceneRunning)
			return;

		m_RuntimeScene->OnRuntimeStart();
		m_SceneRunning = true;
	}

	void RuntimeLayer::OnSceneStop()
	{
		if (!m_RuntimeScene || !m_SceneRunning)
			return;

		if (m_ShowAudioAccessibility)
		{
			m_RuntimeScene->SetPaused(m_AccessibilityWasPaused);
			Input::SetCursorMode(m_AccessibilityCursor);
			m_ShowAudioAccessibility = false;
		}
		m_RuntimeScene->OnRuntimeStop();
		m_SceneRunning = false;
	}

	void RuntimeLayer::CreateSwapChainResources()
	{
		FramebufferSpecification framebufferSpec;
		framebufferSpec.DebugName = "RuntimeSwapChain";
		framebufferSpec.SwapChainTarget = true;
		framebufferSpec.ClearColor = { 0.01f, 0.01f, 0.012f, 1.0f };
		framebufferSpec.Attachments = { ImageFormat::RGBA };
		m_SwapChainFramebuffer = Framebuffer::Create(framebufferSpec);

		PipelineSpecification pipelineSpec;
		pipelineSpec.Layout = {
			{ ShaderDataType::Float3, "a_Position" },
			{ ShaderDataType::Float2, "a_TexCoord" }
		};
		pipelineSpec.BackfaceCulling = false;
		pipelineSpec.DepthTest = false;
		pipelineSpec.DepthWrite = false;
		pipelineSpec.Shader = Renderer::GetShaderLibrary()->Get("TexturePass");
		pipelineSpec.TargetFramebuffer = m_SwapChainFramebuffer;
		pipelineSpec.DebugName = "RuntimeSwapChain";

		RenderPassSpecification renderPassSpec;
		renderPassSpec.DebugName = "RuntimeSwapChain";
		renderPassSpec.Pipeline = Pipeline::Create(pipelineSpec);
		m_SwapChainRenderPass = RenderPass::Create(renderPassSpec);
		m_SwapChainRenderPass->Bake();

		m_SwapChainMaterial = Material::Create(pipelineSpec.Shader, "RuntimeSwapChain");
		m_CommandBuffer = RenderCommandBuffer::Create(0, "RuntimeSwapChain", true);
	}

	void RuntimeLayer::RecreateSwapChainResources(uint32_t width, uint32_t height)
	{
		if (!m_SwapChainFramebuffer)
			return;

		m_SwapChainFramebuffer->Resize(width, height, true);
		if (m_SwapChainRenderPass && m_SwapChainRenderPass->GetPipeline())
			m_SwapChainRenderPass->GetPipeline()->Invalidate();
	}

	void RuntimeLayer::ApplyPlayerSettings()
	{
		m_PlayerSettingsRevision = PlayerSettings::Revision();

		Window& window = Application::Get().GetWindow();
		const auto fullscreen = PlayerSettings::Get(PlayerSettings::Fullscreen);
		const auto width = PlayerSettings::Get(PlayerSettings::Width);
		const auto height = PlayerSettings::Get(PlayerSettings::Height);
		const bool wantsFullscreen = fullscreen ? *fullscreen != 0 : window.IsFullscreen();
		// Without a chosen resolution, going fullscreen takes the desktop's and going windowed the export's.
		uint32_t wantedWidth = window.GetWidth(), wantedHeight = window.GetHeight();
		if (wantsFullscreen != window.IsFullscreen())
		{
			const GLFWvidmode* desktop = glfwGetVideoMode(glfwGetPrimaryMonitor());
			wantedWidth = wantsFullscreen ? desktop->width : Application::Get().GetSpecification().WindowWidth;
			wantedHeight = wantsFullscreen ? desktop->height : Application::Get().GetSpecification().WindowHeight;
		}
		wantedWidth = width.value_or(wantedWidth);
		wantedHeight = height.value_or(wantedHeight);
		if (wantsFullscreen != window.IsFullscreen() || wantedWidth != window.GetWidth() || wantedHeight != window.GetHeight())
			window.SetMode(wantsFullscreen, wantedWidth, wantedHeight);

		if (const auto vsync = PlayerSettings::Get(PlayerSettings::VSync))
			window.SetVSync(*vsync != 0);
		if (const auto limit = PlayerSettings::Get(PlayerSettings::FrameRateLimit))
			Application::Get().SetTargetFrameRate(*limit);

		// Only the categories the player picked: a tier overwrites the project's own tuning of that category.
		bool qualityChanged = false;
		for (uint32_t i = 0; i < static_cast<uint32_t>(QualityCategory::COUNT); i++)
		{
			const auto tier = PlayerSettings::Get(PlayerSettings::FirstQuality + i);
			const QualityCategory category = static_cast<QualityCategory>(i);
			if (tier && static_cast<uint32_t>(m_SceneRenderer->GetCategoryQuality(category)) != *tier)
			{
				m_SceneRenderer->SetCategoryQuality(category, static_cast<QualityPreset>(*tier));
				qualityChanged = true;
			}
		}
		if (qualityChanged)
		{
			m_SceneRenderer->RefreshRenderResolutionScale();
			m_SceneRenderer->RefreshScreenSpaceEffectResources();
		}

		LUX_CORE_INFO_TAG("Core", "Game settings: {}x{} fullscreen={} vsync={} frameLimit={} quality={}", wantedWidth, wantedHeight,
			wantsFullscreen, window.IsVSync(), Application::Get().GetTargetFrameRate(),
			QualityPresetToDisplayString(m_SceneRenderer->GetOptions().Quality));
	}

	void RuntimeLayer::OnRenderThreadIdle()
	{
		if (m_SceneRenderer && m_PlayerSettingsRevision != PlayerSettings::Revision())
			ApplyPlayerSettings();

		// A script asked for another scene (C# Scene.Load). Here and not in OnUpdate: this runs while the render thread is
		// idle, and swapping the scene frees the old one's GPU resources. Not in OnImGuiRender either: a Dist player has
		// no ImGui overlay, so that never runs there.
		if (m_RuntimeScene)
			ApplyRequestedScene();
	}

	void RuntimeLayer::OnImGuiRender()
	{
		// Screen-space UI drawn over the image would sit flat, undistorted and at the same place in
		// both eyes of the headset. VR UI belongs in the world (docs/VR_PLAN.md follow-ups).
		if (m_VRSession)
			return;

		DrawCloudPanel();

		if (!m_RuntimeScene || !AudioAccessibility::IsActive() || !AudioAccessibility::GetConfig().BuiltInUI)
			return;
		const bool wasOpen = m_ShowAudioAccessibility;
		if (ImGui::IsKeyPressed(ImGuiKey_F10, false))
			m_ShowAudioAccessibility = !m_ShowAudioAccessibility;
		ImGuiEx::AudioAccessibilityMenu(m_ShowAudioAccessibility);
		if (m_ShowAudioAccessibility && !wasOpen)
		{
			m_AccessibilityWasPaused = m_RuntimeScene->IsPaused();
			m_AccessibilityCursor = Input::GetCursorMode();
			m_RuntimeScene->SetPaused(true);
			Input::SetCursorMode(CursorMode::Normal);
		}
		else if (!m_ShowAudioAccessibility && wasOpen)
		{
			m_RuntimeScene->SetPaused(m_AccessibilityWasPaused);
			Input::SetCursorMode(m_AccessibilityCursor);
		}
	}

	void RuntimeLayer::DrawCloudPanel()
	{
		if (!m_RuntimeScene || !m_SceneRenderer)
			return;
		const bool wasOpen = m_ShowCloudPanel;
		if (ImGui::IsKeyPressed(ImGuiKey_F6, false))
			m_ShowCloudPanel = !m_ShowCloudPanel;
		if (m_ShowCloudPanel)
		{
			ImGui::SetNextWindowPos(ImVec2(20.0f, 20.0f), ImGuiCond_FirstUseEver);
			ImGui::SetNextWindowSize(ImVec2(420.0f, 640.0f), ImGuiCond_FirstUseEver);
			if (ImGui::Begin("Clouds (F6)", &m_ShowCloudPanel) && ImGui::BeginTabBar("##cloud_tabs"))
			{
				DrawCloudEditorTabs(m_RuntimeScene.Raw(), *m_SceneRenderer, *m_SceneRenderer, m_CloudPanelState);
				ImGui::EndTabBar();
			}
			ImGui::End();
		}
		if (m_ShowCloudPanel == wasOpen)
			return;
		if (m_ShowCloudPanel)
		{
			m_CloudPanelCursor = Input::GetCursorMode();
			Input::SetCursorMode(CursorMode::Normal);
		}
		else
			Input::SetCursorMode(m_CloudPanelCursor);
	}

	void RuntimeLayer::OnUpdate(Timestep ts)
	{
		// The game is drawing: show its window in place of the startup splash. A few frames in, and with nothing
		// left compiling, so the first image the player sees is complete.
		if (m_RuntimeScene && m_SceneRenderer && !m_Loading && !m_WindowShown
			&& ++m_FramesSinceStart >= 4 && RHIDevice::PendingPipelineCount() == 0)
		{
			m_WindowShown = true;
#ifdef LUX_PLATFORM_WINDOWS
			Application::Get().PlaceWindow(); // the deferred window was never centred
#endif
			Application::Get().GetWindow().Show();
			RuntimeSplash::Hide();
			// tests/samples/run_samples.py counts what still compiles after this line (first-use hitches).
			LUX_CORE_INFO_TAG("Runtime", "Game window shown");
		}

		if (!m_RuntimeScene || !m_SceneRenderer)
			return;

		AssetManager::SyncWithAssetThread();
		if (auto assets = Project::GetRuntimeAssetManager(); assets && Project::GetActive())
			assets->EvictUnused(static_cast<uint64_t>(Project::GetActive()->GetConfig().AssetStreamingBudgetMB) << 20);

		m_UpdateFPSTimer -= ts;
		if (m_UpdateFPSTimer <= 0.0f)
		{
			UpdateFPSStat();
			m_UpdateFPSTimer = 1.0f;
		}

		m_UpdatePerformanceTimer -= ts;
		if (m_UpdatePerformanceTimer <= 0.0f)
		{
			UpdatePerformanceTimers();
			m_UpdatePerformanceTimer = 0.2f;
		}

		auto [width, height] = Application::Get().GetWindow().GetSize();
		if (width == 0 || height == 0)
			return;

		if (m_Width != width || m_Height != height)
		{
			m_Width = width;
			m_Height = height;
			RecreateSwapChainResources(width, height);
		}

		if (m_Loading)
		{
			// The pipelines are requested on the render thread, hence a few frames before the count means anything.
			if (++m_LoadingFrames > 3 && RHIDevice::PendingPipelineCount() == 0)
				m_Loading = false;
			else
			{
				m_CommandBuffer->Begin();
				Renderer::BeginRenderPass(m_CommandBuffer, m_SwapChainRenderPass, true);
				Renderer::EndRenderPass(m_CommandBuffer);
				m_CommandBuffer->End();
				SubmitCommandBufferToSwapChain();
				return;
			}
		}

		m_SceneRenderer->SetViewportSize(width, height);
		m_RuntimeScene->OnViewportResize(width, height);
		m_Renderer2DProjection = glm::ortho(0.0f, (float)width, 0.0f, (float)height);

		{
			// Game UI: the mouse in the window's pixels, origin at the bottom left like the canvas.
			const auto [mouseX, mouseY] = Input::GetMousePosition();
			UI::Pointer pointer;
			pointer.Position = { mouseX, (float)height - mouseY };
			pointer.Present = mouseX >= 0.0f && mouseY >= 0.0f && mouseX < (float)width && mouseY < (float)height;
			pointer.Down = Input::IsMouseButtonDown(MouseButton::Left);
			m_RuntimeScene->SetUIPointer(pointer);
		}
		// The simulation thread draws the previous update while this one runs. VR stays serial.
		if (!m_VRSession && m_RuntimeScene->CanUpdateOnSimulationThread())
		{
			const std::function<void()> submit = m_RuntimeScene->PrepareRenderRuntime(m_SceneRenderer);
			m_SimulationThread.Fork([scene = m_RuntimeScene, ts]() mutable { scene->OnUpdateRuntime(ts); }, [&submit]() { if (submit) submit(); });
		}
		else
		{
			m_RuntimeScene->OnUpdateRuntime(ts);
			if (m_VRSession)
			{
				m_VRSession->OnUpdate();
				m_VRSession->Render(m_RuntimeScene, m_SceneRenderer, { width, height });
			}
			else
			{
				m_RuntimeScene->OnRenderRuntime(m_SceneRenderer);
			}
		}

		DrawRuntimeOverlay();
		if (!m_VRSession)
			m_SceneRenderer->ResolveToOutput();
		SubmitFinalImageToSwapChain();
		UpdateAudioVerification();
		UpdateCapture();
	}

	void RuntimeLayer::UpdateCapture()
	{
		if (!m_CaptureState)
			return;

		if (const int state = m_CaptureState->load(std::memory_order_acquire); state != 0)
		{
			m_CaptureState.reset();
			Application::Get().Close();
			return;
		}

		Ref<Image2D> image = m_SceneRenderer ? m_SceneRenderer->GetFinalPassImage() : nullptr;
		if (!image || ++m_CaptureFrames != m_CaptureFrame)
			return;

		const auto& stats = m_SceneRenderer->GetStatistics();
		LUX_CORE_INFO_TAG("Renderer", "Runtime capture residency: {} virtual pages, {} page uploads",
			stats.VirtualTexturePages, stats.VirtualTexturePageUploads);

		// Queued after this frame's rendering, so the copy reads the finished frame. The layout is the golden
		// capture's (Editor/Source/Tools/GoldenCapture.cpp): a 32-byte header, then the texels.
		const std::filesystem::path path = m_CapturePath;
		const auto state = m_CaptureState;
		Renderer::Submit([image, path, state]() mutable
		{
			Buffer pixels;
			image->CopyToHostBuffer(pixels);
			const ImageSpecification& spec = image->GetSpecification();
			uint32_t type = 255; // 0 UNorm8, 1 Float16, 2 Float32, 255 raw
			switch (spec.Format)
			{
				case ImageFormat::RGBA:
				case ImageFormat::SRGBA:   type = 0; break;
				case ImageFormat::RGBA16F: type = 1; break;
				case ImageFormat::RGBA32F: type = 2; break;
				default: break;
			}
			const uint32_t bytesPerPixel = Utils::GetImageFormatBPP(spec.Format);
			const uint64_t size = (uint64_t)spec.Width * spec.Height * bytesPerPixel;
			bool ok = pixels && pixels.Size >= size;
			if (ok)
			{
				const uint32_t header[8] = { 0x4D49584C /* "LXIM" */, 1, spec.Width, spec.Height, type == 255 ? bytesPerPixel : 4, type, (uint32_t)spec.Format, bytesPerPixel };
				std::ofstream file(path, std::ios::binary | std::ios::trunc);
				file.write(reinterpret_cast<const char*>(header), sizeof(header));
				file.write(static_cast<const char*>(pixels.Data), (std::streamsize)size);
				ok = file.good();
			}
			pixels.Release();
			state->store(ok ? 1 : -1, std::memory_order_release);
		});
	}

	void RuntimeLayer::UpdateAudioVerification()
	{
		if (m_AudioVerificationPath.empty() || ++m_AudioVerificationFrames < k_AudioVerificationWarmupFrames)
			return;
		std::string report, error;
		auto status = CaptureSceneAudioVerification(*m_RuntimeScene, report, error);
		if (status == SceneAudioVerificationStatus::Pending)
		{
			if (m_AudioVerificationFrames < k_AudioVerificationTimeoutFrames)
				return;
			status = SceneAudioVerificationStatus::Failed;
			error = "Runtime Soundwave geometry did not become ready before the frame limit";
		}
		if (status == SceneAudioVerificationStatus::Passed)
		{
			std::ofstream file(m_AudioVerificationPath, std::ios::trunc);
			file << report;
			file.flush();
			if (!file.good())
				error = "Could not write runtime acoustic report: " + m_AudioVerificationPath.string();
		}
		const std::filesystem::path statusPath = m_AudioVerificationPath.string() + ".status";
		const std::filesystem::path stagedStatus = statusPath.string() + ".tmp";
		std::ofstream marker(stagedStatus, std::ios::trunc);
		marker << (error.empty() ? "OK" : "FAILED") << "\n" << error << "\n";
		marker.close();
		const bool markerWritten = marker.good();
		if (!markerWritten)
			error = "Could not write runtime acoustic status: " + statusPath.string();
		// Completion is a file protocol, independent of console sinks (absent in Dist).
		// Failed publication leaves no fresh completion marker; the helper reports why.
		const bool published = markerWritten && FileSystem::ReplaceFileAtomically(stagedStatus, statusPath);
		if (!error.empty())
			LUX_CORE_ERROR_TAG("Audio", "Runtime acoustic verification failed: {}", error);
		else if (published)
			LUX_CORE_INFO_TAG("Audio", "Runtime acoustic verification passed: {}", m_AudioVerificationPath.string());
		m_AudioVerificationPath.clear();
		Application::Get().QueueEvent([]() { Application::Get().DispatchEvent<WindowCloseEvent, true>(); });
	}

	void RuntimeLayer::SubmitFinalImageToSwapChain()
	{
		if (!m_CommandBuffer || !m_SwapChainRenderPass || !m_SwapChainMaterial)
			return;

		if (Ref<Image2D> finalImage = m_SceneRenderer->GetFinalPassImage())
			m_SwapChainMaterial->Set("u_Texture", finalImage);

		m_CommandBuffer->Begin();
		Renderer::BeginRenderPass(m_CommandBuffer, m_SwapChainRenderPass, true);
		if (m_SceneRenderer->GetFinalPassImage())
			Renderer::SubmitFullscreenQuad(m_CommandBuffer, m_SwapChainRenderPass->GetPipeline(), m_SwapChainMaterial);
		Renderer::EndRenderPass(m_CommandBuffer);
		m_CommandBuffer->End();

		SubmitCommandBufferToSwapChain();
	}

	void RuntimeLayer::SubmitCommandBufferToSwapChain()
	{
		Ref<RenderCommandBuffer> commandBuffer = m_CommandBuffer;
		RHISwapChain* swapChain = &Application::Get().GetWindow().GetSwapChain();

		Renderer::Submit([commandBuffer, swapChain]() mutable
		{
			commandBuffer->RT_Submit(swapChain);
		});
	}

	void RuntimeLayer::DrawRuntimeOverlay()
	{
		const bool showVRStats = m_VRSession && m_VRSession->IsStatsVisible();
		if (!m_Renderer2D || (!m_ShowDebugDisplay && !showVRStats && !ShouldShowIntroVersion()))
			return;

		// Screen text: never depth tested, or a mesh near the camera would hide it. The target comes second
		// because it is what rebuilds the pipelines for the new setting.
		m_Renderer2D->BeginScene(m_Renderer2DProjection, glm::mat4(1.0f), false);
		m_Renderer2D->SetTargetFramebuffer(m_SceneRenderer->GetExternalCompositeFramebuffer());

		glm::vec2 statsPosition = { 20.0f, (float)m_Height - 35.0f };
		if (m_ShowDebugDisplay)
			DrawDebugStats(statsPosition);
		if (showVRStats)
			DrawVRStats(statsPosition);
		if (ShouldShowIntroVersion())
			DrawVersionInfo();

		m_Renderer2D->EndScene();
	}

	void RuntimeLayer::DrawDebugStats(glm::vec2& position)
	{
		const float fontSize = 22.0f;

		DrawString(std::format("{} fps", m_FramesPerSecond), position, { 0.2f, 1.0f, 0.2f, 1.0f }, fontSize);
		position.y -= fontSize;
		DrawString(std::format("{:.2f} ms frame", m_FrameTime), position, { 0.2f, 1.0f, 0.2f, 1.0f }, fontSize);
		position.y -= fontSize;
		DrawString(std::format("{:.2f} ms CPU", m_CPUTime), position, { 0.2f, 1.0f, 0.2f, 1.0f }, fontSize);
		position.y -= fontSize;
		DrawString(std::format("{:.2f} ms GPU", m_GPUTime), position, { 0.2f, 1.0f, 0.2f, 1.0f }, fontSize);

		const auto gpuStats = Renderer::GetGPUMemoryStats();
		position.y -= fontSize;
		DrawString(std::format("{}/{} VRAM", Utils::BytesToString(gpuStats.Used), Utils::BytesToString(gpuStats.TotalAvailable)), position, { 0.2f, 1.0f, 0.2f, 1.0f }, fontSize);
		position.y -= fontSize;
		DrawString(std::format("{} draws, {} instances", Renderer::GetDrawcallCount(), Renderer::GetInstanceCount()), position, { 0.2f, 1.0f, 0.2f, 1.0f }, fontSize);
		// The next block starts after a blank line.
		position.y -= 2.0f * fontSize;
	}

	void RuntimeLayer::DrawVRStats(glm::vec2& position)
	{
		const float fontSize = 22.0f;
		const glm::vec4 color = { 0.4f, 0.8f, 1.0f, 1.0f };
		const VRSession::Stats stats = m_VRSession->GetStats();

		if (stats.TrackerConnected)
			DrawString(std::format("VR  tracker connected, {} reports/s", stats.TrackerReportsPerSecond), position, color, fontSize);
		else
			DrawString(stats.MouseHead ? "VR  no tracker: mouse head" : "VR  no tracker: hold Alt and move the mouse to turn the head", position, color, fontSize);
		position.y -= fontSize;
		DrawString(std::format("yaw {:6.1f}  pitch {:6.1f}  roll {:6.1f}", stats.HeadYawPitchRoll.x, stats.HeadYawPitchRoll.y, stats.HeadYawPitchRoll.z), position, color, fontSize);
		position.y -= fontSize;
		DrawString(std::format("{:.2f} ms frame, {:.2f} ms GPU", m_FrameTime, m_GPUTime), position, color, fontSize);
		position.y -= fontSize;
		DrawString("Ctrl+F5 recenter  Ctrl+F6 hide  Ctrl+F8 reload settings", position, color, fontSize);
		position.y -= 2.0f * fontSize;
	}

	void RuntimeLayer::DrawVersionInfo()
	{
		const float alpha = glm::clamp(1.0f - (Application::Get().GetTime() / m_IntroVersionDuration), 0.0f, 1.0f);
		DrawString(LUX_VERSION_LONG, { 20.0f, 25.0f }, { 1.0f, 1.0f, 1.0f, alpha }, 26.0f, false);
		if (m_AssetPack)
			DrawString(std::format("AssetPack {}", m_AssetPack->GetBuildVersion()), { 20.0f, 55.0f }, { 1.0f, 1.0f, 1.0f, alpha }, 20.0f, false);
	}

	void RuntimeLayer::DrawString(const std::string& text, const glm::vec2& position, const glm::vec4& color, float size, bool shadow)
	{
		if (!m_Renderer2D)
			return;

		glm::mat4 scale = glm::scale(glm::mat4(1.0f), glm::vec3(size));
		if (shadow)
		{
			glm::mat4 shadowTransform = glm::translate(glm::mat4(1.0f), { position.x + 1.0f, position.y - 1.0f, -0.20f }) * scale;
			m_Renderer2D->DrawString(text, Font::GetDefaultMonoSpacedFont(), shadowTransform, 1000.0f, { 0.0f, 0.0f, 0.0f, color.a });
		}

		glm::mat4 transform = glm::translate(glm::mat4(1.0f), { position.x, position.y, -0.21f }) * scale;
		m_Renderer2D->DrawString(text, Font::GetDefaultMonoSpacedFont(), transform, 1000.0f, color);
	}

	void RuntimeLayer::UpdateFPSStat()
	{
		const float frameTime = (float)Application::Get().GetFrametime();
		m_FramesPerSecond = frameTime > 0.0f ? (uint32_t)(1.0f / frameTime) : 0;
	}

	void RuntimeLayer::UpdatePerformanceTimers()
	{
		const auto& app = Application::Get();
		m_FrameTime = (float)app.GetFrametime().GetMilliseconds();

		const auto& appTimers = app.GetPerformanceTimers();
		m_CPUTime = appTimers.MainThreadWorkTime + appTimers.MainThreadWaitTime + appTimers.RenderThreadWorkTime + appTimers.RenderThreadWaitTime;
		m_GPUTime = m_SceneRenderer ? m_SceneRenderer->GetStatistics().TotalGPUTime : 0.0f;
	}

	bool RuntimeLayer::ShouldShowIntroVersion() const
	{
		return Application::Get().GetTime() < m_IntroVersionDuration;
	}

	void RuntimeLayer::OnEvent(Event& event)
	{
		EventDispatcher dispatcher(event);
		// Game UI text inputs and scroll lists; the event still reaches everything else.
		dispatcher.Dispatch<KeyTypedEvent>([this](KeyTypedEvent& typed)
		{
			if (m_RuntimeScene)
				m_RuntimeScene->AddUITypedCharacter(static_cast<char32_t>(typed.GetKeyCode()));
			return false;
		});
		dispatcher.Dispatch<MouseScrolledEvent>([this](MouseScrolledEvent& scrolled)
		{
			if (m_RuntimeScene)
				m_RuntimeScene->AddUIScroll(scrolled.GetYOffset());
			return false;
		});
		dispatcher.Dispatch<KeyPressedEvent>([this](KeyPressedEvent& keyEvent)
		{
			if (keyEvent.GetRepeatCount() == 0 && Input::IsKeyDown(KeyCode::LeftControl) && keyEvent.GetKeyCode() == KeyCode::F3)
			{
				m_ShowDebugDisplay = !m_ShowDebugDisplay;
				return true;
			}

			return m_VRSession && m_VRSession->OnKeyPressed(keyEvent);
		});
	}
}
