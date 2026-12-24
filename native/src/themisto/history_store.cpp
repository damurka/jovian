#include "history_store.hpp"

#include <algorithm>
#include <cctype>
#include <fstream>
#include <iostream>
#include <map>
#include <stdexcept>

namespace themisto
{
    using adrastea::json;
    namespace fs = std::filesystem;

    namespace
    {
        constexpr const char* kExtension = ".jsonl";
        constexpr const char* kIdField = "{\"id\":\"";
        constexpr const char* kExecutionField = ",\"execution\":";

        // The two parts of a line() as they were written, or neither. An execution may be megabytes: it is not parsed.
        struct Line
        {
            std::string id;
            std::string execution;
        };
        std::optional<Line> split(const std::string& line)
        {
            const std::string start = kIdField, middle = kExecutionField;
            if (!line.starts_with(start) || !line.ends_with("}}")) return std::nullopt;
            std::size_t end = start.size();
            while (end < line.size() && line[end] != '"') end += line[end] == '\\' ? 2 : 1;
            if (end + 1 >= line.size() || line.compare(end + 1, middle.size(), middle) != 0) return std::nullopt;
            const std::size_t from = end + 1 + middle.size();
            return Line{ line.substr(start.size(), end - start.size()), line.substr(from, line.size() - from - 1) };
        }

        std::int64_t writtenAt(const fs::path& file)
        {
            std::error_code ec;
            const auto time = fs::last_write_time(file, ec);
            if (ec) return 0;
            // (libc++ has no clock_cast for this clock)
            const auto age = fs::file_time_type::clock::now() - time;
            return std::chrono::duration_cast<std::chrono::milliseconds>((std::chrono::system_clock::now() - age).time_since_epoch()).count();
        }
    }

    HistoryStore::HistoryStore(fs::path folder, std::chrono::hours keep) : m_folder(std::move(folder))
    {
        fs::create_directories(m_folder);
#ifndef _WIN32
        fs::permissions(m_folder, fs::perms::owner_all);
#endif
        for (const auto& entry : fs::directory_iterator(m_folder))
        {
            std::error_code ec;
            if (entry.path().extension() == kExtension && entry.last_write_time(ec) < fs::file_time_type::clock::now() - keep && !ec) fs::remove(entry.path(), ec);
        }
        m_writer = std::thread([this] { work(); });
    }

    HistoryStore::~HistoryStore()
    {
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_stopping = true;
        }
        m_changed.notify_all();
        m_writer.join();
    }

    std::string HistoryStore::line(const std::string& id, const std::string& execution)
    {
        return "{\"id\":" + json(id).dump(-1, ' ', false, json::error_handler_t::replace) + kExecutionField + execution + "}\n";
    }

    std::optional<fs::path> HistoryStore::fileOf(const std::string& sessionId) const
    {
        const bool plain = !sessionId.empty() && std::all_of(sessionId.begin(), sessionId.end(), [](unsigned char c) { return std::isalnum(c) || c == '-'; });
        if (!plain) return std::nullopt;
        return m_folder / (sessionId + kExtension);
    }

    void HistoryStore::put(const std::string& sessionId, std::string lines, bool replaces)
    {
        const auto file = fileOf(sessionId);
        if (!file) return;
        {
            std::lock_guard<std::mutex> lock(m_mutex);
            m_writes.push_back({ *file, std::move(lines), replaces });
        }
        m_changed.notify_all();
    }

    void HistoryStore::append(const std::string& sessionId, std::string lines) { put(sessionId, std::move(lines), false); }
    void HistoryStore::replace(const std::string& sessionId, std::string lines) { put(sessionId, std::move(lines), true); }

    bool HistoryStore::write(const Write& one)
    {
        const bool fresh = !fs::exists(one.file);
        // All of it, or what was there: written beside it first, then put in its place.
        const fs::path target = one.replaces ? fs::path(one.file).concat(".new") : one.file;
        {
            std::ofstream out(target, std::ios::binary | (one.replaces ? std::ios::trunc : std::ios::app));
#ifndef _WIN32
            std::error_code ec;
            if (fresh || one.replaces) fs::permissions(target, fs::perms::owner_read | fs::perms::owner_write, ec);
#else
            (void)fresh; // (a user's folder is private to them)
#endif
            out << one.lines;
            out.flush();
            if (!out) return false;
        }
        std::error_code ec;
        if (one.replaces) fs::rename(target, one.file, ec);
        return !ec;
    }

    void HistoryStore::work()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        for (;;)
        {
            m_changed.wait(lock, [this] { return m_stopping || !m_writes.empty(); });
            if (m_writes.empty()) return;
            const Write one = std::move(m_writes.front());
            m_writes.pop_front();
            m_writing = true;
            lock.unlock();
            const bool written = write(one);
            lock.lock();
            m_writing = false;
            if (!written && !m_complained)
            {
                m_complained = true;
                std::cerr << "[themisto] the history can't be written to " << m_folder.string() << std::endl;
            }
            m_changed.notify_all();
        }
    }

    void HistoryStore::flush()
    {
        std::unique_lock<std::mutex> lock(m_mutex);
        m_changed.wait(lock, [this] { return m_writes.empty() && !m_writing; });
    }

    json HistoryStore::list()
    {
        flush();
        std::vector<json> found;
        std::error_code ec;
        for (const auto& entry : fs::directory_iterator(m_folder, ec))
        {
            if (entry.path().extension() != kExtension) continue;
            std::ifstream in(entry.path(), std::ios::binary);
            std::string first;
            std::getline(in, first);
            json about = json::parse(first, nullptr, false);
            if (!about.is_object() || !about.contains("session") || !about["session"].is_object()) continue;
            about = about["session"];
            about["sessionId"] = entry.path().stem().string();
            about["lastUsed"] = writtenAt(entry.path());
            found.push_back(std::move(about));
        }
        std::sort(found.begin(), found.end(), [](const json& a, const json& b) { return a["lastUsed"].get<std::int64_t>() > b["lastUsed"].get<std::int64_t>(); });
        return found;
    }

    std::optional<std::string> HistoryStore::read(const std::string& sessionId)
    {
        const auto file = fileOf(sessionId);
        if (!file) return std::nullopt;
        flush();
        std::ifstream in(*file, std::ios::binary);
        if (!in) return std::nullopt;
        std::vector<Line> executions;
        std::map<std::string, std::size_t> places;
        for (std::string text; std::getline(in, text);)
        {
            auto line = split(text); // (not the first one; nor one whose writing was cut short)
            if (!line) continue;
            const auto [place, added] = places.emplace(line->id, executions.size());
            if (added) executions.push_back(std::move(*line));
            else executions[place->second] = std::move(*line);
        }
        std::string all = "[";
        for (const Line& line : executions)
        {
            if (all.size() > 1) all += ',';
            all += line.execution;
        }
        return all + "]";
    }

    bool HistoryStore::remove(const std::string& sessionId)
    {
        const auto file = fileOf(sessionId);
        flush();
        std::error_code ec;
        return file && fs::remove(*file, ec);
    }
}
