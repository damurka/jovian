#ifndef THEMISTO_PROGRAM_HPP
#define THEMISTO_PROGRAM_HPP

#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <string>
#include <utility>
#include <vector>

namespace themisto
{
    struct ProgramOptions
    {
        // Set on top of this process's environment.
        std::map<std::string, std::string> env;
        std::chrono::milliseconds timeout{ 10'000 };
        // What it prints, as it comes, a piece at a time.
        std::function<void(const std::string&)> onOutput;
        // Whether that includes its standard error (otherwise dropped).
        bool withErrors = false;
        // Asked often: true stops it.
        std::function<bool()> cancelled;
    };

    struct ProgramResult
    {
        bool started = false;
        // -1 when it did not end by itself.
        int code = -1;
        bool timedOut = false;
    };

    // Runs a program (a full path) to its end, with nothing on its standard input and no window.
    ProgramResult runProgram(const std::filesystem::path& executable, const std::vector<std::string>& args, const ProgramOptions& options);

    // Gives text that comes in pieces to `onLine`, a line at a time, without its line end.
    class LineReader
    {
    public:
        explicit LineReader(std::function<void(const std::string&)> onLine) : m_onLine(std::move(onLine)) {}
        void add(const std::string& piece)
        {
            m_partial += piece;
            std::size_t from = 0;
            for (std::size_t end; (end = m_partial.find('\n', from)) != std::string::npos; from = end + 1)
            {
                give(m_partial.substr(from, end - from));
            }
            m_partial.erase(0, from);
        }
        // What was left without a line end.
        void finish()
        {
            if (!m_partial.empty()) give(std::exchange(m_partial, {}));
        }

    private:
        void give(std::string line)
        {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            m_onLine(line);
        }
        std::function<void(const std::string&)> m_onLine;
        std::string m_partial;
    };
}

#endif
