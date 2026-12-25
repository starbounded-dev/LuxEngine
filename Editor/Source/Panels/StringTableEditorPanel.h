// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Asset/Asset.h"
#include "Lux/Editor/EditorPanel.h"

#include <string>

namespace Lux
{
	// Edits a string table (.lstrings) as a grid of keys by languages, and picks the language the viewport shows.
	// Every edit is saved at once. Main thread only.
	class StringTableEditorPanel : public EditorPanel
	{
	public:
		void OnImGuiRender(bool& isOpen) override;
		void OnProjectChanged(const Ref<Project>& project) override;
		void OnClose() override { m_RequestFocus = false; }
		void OpenTable(AssetHandle table);

	private:
		AssetHandle m_Table = 0;
		bool m_RequestFocus = false;
		std::string m_NewKey, m_NewLanguage, m_Filter, m_Error;
	};
}
