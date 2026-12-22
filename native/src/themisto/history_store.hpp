#ifndef THEMISTO_HISTORY_STORE_HPP
#define THEMISTO_HISTORY_STORE_HPP

#include <chrono>
#include <condition_variable>
#include <deque>
#include <filesystem>
#include <functional>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

#include "adrastea/json.hpp"

namespace themisto
{
    // Sessions' histories in a folder, so that they can be read after Themisto itself has been restarted: a file
    // for each session, <session id>.jsonl, readable by this user only. Its first line says what session it was:
    // {"session": {...}}; every other is an execution, {"id": ..., "execution": {...}}, and a later line about the
    // same one takes the place of an earlier: one is written when it starts, and again, whole, when it is over.
    //
    // Written by a thread of its own: nobody who has something to write waits for the disk.
    class HistoryStore
    {
    public:
        // Makes the folder, and removes the files last written more than `keep` ago. Throws when it can't be used.
        HistoryStore(std::filesystem::path folder, std::chrono::hours keep);
        ~HistoryStore();

        // What is written of an execution, `execution` being JSON text.
        static std::string line(const std::string& id, const std::string& execution);

        void append(const std::string& sessionId, std::string lines);
        // In place of all there was.
        void replace(const std::string& sessionId, std::string lines);
        // Until all of it is on the disk.
        void flush();

        // What its first line says of each session, with "lastUsed" (ms): the latest first.
        adrastea::json list();
        // Its executions, as ExecutionHistory::toJson() gives them.
        std::optional<std::string> read(const std::string& sessionId);
        bool remove(const std::string& sessionId);

    private:
        struct Write
        {
            std::filesystem::path file;
            std::string lines;
            bool replaces = false;
        };
        // None for what can't be a session's id: it is part of a path.
        std::optional<std::filesystem::path> fileOf(const std::string& sessionId) const;
        void put(const std::string& sessionId, std::string lines, bool replaces);
        void work();
        static bool write(const Write& one);

        const std::filesystem::path m_folder;
        std::mutex m_mutex;
        std::condition_variable m_changed;
        std::deque<Write> m_writes;
        bool m_writing = false;
        bool m_stopping = false;
        bool m_complained = false;
        std::thread m_writer;
    };
}

#endif
