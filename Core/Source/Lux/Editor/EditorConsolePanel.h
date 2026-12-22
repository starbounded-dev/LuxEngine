// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "EditorPanel.h"

#include "EditorConsole/ConsoleMessage.h"

#include "Lux/Renderer/Texture.h"
#include "Lux/Utilities/SourceLocation.h"

#include <imgui/imgui.h>

#include <cstdint>
#include <functional>
#include <vector>
#include <set>
#include <string>
#include <utility>

namespace Lux {
	class EditorConsolePanel : public EditorPanel
	{
	public:
		EditorConsolePanel();
		~EditorConsolePanel();

		virtual void OnEvent(Event& e) override;
		virtual void OnImGuiRender(bool& isOpen) override;
		virtual void OnProjectChanged(const Ref<Project>& project) override;
		void OnClose() override;
#ifndef LUX_DIST
		bool RunSelfTests(std::vector<std::string>& failures);
#endif

		void Focus();

		// What the panel holds, up to date while it is closed too.
		struct ProblemCounts
		{
			uint32_t Errors = 0;
			uint32_t Warnings = 0;
		};
		ProblemCounts GetProblemCounts();

		// A click on a message with a file and line in it (a compiler error, a C# stack trace, a shader error) opens that place: the
		// editor gives the console a way to open Beam, and the console only finds the places.
		void SetOpenSourceCallback(std::function<void(const SourceLocation&)> callback) { m_OpenSource = std::move(callback); }

		struct SourceLink
		{
			SourceLocation Location;
			std::string Line; // the message line it came from, for the tooltip
		};
		// Every distinct file and line named in a message's lines whose file exists. Relative paths are looked for under the project and
		// its assets.
		static std::vector<SourceLink> FindSourceLinks(const std::string& message);

		// Honours the "Clear on Play" toggle. Called by the editor when a Play session starts.
		void OnScenePlay();

		void SetProgress(const std::string& label, float progress);
		void ClearProgress();
	private:
		void DrainPendingMessages();
		void RebuildVisibleMessages();
		void AddRecentSearch(const std::string& query);
		void LoadRecentSearches();
		void SaveRecentSearches() const;
		void RenderMenu();
		void RenderConsole(const ImVec2& size);
		void RenderDetails();
		void CloseDetails();
		void AppendMessage(ConsoleMessage message);
		const char* GetMessageType(const ConsoleMessage& message) const;
		const ImVec4& GetMessageColor(const ConsoleMessage& message) const;

	private:
		static void PushMessage(const ConsoleMessage& message);

	private:
		const char* m_PanelName = "Log";
		bool m_ClearOnPlay = true;

		// UI thread only; other threads go through PushMessage.
		struct MessageRow
		{
			ConsoleMessage Message;
			uint64_t ID;
			std::string Time;
			std::string Caption;
		};
		std::vector<MessageRow> m_MessageBuffer;
		std::vector<ConsoleMessage> m_DrainBuffer;
		uint64_t m_NextMessageID = 1;
		// Indices into m_MessageBuffer that pass the severity, tag and search filters. Rebuilt only when
		// the buffer or a filter changes, since matching the search against every message is not free.
		std::vector<uint32_t> m_VisibleMessages;
		bool m_VisibleMessagesDirty = true;
		ProblemCounts m_ProblemCounts;
		std::pair<uint64_t, size_t> m_CountedMessages; // next ID and size when they were counted

		std::string m_SearchQuery;
		std::vector<std::string> m_RecentSearches; // Newest first, persisted in the application settings.
		double m_SearchEditTime = 0.0;
		bool m_SearchCommitPending = false;
		std::set<std::string> m_KnownTags;  // Every tag seen this session, kept across Clear so hidden tags stay hidden.
		std::set<std::string> m_HiddenTags;

		bool m_EnableScrollToLatest = true;

		int16_t m_MessageFilters = (int16_t)ConsoleMessageFlags::All;

		std::function<void(const SourceLocation&)> m_OpenSource;
		std::vector<SourceLink> m_DetailedLinks;

		bool m_DetailedPanelOpen = false;
		std::string m_DetailedMessage;
		std::string m_DetailedCaption;
		ImGuiID m_DetailsPopupID = 0;
		bool m_IsFocused = false;
		bool m_FocusSearch = false;

		std::string m_ProgressLabel;
		float m_Progress = 0.0f;
	private:
		friend class EditorConsoleSink;
	};

}
