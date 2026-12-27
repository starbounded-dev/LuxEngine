// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Lux/Debug/Profiler.h"
#include "StringTableEditorPanel.h"

#include "Lux/Asset/AssetManager.h"
#include "Lux/Audio/DialogueTable.h"
#include "Lux/ImGui/Colors.h"
#include "Lux/ImGui/ImGuiEx.h"
#include "Lux/ImGui/PanelControls.h"
#include "Lux/Localization/Localization.h"
#include "Lux/Project/Project.h"

#include <imgui/misc/cpp/imgui_stdlib.h>

#include <algorithm>

namespace Lux
{
	void StringTableEditorPanel::OpenTable(AssetHandle table)
	{
		m_Table = table;
		m_RequestFocus = true;
		m_NewKey.clear();
		m_Filter.clear();
		m_Error.clear();
	}

	void StringTableEditorPanel::OnProjectChanged(const Ref<Project>&)
	{
		OpenTable(0);
		OnClose();
		Localization::ResetLanguage();
	}

	void StringTableEditorPanel::OnImGuiRender(bool& isOpen)
	{
		LUX_PROFILE_SCOPE_NOSTACK("StringTableEditorPanel::OnImGuiRender");
		if (!isOpen)
			return;
		if (m_RequestFocus)
		{
			ImGui::SetNextWindowFocus();
			m_RequestFocus = false;
		}
		ImGuiEx::SetNextPanelSize(900.0f, 520.0f);
		if (!ImGui::Begin("String Table Editor", &isOpen))
		{
			ImGui::End();
			return;
		}

		Ref<StringTable> table = m_Table && Project::GetEditorAssetManager() && AssetManager::GetAssetType(m_Table) == AssetType::StringTable
			? AssetManager::GetAsset<StringTable>(m_Table) : nullptr;
		if (!table)
		{
			ImGui::TextDisabled("Double-click a string table (.lstrings) in the Content Browser to edit it.");
			ImGui::End();
			return;
		}

		bool changed = false;

		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 8.0f);
		const std::string language = Localization::GetLanguage();
		if (ImGui::BeginCombo("Preview language", language.c_str()))
		{
			for (const std::string& option : Localization::GetLanguages())
			{
				if (ImGui::Selectable(option.c_str(), option == language))
					Localization::SetLanguage(option);
			}
			ImGui::EndCombo();
		}

		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 14.0f);
		const bool enterKey = ImGui::InputTextWithHint("##new_key", "new.key", &m_NewKey, ImGuiInputTextFlags_EnterReturnsTrue);
		ImGui::SameLine();
		if ((ImGui::Button("Add Key") || enterKey) && !m_NewKey.empty())
		{
			if (table->Rows.size() < StringTable::MaxKeys && table->Rows.try_emplace(m_NewKey, table->Languages.size()).second)
			{
				changed = true;
				m_Filter = m_NewKey;
				m_NewKey.clear();
				m_Error.clear();
			}
			else
				m_Error = "That key is already in the table.";
		}
		ImGui::SameLine();
		ImGui::SetNextItemWidth(ImGui::GetFontSize() * 6.0f);
		ImGui::InputTextWithHint("##new_language", "fr", &m_NewLanguage);
		ImGui::SameLine();
		if (ImGui::Button("Add Language"))
		{
			if (DialogueTable::ValidLanguage(m_NewLanguage) && table->Languages.size() < StringTable::MaxLanguages
				&& std::find(table->Languages.begin(), table->Languages.end(), m_NewLanguage) == table->Languages.end())
			{
				table->Languages.push_back(m_NewLanguage);
				for (auto& [key, texts] : table->Rows)
					texts.resize(table->Languages.size());
				changed = true;
				m_NewLanguage.clear();
				m_Error.clear();
			}
			else
				m_Error = "Use a new language code, such as fr or pt-BR.";
		}
		ImGui::SetNextItemWidth(-FLT_MIN);
		ImGui::InputTextWithHint("##filter", "Filter keys", &m_Filter);

		if (!m_Error.empty())
		{
			ImGuiEx::ScopedColour errorColour(ImGuiCol_Text, Colors::Theme::textError);
			ImGui::TextWrapped("%s", m_Error.c_str());
		}

		std::vector<std::map<std::string, std::vector<std::string>>::iterator> visible;
		for (auto row = table->Rows.begin(); row != table->Rows.end(); ++row)
		{
			if (m_Filter.empty() || row->first.find(m_Filter) != std::string::npos)
				visible.push_back(row);
		}

		// Applied after the grid, which holds iterators into the table.
		std::string removeKey, renameFrom, renameTo;
		int removeColumn = -1;
		const int languageCount = static_cast<int>(table->Languages.size());
		constexpr ImGuiTableFlags flags = ImGuiTableFlags_Borders | ImGuiTableFlags_Resizable | ImGuiTableFlags_ScrollX | ImGuiTableFlags_ScrollY;
		if (ImGui::BeginTable("##strings", languageCount + 2, flags))
		{
			ImGui::TableSetupScrollFreeze(1, 1);
			ImGui::TableSetupColumn("Key", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 14.0f);
			for (const std::string& code : table->Languages)
				ImGui::TableSetupColumn(code.c_str(), ImGuiTableColumnFlags_WidthFixed, ImGui::GetFontSize() * 18.0f);
			ImGui::TableSetupColumn("##remove", ImGuiTableColumnFlags_WidthFixed, ImGui::GetFrameHeight());

			ImGui::TableNextRow(ImGuiTableRowFlags_Headers);
			ImGui::TableSetColumnIndex(0);
			ImGui::TableHeader("Key");
			for (int i = 0; i < languageCount; i++)
			{
				ImGui::TableSetColumnIndex(i + 1);
				ImGui::TableHeader(table->Languages[i].c_str());
				if (languageCount > 1 && ImGui::BeginPopupContextItem(table->Languages[i].c_str()))
				{
					if (ImGui::MenuItem("Remove language and its text"))
						removeColumn = i;
					ImGui::EndPopup();
				}
			}

			ImGuiListClipper clipper;
			clipper.Begin(static_cast<int>(visible.size()));
			while (clipper.Step())
			{
				for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++)
				{
					auto& [key, texts] = *visible[i];
					ImGuiEx::ScopedID rowID(key.c_str());
					ImGui::TableNextRow();
					ImGui::TableSetColumnIndex(0);
					std::string edited = key;
					ImGui::SetNextItemWidth(-FLT_MIN);
					ImGui::InputText("##key", &edited);
					if (ImGui::IsItemDeactivatedAfterEdit() && !edited.empty() && edited != key)
					{
						renameFrom = key;
						renameTo = edited;
					}
					for (int column = 0; column < languageCount && column < static_cast<int>(texts.size()); column++)
					{
						ImGui::TableSetColumnIndex(column + 1);
						ImGuiEx::ScopedID cellID(column);
						// Ctrl+Enter starts a new line.
						ImGui::InputTextMultiline("##text", &texts[column], ImVec2(-FLT_MIN, ImGui::GetFrameHeight()), ImGuiInputTextFlags_CtrlEnterForNewLine);
						changed |= ImGui::IsItemDeactivatedAfterEdit();
					}
					ImGui::TableSetColumnIndex(languageCount + 1);
					if (ImGui::Button("x", ImVec2(ImGui::GetFrameHeight(), 0.0f)))
						removeKey = key;
				}
			}
			ImGui::EndTable();
		}

		if (!removeKey.empty())
			changed |= table->Rows.erase(removeKey) != 0;
		if (!renameFrom.empty())
		{
			if (table->Rows.contains(renameTo))
				m_Error = "That key is already in the table.";
			else
			{
				auto node = table->Rows.extract(renameFrom);
				node.key() = renameTo;
				table->Rows.insert(std::move(node));
				changed = true;
			}
		}
		if (removeColumn >= 0)
		{
			table->Languages.erase(table->Languages.begin() + removeColumn);
			for (auto& [key, texts] : table->Rows)
				texts.erase(texts.begin() + removeColumn);
			changed = true;
		}
		if (changed)
			AssetManager::SaveAsset(table);

		ImGui::End();
	}
}
