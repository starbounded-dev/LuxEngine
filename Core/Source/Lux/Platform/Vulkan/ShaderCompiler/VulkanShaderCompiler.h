// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "vulkan/vulkan.h"

#include "Lux/Renderer/RHI/RHITypes.h"

#include "Lux/Renderer/ShaderReflection.h"
#include "Lux/Platform/Vulkan/ShaderCompiler/ShaderCompilerUtils.h"
#include "Lux/Renderer/RHI/RHIShader.h"

#include "ShaderPreprocessing/ShaderPreprocessor.h"

#include <map>
#include <unordered_map>
#include <unordered_set>
#include <filesystem>

struct IDxcCompiler3;
struct IDxcUtils;

namespace Lux {

	struct DxcInstances
	{
		inline static IDxcCompiler3* Compiler = nullptr;
		inline static IDxcUtils* Utils = nullptr;
	};
	struct StageData
	{
		std::unordered_set<IncludeData> Headers;
		uint32_t HashValue = 0;
		bool operator== (const StageData& other) const noexcept { return this->Headers == other.Headers && this->HashValue == other.HashValue; }
		bool operator!= (const StageData& other) const noexcept { return !(*this == other); }
	};

	class RHIShader;

	class VulkanShaderCompiler : public RefCounted
	{
	public:
		VulkanShaderCompiler(const std::filesystem::path& shaderSourcePath, bool disableOptimization = false);

		bool Reload(bool forceCompile = false);

		const std::map<ShaderStage, std::vector<uint32_t>>& GetSPIRVData() const { return m_SPIRVData; }
		const std::unordered_set<std::string>& GetAcknowledgedMacros() const { return m_AcknowledgedMacros; }

		static void ClearUniformBuffers();
		// Makes this the engine's shader compiler (ShaderCompiler::Install, Renderer/Shader.h). Calling it is
		// what links the compiler into an executable; the Dist player never does.
		static void InstallAsShaderCompiler();

		static Ref<RHIShader> Compile(const std::filesystem::path& shaderSourcePath, bool forceCompile = false, bool disableOptimization = false);
		static bool TryRecompile(Ref<RHIShader> shader);
		// Recompiles on a worker thread (one queue, in order) and lands the results later: the shader keeps its
		// old program meanwhile. Everything queued between two ApplyRecompiles calls is one batch, landed together.
		// A newer queue of the same shader drops the older result. Threading.md.
		static bool QueueRecompile(Ref<RHIShader> shader, bool forceCompile);
		static uint32_t ApplyRecompiles();
		static uint32_t PendingRecompiles();
		static void DrainRecompiles();
		// Compiles one GLSL stage from source with the engine's include paths and macros, keeping
		// nothing: the compiler's messages, empty when it compiled. For checking generated code.
		static std::string TryCompileGLSL(const std::string& source, ShaderStage stage);
	private:
		std::map<ShaderStage, std::string> PreProcess(const std::string& source);
		std::map<ShaderStage, std::string> PreProcessGLSL(const std::string& source);
		std::map<ShaderStage, std::string> PreProcessHLSL(const std::string& source);

		struct CompilationOptions
		{
			bool GenerateDebugInfo = false;
			bool Optimize = true;
		};

		std::string Compile(std::vector<uint32_t>& outputBinary, const ShaderStage stage, CompilationOptions options) const;
		std::string BuildShaderCompileErrorMessage(ShaderStage stage, bool debug, const std::string& compilerError, bool loadedCachedBinary) const;
		void ReportShaderCompileError(ShaderStage stage, bool debug, const std::string& compilerError, bool loadedCachedBinary) const;
		bool CompileOrGetVulkanBinaries(std::map<ShaderStage, std::vector<uint32_t>>& outputDebugBinary, std::map<ShaderStage, std::vector<uint32_t>>& outputBinary, const ShaderStage changedStages, const bool forceCompile);
		bool CompileOrGetVulkanBinary(ShaderStage stage, std::vector<uint32_t>& outputBinary, bool debug, ShaderStage changedStages, bool forceCompile);

		void ClearReflectionData();
		// Swaps a finished compile into `shader`, on the main thread.
		static void ApplyCompiled(Ref<RHIShader> shader, VulkanShaderCompiler& compiler);

		void TryGetVulkanCachedBinary(const std::filesystem::path& cacheDirectory, const std::string& extension, std::vector<uint32_t>& outputBinary) const;
		// Every binary this shader was compiled to, by the hash of the source it was compiled from (macros included): the
		// registry and the main cache file hold only the latest, so switching a macro back would recompile.
		std::filesystem::path VariantCachePath(ShaderStage stage, const std::string& extension) const;
		void StoreBinary(ShaderStage stage, const std::string& extension, const std::vector<uint32_t>& binary) const;
		bool TryReadCachedReflectionData();
		void SerializeReflectionData();
		void SerializeReflectionData(StreamWriter* serializer);

		void ReflectAllShaderStages(const std::map<ShaderStage, std::vector<uint32_t>>& shaderData);
		void Reflect(ShaderStage shaderStage, const std::vector<uint32_t>& shaderData);
	private:
		std::filesystem::path m_ShaderSourcePath;
		bool m_DisableOptimization = false;
		// The global macros as they were when this compiler was made: a recompile on a worker thread must not
		// read the live map, which the main thread changes.
		std::unordered_map<std::string, std::string> m_GlobalMacros;

		std::map<ShaderStage, std::string> m_ShaderSource;
		std::map<ShaderStage, std::vector<uint32_t>> m_SPIRVDebugData, m_SPIRVData;

		// Reflection info
		RHIShader::ReflectionData m_ReflectionData;

		// Names of macros that are parsed from shader.
		// These are used to reliably get informattion about what shaders need what macros
		std::unordered_set<std::string> m_AcknowledgedMacros;
		ShaderUtils::SourceLang m_Language;

		std::map<ShaderStage, StageData> m_StagesMetadata;
		
		friend class RHIShader;
		friend class VulkanShaderCache;
		friend class ShaderPack;
	};

}
