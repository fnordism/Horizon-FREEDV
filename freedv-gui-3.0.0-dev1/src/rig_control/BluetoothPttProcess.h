// SPDX-License-Identifier: LGPL-2.1-only
#pragma once
#if defined(WIN32)
#include <wx/string.h>
#include <wx/filename.h>
#include <wx/stdpaths.h>
#include <windows.h>
#include <string>
#include <vector>

// The WinRT helper is a sibling of freedv.exe. Use an explicit executable
// path and validated arguments (no shell), a private pipe, and a kill-on-close
// job so the child cannot outlive Horizon even after an abnormal exit.
class BluetoothPttProcess
{
public:
    BluetoothPttProcess() = default;
    ~BluetoothPttProcess() { stop(); }
    BluetoothPttProcess(const BluetoothPttProcess&) = delete;
    BluetoothPttProcess& operator=(const BluetoothPttProcess&) = delete;

    static wxString helperPath()
    {
        wxFileName path(wxStandardPaths::Get().GetExecutablePath());
        path.SetFullName("HorizonBlePtt.exe");
        return path.GetFullPath();
    }

    static bool validToken(const wxString& value)
    {
        if (value.length() != 13 || (value[0] != 'P' && value[0] != 'R' && value[0] != 'U')) return false;
        for (size_t i = 1; i < value.length(); ++i)
            if (!((value[i] >= '0' && value[i] <= '9') ||
                  (value[i] >= 'A' && value[i] <= 'F'))) return false;
        return true;
    }

    bool start(const wxString& token = {})
    {
        stop();
        if (!token.empty() && !validToken(token)) return false;
        auto path = helperPath();
        if (!wxFileName::FileExists(path)) return false;

        SECURITY_ATTRIBUTES sa{};
        sa.nLength = sizeof(sa);
        sa.bInheritHandle = TRUE;
        HANDLE write = nullptr;
        if (!CreatePipe(&read_, &write, &sa, 0)) { stop(); return false; }
        if (!SetHandleInformation(read_, HANDLE_FLAG_INHERIT, 0))
        {
            CloseHandle(write); stop(); return false;
        }
        HANDLE input = CreateFileW(L"NUL", GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE,
            &sa, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (input == INVALID_HANDLE_VALUE)
        {
            CloseHandle(write); stop(); return false;
        }

        STARTUPINFOW si{};
        si.cb = sizeof(si);
        si.dwFlags = STARTF_USESTDHANDLES;
        si.hStdInput = input;
        si.hStdOutput = write;
        si.hStdError = write;
        PROCESS_INFORMATION pi{};
        wxString command = "\"" + path + "\" " + (token.empty() ? wxString("scan") : "monitor " + token);
        std::wstring mutableCommand = command.ToStdWstring();
        const std::wstring executable = path.ToStdWstring();
        BOOL ok = CreateProcessW(executable.c_str(), mutableCommand.data(), nullptr, nullptr, TRUE,
            CREATE_NO_WINDOW | CREATE_SUSPENDED, nullptr, nullptr, &si, &pi);
        CloseHandle(input);
        CloseHandle(write);
        if (!ok) { stop(); return false; }
        process_ = pi.hProcess;
        job_ = CreateJobObjectW(nullptr, nullptr);
        JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
        limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE;
        if (!job_ || !SetInformationJobObject(job_, JobObjectExtendedLimitInformation, &limits, sizeof(limits))
            || !AssignProcessToJobObject(job_, process_) || ResumeThread(pi.hThread) == DWORD(-1))
        {
            CloseHandle(pi.hThread); stop(); return false;
        }
        CloseHandle(pi.hThread);
        return true;
    }

    bool running() const
    {
        return process_ && WaitForSingleObject(process_, 0) == WAIT_TIMEOUT;
    }

    // Polling is nonblocking, so a failed scan or WinRT callback cannot hang
    // the GUI. Bound per-tick work and never parse partial lines.
    std::vector<std::string> lines()
    {
        std::vector<std::string> result;
        if (!read_) return result;
        for (int i = 0; i < 16; ++i)
        {
            DWORD available = 0, count = 0;
            char buf[4096];
            if (!PeekNamedPipe(read_, nullptr, 0, nullptr, &available, nullptr) || !available) break;
            if (!ReadFile(read_, buf, available < static_cast<DWORD>(sizeof(buf)) ? available : static_cast<DWORD>(sizeof(buf)), &count, nullptr) || !count) break;
            pending_.append(buf, count);
            size_t newline;
            while ((newline = pending_.find('\n')) != std::string::npos)
            {
                auto line = pending_.substr(0, newline);
                pending_.erase(0, newline + 1);
                if (!line.empty() && line.back() == '\r') line.pop_back();
                if (line.size() <= 2048) result.push_back(std::move(line));
            }
            if (pending_.size() > 4096) { stop(); break; }
        }
        return result;
    }

    void stop()
    {
        if (process_)
        {
            if (running()) TerminateProcess(process_, 0);
            CloseHandle(process_);
            process_ = nullptr;
        }
        if (job_) { CloseHandle(job_); job_ = nullptr; }
        if (read_) { CloseHandle(read_); read_ = nullptr; }
        pending_.clear();
    }

private:
    HANDLE process_ = nullptr;
    HANDLE job_ = nullptr;
    HANDLE read_ = nullptr;
    std::string pending_;
};
#endif
