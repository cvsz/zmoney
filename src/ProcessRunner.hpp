#pragma once

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <stdexcept>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#define NOMINMAX
#include <windows.h>
#else
#include <cerrno>
#include <csignal>
#include <spawn.h>
#include <sys/types.h>
#include <sys/wait.h>
#include <unistd.h>
#endif

struct ProcessResult {
    int exit_code = -1;
    bool timed_out = false;
    std::string output;
};

inline constexpr std::size_t kProcessOutputLimit = 1024 * 1024;
inline constexpr auto kProcessTimeout = std::chrono::minutes(20);

inline void append_process_output(std::string& output, const char* data, std::size_t size) {
    if (output.size() < kProcessOutputLimit) {
        output.append(data, std::min(size, kProcessOutputLimit - output.size()));
    }
}

#ifdef _WIN32
inline std::wstring utf8_to_wide(const std::string& value) {
    if (value.empty()) return {};
    const int size = MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                                         static_cast<int>(value.size()), nullptr, 0);
    if (size <= 0) throw std::runtime_error("Could not encode process argument as UTF-16");
    std::wstring result(static_cast<std::size_t>(size), L'\0');
    if (MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, value.data(),
                            static_cast<int>(value.size()), result.data(), size) != size) {
        throw std::runtime_error("Could not encode process argument as UTF-16");
    }
    return result;
}

inline std::wstring quote_windows_argument(const std::wstring& argument) {
    std::wstring result = L"\"";
    std::size_t slashes = 0;
    for (const wchar_t character : argument) {
        if (character == L'\\') {
            ++slashes;
        } else if (character == L'"') {
            result.append(slashes * 2 + 1, L'\\');
            result.push_back(character);
            slashes = 0;
        } else {
            result.append(slashes, L'\\');
            result.push_back(character);
            slashes = 0;
        }
    }
    result.append(slashes * 2, L'\\');
    result.push_back(L'"');
    return result;
}

inline ProcessResult run_process(const std::vector<std::string>& arguments) {
    if (arguments.empty()) throw std::invalid_argument("Process command is empty");
    SECURITY_ATTRIBUTES security{sizeof(SECURITY_ATTRIBUTES), nullptr, TRUE};
    HANDLE read_pipe = nullptr;
    HANDLE write_pipe = nullptr;
    if (!CreatePipe(&read_pipe, &write_pipe, &security, 0)) {
        throw std::runtime_error("Could not create process output pipe");
    }
    SetHandleInformation(read_pipe, HANDLE_FLAG_INHERIT, 0);

    std::wstring command_line;
    for (const auto& argument : arguments) {
        if (!command_line.empty()) command_line.push_back(L' ');
        command_line += quote_windows_argument(utf8_to_wide(argument));
    }
    std::vector<wchar_t> mutable_command(command_line.begin(), command_line.end());
    mutable_command.push_back(L'\0');

    STARTUPINFOW startup{};
    startup.cb = sizeof(startup);
    startup.dwFlags = STARTF_USESTDHANDLES;
    startup.hStdInput = GetStdHandle(STD_INPUT_HANDLE);
    startup.hStdOutput = write_pipe;
    startup.hStdError = write_pipe;
    PROCESS_INFORMATION process{};
    const BOOL started = CreateProcessW(nullptr, mutable_command.data(), nullptr, nullptr, TRUE,
                                         CREATE_NO_WINDOW, nullptr, nullptr, &startup, &process);
    CloseHandle(write_pipe);
    if (!started) {
        CloseHandle(read_pipe);
        throw std::runtime_error("Could not start external media process");
    }

    ProcessResult result;
    std::thread reader([&] {
        char buffer[4096];
        DWORD count = 0;
        while (ReadFile(read_pipe, buffer, sizeof(buffer), &count, nullptr) && count > 0) {
            append_process_output(result.output, buffer, count);
        }
    });
    const DWORD wait = WaitForSingleObject(process.hProcess, static_cast<DWORD>(
        std::chrono::duration_cast<std::chrono::milliseconds>(kProcessTimeout).count()));
    if (wait == WAIT_TIMEOUT) result.timed_out = true;
    if (wait != WAIT_OBJECT_0) {
        TerminateProcess(process.hProcess, result.timed_out ? 124 : 1);
        WaitForSingleObject(process.hProcess, INFINITE);
    } else {
        DWORD exit_code = 1;
        GetExitCodeProcess(process.hProcess, &exit_code);
        result.exit_code = static_cast<int>(exit_code);
    }
    CloseHandle(process.hThread);
    CloseHandle(process.hProcess);
    reader.join();
    CloseHandle(read_pipe);
    return result;
}
#else
extern char** environ;
inline ProcessResult run_process(const std::vector<std::string>& arguments) {
    if (arguments.empty()) throw std::invalid_argument("Process command is empty");
    int output_pipe[2];
    if (pipe(output_pipe) != 0) throw std::runtime_error("Could not create process output pipe");
    posix_spawn_file_actions_t actions;
    if (posix_spawn_file_actions_init(&actions) != 0) {
        close(output_pipe[0]);
        close(output_pipe[1]);
        throw std::runtime_error("Could not initialize process file actions");
    }
    const bool actions_ready =
        posix_spawn_file_actions_addclose(&actions, output_pipe[0]) == 0 &&
        posix_spawn_file_actions_adddup2(&actions, output_pipe[1], STDOUT_FILENO) == 0 &&
        posix_spawn_file_actions_adddup2(&actions, output_pipe[1], STDERR_FILENO) == 0 &&
        posix_spawn_file_actions_addclose(&actions, output_pipe[1]) == 0;
    if (!actions_ready) {
        posix_spawn_file_actions_destroy(&actions);
        close(output_pipe[0]);
        close(output_pipe[1]);
        throw std::runtime_error("Could not configure process output capture");
    }

    std::vector<char*> argv;
    argv.reserve(arguments.size() + 1);
    for (const auto& argument : arguments) argv.push_back(const_cast<char*>(argument.c_str()));
    argv.push_back(nullptr);
    pid_t child = -1;
    const int spawn_status = posix_spawnp(&child, argv.front(), &actions, nullptr, argv.data(), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (spawn_status != 0) {
        close(output_pipe[0]);
        close(output_pipe[1]);
        throw std::runtime_error("Could not start external media process");
    }

    close(output_pipe[1]);
    ProcessResult result;
    std::thread reader([&] {
        char buffer[4096];
        ssize_t count = 0;
        while ((count = read(output_pipe[0], buffer, sizeof(buffer))) > 0) {
            append_process_output(result.output, buffer, static_cast<std::size_t>(count));
        }
    });
    const auto deadline = std::chrono::steady_clock::now() + kProcessTimeout;
    int status = 0;
    for (;;) {
        const pid_t waited = waitpid(child, &status, WNOHANG);
        if (waited == child) break;
        if (waited < 0 && errno != EINTR) {
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            reader.join();
            close(output_pipe[0]);
            throw std::runtime_error("Could not wait for external media process");
        }
        if (std::chrono::steady_clock::now() >= deadline) {
            result.timed_out = true;
            kill(child, SIGKILL);
            waitpid(child, &status, 0);
            break;
        }
        std::this_thread::sleep_for(std::chrono::milliseconds(25));
    }
    if (WIFEXITED(status)) result.exit_code = WEXITSTATUS(status);
    else if (WIFSIGNALED(status)) result.exit_code = 128 + WTERMSIG(status);
    reader.join();
    close(output_pipe[0]);
    return result;
}
#endif
