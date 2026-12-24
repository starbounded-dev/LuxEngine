// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "GraphDocument.h"
#include "NodeCanvasCore.h"

#include "Lux/Audio/Sound.h"

#include <string>
#include <vector>

namespace Lux
{
	// A Sound (.lsound) as a node graph in the Node Canvas: the same node tree the Sound Editor shows, root on
	// the left. Waveforms, curves and parameters stay in the Sound Editor. Node positions are laid out from the
	// tree and not saved, so the file format is unchanged. Main thread (ImGui).
	class SoundGraphDocument final : public GraphDocument
	{
	public:
		static OpenFn MakeFactory();
		SoundGraphDocument(const Ref<Sound>& sound, const std::filesystem::path& path);

		bool IsDirty() const override { return m_Sound->Nodes != m_Saved; }
		bool Save() override;
		void Discard() override;
		AssetHandle Draw() override;
		void SaveView(Yaml::Writer& out, bool navigation) const override;
		void LoadView(const Yaml::Node& state, bool navigation) override;

	private:
		void Restore(const std::vector<SoundNode>& nodes);
		void DrawNode(uint32_t index, int parent);
		void Layout();

		Ref<Sound> m_Sound;
		NodeCanvasCore m_Canvas;
		std::vector<SoundNode> m_Saved;
		std::vector<SoundNode> m_Baseline; // before the edit in progress
		std::vector<std::vector<uint32_t>> m_LaidOut; // the children lists the layout was made for
		uint32_t m_Selected = 0;
		bool m_Edited = false;
	};
}
