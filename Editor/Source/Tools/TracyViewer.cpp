// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#include "lpch.h"
#include "TracyViewer.h"

#include "TextureLibrary.h" // HttpGet

#include "Lux/Utilities/FileSystem.h"
#include "Lux/Utilities/Process.h"

#include <common/TracyVersion.hpp>

#include <cstdlib>
#include <fstream>
#include <thread>

#ifdef LUX_PLATFORM_WINDOWS
#include <windows.h>
#include <bcrypt.h>
#pragma comment(lib, "bcrypt.lib")
#else
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>
extern char** environ;
#endif

namespace Lux::TracyViewer {

	namespace {

		// The profiler only talks to the client version it was built from. A new Tracy submodule needs
		// its release hash here and in scripts/DevTools.py.
		static_assert(tracy::Version::Major == 0 && tracy::Version::Minor == 13 && tracy::Version::Patch == 1,
			"Update the Tracy release hash for the new version");
		constexpr const char* kWindowsSha256 = "ee6db1a7e71a12deb5973a8dbfdf9f36d3635bec0e0b31b1cc74f28de7dac4c9";

#ifdef LUX_PLATFORM_WINDOWS
		constexpr const char* kExecutable = "tracy-profiler.exe";

		std::string Sha256(const std::vector<uint8_t>& bytes)
		{
			unsigned char digest[32] = {};
			BCRYPT_ALG_HANDLE algorithm = nullptr;
			if (BCryptOpenAlgorithmProvider(&algorithm, BCRYPT_SHA256_ALGORITHM, nullptr, 0) < 0)
				return {};
			BCRYPT_HASH_HANDLE hash = nullptr;
			const bool hashed = BCryptCreateHash(algorithm, &hash, nullptr, 0, nullptr, 0, 0) >= 0
				&& BCryptHashData(hash, const_cast<PUCHAR>(bytes.data()), static_cast<ULONG>(bytes.size()), 0) >= 0
				&& BCryptFinishHash(hash, digest, sizeof(digest), 0) >= 0;
			if (hash)
				BCryptDestroyHash(hash);
			BCryptCloseAlgorithmProvider(algorithm, 0);
			if (!hashed)
				return {};
			std::string text;
			for (const unsigned char byte : digest)
			{
				text += "0123456789abcdef"[byte >> 4];
				text += "0123456789abcdef"[byte & 15];
			}
			return text;
		}
#else
		constexpr const char* kExecutable = "tracy-profiler";
#endif

		bool IsFile(const std::filesystem::path& path)
		{
			std::error_code error;
			return std::filesystem::is_regular_file(path, error);
		}

	}

	std::string Version()
	{
		return std::to_string(tracy::Version::Major) + "." + std::to_string(tracy::Version::Minor) + "." + std::to_string(tracy::Version::Patch);
	}

	std::filesystem::path InstallDirectory()
	{
		return FileSystem::GetPersistentStoragePath() / "Tools" / ("tracy-" + Version());
	}

	bool CanInstall()
	{
#ifdef LUX_PLATFORM_WINDOWS
		return true;
#else
		return false;
#endif
	}

	std::filesystem::path Find()
	{
		if (const auto installed = InstallDirectory() / kExecutable; IsFile(installed))
			return installed;

		// What scripts/DevTools.py puts in a source checkout; the editor runs from Editor/.
		std::error_code error;
		const auto fromSource = std::filesystem::absolute(std::filesystem::path("..") / "bin" / "tools" / ("tracy-" + Version()) / kExecutable, error);
		if (!error && IsFile(fromSource))
			return fromSource;

#ifndef LUX_PLATFORM_WINDOWS
		if (const char* path = std::getenv("PATH"))
		{
			const std::string_view list = path;
			for (size_t begin = 0; begin <= list.size();)
			{
				const size_t end = std::min(list.find(':', begin), list.size());
				if (end > begin)
				{
					if (const auto found = std::filesystem::path(list.substr(begin, end - begin)) / kExecutable; IsFile(found))
						return found;
				}
				begin = end + 1;
			}
		}
#endif
		return {};
	}

	std::string Install()
	{
#ifdef LUX_PLATFORM_WINDOWS
		const std::string url = "https://github.com/wolfpld/tracy/releases/download/v" + Version() + "/windows-" + Version() + ".zip";
		std::vector<uint8_t> bytes;
		std::string error;
		if (!TextureLibrary::HttpGet(url, bytes, error))
			return "Download failed: " + error;
		if (Sha256(bytes) != kWindowsSha256)
			return "The download does not match the expected checksum, so it was not used.";

		const std::filesystem::path destination = InstallDirectory();
		const std::filesystem::path staging = destination.parent_path() / (".unpack-tracy-" + Version());
		const std::filesystem::path archive = staging / "tracy.zip";
		std::error_code code;
		std::filesystem::remove_all(staging, code);
		std::filesystem::create_directories(staging, code);
		{
			std::ofstream file(archive, std::ios::binary);
			file.write(reinterpret_cast<const char*>(bytes.data()), static_cast<std::streamsize>(bytes.size()));
			if (!file)
				return "Could not write to " + staging.string();
		}

		// Windows has shipped tar, which reads zip files, since 2018.
		wchar_t system[MAX_PATH] = {};
		GetSystemDirectoryW(system, MAX_PATH);
		const auto utf8 = [](const std::filesystem::path& path) { const auto text = path.u8string(); return std::string(text.begin(), text.end()); };
		ProcessOptions options;
		options.Arguments = { utf8(std::filesystem::path(system) / "tar.exe"), "-xf", utf8(archive), "-C", utf8(staging) };
		const ProcessResult result = Process::Run(options);
		if (!result.Started || result.ExitCode != 0 || !IsFile(staging / kExecutable))
			return "Could not unpack the download.";

		std::filesystem::remove(archive, code);
		std::filesystem::remove_all(destination, code);
		std::filesystem::rename(staging, destination, code);
		return code ? "Could not move Tracy into " + destination.string() : std::string();
#else
		return "Tracy has no binaries for this platform. Build it with: python scripts/DevTools.py";
#endif
	}

	std::string Launch(const std::filesystem::path& executable)
	{
#ifdef LUX_PLATFORM_WINDOWS
		// The client listens on localhost only (TRACY_ONLY_LOCALHOST).
		std::wstring commandLine = L"\"" + executable.wstring() + L"\" -a 127.0.0.1";
		STARTUPINFOW startup{};
		startup.cb = sizeof(startup);
		PROCESS_INFORMATION process{};
		if (!CreateProcessW(executable.c_str(), commandLine.data(), nullptr, nullptr, FALSE, DETACHED_PROCESS, nullptr,
				executable.parent_path().c_str(), &startup, &process))
			return "Could not start Tracy (error " + std::to_string(GetLastError()) + ").";
		CloseHandle(process.hThread);
		LUX_CONSOLE_LOG_INFO("Open Tracy: started {}", executable.string());
		// A Tracy that quits at once shows nothing, so say it.
		std::thread([handle = process.hProcess]
		{
			DWORD code = 0;
			if (WaitForSingleObject(handle, 5000) == WAIT_OBJECT_0 && GetExitCodeProcess(handle, &code) && code != 0)
				LUX_CONSOLE_LOG_ERROR("Open Tracy: Tracy closed right after starting (exit code {}).", code);
			CloseHandle(handle);
		}).detach();
#else
		std::string program = executable.string(), flag = "-a", address = "127.0.0.1";
		char* arguments[] = { program.data(), flag.data(), address.data(), nullptr };
		pid_t child = 0;
		if (posix_spawn(&child, program.c_str(), nullptr, nullptr, arguments, environ) != 0)
			return "Could not start Tracy.";
		LUX_CONSOLE_LOG_INFO("Open Tracy: started {}", program);
		// Collect it when it closes, so it does not linger as a zombie.
		std::thread([child]
		{
			int status = 0;
			if (waitpid(child, &status, 0) == child && WIFEXITED(status) && WEXITSTATUS(status) != 0)
				LUX_CONSOLE_LOG_ERROR("Open Tracy: Tracy closed with exit code {}.", WEXITSTATUS(status));
		}).detach();
#endif
		return {};
	}

}
