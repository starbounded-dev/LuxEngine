// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "Shader.h"

#include <utility>

#include "Lux/Renderer/Renderer.h"
#include "Lux/Renderer/RHI/RHIShader.h"

#include "Lux/Renderer/RendererAPI.h"
#include "Lux/Renderer/ShaderPack.h"

namespace Lux {

	namespace {
		ShaderCompilerHooks s_ShaderCompiler;
	}

	void ShaderCompiler::Install(const ShaderCompilerHooks& hooks) { s_ShaderCompiler = hooks; }
	bool ShaderCompiler::IsAvailable() { return s_ShaderCompiler.Compile != nullptr; }
	const ShaderCompilerHooks& ShaderCompiler::Get() { return s_ShaderCompiler; }

	Ref<Shader> Shader::Create(const std::string& filepath, bool forceCompile, bool disableOptimization)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Ref<Shader> result = nullptr;

		switch (RendererAPI::Current())
		{
		case RendererAPIType::None: return nullptr;
		case RendererAPIType::Vulkan:
			result = Ref<RHIShader>::Create(filepath, forceCompile, disableOptimization);
			break;
		}
		return result;
	}

	Ref<Shader> Shader::CreateFromString(const std::string& source)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Ref<Shader> result = nullptr;

		switch (RendererAPI::Current())
		{
		case RendererAPIType::None: return nullptr;
		}
		return result;
	}

	ShaderLibrary::ShaderLibrary()
	{
	}

	ShaderLibrary::~ShaderLibrary()
	{
	}

	void ShaderLibrary::Add(const Lux::Ref<Shader>& shader)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		auto& name = shader->GetName();
		LUX_CORE_ASSERT(m_Shaders.find(name) == m_Shaders.end());
		m_Shaders[name] = shader;
	}

	void ShaderLibrary::Load(std::string_view path, bool forceCompile, bool disableOptimization)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		Ref<Shader> shader;
		if (!forceCompile && m_ShaderPack && m_ShaderPack->Contains(path))
			shader = m_ShaderPack->LoadShader(path);
		else if (ShaderCompiler::IsAvailable())
			// No pack, or the pack lacks it: compile from source.
			shader = ShaderCompiler::Get().Compile(std::filesystem::path(path), forceCompile, disableOptimization);
		else
			// Nothing can produce it here, and rendering without it fails later in a way that names nothing.
			LUX_CORE_VERIFY(!m_ShaderPack, "Shader '{}' is not in the shader pack and this build cannot compile it: rebuild the engine pack (Editor.exe --build-shader-pack) or export the game again", path);

		if (!shader)
		{
			LUX_CORE_ERROR_TAG("Renderer", "Shader '{}' failed to load.", path);
			return;
		}

		auto& name = shader->GetName();
		LUX_CORE_ASSERT(m_Shaders.find(name) == m_Shaders.end());
		m_Shaders[name] = shader;
	}

	void ShaderLibrary::Load(std::string_view name, const std::string& path)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_CORE_ASSERT(m_Shaders.find(std::string(name)) == m_Shaders.end());
		m_Shaders[std::string(name)] = Shader::Create(path);
	}

	bool ShaderLibrary::HasRayTracingShaders() const
	{
		return ShaderCompiler::IsAvailable() || (m_ShaderPack && m_ShaderPack->Contains("Resources/Shaders/PathTracing/PathTrace.glsl"));
	}

	void ShaderLibrary::LoadShaderPack(const std::filesystem::path& path)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		m_ShaderPack = Ref<ShaderPack>::Create(path);
		if (!m_ShaderPack->IsLoaded())
		{
			m_ShaderPack = nullptr;
			LUX_CORE_ERROR("Could not load shader pack: {}", path.string());
		}
	}

	const Ref<Shader>& ShaderLibrary::Get(const std::string& name) const
	{
		LUX_CORE_ASSERT(m_Shaders.find(name) != m_Shaders.end());
		return m_Shaders.at(name);
	}

	ShaderUniform::ShaderUniform(std::string name, const ShaderUniformType type, const uint32_t size, const uint32_t offset)
		: m_Name(std::move(name)), m_Type(type), m_Size(size), m_Offset(offset)
	{
	}

	constexpr std::string_view ShaderUniform::UniformTypeToString(const ShaderUniformType type)
	{
		if (type == ShaderUniformType::Bool)
		{
			return std::string("Boolean");
		}
		else if (type == ShaderUniformType::Int)
		{
			return std::string("Int");
		}
		else if (type == ShaderUniformType::Float)
		{
			return std::string("Float");
		}

		return std::string("None");
	}

}
