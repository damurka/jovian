#ifndef THEMISTO_JUPYTER_API_HPP
#define THEMISTO_JUPYTER_API_HPP

#include <chrono>
#include <functional>
#include <map>
#include <mutex>
#include <string>

#include <httplib.h>

#include "activity.hpp"
#include "auth.hpp"
#include "contents.hpp"
#include "session_registry.hpp"

namespace themisto
{
    // The part of a Jupyter Server's REST API that its clients (JupyterLab,
    // VS Code, @jupyterlab/services ...) need to run code and edit files:
    // /api, /api/status, /api/me, /api/kernelspecs, /api/kernels,
    // /api/sessions, /api/contents and /files. The kernels are the same ones
    // the supervisor's own API has: a Jupyter kernel id is a session id there.
    // (The kernels' WebSocket is HttpApi's.)
    class JupyterApi
    {
    public:
        JupyterApi(SessionRegistry& registry, Activity& activity, const std::string& rootDir);

        // Adds the routes under `base` ("/", "/user/ada/"). `identify`: who sent a request (already let in).
        void mount(httplib::Server& server, const std::string& base, std::function<Identity(const httplib::Request&)> identify);

    private:
        // Jupyter's "session": a kernel with the document it runs for.
        struct Document
        {
            std::string id;
            std::string path;
            std::string name;
            std::string type;
            std::string kernelId;
        };

        std::string startKernel(const std::string& name, const std::string& path, const std::string& owner);
        // Throws ApiError 404 when there is no such kernel.
        adrastea::json kernelModel(const std::string& id);
        adrastea::json documentModel(const Document& document);
        adrastea::json listDocuments();
        adrastea::json createDocument(const adrastea::json& body, const std::string& owner);
        adrastea::json updateDocument(const std::string& id, const adrastea::json& body, const std::string& owner);
        void removeDocument(const std::string& id);
        Document documentById(const std::string& id);

        SessionRegistry& m_registry;
        Activity& m_activity;
        Contents m_contents;
        std::string m_base;
        const std::chrono::system_clock::time_point m_started = std::chrono::system_clock::now();
        std::mutex m_mutex;
        std::map<std::string, Document> m_documents;
    };

    // `text` with everything a regular expression gives a meaning escaped, for a route.
    std::string regexEscape(const std::string& text);
}

#endif
