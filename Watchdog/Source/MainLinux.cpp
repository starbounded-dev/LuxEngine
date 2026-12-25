// SPDX-License-Identifier: Apache-2.0
// Copyright (c) 2025-2026 starbounded-dev

// Lux-Watchdog on Linux. The watched process starts it (Core/Source/Lux/Debug/CrashWatchdog.cpp) with the
// read end of a pipe and writes to it: 'H' once per frame, 'D'/'d' hang detection on/off, 'C' clean exit,
// 'X' followed by the crash text. The pipe closing without 'C' is a crash or a kill. Depends on nothing
// but the system, so it keeps working whatever state the engine is in.
//
//   Lux-Watchdog <pipe fd> <process id> <app name> <report directory> <log directory>
//
// The dialog is zenity's or kdialog's, whichever the desktop has; with neither, the message only goes to stderr.
//
// shortcut: no memory dump (the system's core dump covers that); add one if reports from players turn out not
// to be enough.

#include <algorithm>
#include <chrono>
#include <cstdio>
#include <cstdlib>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <poll.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

namespace fs = std::filesystem;

extern char** environ;

namespace {

	constexpr int HangSeconds = 30;      // as CrashWatchdogProtocol.h (Windows)
	constexpr size_t ReportsKept = 10;

	std::string Timestamp(const char* format)
	{
		const std::time_t now = std::time(nullptr);
		std::tm local{};
		localtime_r(&now, &local);
		char buffer[64];
		std::strftime(buffer, sizeof(buffer), format, &local);
		return buffer;
	}

	// Arguments are passed as they are, never through a shell: the game's name is in them.
	bool Run(std::vector<std::string> arguments)
	{
		std::vector<char*> argv;
		for (std::string& argument : arguments)
			argv.push_back(argument.data());
		argv.push_back(nullptr);
		pid_t child = 0;
		int status = 0;
		if (posix_spawnp(&child, argv[0], nullptr, nullptr, argv.data(), environ) != 0 || waitpid(child, &status, 0) != child)
			return false;
		return WIFEXITED(status) && WEXITSTATUS(status) != 127;
	}

	void ShowDialog(const std::string& app, const std::string& message)
	{
		if (std::getenv("LUX_WATCHDOG_QUIET")) // automated runs
			return;
		if (!Run({ "zenity", "--error", "--no-markup", "--title=" + app, "--text=" + message }))
			Run({ "kdialog", "--title", app, "--error", message });
	}

	void WriteReport(const std::string& app, const std::string& pid, const fs::path& root, const fs::path& logs,
		const std::string& headline, const std::string& details)
	{
		std::error_code error;
		const fs::path folder = root / (app + "-" + Timestamp("%Y-%m-%d_%H-%M-%S"));
		fs::create_directories(folder, error);

		std::ofstream out(folder / "report.txt", std::ios::app);
		out << "LuxEngine " << headline << "\n\nApp: " << app << "\nProcess: " << pid
			<< "\nTime: " << Timestamp("%Y-%m-%d %H:%M:%S") << "\n" << details << "\n";

		const std::string suffix = "_" + pid + ".log";
		for (const auto& entry : fs::directory_iterator(logs, error))
		{
			const std::string name = entry.path().filename().string();
			if (!name.ends_with(suffix))
				continue;
			fs::copy_file(entry.path(), folder / name, fs::copy_options::overwrite_existing, error);
			if (!name.starts_with("LUX_"))
				continue;
			std::ifstream in(entry.path());
			std::vector<std::string> tail;
			for (std::string line; std::getline(in, line);)
			{
				tail.push_back(std::move(line));
				if (tail.size() > 60)
					tail.erase(tail.begin());
			}
			out << "\nLast lines of " << name << ":\n";
			for (const std::string& line : tail)
				out << "  " << line << "\n";
		}

		std::vector<fs::path> folders;
		for (const auto& entry : fs::directory_iterator(root, error))
			if (entry.is_directory(error))
				folders.push_back(entry.path());
		std::sort(folders.begin(), folders.end(), [](const fs::path& a, const fs::path& b)
			{
				std::error_code ignored;
				return fs::last_write_time(a, ignored) < fs::last_write_time(b, ignored);
			});
		for (size_t i = 0; i + ReportsKept < folders.size(); i++)
			fs::remove_all(folders[i], error);

		std::fprintf(stderr, "%s %s. A report was saved to %s\n", app.c_str(), headline.c_str(), folder.c_str());
		if (!headline.starts_with("hang")) // it may still recover
			ShowDialog(app, app + " stopped working.\n\nA report was saved to:\n" + folder.string()
				+ "\n\nSending that folder to the developer helps them fix it.");
	}

}

int main(int argc, char** argv)
{
	if (argc != 6)
		return 2;
	const int pipe = std::atoi(argv[1]);
	const std::string pid = argv[2], app = argv[3];
	const fs::path reports = argv[4], logs = argv[5];

	auto lastProgress = std::chrono::steady_clock::now();
	bool hangDetection = false, hangReported = false, clean = false, crashed = false;
	std::string crashText;
	for (;;)
	{
		pollfd descriptor{ pipe, POLLIN, 0 };
		if (poll(&descriptor, 1, 1000) > 0)
		{
			char buffer[4096];
			const ssize_t count = read(pipe, buffer, sizeof(buffer));
			if (count <= 0)
				break;   // the watched process is gone
			for (ssize_t i = 0; i < count; i++)
			{
				if (crashed)
					crashText += buffer[i];
				else if (buffer[i] == 'X')
					crashed = true;
				else if (buffer[i] == 'C')
					clean = true;
				else if (buffer[i] == 'D' || buffer[i] == 'd' || buffer[i] == 'H')
				{
					if (buffer[i] != 'H')
						hangDetection = buffer[i] == 'D';
					lastProgress = std::chrono::steady_clock::now();
					hangReported = false;
				}
			}
		}
		if (hangDetection && !hangReported && !crashed
			&& std::chrono::steady_clock::now() - lastProgress >= std::chrono::seconds(HangSeconds))
		{
			hangReported = true;
			WriteReport(app, pid, reports, logs, "hang report: stopped responding",
				"The main loop did not advance for " + std::to_string(HangSeconds) + " s.");
		}
	}

	if (crashed)
		WriteReport(app, pid, reports, logs, "crash report: crashed", crashText);
	else if (!clean)
		WriteReport(app, pid, reports, logs, "crash report: ended unexpectedly",
			"The process ended without a signal the watchdog could catch (it was killed, for example by the system).");
	return 0;
}
