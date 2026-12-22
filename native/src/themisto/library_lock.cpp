#include "library_lock.hpp"

#include <algorithm>
#include <cerrno>
#include <fstream>
#include <iterator>
#include <optional>
#include <stdexcept>
#include <system_error>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <csignal>
#include <fcntl.h>
#include <unistd.h>
#endif

#include "adrastea/guid.hpp"
#include "adrastea/json.hpp"

namespace themisto
{
    namespace fs = std::filesystem;
    using adrastea::json;

    namespace
    {
        using namespace std::chrono_literals;

        long long ownPid()
        {
#ifdef _WIN32
            return static_cast<long long>(GetCurrentProcessId());
#else
            return static_cast<long long>(getpid());
#endif
        }

        // Whether a process is running: one of another user (an elevated application) counts too.
        bool isRunning(long long pid)
        {
#ifdef _WIN32
            HANDLE process = OpenProcess(PROCESS_QUERY_LIMITED_INFORMATION, FALSE, static_cast<DWORD>(pid));
            if (!process) return GetLastError() == ERROR_ACCESS_DENIED;
            DWORD code = 0;
            const bool running = GetExitCodeProcess(process, &code) && code == STILL_ACTIVE;
            CloseHandle(process);
            return running;
#else
            return kill(static_cast<pid_t>(pid), 0) == 0 || errno == EPERM;
#endif
        }

        // Makes the file with this text; false when there is one already.
        bool createNew(const fs::path& file, const std::string& text)
        {
#ifdef _WIN32
            HANDLE handle = INVALID_HANDLE_VALUE;
            for (int attempt = 0; handle == INVALID_HANDLE_VALUE; ++attempt)
            {
                handle = CreateFileW(file.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, CREATE_NEW, FILE_ATTRIBUTE_NORMAL, nullptr);
                if (handle != INVALID_HANDLE_VALUE) break;
                const DWORD error = GetLastError();
                if (error == ERROR_FILE_EXISTS) return false;
                // refused for a moment while the one before is being removed
                if (error != ERROR_ACCESS_DENIED || attempt == 20) throw std::system_error(static_cast<int>(error), std::system_category(), "can't write " + file.string());
                Sleep(50);
            }
            DWORD written = 0;
            WriteFile(handle, text.data(), static_cast<DWORD>(text.size()), &written, nullptr);
            CloseHandle(handle);
#else
            const int handle = open(file.c_str(), O_WRONLY | O_CREAT | O_EXCL, 0644);
            if (handle < 0 && errno == EEXIST) return false;
            if (handle < 0) throw std::system_error(errno, std::generic_category(), "can't write " + file.string());
            const bool written = write(handle, text.data(), text.size()) == static_cast<ssize_t>(text.size());
            close(handle);
            if (!written)
            {
                std::error_code ec;
                fs::remove(file, ec);
                throw std::runtime_error("can't write " + file.string());
            }
#endif
            return true;
        }

        std::optional<std::string> read(const fs::path& file)
        {
            std::ifstream stream(file, std::ios::binary);
            if (!stream) return std::nullopt;
            return std::string(std::istreambuf_iterator<char>(stream), {});
        }
    }

    std::unique_ptr<LibraryLock> LibraryLock::take(const fs::path& library, const Waiting& waiting)
    {
        fs::create_directories(library);
        const fs::path file = library / kLibraryLockFile;
        const std::string token = std::to_string(ownPid()) + "-" + adrastea::newGuid().toString();
        for (bool waited = false;;)
        {
            if (waiting.cancelled && waiting.cancelled()) return nullptr;
            const auto now = std::chrono::duration_cast<std::chrono::milliseconds>(std::chrono::system_clock::now().time_since_epoch()).count();
            if (createNew(file, json{ { "pid", ownPid() }, { "token", token }, { "at", now } }.dump()))
            {
                return std::unique_ptr<LibraryLock>(new LibraryLock(file, token, std::clamp(waiting.stale / 4, std::chrono::milliseconds(50), std::chrono::milliseconds(15'000))));
            }

            const auto text = read(file);
            const json holder = json::parse(text.value_or(""), nullptr, false); // unreadable: just made and not written yet, or gone since
            std::error_code ec;
            const auto refreshed = fs::last_write_time(file, ec);
            if (!ec)
            {
                const bool gone = holder.is_object() && holder.contains("pid") && holder["pid"].is_number_integer() && !isRunning(holder["pid"].get<long long>());
                if (gone || fs::file_time_type::clock::now() - refreshed > waiting.stale)
                {
                    // Moved aside, then looked at: when it is no longer the lock just read (another waiter took the
                    // stale one over a moment ago, and this is its fresh lock), it goes back.
                    const fs::path aside = file.string() + "." + token;
                    fs::rename(file, aside, ec);
                    if (!ec)
                    {
                        if (read(aside) != text) fs::create_hard_link(aside, file, ec);
                        fs::remove(aside, ec);
                        continue;
                    }
                }
            }
            if (!std::exchange(waited, true) && waiting.onWait) waiting.onWait();
            for (auto slept = 0ms; slept < waiting.lookEvery && !(waiting.cancelled && waiting.cancelled()); slept += 50ms) std::this_thread::sleep_for(50ms);
        }
    }

    LibraryLock::LibraryLock(fs::path file, std::string token, std::chrono::milliseconds beat) : m_file(std::move(file)), m_token(std::move(token))
    {
        m_heart = std::thread([this, beat] {
            std::unique_lock<std::mutex> lock(m_mutex);
            while (!m_given.wait_for(lock, beat, [this] { return m_done; }))
            {
                std::error_code ec;
                fs::last_write_time(m_file, fs::file_time_type::clock::now(), ec);
            }
        });
    }

    LibraryLock::~LibraryLock()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_done = true;
        }
        m_given.notify_all();
        m_heart.join();
        // only its own: had this process looked dead for a while, the lock there now is another's
        const auto text = read(m_file);
        std::error_code ec;
        if (text && text->find(m_token) != std::string::npos) fs::remove(m_file, ec);
    }
}
