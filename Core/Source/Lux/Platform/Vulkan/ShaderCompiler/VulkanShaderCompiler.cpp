// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "VulkanShaderCompiler.h"

#include "VulkanShaderCache.h"

#include "ShaderPreprocessing/GlslIncluder.h"
#include "ShaderPreprocessing/HlslIncluder.h"

#include "Lux/Core/Hash.h"
#include "Lux/Renderer/RHI/RHIShader.h"
#include "Lux/Renderer/Renderer.h"
#include "Lux/Serialization/FileStream.h"
#include "Lux/Utilities/StringUtils.h"
#include "Lux/Utilities/FileSystem.h"

#include <dxc/dxcapi.h>
#include <libshaderc_util/file_finder.h>
#include <shaderc/shaderc.hpp>
#include <spirv_cross/spirv_glsl.hpp>
#include <spirv-tools/libspirv.h>

#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdlib>
#include <deque>
#include <format>
#include <fstream>
#include <mutex>
#include <thread>
#include <regex>
#include <sstream>

#if defined(LUX_PLATFORM_LINUX)
#include <fcntl.h>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif


namespace Lux {

#ifndef LUX_SHADER_COMPILER_VERBOSE_LOGS
#define LUX_SHADER_COMPILER_VERBOSE_LOGS 0
#endif

#if LUX_SHADER_COMPILER_VERBOSE_LOGS
#define LUX_SHADER_COMPILER_TRACE(...) LUX_CORE_TRACE_TAG("Renderer", __VA_ARGS__)
#define LUX_SHADER_REFLECTION_INFO(...) LUX_CORE_INFO_TAG("Renderer", __VA_ARGS__)
#else
#define LUX_SHADER_COMPILER_TRACE(...) ((void)0)
#define LUX_SHADER_REFLECTION_INFO(...) ((void)0)
#endif

	static std::unordered_map<uint32_t, std::unordered_map<uint32_t, ShaderResource::UniformBuffer>> s_UniformBuffers; // set -> binding point -> buffer
	static std::unordered_map<uint32_t, std::unordered_map<uint32_t, ShaderResource::StorageBuffer>> s_StorageBuffers; // set -> binding point -> buffer
	// Guards the shared (set,binding) registries above; they are process-global statics.
	static std::mutex s_ShaderBuffersMutex;
	// One compile at a time: the shared shaderc and DXC objects, the shader registry file and the reflection
	// registries above. The main thread compiles in place (Compile, TryRecompile) while the recompile worker runs.
	static std::mutex s_CompileMutex;

	namespace {
		const char* ShaderSourceLanguageToString(ShaderUtils::SourceLang language)
		{
			switch (language)
			{
				case ShaderUtils::SourceLang::NONE: return "None";
				case ShaderUtils::SourceLang::GLSL: return "GLSL";
				case ShaderUtils::SourceLang::HLSL: return "HLSL";
			}
			return "Unknown";
		}

		uint32_t ExtractCompilerLineNumber(const std::string& compilerError)
		{
			std::smatch match;

			const std::regex hlslLineColumnPattern(R"(\((\d+)\s*,\s*\d+\))");
			if (std::regex_search(compilerError, match, hlslLineColumnPattern) && match.size() > 1)
				return static_cast<uint32_t>(std::stoul(match[1].str()));

			const std::regex glslLinePattern(R"((?:^|\n)[^\n:]*:(\d+):(?:\d+:)?)");
			if (std::regex_search(compilerError, match, glslLinePattern) && match.size() > 1)
				return static_cast<uint32_t>(std::stoul(match[1].str()));

			return 0;
		}

		std::string GetSourceLine(const std::string& source, uint32_t lineNumber)
		{
			if (lineNumber == 0)
				return {};

			std::istringstream stream(source);
			std::string line;
			for (uint32_t currentLine = 1; std::getline(stream, line); currentLine++)
			{
				if (currentLine == lineNumber)
					return line;
			}

			return {};
		}
	}

	namespace Utils {

		static const char* GetCacheDirectory()
		{
			// TODO: make sure the assets directory is valid
			return "Resources/Cache/Shader/Vulkan";
		}

		static void CreateCacheDirectoryIfNeeded()
		{
			std::string cacheDirectory = GetCacheDirectory();
			if (!std::filesystem::exists(cacheDirectory))
				std::filesystem::create_directories(cacheDirectory);
		}

		static ShaderUniformType SPIRTypeToShaderUniformType(spirv_cross::SPIRType type)
		{
			switch (type.basetype)
			{
				case spirv_cross::SPIRType::Boolean:  return ShaderUniformType::Bool;
				case spirv_cross::SPIRType::Int:
					if (type.vecsize == 1)            return ShaderUniformType::Int;
					if (type.vecsize == 2)            return ShaderUniformType::IVec2;
					if (type.vecsize == 3)            return ShaderUniformType::IVec3;
					if (type.vecsize == 4)            return ShaderUniformType::IVec4;

				case spirv_cross::SPIRType::UInt:     return ShaderUniformType::UInt;
				case spirv_cross::SPIRType::Float:
					if (type.columns == 3)            return ShaderUniformType::Mat3;
					if (type.columns == 4)            return ShaderUniformType::Mat4;

					if (type.vecsize == 1)            return ShaderUniformType::Float;
					if (type.vecsize == 2)            return ShaderUniformType::Vec2;
					if (type.vecsize == 3)            return ShaderUniformType::Vec3;
					if (type.vecsize == 4)            return ShaderUniformType::Vec4;
					break;
			}
			LUX_CORE_ASSERT(false, "Unknown type!");
			return ShaderUniformType::None;
		}
	}

	VulkanShaderCompiler::VulkanShaderCompiler(const std::filesystem::path& shaderSourcePath, bool disableOptimization)
		: m_ShaderSourcePath(shaderSourcePath), m_DisableOptimization(disableOptimization), m_GlobalMacros(Renderer::GetGlobalShaderMacros())
	{
		m_Language = ShaderUtils::ShaderLangFromExtension(shaderSourcePath.extension().string());
	}

	bool VulkanShaderCompiler::Reload(bool forceCompile)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock compileLock(s_CompileMutex);
		m_ShaderSource.clear();
		m_StagesMetadata.clear();
		m_SPIRVDebugData.clear();
		m_SPIRVData.clear();

		Utils::CreateCacheDirectoryIfNeeded();
        const std::string source = Utils::ReadFileAndSkipBOM(m_ShaderSourcePath);
        // Enhanced diagnostics for shader loading failures
        if (source.empty())
        {
            const char* langStr = nullptr;
            switch (m_Language)
            {
            case ShaderUtils::SourceLang::GLSL: langStr = "GLSL"; break;
            case ShaderUtils::SourceLang::HLSL: langStr = "HLSL"; break;
            default: langStr = "NONE"; break;
            }
            LUX_CORE_ERROR_TAG("Renderer", "Failed to load shader. Path: '{}', Language: {}, SourceSize: 0", m_ShaderSourcePath.string(), langStr);
            return false;
        }
        LUX_SHADER_COMPILER_TRACE("Loaded shader: {} (Language: {}) size={}", m_ShaderSourcePath.string(), (m_Language==ShaderUtils::SourceLang::GLSL?"GLSL":"HLSL"), source.size());

		LUX_SHADER_COMPILER_TRACE("Compiling shader: {}", m_ShaderSourcePath.string());
		m_ShaderSource = PreProcess(source);
		const ShaderStage changedStages = VulkanShaderCache::HasChanged(this);

		bool compileSucceeded = CompileOrGetVulkanBinaries(m_SPIRVDebugData, m_SPIRVData, changedStages, forceCompile);
		if (!compileSucceeded)
		{
			return false;
		}


		// Reflection
		if (forceCompile || changedStages != ShaderStage::None || !TryReadCachedReflectionData())
		{
			ReflectAllShaderStages(m_SPIRVDebugData);
			SerializeReflectionData();
		}

		return true;
	}

	void VulkanShaderCompiler::InstallAsShaderCompiler()
	{
		ShaderCompilerHooks hooks;
		hooks.Compile = [](const std::filesystem::path& source, bool forceCompile, bool disableOptimization)
		{
			return VulkanShaderCompiler::Compile(source, forceCompile, disableOptimization);
		};
		hooks.Recompile = [](Ref<RHIShader> shader) { return VulkanShaderCompiler::TryRecompile(shader); };
		hooks.TryCompileGLSL = [](const std::string& source, ShaderStage stage) { return VulkanShaderCompiler::TryCompileGLSL(source, stage); };
		hooks.ClearUniformBuffers = []() { VulkanShaderCompiler::ClearUniformBuffers(); };
		hooks.QueueRecompile = [](Ref<RHIShader> shader, bool forceCompile) { return VulkanShaderCompiler::QueueRecompile(shader, forceCompile); };
		hooks.ApplyRecompiles = []() { return VulkanShaderCompiler::ApplyRecompiles(); };
		hooks.PendingRecompiles = []() { return VulkanShaderCompiler::PendingRecompiles(); };
		hooks.DrainRecompiles = []() { VulkanShaderCompiler::DrainRecompiles(); };
		ShaderCompiler::Install(hooks);
	}

	void VulkanShaderCompiler::ClearUniformBuffers()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::lock_guard<std::mutex> bufferRegistryLock(s_ShaderBuffersMutex);
		s_UniformBuffers.clear();
		s_StorageBuffers.clear();
	}

	std::map<ShaderStage, std::string> VulkanShaderCompiler::PreProcess(const std::string& source)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		switch (m_Language)
		{
			case ShaderUtils::SourceLang::GLSL: return PreProcessGLSL(source);
			case ShaderUtils::SourceLang::HLSL: return PreProcessHLSL(source);
		}

		LUX_CORE_VERIFY(false);
		return {};
	}

	std::map<ShaderStage, std::string> VulkanShaderCompiler::PreProcessGLSL(const std::string& source)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::map<ShaderStage, std::string> shaderSources = ShaderPreprocessor::PreprocessShader<ShaderUtils::SourceLang::GLSL>(source, m_AcknowledgedMacros);

		static shaderc::Compiler compiler;

		shaderc_util::FileFinder fileFinder;
		fileFinder.search_path().emplace_back("Resources/Shaders/Include/GLSL/"); //Main include directory
		fileFinder.search_path().emplace_back("Resources/Shaders/Include/Common/"); //Shared include directory
		fileFinder.search_path().emplace_back("Resources/Cache/Shader/Generated/"); // Per-project generated code (MaterialGraphRegistry)
		for (auto& [stage, shaderSource] : shaderSources)
		{
			shaderc::CompileOptions options;
			options.AddMacroDefinition("__GLSL__");
			options.AddMacroDefinition(std::string(ShaderUtils::ShaderStageToShaderMacro(stage)));

			for (const auto& [name, value] : m_GlobalMacros)
				options.AddMacroDefinition(name, value);

			// Deleted by shaderc and created per stage
			GlslIncluder* includer = new GlslIncluder(&fileFinder);

			options.SetIncluder(std::unique_ptr<GlslIncluder>(includer));
			const auto preProcessingResult = compiler.PreprocessGlsl(shaderSource, ShaderUtils::ShaderStageToShaderC(stage), m_ShaderSourcePath.string().c_str(), options);
			if (preProcessingResult.GetCompilationStatus() != shaderc_compilation_status_success)
			{
				const std::string error = std::format("Shader pre-process error\nShader: {}\nStage: {}\nLanguage: GLSL\nCompiler output:\n{}",
					m_ShaderSourcePath.string(),
					ShaderStageToString(stage),
					preProcessingResult.GetErrorMessage());
				LUX_CORE_ERROR_TAG("Renderer", "{}", error);
				if (Log::GetEditorConsoleLogger())
					Log::GetEditorConsoleLogger()->error("{}", error);
			}

			// Hash what the compiler will see, not the file's text: global macros pick the variant
			// (#if ENABLED_GTAO), and a cached binary built for another macro value must not pass
			// as unchanged in a later session. A failed pre-process leaves nothing to hash.
			const std::string preprocessedSource(preProcessingResult.begin(), preProcessingResult.end());
			m_StagesMetadata[stage].HashValue = Hash::GenerateFNVHash(preprocessedSource.empty() ? shaderSource : preprocessedSource);
			m_StagesMetadata[stage].Headers = std::move(includer->GetIncludeData());

			m_AcknowledgedMacros.merge(includer->GetParsedSpecialMacros());

			shaderSource = preprocessedSource;
		}
		return shaderSources;
	}

	std::string VulkanShaderCompiler::TryCompileGLSL(const std::string& source, ShaderStage stage)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::scoped_lock compileLock(s_CompileMutex);
		static shaderc::Compiler compiler;

		shaderc_util::FileFinder fileFinder;
		fileFinder.search_path().emplace_back("Resources/Shaders/Include/GLSL/");
		fileFinder.search_path().emplace_back("Resources/Shaders/Include/Common/");
		fileFinder.search_path().emplace_back("Resources/Cache/Shader/Generated/");

		shaderc::CompileOptions options;
		options.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_2);
		options.SetWarningsAsErrors();
		options.AddMacroDefinition("__GLSL__");
		options.AddMacroDefinition(std::string(ShaderUtils::ShaderStageToShaderMacro(stage)));
		for (const auto& [name, value] : Renderer::GetGlobalShaderMacros())
			options.AddMacroDefinition(name, value);
		options.SetIncluder(std::make_unique<GlslIncluder>(&fileFinder));

		const shaderc::SpvCompilationResult result = compiler.CompileGlslToSpv(source, ShaderUtils::ShaderStageToShaderC(stage), "generated.glsl", options);
		return result.GetCompilationStatus() == shaderc_compilation_status_success ? std::string() : result.GetErrorMessage();
	}

	std::map<ShaderStage, std::string> VulkanShaderCompiler::PreProcessHLSL(const std::string& source)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		std::map<ShaderStage, std::string> shaderSources = ShaderPreprocessor::PreprocessShader<ShaderUtils::SourceLang::HLSL>(source, m_AcknowledgedMacros);

#ifdef LUX_PLATFORM_WINDOWS
		std::wstring buffer = m_ShaderSourcePath.wstring();
#else
		std::wstring buffer;
		buffer.resize(m_ShaderSourcePath.string().size() * 2);
		mbstowcs(buffer.data(), m_ShaderSourcePath.string().c_str(), m_ShaderSourcePath.string().size());
#endif

		std::vector<const wchar_t*> arguments{ buffer.c_str(), L"-P", DXC_ARG_WARNINGS_ARE_ERRORS,
			L"-I Resources/Shaders/Include/Common/",
			L"-I Resources/Shaders/Include/HLSL/", //Main include directory
			L"-D", L"__HLSL__",
		};

		const auto& globalMacros = m_GlobalMacros;
		for (const auto& [name, value] : globalMacros)
		{
			arguments.emplace_back(L"-D");
			arguments.push_back(nullptr);
			std::string def;
			if (value.size())
				def = std::format("{}={}", name, value);
			else
				def = name;

			wchar_t* def_buffer = new wchar_t[def.size() + 1];
			mbstowcs(def_buffer, def.c_str(), def.size());
			def_buffer[def.size()] = 0;
			arguments[arguments.size() - 1] = def_buffer;
		}

		if (!DxcInstances::Compiler)
		{
#ifdef LUX_PLATFORM_WINDOWS
			DxcCreateInstance(CLSID_DxcCompiler, IID_PPV_ARGS(&DxcInstances::Compiler));
			DxcCreateInstance(CLSID_DxcUtils, IID_PPV_ARGS(&DxcInstances::Utils));
#endif
		}

		for (auto& [stage, shaderSource] : shaderSources)
		{
#ifdef LUX_PLATFORM_WINDOWS
			IDxcBlobEncoding* pSource;
			DxcInstances::Utils->CreateBlob(shaderSource.c_str(), (uint32_t)shaderSource.size(), CP_UTF8, &pSource);

			DxcBuffer sourceBuffer;
			sourceBuffer.Ptr = pSource->GetBufferPointer();
			sourceBuffer.Size = pSource->GetBufferSize();
			sourceBuffer.Encoding = 0;

			const std::unique_ptr<HlslIncluder> includer = std::make_unique<HlslIncluder>();
			IDxcResult* pCompileResult;
			HRESULT err = DxcInstances::Compiler->Compile(&sourceBuffer, arguments.data(), (uint32_t)arguments.size(), includer.get(), IID_PPV_ARGS(&pCompileResult));

			// Error Handling
			std::string error;
			const bool failed = FAILED(err);
			if (failed)
				error = std::format("Failed to pre-process, Error: {}\n", err);
			IDxcBlobEncoding* pErrors = nullptr;
			pCompileResult->GetErrorBuffer(&pErrors);
			if (pErrors->GetBufferPointer() && pErrors->GetBufferSize())
				error.append(std::format("{}\nWhile pre-processing shader file: {} \nAt stage: {}", (char*)pErrors->GetBufferPointer(), m_ShaderSourcePath.string(), ShaderStageToString(stage)));

			if (error.empty())
			{
				// Successful compilation
				IDxcBlob* pResult;
				pCompileResult->GetResult(&pResult);

				const size_t size = pResult->GetBufferSize();
				shaderSource = (const char*)pResult->GetBufferPointer();
				pResult->Release();
			}
			else
			{
				LUX_CORE_ERROR_TAG("Renderer", error);
				if (Log::GetEditorConsoleLogger())
					Log::GetEditorConsoleLogger()->error("Shader pre-process error\nShader: {}\nStage: {}\nLanguage: HLSL\nCompiler output:\n{}",
						m_ShaderSourcePath.string(),
						ShaderStageToString(stage),
						error);
			}

			m_StagesMetadata[stage].HashValue = Hash::GenerateFNVHash(shaderSource);
			m_StagesMetadata[stage].Headers = std::move(includer->GetIncludeData());

			m_AcknowledgedMacros.merge(includer->GetParsedSpecialMacros());
#else
			// Linux resolves HLSL includes in the dxc CLI at compile time (via -I flags), so it
			// skips the DXC-based preprocessor here. Hash source + global macros so the shader
			// cache invalidates when either changes.
			m_StagesMetadata[stage] = StageData{};
			std::string hashInput = shaderSource;
			for (const auto& [name, value] : m_GlobalMacros)
			{
				hashInput += name;
				hashInput += '=';
				hashInput += value;
				hashInput += ';';
			}
			m_StagesMetadata[stage].HashValue = Hash::GenerateFNVHash(hashInput);
#endif
		}
		return shaderSources;
	}

	std::string VulkanShaderCompiler::Compile(std::vector<uint32_t>& outputBinary, const ShaderStage stage, CompilationOptions options) const
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const std::string& stageSource = m_ShaderSource.at(stage);

		if (m_Language == ShaderUtils::SourceLang::GLSL)
		{
			static shaderc::Compiler compiler;
			shaderc::CompileOptions shaderCOptions;
			shaderCOptions.SetTargetEnvironment(shaderc_target_env_vulkan, shaderc_env_version_vulkan_1_2);
			shaderCOptions.SetWarningsAsErrors();
			if (options.GenerateDebugInfo)
				shaderCOptions.SetGenerateDebugInfo();

			if (options.Optimize)
				shaderCOptions.SetOptimizationLevel(shaderc_optimization_level_performance);

			// Compile shader
			const shaderc::SpvCompilationResult module = compiler.CompileGlslToSpv(stageSource, ShaderUtils::ShaderStageToShaderC(stage), m_ShaderSourcePath.string().c_str(), shaderCOptions);

			if (module.GetCompilationStatus() != shaderc_compilation_status_success)
				return std::format("{}While compiling shader file: {} \nAt stage: {}", module.GetErrorMessage(), m_ShaderSourcePath.string(), ShaderStageToString(stage));

			outputBinary = std::vector<uint32_t>(module.begin(), module.end());
			return {}; // Success
		}
		else if (m_Language == ShaderUtils::SourceLang::HLSL)
		{
#ifdef LUX_PLATFORM_WINDOWS
			std::wstring buffer = m_ShaderSourcePath.wstring();
			std::vector<const wchar_t*> arguments{ buffer.c_str(), L"-E", L"main", L"-T",ShaderUtils::HLSLShaderProfile(stage), L"-spirv", L"-fspv-target-env=vulkan1.2",
				DXC_ARG_PACK_MATRIX_COLUMN_MAJOR, DXC_ARG_WARNINGS_ARE_ERRORS

				// TODO(Karim): L"-fspv-reflect" causes a validation error about SPV_GOOGLE_hlsl_functionality1
				// Without this argument, not much info will be in Nsight.
				//L"-fspv-reflect", 
			};

			if (options.GenerateDebugInfo)
			{
				arguments.emplace_back(L"-Qembed_debug");
				arguments.emplace_back(DXC_ARG_DEBUG);
			}

			if ((uint16_t)stage & ((uint16_t)ShaderStage::Vertex | (uint16_t)ShaderStage::Hull | (uint16_t)ShaderStage::Geometry))
				arguments.push_back(L"-fvk-invert-y");

			IDxcBlobEncoding* pSource;
			DxcInstances::Utils->CreateBlob(stageSource.c_str(), (uint32_t)stageSource.size(), CP_UTF8, &pSource);

			DxcBuffer sourceBuffer;
			sourceBuffer.Ptr = pSource->GetBufferPointer();
			sourceBuffer.Size = pSource->GetBufferSize();
			sourceBuffer.Encoding = 0;

			IDxcResult* pCompileResult;
			std::string error;

			HRESULT err = DxcInstances::Compiler->Compile(&sourceBuffer, arguments.data(), (uint32_t)arguments.size(), nullptr, IID_PPV_ARGS(&pCompileResult));

			// Error Handling
			const bool failed = FAILED(err);
			if (failed)
				error = std::format("Failed to compile, Error: {}\n", err);
			IDxcBlobUtf8* pErrors;
			pCompileResult->GetOutput(DXC_OUT_ERRORS, IID_PPV_ARGS(&pErrors), NULL);
			if (pErrors && pErrors->GetStringLength() > 0)
				error.append(std::format("{}\nWhile compiling shader file: {} \nAt stage: {}", (char*)pErrors->GetBufferPointer(), m_ShaderSourcePath.string(), ShaderStageToString(stage)));

			if (error.empty())
			{
				// Successful compilation
				IDxcBlob* pResult;
				pCompileResult->GetResult(&pResult);

				const size_t size = pResult->GetBufferSize();
				outputBinary.resize(size / sizeof(uint32_t));
				std::memcpy(outputBinary.data(), pResult->GetBufferPointer(), size);
				pResult->Release();
			}
			pCompileResult->Release();
			pSource->Release();

			return error;
#elif defined(LUX_PLATFORM_LINUX)
			// Write stage-specific source to a temp file so dxc only sees one stage
			// (the preprocessor already split the multi-stage .hlsl by #pragma stage).
			char srcTempName[] = "/tmp/lux-hlsl-src-XXXXXX.hlsl";
			int srcFd = mkstemps(srcTempName, 5);
			write(srcFd, stageSource.c_str(), stageSource.size());
			close(srcFd);

			char outTempName[] = "/tmp/lux-hlsl-out-XXXXXX.spv";
			int outFd = mkstemps(outTempName, 4);
			close(outFd);

			std::string dxc = std::format("{}/bin/dxc", FileSystem::GetEnvironmentVariable("VULKAN_SDK"));

			std::vector<const char*> exec{
				dxc.c_str(),
				srcTempName,

				"-E", "main",
				"-T", ShaderUtils::HLSLShaderProfile(stage),
				"-spirv",
				"-fspv-target-env=vulkan1.2",
				"-Zpc",
				"-WX",

				"-I", "Resources/Shaders/Include/Common",
				"-I", "Resources/Shaders/Include/HLSL",

				"-Fo", outTempName
			};

			const auto& globalMacros = m_GlobalMacros;
			std::vector<std::string> macroDefs;
			macroDefs.reserve(globalMacros.size());
			for (const auto& [name, value] : globalMacros)
			{
				exec.push_back("-D");
				if (value.size())
					macroDefs.push_back(std::format("{}={}", name, value));
				else
					macroDefs.push_back(name);
				exec.push_back(macroDefs.back().c_str());
			}

			if (options.GenerateDebugInfo)
			{
				exec.push_back("-Qembed_debug");
				exec.push_back("-Zi");
			}

			if ((uint16_t)stage & ((uint16_t)ShaderStage::Vertex | (uint16_t)ShaderStage::Hull | (uint16_t)ShaderStage::Geometry))
				exec.push_back("-fvk-invert-y");

			exec.push_back(NULL);

			// Capture stderr from dxc for error messages
			int errPipe[2];
			pipe(errPipe);

			posix_spawn_file_actions_t fileActions;
			posix_spawn_file_actions_init(&fileActions);
			posix_spawn_file_actions_adddup2(&fileActions, errPipe[1], STDERR_FILENO);
			posix_spawn_file_actions_addclose(&fileActions, errPipe[0]);

			pid_t pid;
			std::string ld_lib_path = std::format("LD_LIBRARY_PATH={}", getenv("LD_LIBRARY_PATH") ? getenv("LD_LIBRARY_PATH") : "");
			char* spawnEnv[] = { ld_lib_path.data(), NULL };
			int spawnErr = posix_spawn(&pid, exec[0], &fileActions, nullptr, (char**)exec.data(), spawnEnv);
			close(errPipe[1]);

			if (spawnErr)
			{
				close(errPipe[0]);
				unlink(srcTempName);
				unlink(outTempName);
				return std::format("Could not execute `{}` for shader compilation: {} {}", exec[0], m_ShaderSourcePath.string(), ShaderStageToString(stage));
			}

			// Read dxc stderr
			std::string dxcErrors;
			char buf[4096];
			ssize_t n;
			while ((n = read(errPipe[0], buf, sizeof(buf))) > 0)
				dxcErrors.append(buf, n);
			close(errPipe[0]);

			int status;
			waitpid(pid, &status, 0);
			posix_spawn_file_actions_destroy(&fileActions);

			unlink(srcTempName);

			if (WEXITSTATUS(status))
			{
				unlink(outTempName);
				return std::format("{}\nWhile compiling shader file: {} \nAt stage: {}", dxcErrors, m_ShaderSourcePath.string(), ShaderStageToString(stage));
			}

			int outfile = open(outTempName, O_RDONLY);
			off_t size = lseek(outfile, 0, SEEK_END);
			lseek(outfile, 0, SEEK_SET);
			outputBinary.resize(size / sizeof(uint32_t));
			read(outfile, outputBinary.data(), size);
			close(outfile);
			unlink(outTempName);

			return {};
#endif
		}
		return "Unknown language!";
	}

	std::string VulkanShaderCompiler::BuildShaderCompileErrorMessage(ShaderStage stage, bool debug, const std::string& compilerError, bool loadedCachedBinary) const
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const uint32_t lineNumber = ExtractCompilerLineNumber(compilerError);
		std::string sourceLine;
		if (const auto sourceIt = m_ShaderSource.find(stage); sourceIt != m_ShaderSource.end())
			sourceLine = GetSourceLine(sourceIt->second, lineNumber);

		std::ostringstream macroStream;
		if (m_Language == ShaderUtils::SourceLang::HLSL)
			macroStream << "  __HLSL__=1\n";
		else if (m_Language == ShaderUtils::SourceLang::GLSL)
			macroStream << "  __GLSL__=1\n";
		else
			macroStream << "  <unknown source language macro>\n";
		macroStream << "  " << ShaderUtils::ShaderStageToShaderMacro(stage) << "=1\n";

		const auto& globalMacros = m_GlobalMacros;
		if (!globalMacros.empty())
		{
			for (const auto& [name, value] : globalMacros)
				macroStream << "  " << name << "=" << (value.empty() ? "1" : value) << "\n";
		}
		else
		{
			macroStream << "  <no global renderer macros>\n";
		}

		if (!m_AcknowledgedMacros.empty())
		{
			macroStream << "Acknowledged shader macros:\n";
			for (const std::string& macro : m_AcknowledgedMacros)
				macroStream << "  " << macro << "\n";
		}

		const std::string lineText = lineNumber > 0 ? std::to_string(lineNumber) : "unavailable";
		const std::string sourceLineText = !sourceLine.empty() ? std::format("{}: {}", lineNumber, sourceLine) : "unavailable";
		const std::string cacheStatus = loadedCachedBinary
			? "A cached binary was loaded, so the old shader can keep running."
			: "No cached binary was available for this permutation.";

		return std::format(
			"Shader compile error\n"
			"Shader: {0}\n"
			"Stage: {1}\n"
			"Permutation: {2} {1}\n"
			"Language: {3}\n"
			"Exact line: {4}\n"
			"Source line: {5}\n"
			"Cache fallback: {6}\n"
			"Macro set:\n{7}"
			"Compiler output:\n{8}",
			m_ShaderSourcePath.string(),
			ShaderStageToString(stage),
			debug ? "Debug" : "Optimized",
			ShaderSourceLanguageToString(m_Language),
			lineText,
			sourceLineText,
			cacheStatus,
			macroStream.str(),
			compilerError);
	}

	void VulkanShaderCompiler::ReportShaderCompileError(ShaderStage stage, bool debug, const std::string& compilerError, bool loadedCachedBinary) const
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const std::string message = BuildShaderCompileErrorMessage(stage, debug, compilerError, loadedCachedBinary);
		LUX_CORE_ERROR_TAG("Renderer", "{}", message);
		if (Log::GetEditorConsoleLogger())
			Log::GetEditorConsoleLogger()->error("{}", message);
	}

	Ref<RHIShader> VulkanShaderCompiler::Compile(const std::filesystem::path& shaderSourcePath, bool forceCompile, bool disableOptimization)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		// Set name
		std::string path = shaderSourcePath.string();
		size_t found = path.find_last_of("/\\");
		std::string name = found != std::string::npos ? path.substr(found + 1) : path;
		found = name.find_last_of('.');
		name = found != std::string::npos ? name.substr(0, found) : name;

		Ref<RHIShader> shader = Ref<RHIShader>::Create();
		shader->m_AssetPath = shaderSourcePath;
		shader->m_Name = name;
		shader->m_DisableOptimization = disableOptimization;

		Ref<VulkanShaderCompiler> compiler = Ref<VulkanShaderCompiler>::Create(shaderSourcePath, disableOptimization);
		if (!compiler->Reload(forceCompile))
		{
			LUX_CORE_ERROR_TAG("Renderer", "Shader '{}' was not loaded because compilation failed and no usable cache was available.", shaderSourcePath.string());
			if (Log::GetEditorConsoleLogger())
				Log::GetEditorConsoleLogger()->error("Shader '{}' was not loaded because compilation failed and no usable cache was available.", shaderSourcePath.string());
			return nullptr;
		}

		shader->SetShaderData(compiler->GetSPIRVData());
		shader->SetReflectionData(compiler->m_ReflectionData);
		shader->CreateDescriptors();

		Renderer::AcknowledgeParsedGlobalMacros(compiler->GetAcknowledgedMacros(), shader);
		Renderer::OnShaderReloaded(shader->GetHash());
		return shader;
	}

	namespace {

		// One recompile on the worker. The compiler is made on the queueing thread (it snapshots the global macros)
		// and used by the worker alone until `Done`; the job names its shader only through a WeakRef, which only the
		// main thread locks.
		struct RecompileJob
		{
			WeakRef<RHIShader> Shader;
			std::string Name;
			size_t Hash = 0;
			uint64_t Serial = 0;
			bool ForceCompile = false;
			Ref<VulkanShaderCompiler> Compiler;
			std::atomic<bool> Done{ false };
			bool Succeeded = false;
		};

		using RecompileBatch = std::vector<std::shared_ptr<RecompileJob>>;

		struct RecompileState
		{
			std::mutex Mutex;
			std::condition_variable Wake;
			std::deque<std::shared_ptr<RecompileJob>> Queue;	// for the worker, in order
			RecompileBatch Open;								// queued since the last ApplyRecompiles
			std::deque<RecompileBatch> Batches;					// sealed, landed in order once every job is done
			std::unordered_map<size_t, uint64_t> Latest;		// shader hash -> serial of its newest job
			uint64_t NextSerial = 1;
			std::thread Worker;
			bool Stop = false;

			~RecompileState()
			{
				{
					std::scoped_lock lock(Mutex);
					Stop = true;
					Queue.clear();
				}
				Wake.notify_all();
				if (Worker.joinable())
					Worker.join();
			}
		};

		RecompileState& Recompiles()
		{
			static RecompileState s_State;
			return s_State;
		}

		void RecompileWorker(RecompileState& state)
		{
			for (;;)
			{
				std::shared_ptr<RecompileJob> job;
				{
					std::unique_lock lock(state.Mutex);
					state.Wake.wait(lock, [&]() { return state.Stop || !state.Queue.empty(); });
					if (state.Stop)
						return;
					job = std::move(state.Queue.front());
					state.Queue.pop_front();
				}

				const auto start = std::chrono::steady_clock::now();
				job->Succeeded = job->Compiler->Reload(job->ForceCompile);
				const double seconds = std::chrono::duration<double>(std::chrono::steady_clock::now() - start).count();
				if (seconds >= 0.5)
					LUX_CORE_INFO_TAG("Renderer", "[ShaderReload] {} compiled in the background in {:.1f} s", job->Name, seconds);
				job->Done.store(true, std::memory_order_release);
			}
		}

	}

	void VulkanShaderCompiler::ApplyCompiled(Ref<RHIShader> shader, VulkanShaderCompiler& compiler)
	{
		shader->Release();

		shader->SetShaderData(compiler.GetSPIRVData());
		shader->SetReflectionData(compiler.m_ReflectionData);
		shader->CreateDescriptors();

		Renderer::AcknowledgeParsedGlobalMacros(compiler.GetAcknowledgedMacros(), shader);
		Renderer::OnShaderReloaded(shader->GetHash());
	}

	bool VulkanShaderCompiler::TryRecompile(Ref<RHIShader> shader)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		{
			// This compile is the newest: a background one still running for the shader must not land over it.
			RecompileState& state = Recompiles();
			std::scoped_lock lock(state.Mutex);
			state.Latest[shader->GetHash()] = state.NextSerial++;
		}

		Ref<VulkanShaderCompiler> compiler = Ref<VulkanShaderCompiler>::Create(shader->m_AssetPath, shader->m_DisableOptimization);
		bool compileSucceeded = compiler->Reload(true);
		if (!compileSucceeded)
			return false;

		ApplyCompiled(shader, *compiler);
		return true;
	}

	bool VulkanShaderCompiler::QueueRecompile(Ref<RHIShader> shader, bool forceCompile)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		if (!shader)
			return false;

		auto job = std::make_shared<RecompileJob>();
		job->Shader = shader;
		job->Name = shader->GetName();
		job->Hash = shader->GetHash();
		job->ForceCompile = forceCompile;
		job->Compiler = Ref<VulkanShaderCompiler>::Create(shader->m_AssetPath, shader->m_DisableOptimization);

		RecompileState& state = Recompiles();
		{
			std::scoped_lock lock(state.Mutex);
			job->Serial = state.NextSerial++;
			state.Latest[job->Hash] = job->Serial;
			state.Open.push_back(job);
			state.Queue.push_back(job);
			if (!state.Worker.joinable())
				state.Worker = std::thread([&state]() { RecompileWorker(state); });
		}
		state.Wake.notify_one();
		return true;
	}

	uint32_t VulkanShaderCompiler::ApplyRecompiles()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		RecompileState& state = Recompiles();
		std::vector<RecompileBatch> ready;
		{
			std::scoped_lock lock(state.Mutex);
			if (!state.Open.empty())
				state.Batches.push_back(std::move(state.Open));
			state.Open.clear();

			// In order, and a batch only when all of it is done: its shaders change together.
			while (!state.Batches.empty())
			{
				const bool done = std::ranges::all_of(state.Batches.front(), [](const auto& job) { return job->Done.load(std::memory_order_acquire); });
				if (!done)
					break;
				ready.push_back(std::move(state.Batches.front()));
				state.Batches.pop_front();
			}
		}

		if (ready.empty())
			return 0;

		uint32_t queued = 0;
		for (const RecompileBatch& batch : ready)
			queued += static_cast<uint32_t>(batch.size());

		// The swap runs on the render thread, between two frames' commands: a shader's layout is released and
		// rebuilt there, and drawing with it from another thread would see none. Everything in `ready` lands in one
		// command, so no frame sees a mix of variants. Work the swap submits (pipeline and pass rebuilds) runs inline.
		Renderer::Submit([ready = std::move(ready)]() mutable
		{
			RecompileState& state = Recompiles();
			uint32_t changed = 0;
			for (RecompileBatch& batch : ready)
			{
				for (const std::shared_ptr<RecompileJob>& job : batch)
				{
					bool latest;
					{
						std::scoped_lock lock(state.Mutex);
						const auto it = state.Latest.find(job->Hash);
						latest = it != state.Latest.end() && it->second == job->Serial;
						if (latest)
							state.Latest.erase(it);
					}
					// A newer compile of this shader exists: it lands instead (a macro switched on and off again within
					// one compile ends on the last value).
					if (!latest)
						continue;
					if (!job->Succeeded)
						continue; // The compiler logged it; the shader keeps its program.

					Ref<RHIShader> shader = job->Shader.Lock();
					if (!shader)
						continue;
					// Same SPIR-V (the cache held it, or the macro changes nothing here): nothing to rebuild.
					if (!job->ForceCompile && shader->m_ShaderData == job->Compiler->GetSPIRVData())
						continue;

					ApplyCompiled(shader, *job->Compiler);
					changed++;
				}
			}
			if (changed > 0)
				LUX_CORE_INFO_TAG("Renderer", "[ShaderReload] landed {} recompiled shader(s)", changed);
		});
		return queued;
	}

	uint32_t VulkanShaderCompiler::PendingRecompiles()
	{
		RecompileState& state = Recompiles();
		std::scoped_lock lock(state.Mutex);
		uint32_t pending = 0;
		for (const auto& job : state.Open)
			pending += job->Done.load(std::memory_order_acquire) ? 0 : 1;
		for (const RecompileBatch& batch : state.Batches)
			for (const auto& job : batch)
				pending += job->Done.load(std::memory_order_acquire) ? 0 : 1;
		return pending;
	}

	void VulkanShaderCompiler::DrainRecompiles()
	{
		RecompileState& state = Recompiles();
		std::thread worker;
		{
			std::scoped_lock lock(state.Mutex);
			state.Stop = true;
			state.Queue.clear();
			worker = std::move(state.Worker);
		}
		state.Wake.notify_all();
		// A compile in progress cannot be cancelled; the shader library must outlive nothing it reads, and it reads none.
		if (worker.joinable())
			worker.join();

		std::scoped_lock lock(state.Mutex);
		state.Open.clear();
		state.Batches.clear();
		state.Latest.clear();
		state.Stop = false;
	}

	bool VulkanShaderCompiler::CompileOrGetVulkanBinaries(std::map<ShaderStage, std::vector<uint32_t>>& outputDebugBinary, std::map<ShaderStage, std::vector<uint32_t>>& outputBinary, const ShaderStage changedStages, const bool forceCompile)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		for (auto [stage, source] : m_ShaderSource)
		{
			if (!CompileOrGetVulkanBinary(stage, outputDebugBinary[stage], true, changedStages, forceCompile))
				return false;
			if (!CompileOrGetVulkanBinary(stage, outputBinary[stage], false, changedStages, forceCompile))
				return false;
		}
		return true;
	}


	bool VulkanShaderCompiler::CompileOrGetVulkanBinary(ShaderStage stage, std::vector<uint32_t>& outputBinary, bool debug, ShaderStage changedStages, bool forceCompile)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const std::filesystem::path cacheDirectory = Utils::GetCacheDirectory();

		// Compile shader with debug info so we can reflect
		const auto extension = ShaderUtils::ShaderStageCachedFileExtension(stage, debug);
		if (!forceCompile && (uint16_t)stage & ~(uint16_t)changedStages) // Per-stage cache is found and is unchanged 
		{
			TryGetVulkanCachedBinary(cacheDirectory, extension, outputBinary);
		}

		// A variant built before (the same preprocessed source: another macro value switched back, or an edit undone).
		// The main cache file is rewritten to it, so it matches the registry the way a fresh compile would leave it.
		if (outputBinary.empty() && !forceCompile)
		{
			std::ifstream variant(VariantCachePath(stage, extension), std::ios::binary | std::ios::ate);
			if (variant)
			{
				const std::streamsize size = variant.tellg();
				variant.seekg(0);
				outputBinary.resize(static_cast<size_t>(size) / sizeof(uint32_t));
				variant.read(reinterpret_cast<char*>(outputBinary.data()), static_cast<std::streamsize>(outputBinary.size() * sizeof(uint32_t)));
				if (!variant || outputBinary.empty())
					outputBinary.clear();
				else
				{
					LUX_CORE_INFO_TAG("Renderer", "[ShaderCache] {} {}: reusing a cached variant", m_ShaderSourcePath.filename().string(), ShaderStageToString(stage));
					StoreBinary(stage, extension, outputBinary);
					return true;
				}
			}
		}

		if (outputBinary.empty())
		{
			CompilationOptions options;
			if (debug)
			{
				options.GenerateDebugInfo = true;
				options.Optimize = false;
			}
			else
			{
				options.GenerateDebugInfo = false;
				// Disable optimization for compute shaders because of shaderc internal error
				options.Optimize = !m_DisableOptimization && stage != VK_SHADER_STAGE_COMPUTE_BIT;
			}

			if (std::string error = Compile(outputBinary, stage, options); error.size())
			{
				TryGetVulkanCachedBinary(cacheDirectory, extension, outputBinary);
				const bool loadedCachedBinary = !outputBinary.empty();
				ReportShaderCompileError(stage, debug, error, loadedCachedBinary);
				return loadedCachedBinary;
			}
			else // Compile success
			{
				StoreBinary(stage, extension, outputBinary);
			}
		}

		return true;
	}

	std::filesystem::path VulkanShaderCompiler::VariantCachePath(ShaderStage stage, const std::string& extension) const
	{
		uint32_t hash = 0;
		if (const auto it = m_StagesMetadata.find(stage); it != m_StagesMetadata.end())
			hash = it->second.HashValue;
		return std::filesystem::path(Utils::GetCacheDirectory()) / "Variants" / std::format("{}.{:08x}{}{}", m_ShaderSourcePath.filename().string(), hash, m_DisableOptimization ? ".noopt" : "", extension);
	}

	// Writes the main cache file and the variant copy. Of the variants of one shader and stage file the newest few are kept.
	void VulkanShaderCompiler::StoreBinary(ShaderStage stage, const std::string& extension, const std::vector<uint32_t>& binary) const
	{
		const auto write = [&](const std::filesystem::path& path)
		{
			std::ofstream file(path, std::ios::binary | std::ios::trunc);
			if (!file)
				return false;
			file.write(reinterpret_cast<const char*>(binary.data()), static_cast<std::streamsize>(binary.size() * sizeof(uint32_t)));
			return static_cast<bool>(file);
		};
		if (!write(std::filesystem::path(Utils::GetCacheDirectory()) / (m_ShaderSourcePath.filename().string() + extension)))
			LUX_CORE_ERROR("Failed to cache shader binary!");

		const std::filesystem::path variantPath = VariantCachePath(stage, extension);
		std::error_code error;
		std::filesystem::create_directories(variantPath.parent_path(), error);
		if (!write(variantPath))
			return;

		// Same shader, stage and options, other hashes: keep the newest k_KeptVariants.
		constexpr size_t k_KeptVariants = 8;
		const std::string prefix = m_ShaderSourcePath.filename().string() + ".";
		const std::string suffix = std::string(m_DisableOptimization ? ".noopt" : "") + extension;
		std::vector<std::pair<std::filesystem::file_time_type, std::filesystem::path>> variants;
		for (const auto& entry : std::filesystem::directory_iterator(variantPath.parent_path(), error))
		{
			const std::string name = entry.path().filename().string();
			// <name>.<8 hex digits><suffix>: the hash is the whole text between the two.
			if (name.size() == prefix.size() + 8 + suffix.size() && name.starts_with(prefix) && name.ends_with(suffix))
				variants.emplace_back(entry.last_write_time(error), entry.path());
		}
		if (variants.size() > k_KeptVariants)
		{
			std::ranges::sort(variants, [](const auto& a, const auto& b) { return a.first > b.first; });
			for (size_t i = k_KeptVariants; i < variants.size(); i++)
				std::filesystem::remove(variants[i].second, error);
		}
	}

	void VulkanShaderCompiler::ClearReflectionData()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		m_ReflectionData.ShaderDescriptorSets.clear();
		m_ReflectionData.Resources.clear();
		m_ReflectionData.ConstantBuffers.clear();
		m_ReflectionData.PushConstantRanges.clear();
	}

	void VulkanShaderCompiler::TryGetVulkanCachedBinary(const std::filesystem::path& cacheDirectory, const std::string& extension, std::vector<uint32_t>& outputBinary) const
	{
		LUX_PROFILE_FUNCTION_AUTO;
		const auto path = cacheDirectory / (m_ShaderSourcePath.filename().string() + extension);
		const std::string cachedFilePath = path.string();

		FILE* f = fopen(cachedFilePath.data(), "rb");
		if (!f)
			return;

		fseek(f, 0, SEEK_END);
		uint64_t size = ftell(f);
		fseek(f, 0, SEEK_SET);
		outputBinary = std::vector<uint32_t>(size / sizeof(uint32_t));
		fread(outputBinary.data(), sizeof(uint32_t), outputBinary.size(), f);
		fclose(f);
	}

	bool VulkanShaderCompiler::TryReadCachedReflectionData()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		struct ReflectionFileHeader
		{
			char Header[4] = { 'L','X','S','R' };
		} header;

		std::filesystem::path cacheDirectory = Utils::GetCacheDirectory();
		const auto path = cacheDirectory / (m_ShaderSourcePath.filename().string() + ".cached_vulkan.refl");
		FileStreamReader serializer(path);
		if (!serializer)
			return false;

		serializer.ReadRaw(header);

		bool validHeader = memcmp(&header, "LXSR", 4) == 0;
		LUX_CORE_VERIFY(validHeader);
		if (!validHeader)
			return false;

		ClearReflectionData();

		uint32_t shaderDescriptorSetCount;
		serializer.ReadRaw<uint32_t>(shaderDescriptorSetCount);

		for (uint32_t i = 0; i < shaderDescriptorSetCount; i++)
		{
			auto& descriptorSet = m_ReflectionData.ShaderDescriptorSets.emplace_back();
			serializer.ReadMap(descriptorSet.UniformBuffers);
			serializer.ReadMap(descriptorSet.StorageBuffers);
			serializer.ReadMap(descriptorSet.ImageSamplers);
			serializer.ReadMap(descriptorSet.StorageImages);
			serializer.ReadMap(descriptorSet.SeparateTextures);
			serializer.ReadMap(descriptorSet.SeparateSamplers);
			serializer.ReadMap(descriptorSet.InputDeclarations);
		}

		serializer.ReadMap(m_ReflectionData.Resources);
		serializer.ReadMap(m_ReflectionData.ConstantBuffers);
		serializer.ReadArray(m_ReflectionData.PushConstantRanges);

		return true;
	}

	void VulkanShaderCompiler::SerializeReflectionData()
	{
		LUX_PROFILE_FUNCTION_AUTO;
		struct ReflectionFileHeader
		{
			char Header[4] = { 'L','X','S','R' };
		} header;

		std::filesystem::path cacheDirectory = Utils::GetCacheDirectory();
		const auto path = cacheDirectory / (m_ShaderSourcePath.filename().string() + ".cached_vulkan.refl");
		FileStreamWriter serializer(path);
		serializer.WriteRaw(header);
		SerializeReflectionData(&serializer);
	}

	void VulkanShaderCompiler::SerializeReflectionData(StreamWriter* serializer)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		serializer->WriteRaw<uint32_t>((uint32_t)m_ReflectionData.ShaderDescriptorSets.size());
		for (const auto& descriptorSet : m_ReflectionData.ShaderDescriptorSets)
		{
			serializer->WriteMap(descriptorSet.UniformBuffers);
			serializer->WriteMap(descriptorSet.StorageBuffers);
			serializer->WriteMap(descriptorSet.ImageSamplers);
			serializer->WriteMap(descriptorSet.StorageImages);
			serializer->WriteMap(descriptorSet.SeparateTextures);
			serializer->WriteMap(descriptorSet.SeparateSamplers);
			serializer->WriteMap(descriptorSet.InputDeclarations);
		}

		serializer->WriteMap(m_ReflectionData.Resources);
		serializer->WriteMap(m_ReflectionData.ConstantBuffers);
		serializer->WriteArray(m_ReflectionData.PushConstantRanges);
	}

	void VulkanShaderCompiler::ReflectAllShaderStages(const std::map<ShaderStage, std::vector<uint32_t>>& shaderData)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		ClearReflectionData();

		for (auto [stage, data] : shaderData)
		{
			Reflect(stage, data);
		}
	}

	void VulkanShaderCompiler::Reflect(ShaderStage shaderStage, const std::vector<uint32_t>& shaderData)
	{
		LUX_PROFILE_FUNCTION_AUTO;
		LUX_SHADER_REFLECTION_INFO("===========================");
		LUX_SHADER_REFLECTION_INFO(" Vulkan Shader Reflection");
		LUX_SHADER_REFLECTION_INFO("===========================");
		LUX_SHADER_REFLECTION_INFO(m_ShaderSourcePath.string());

		spirv_cross::Compiler compiler(shaderData);
		auto resources = compiler.get_shader_resources();

		// The shared (set,binding) registries are process-global statics; guard access so
		// reflection stays correct if shaders are ever compiled off the main thread.
		std::lock_guard<std::mutex> bufferRegistryLock(s_ShaderBuffersMutex);

		LUX_SHADER_REFLECTION_INFO("Uniform Buffers:");
		for (const auto& resource : resources.uniform_buffers)
		{
			auto activeBuffers = compiler.get_active_buffer_ranges(resource.id);
			// Discard unused buffers from headers
			if (activeBuffers.size())
			{
				const auto& name = resource.name;
				auto& bufferType = compiler.get_type(resource.base_type_id);
				int memberCount = (uint32_t)bufferType.member_types.size();
				uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
				uint32_t descriptorSet = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
				uint32_t size = (uint32_t)compiler.get_declared_struct_size(bufferType);

				if (descriptorSet >= m_ReflectionData.ShaderDescriptorSets.size())
					m_ReflectionData.ShaderDescriptorSets.resize(descriptorSet + 1);

				ShaderResource::ShaderDescriptorSet& shaderDescriptorSet = m_ReflectionData.ShaderDescriptorSets[descriptorSet];
				if (s_UniformBuffers[descriptorSet].find(binding) == s_UniformBuffers[descriptorSet].end())
				{
					ShaderResource::UniformBuffer uniformBuffer;
					uniformBuffer.BindingPoint = binding;
					uniformBuffer.Size = size;
					uniformBuffer.Name = name;
					uniformBuffer.ShaderStage = ShaderStage::All;
					s_UniformBuffers.at(descriptorSet)[binding] = uniformBuffer;
				}
				else
				{
					ShaderResource::UniformBuffer& uniformBuffer = s_UniformBuffers.at(descriptorSet).at(binding);
					// (set,binding) is a GLOBAL namespace shared by every shader. Same-name buffers are
					// intentionally merged (shared renderer UBOs); a DIFFERENT name at the same slot is an
					// accidental collision that silently corrupts the other shader's binding.
					//
					// SPIRV-Cross names HLSL constant buffers "type.ConstantBuffer.<Type>", so an HLSL
					// shader that legitimately shares a renderer UBO (e.g. GTAO.hlsl reading 'Camera' /
					// 'ScreenData') would otherwise false-positive against the GLSL block name. Compare
					// the names with that prefix stripped so only genuine collisions are reported.
					auto normalizeBufferName = [](const std::string& bufferName) -> std::string
						{
							static const std::string kHLSLConstantBufferPrefix = "type.ConstantBuffer.";
							if (bufferName.rfind(kHLSLConstantBufferPrefix, 0) == 0)
								return bufferName.substr(kHLSLConstantBufferPrefix.size());
							return bufferName;
						};
					if (normalizeBufferName(uniformBuffer.Name) != normalizeBufferName(name))
						LUX_CORE_ERROR_TAG("Renderer", "Uniform buffer binding collision at (set={0}, binding={1}): existing '{2}' vs '{3}' in '{4}'. Give this buffer a unique (set,binding).", descriptorSet, binding, uniformBuffer.Name, name, m_ShaderSourcePath.string());
					if (size > uniformBuffer.Size)
						uniformBuffer.Size = size;
				}
				shaderDescriptorSet.UniformBuffers[binding] = s_UniformBuffers.at(descriptorSet).at(binding);

				LUX_SHADER_REFLECTION_INFO("  {0} ({1}, {2})", name, descriptorSet, binding);
				LUX_SHADER_REFLECTION_INFO("  Member Count: {0}", memberCount);
				LUX_SHADER_REFLECTION_INFO("  Size: {0}", size);
				LUX_SHADER_REFLECTION_INFO("-------------------");
			}
		}

		LUX_SHADER_REFLECTION_INFO("Storage Buffers:");
		for (const auto& resource : resources.storage_buffers)
		{
			auto activeBuffers = compiler.get_active_buffer_ranges(resource.id);
			// Discard unused buffers from headers
			if (activeBuffers.size())
			{
				const auto& name = resource.name;
				auto& bufferType = compiler.get_type(resource.base_type_id);
				uint32_t memberCount = (uint32_t)bufferType.member_types.size();
				uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
				uint32_t descriptorSet = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
				uint32_t size = (uint32_t)compiler.get_declared_struct_size(bufferType);
				bool readOnly = compiler.has_decoration(resource.id, spv::DecorationNonWritable);

				if (descriptorSet >= m_ReflectionData.ShaderDescriptorSets.size())
					m_ReflectionData.ShaderDescriptorSets.resize(descriptorSet + 1);

				ShaderResource::ShaderDescriptorSet& shaderDescriptorSet = m_ReflectionData.ShaderDescriptorSets[descriptorSet];
				if (s_StorageBuffers[descriptorSet].find(binding) == s_StorageBuffers[descriptorSet].end())
				{
					ShaderResource::StorageBuffer storageBuffer;
					storageBuffer.BindingPoint = binding;
					storageBuffer.Size = size;
					storageBuffer.Name = name;
					storageBuffer.ShaderStage = ShaderStage::All;
					storageBuffer.ReadOnly = readOnly;
					s_StorageBuffers.at(descriptorSet)[binding] = storageBuffer;
				}
				else
				{
					ShaderResource::StorageBuffer& storageBuffer = s_StorageBuffers.at(descriptorSet).at(binding);
					// See the uniform-buffer note above: a different name at the same (set,binding) is an
					// accidental collision in the global storage-buffer namespace.
					if (storageBuffer.Name != name)
						LUX_CORE_ERROR_TAG("Renderer", "Storage buffer binding collision at (set={0}, binding={1}): existing '{2}' vs '{3}' in '{4}'. Give this buffer a unique (set,binding).", descriptorSet, binding, storageBuffer.Name, name, m_ShaderSourcePath.string());
					if (size > storageBuffer.Size)
						storageBuffer.Size = size;
					// If any stage marks it as non-readonly, it's not readonly
					if (!readOnly)
						storageBuffer.ReadOnly = false;
				}

				shaderDescriptorSet.StorageBuffers[binding] = s_StorageBuffers.at(descriptorSet).at(binding);

				LUX_SHADER_REFLECTION_INFO("  {0} ({1}, {2})", name, descriptorSet, binding);
				LUX_SHADER_REFLECTION_INFO("  Member Count: {0}", memberCount);
				LUX_SHADER_REFLECTION_INFO("  Size: {0}", size);
				LUX_SHADER_REFLECTION_INFO("  ReadOnly: {0}", readOnly);
				LUX_SHADER_REFLECTION_INFO("-------------------");
			}
		}

		LUX_SHADER_REFLECTION_INFO("Push Constant Buffers:");
		for (const auto& resource : resources.push_constant_buffers)
		{
			const auto& bufferName = resource.name;
			auto& bufferType = compiler.get_type(resource.base_type_id);
			auto bufferSize = (uint32_t)compiler.get_declared_struct_size(bufferType);
			uint32_t memberCount = uint32_t(bufferType.member_types.size());
			uint32_t bufferOffset = 0;
			if (m_ReflectionData.PushConstantRanges.size())
				bufferOffset = m_ReflectionData.PushConstantRanges.back().Offset + m_ReflectionData.PushConstantRanges.back().Size;

			auto& pushConstantRange = m_ReflectionData.PushConstantRanges.emplace_back();
			pushConstantRange.ShaderStage = shaderStage;
			pushConstantRange.Size = bufferSize;
			pushConstantRange.Offset = 0;// bufferOffset;

			// Skip empty push constant buffers - these are for the renderer only
			if (bufferName.empty() || bufferName == "u_Renderer")
				continue;

			ShaderBuffer& buffer = m_ReflectionData.ConstantBuffers[bufferName];
			buffer.Name = bufferName;
			buffer.Size = bufferSize;

			LUX_SHADER_REFLECTION_INFO("  Name: {0}", bufferName);
			LUX_SHADER_REFLECTION_INFO("  Member Count: {0}", memberCount);
			LUX_SHADER_REFLECTION_INFO("  Size: {0}", bufferSize);

			for (uint32_t i = 0; i < memberCount; i++)
			{
				auto type = compiler.get_type(bufferType.member_types[i]);
				const auto& memberName = compiler.get_member_name(bufferType.self, i);
				auto size = (uint32_t)compiler.get_declared_struct_member_size(bufferType, i);
				auto offset = compiler.type_struct_member_offset(bufferType, i);

				std::string uniformName = std::format("{}.{}", bufferName, memberName);
				buffer.Uniforms[uniformName] = ShaderUniform(uniformName, Utils::SPIRTypeToShaderUniformType(type), size, offset);
			}
		}

		LUX_SHADER_REFLECTION_INFO("Sampled Images:");
		for (const auto& resource : resources.sampled_images)
		{
			const auto& name = resource.name;
			// NRI has no combined image-sampler descriptor: declare a texture plus a separate sampler.
			LUX_CORE_ERROR_TAG("Renderer", "Combined image samplers are not supported (NRI): {} in {}", name, m_ShaderSourcePath.string());
			auto& baseType = compiler.get_type(resource.base_type_id);
			auto& type = compiler.get_type(resource.type_id);
			uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
			uint32_t descriptorSet = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
			uint32_t dimension = 0;
			switch (baseType.image.dim)
			{
				case spv::Dim::Dim1D:
					dimension = 1;
					break;
				case spv::Dim::Dim2D:
					dimension = 2;
					break;
				case spv::Dim::Dim3D:
					dimension = 4; // true 3D volume (distinct from cubemap)
					break;
				case spv::Dim::DimCube:
					dimension = 3;
					break;
			}
			uint32_t arraySize = type.array.size() > 0 ? type.array[0] : 1;
			if (arraySize == 0)
				arraySize = 1;
			if (descriptorSet >= m_ReflectionData.ShaderDescriptorSets.size())
				m_ReflectionData.ShaderDescriptorSets.resize(descriptorSet + 1);

			ShaderResource::ShaderDescriptorSet& shaderDescriptorSet = m_ReflectionData.ShaderDescriptorSets[descriptorSet];
			auto& imageSampler = shaderDescriptorSet.ImageSamplers[binding];
			imageSampler.BindingPoint = binding;
			imageSampler.DescriptorSet = descriptorSet;
			imageSampler.Name = name;
			imageSampler.ShaderStage = shaderStage;
			imageSampler.Dimension = dimension;
			imageSampler.ArraySize = arraySize;

			m_ReflectionData.Resources[name] = ShaderResourceDeclaration(name, descriptorSet, binding, arraySize);

			LUX_SHADER_REFLECTION_INFO("  {0} ({1}, {2})", name, descriptorSet, binding);
		}

		LUX_SHADER_REFLECTION_INFO("Separate Images:");
		for (const auto& resource : resources.separate_images)
		{
			const auto& name = resource.name;
			auto& baseType = compiler.get_type(resource.base_type_id);
			auto& type = compiler.get_type(resource.type_id);
			uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
			uint32_t descriptorSet = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
			uint32_t dimension = 0;
			switch (baseType.image.dim)
			{
				case spv::Dim::Dim1D:
					dimension = 1;
					break;
				case spv::Dim::Dim2D:
					dimension = 2;
					break;
				case spv::Dim::Dim3D:
					dimension = 4; // true 3D volume (distinct from cubemap)
					break;
				case spv::Dim::DimCube:
					dimension = 3;
					break;
			}
			uint32_t arraySize = type.array.size() > 0 ? type.array[0] : 1;
			if (arraySize == 0)
				arraySize = 1;
			if (descriptorSet >= m_ReflectionData.ShaderDescriptorSets.size())
				m_ReflectionData.ShaderDescriptorSets.resize(descriptorSet + 1);

			ShaderResource::ShaderDescriptorSet& shaderDescriptorSet = m_ReflectionData.ShaderDescriptorSets[descriptorSet];
			auto& imageSampler = shaderDescriptorSet.SeparateTextures[binding];
			imageSampler.BindingPoint = binding;
			imageSampler.DescriptorSet = descriptorSet;
			imageSampler.Name = name;
			imageSampler.ShaderStage = shaderStage;
			imageSampler.Dimension = dimension;
			imageSampler.ArraySize = arraySize;

			m_ReflectionData.Resources[name] = ShaderResourceDeclaration(name, descriptorSet, binding, arraySize);

			LUX_SHADER_REFLECTION_INFO("  {0} ({1}, {2})", name, descriptorSet, binding);
		}

		LUX_SHADER_REFLECTION_INFO("Separate Samplers:");
		for (const auto& resource : resources.acceleration_structures)
		{
			const uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
			const uint32_t descriptorSet = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
			if (descriptorSet >= m_ReflectionData.ShaderDescriptorSets.size())
				m_ReflectionData.ShaderDescriptorSets.resize(descriptorSet + 1);
			auto& entry = m_ReflectionData.ShaderDescriptorSets[descriptorSet].SeparateSamplers[binding];
			entry.BindingPoint = binding;
			entry.DescriptorSet = descriptorSet;
			entry.Name = resource.name;
			entry.Dimension = ShaderResource::k_AccelerationStructureDimension;
			entry.ArraySize = 1;
			entry.ShaderStage = shaderStage;
		}

		for (const auto& resource : resources.separate_samplers)
		{
			const auto& name = resource.name;
			auto& baseType = compiler.get_type(resource.base_type_id);
			auto& type = compiler.get_type(resource.type_id);
			uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
			uint32_t descriptorSet = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
			uint32_t dimension = 0;
			uint32_t arraySize = type.array.size() > 0 ? type.array[0] : 1;
			if (arraySize == 0)
				arraySize = 1;
			if (descriptorSet >= m_ReflectionData.ShaderDescriptorSets.size())
				m_ReflectionData.ShaderDescriptorSets.resize(descriptorSet + 1);

			ShaderResource::ShaderDescriptorSet& shaderDescriptorSet = m_ReflectionData.ShaderDescriptorSets[descriptorSet];
			auto& imageSampler = shaderDescriptorSet.SeparateSamplers[binding];
			imageSampler.BindingPoint = binding;
			imageSampler.DescriptorSet = descriptorSet;
			imageSampler.Name = name;
			imageSampler.ShaderStage = shaderStage;
			imageSampler.Dimension = dimension;
			imageSampler.ArraySize = arraySize;

			m_ReflectionData.Resources[name] = ShaderResourceDeclaration(name, descriptorSet, binding, arraySize);

			LUX_SHADER_REFLECTION_INFO("  {0} ({1}, {2})", name, descriptorSet, binding);
		}

		LUX_SHADER_REFLECTION_INFO("Storage Images:");
		for (const auto& resource : resources.storage_images)
		{
			const auto& name = resource.name;
			auto& type = compiler.get_type(resource.type_id);
			uint32_t binding = compiler.get_decoration(resource.id, spv::DecorationBinding);
			uint32_t descriptorSet = compiler.get_decoration(resource.id, spv::DecorationDescriptorSet);
			uint32_t dimension = 0;
			switch (type.image.dim)
			{
				case spv::Dim::Dim1D:
					dimension = 1;
					break;
				case spv::Dim::Dim2D:
					dimension = 2;
					break;
				case spv::Dim::Dim3D:
					dimension = 4; // true 3D volume (distinct from cubemap)
					break;
				case spv::Dim::DimCube:
					dimension = 3;
					break;
			}
			uint32_t arraySize = type.array.size() > 0 ? type.array[0] : 1;
			if (arraySize == 0)
				arraySize = 1;
			if (descriptorSet >= m_ReflectionData.ShaderDescriptorSets.size())
				m_ReflectionData.ShaderDescriptorSets.resize(descriptorSet + 1);

			ShaderResource::ShaderDescriptorSet& shaderDescriptorSet = m_ReflectionData.ShaderDescriptorSets[descriptorSet];
			auto& imageSampler = shaderDescriptorSet.StorageImages[binding];
			imageSampler.BindingPoint = binding;
			imageSampler.DescriptorSet = descriptorSet;
			imageSampler.Name = name;
			imageSampler.Dimension = dimension;
			imageSampler.ArraySize = arraySize;
			imageSampler.ShaderStage = shaderStage;

			m_ReflectionData.Resources[name] = ShaderResourceDeclaration(name, descriptorSet, binding, arraySize);

			LUX_SHADER_REFLECTION_INFO("  {0} ({1}, {2})", name, descriptorSet, binding);
		}

		LUX_SHADER_REFLECTION_INFO("Special macros:");
		for (const auto& macro : m_AcknowledgedMacros)
		{
			LUX_SHADER_REFLECTION_INFO("  {0}", macro);
		}

		LUX_SHADER_REFLECTION_INFO("===========================");


	}


}
