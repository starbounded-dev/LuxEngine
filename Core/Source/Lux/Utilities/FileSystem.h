// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

#pragma once

#include "Lux/Core/Buffer.h"

// NOTE(Peter): This is really just a workaround Microsoft being extremely dumb and thinking no one would ever use the name CreateDirectory, etc... for a method...
//				If this causes any issues in the future we'll just remove these. I thought about renaming the methods, but that doesn't really work for DeleteFile, MoveFile or CopyFile
//				Seriously, I don't like using undef, but it's just such an annoying situation.
#ifdef CreateDirectory
#undef CreateDirectory
#undef DeleteFile
#undef MoveFile
#undef CopyFile
#undef SetEnvironmentVariable
#undef GetEnvironmentVariable
#endif

#include <functional>
#include <filesystem>

namespace Lux {

	class FileLock
	{
	public:
		virtual ~FileLock() = default;
	};

	enum class FileStatus
	{
		Success = 0, Invalid, Locked, OtherError
	};

	class FileSystem
	{
	public:
		static std::filesystem::path GetWorkingDirectory();
		static void SetWorkingDirectory(std::filesystem::path path);
		static bool CreateDirectory(const std::filesystem::path& directory);
		static bool CreateDirectory(const std::string& directory);
		static bool Exists(const std::filesystem::path& filepath);
		static bool Exists(const std::string& filepath);
		static bool DeleteFile(const std::filesystem::path& filepath);
		// Atomically replace an existing destination with a completed file on the same volume.
		static bool ReplaceFileAtomically(const std::filesystem::path& replacement, const std::filesystem::path& destination);
		// Writes `text` to `<path>.tmp`, then replaces `path` with it, so a crash, full disk or lock
		// mid-save leaves the previous file intact. Text mode keeps the platform's line endings.
		// False, logged, on any failure.
		static bool WriteFileAtomically(const std::filesystem::path& path, std::string_view text, bool binary = false);
		// Non-blocking cross-process lock, released by destruction (and by the OS on a crash).
		// The lock file remains; its existence does not imply that a process holds the lock.
		static Scope<FileLock> TryLockFile(const std::filesystem::path& path);
		// One std::system argument. /bin/sh: single-quoted, so $() and backticks stay literal.
		// Windows: double-quoted; throws std::invalid_argument for " % ! or newlines, which cmd.exe
		// would expand or misparse even inside quotes.
		static std::string QuoteShellArgument(const std::filesystem::path& argument);
		static bool MoveFile(const std::filesystem::path& filepath, const std::filesystem::path& dest);
		static bool CopyFile(const std::filesystem::path& filepath, const std::filesystem::path& dest);
		static bool IsDirectory(const std::filesystem::path& filepath);

		static FileStatus TryOpenFile(const std::filesystem::path& filepath);

		// If file is locked, wait specified duration (ms) and try again once
		static FileStatus TryOpenFileAndWait(const std::filesystem::path& filepath, uint64_t waitms = 100);

		static bool IsNewer(const std::filesystem::path& fileA, const std::filesystem::path& fileB);

		static bool Move(const std::filesystem::path& oldFilepath, const std::filesystem::path& newFilepath);
		static bool Copy(const std::filesystem::path& oldFilepath, const std::filesystem::path& newFilepath);
		static bool Rename(const std::filesystem::path& oldFilepath, const std::filesystem::path& newFilepath);
		static bool RenameFilename(const std::filesystem::path& oldFilepath, const std::string& newName);

		static bool ShowFileInExplorer(const std::filesystem::path& path);
		static bool OpenDirectoryInExplorer(const std::filesystem::path& path);
		static bool OpenExternally(const std::filesystem::path& path);

		static bool WriteBytes(const std::filesystem::path& filepath, const Buffer& buffer);
		static Buffer ReadBytes(const std::filesystem::path& filepath);

		static std::filesystem::path GetUniqueFileName(const std::filesystem::path& filepath);
		static uint64_t GetLastWriteTime(const std::filesystem::path& filepath);
	public:
		struct FileDialogFilterItem
		{
			const char* Name;
			const char* Spec;
		};

		static std::filesystem::path OpenFileDialog(const std::initializer_list<FileDialogFilterItem> inFilters = {});
		static std::filesystem::path OpenFolderDialog(const char* initialFolder = "");
		static std::filesystem::path SaveFileDialog(const std::initializer_list<FileDialogFilterItem> inFilters = {});

		static std::filesystem::path GetPersistentStoragePath();
		// A game's name as a file or folder name, for its files in the persistent storage.
		static std::string ToFileName(std::string name)
		{
			for (char& c : name)
			{
				if (!((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || (c >= '0' && c <= '9') || c == '-'))
					c = '_';
			}
			return name.empty() ? "Game" : name;
		}
		// The running executable's file; empty if the OS does not say.
		static std::filesystem::path GetExecutablePath();

	public:
		static bool HasEnvironmentVariable(const std::string& key);
		static bool SetEnvironmentVariable(const std::string& key, const std::string& value);
		static std::string GetEnvironmentVariable(const std::string& key);
	};
}
