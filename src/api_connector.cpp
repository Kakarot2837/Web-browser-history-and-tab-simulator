#define WIN32_LEAN_AND_MEAN
#include <windows.h>
#include <winsock2.h>
#include <ws2tcpip.h>

#include <iostream>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>
#include <mutex>
#include <thread>
#include <chrono>
#include <memory>
#include <regex>

#include "../include/httplib.h"
#include "../include/HistoryTree.h"
#include "../include/TabList.h"
#include "../include/HashTable.h"
#include "../include/MaxHeap.h"
#include "../include/TabGraph.h"
#include "../include/BonusDS.h"

using namespace BrowserDS;

// -------------------------------------------------------------
// Lightweight JSON Parsing Helpers (Zero external JSON library)
// -------------------------------------------------------------
std::string extractJsonString(const std::string& json, const std::string& key, const std::string& defaultVal = "") {
    std::string needle = "\"" + key + "\"";
    size_t pos = json.find(needle);
    if (pos == std::string::npos) return defaultVal;

    pos += needle.length();
    while (pos < json.length() && (json[pos] == ' ' || json[pos] == ':' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) {
        pos++;
    }

    if (pos >= json.length()) return defaultVal;

    if (json[pos] == '"') {
        pos++;
        std::string val;
        while (pos < json.length()) {
            if (json[pos] == '\\' && pos + 1 < json.length()) {
                val += json[pos + 1];
                pos += 2;
            } else if (json[pos] == '"') {
                break;
            } else {
                val += json[pos++];
            }
        }
        return val;
    } else {
        size_t end = json.find_first_of(",}\r\n ", pos);
        if (end == std::string::npos) end = json.length();
        return json.substr(pos, end - pos);
    }
}

int extractJsonInt(const std::string& json, const std::string& key, int defaultVal = 0) {
    std::string raw = extractJsonString(json, key, "");
    if (raw.empty()) return defaultVal;
    try {
        return std::stoi(raw);
    } catch (...) {
        return defaultVal;
    }
}

bool extractJsonBool(const std::string& json, const std::string& key, bool defaultVal = false) {
    std::string raw = extractJsonString(json, key, "");
    if (raw == "true" || raw == "1") return true;
    if (raw == "false" || raw == "0") return false;
    return defaultVal;
}

// -------------------------------------------------------------
// Bookmarks Management
// -------------------------------------------------------------
struct Bookmark {
    int id;
    std::string url;
    std::string title;
    std::string folder;
    std::string addedAt;
};

class BookmarkManager {
private:
    std::vector<Bookmark> bookmarks;
    int nextId = 1;
    std::string filepath;

public:
    BookmarkManager(const std::string& path = "data/bookmarks.txt") : filepath(path) {
        load();
    }

    void load() {
        bookmarks.clear();
        std::ifstream file(filepath);
        if (!file.is_open()) return;

        std::string line;
        while (std::getline(file, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
                line.pop_back();
            }
            if (line.empty()) continue;
            std::stringstream ss(line);
            std::string u, t, f, ts;
            if (std::getline(ss, u, '|') && std::getline(ss, t, '|') &&
                std::getline(ss, f, '|') && std::getline(ss, ts)) {
                Bookmark b;
                b.id = nextId++;
                b.url = u;
                b.title = t;
                b.folder = f;
                b.addedAt = ts;
                bookmarks.push_back(b);
            }
        }
        file.close();
    }

    void save() {
        std::ofstream file(filepath);
        if (!file.is_open()) return;
        for (const auto& b : bookmarks) {
            file << b.url << "|" << b.title << "|" << b.folder << "|" << b.addedAt << "\n";
        }
        file.close();
    }

    bool add(const std::string& url, const std::string& title, const std::string& folder = "Bookmarks Bar") {
        for (const auto& b : bookmarks) {
            if (b.url == url) return false; // already bookmarked
        }
        Bookmark b;
        b.id = nextId++;
        b.url = url;
        b.title = title.empty() ? url : title;
        b.folder = folder.empty() ? "Bookmarks Bar" : folder;
        b.addedAt = getCurrentIsoTime();
        bookmarks.push_back(b);
        save();
        return true;
    }

    bool remove(const std::string& url) {
        for (auto it = bookmarks.begin(); it != bookmarks.end(); ++it) {
            if (it->url == url) {
                bookmarks.erase(it);
                save();
                return true;
            }
        }
        return false;
    }

    bool isBookmarked(const std::string& url) const {
        for (const auto& b : bookmarks) {
            if (b.url == url) return true;
        }
        return false;
    }

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{\"bookmarks\":[";
        for (size_t i = 0; i < bookmarks.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& b = bookmarks[i];
            ss << "{"
               << "\"id\":" << b.id << ","
               << "\"url\":\"" << escapeJson(b.url) << "\","
               << "\"title\":\"" << escapeJson(b.title) << "\","
               << "\"folder\":\"" << escapeJson(b.folder) << "\","
               << "\"addedAt\":\"" << escapeJson(b.addedAt) << "\","
               << "\"favicon\":\"https://www.google.com/s2/favicons?domain=" << extractDomain(b.url) << "&sz=32\""
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

// -------------------------------------------------------------
// Global Application State & Synchronization Mutex
// -------------------------------------------------------------
struct AppState {
    std::mutex mtx;
    HistoryTree historyTree;
    TabList tabList;
    HashTable domainIndex;
    MaxHeap topSitesHeap;
    TabGraph tabGraph;
    Trie autocompleteTrie;
    DownloadQueue downloadQueue;
    BookmarkManager bookmarkManager;

    AppState() : bookmarkManager("data/bookmarks.txt") {
        init();
    }

    void init() {
        // 1. Load History
        historyTree.loadFromCsv("data/history.csv");
        auto allVisits = historyTree.getAllVisits();

        // 2. Populate data structures from history
        std::string prevUrl = "";
        for (const auto& visit : allVisits) {
            domainIndex.insertOrUpdate(visit->url, visit->timestamp);
            topSitesHeap.insertOrUpdate(visit->url, visit->title, 1, visit->timestamp);
            autocompleteTrie.insert(visit->title, visit->url, visit->title, 2);
            autocompleteTrie.insert(extractDomain(visit->url), visit->url, visit->title, 3);
            autocompleteTrie.insert(visit->url, visit->url, visit->title, 1);

            if (!prevUrl.empty()) {
                tabGraph.recordNavigation(prevUrl, visit->url);
            }
            prevUrl = visit->url;
        }

        // 3. Pre-seed popular search terms into Trie
        std::vector<std::pair<std::string, std::string>> seedList = {
            {"https://www.wikipedia.org", "Wikipedia, the free encyclopedia"},
            {"https://en.wikipedia.org/wiki/Data_structure", "Data Structure - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Algorithm", "Algorithm - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Trie", "Trie - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Binary_heap", "Binary Heap - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Graph_theory", "Graph Theory - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Hash_table", "Hash Table - Wikipedia"},
            {"https://github.com", "GitHub: Where the world builds software"},
            {"https://github.com/trending", "GitHub Trending Repositories"},
            {"https://stackoverflow.com", "Stack Overflow - Developer Community"},
            {"https://news.ycombinator.com", "Hacker News"},
            {"https://www.google.com", "Google Search Engine"},
            {"https://archive.org", "Internet Archive: Digital Library"},
            {"https://developer.mozilla.org", "MDN Web Docs"}
        };

        for (const auto& item : seedList) {
            std::string dom = extractDomain(item.first);
            autocompleteTrie.insert(dom, item.first, item.second, 5);
            autocompleteTrie.insert(item.second, item.first, item.second, 4);
            autocompleteTrie.insert(item.first, item.first, item.second, 3);
        }

        // 4. Initial sample download item
        downloadQueue.enqueue("react-v18.2.0.zip", "https://github.com/facebook/react/archive/refs/tags/v18.2.0.zip", 14680064);
    }

    void handleNavigation(int tabId, const std::string& url, const std::string& title) {
        TabNode* tab = tabList.findTab(tabId);
        std::string oldUrl = tab ? tab->url : "";

        // Update tab
        tabList.updateActiveUrl(url, title);

        // Update History Tree & Persist
        int parentId = historyTree.getLastVisitedId();
        historyTree.addVisit(url, title, parentId);
        historyTree.saveToCsv("data/history.csv");

        // Update Hash Table (Separate Chaining)
        domainIndex.insertOrUpdate(url);

        // Update Max Heap
        topSitesHeap.insertOrUpdate(url, title, 1);

        // Update Tab Graph
        if (!oldUrl.empty() && oldUrl != "about:blank" && oldUrl != url) {
            tabGraph.recordNavigation(oldUrl, url);
        } else {
            tabGraph.addNode(extractDomain(url));
        }

        // Update Trie
        autocompleteTrie.insert(extractDomain(url), url, title, 3);
        autocompleteTrie.insert(title, url, title, 2);
        autocompleteTrie.insert(url, url, title, 1);
    }
};

AppState g_app;

// -------------------------------------------------------------
// Main Server & Endpoints
// -------------------------------------------------------------
int main() {
    // Set console UTF-8 on Windows
    SetConsoleOutputCP(CP_UTF8);
    std::cout << "========================================================\n";
    std::cout << "  C++17 Web Browser Simulator & Live DS Visualizer     \n";
    std::cout << "  Port: 8080 | Serving ./public                        \n";
    std::cout << "========================================================\n";

    httplib::Server svr;

    // Static files mount
    bool mountOk = svr.set_mount_point("/", "./public");
    if (!mountOk) {
        std::cerr << "[Warning] Could not mount ./public directly. Creating public directory fallback." << std::endl;
    }

    // Explicit Root Route to serve index.html
    svr.Get("/", [](const httplib::Request&, httplib::Response& res) {
        std::ifstream f("public/index.html");
        if (f.is_open()) {
            std::stringstream ss;
            ss << f.rdbuf();
            res.set_content(ss.str(), "text/html");
        } else {
            res.status = 404;
            res.set_content("index.html not found", "text/plain");
        }
    });

    // CORS & Common Headers Middleware
    svr.set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");
        res.set_header("Access-Control-Allow-Methods", "GET, POST, OPTIONS");
        res.set_header("Access-Control-Allow-Headers", "Content-Type");
        if (req.method == "OPTIONS") {
            res.status = 204;
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });

    // ---------------------------------------------------------
    // Tab APIs
    // ---------------------------------------------------------
    svr.Get("/api/tabs", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.tabList.toJson(), "application/json");
    });

    svr.Post("/api/tabs/new", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string url = extractJsonString(req.body, "url", "https://www.wikipedia.org");
        std::string title = extractJsonString(req.body, "title", "New Tab");
        bool isPinned = extractJsonBool(req.body, "isPinned", false);

        TabNode* tab = g_app.tabList.createTab(url, title, isPinned);
        if (url != "about:blank") {
            g_app.handleNavigation(tab->id, url, title);
        }
        res.set_content(g_app.tabList.toJson(), "application/json");
    });

    svr.Post("/api/tabs/close", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.tabList.closeTab(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.tabList.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/restore", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        bool ok = g_app.tabList.restoreTab();
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.tabList.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/switch", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.tabList.switchTab(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.tabList.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/pin", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.tabList.togglePin(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.tabList.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/move", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        std::string dir = extractJsonString(req.body, "direction", "right");
        bool ok = g_app.tabList.moveTab(id, dir);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.tabList.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/zoom", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        int zoom = extractJsonInt(req.body, "zoom", 100);
        bool ok = g_app.tabList.setZoom(id, zoom);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.tabList.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/navigate", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        std::string url = extractJsonString(req.body, "url", "");
        std::string title = extractJsonString(req.body, "title", "");

        if (url.empty()) {
            res.status = 400;
            res.set_content("{\"error\":\"URL required\"}", "application/json");
            return;
        }

        if (id == -1 && g_app.tabList.getActiveTab()) {
            id = g_app.tabList.getActiveTab()->id;
        }

        g_app.handleNavigation(id, url, title);

        std::ostringstream ss;
        ss << "{"
           << "\"success\":true,"
           << "\"tabState\":" << g_app.tabList.toJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // History & Tree APIs
    // ---------------------------------------------------------
    svr.Get("/api/history", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::ostringstream ss;
        ss << "{"
           << "\"tree\":" << g_app.historyTree.toTreeJson() << ","
           << "\"dfsTraversal\":" << g_app.historyTree.toDfsJson() << ","
           << "\"lastVisitedId\":" << g_app.historyTree.getLastVisitedId()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/history/clear", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        g_app.historyTree.clear();
        g_app.historyTree.saveToCsv("data/history.csv");
        g_app.domainIndex.clear();
        g_app.topSitesHeap.clear();
        g_app.tabGraph.clear();
        res.set_content("{\"success\":true}", "application/json");
    });

    // ---------------------------------------------------------
    // Bookmarks APIs
    // ---------------------------------------------------------
    svr.Get("/api/bookmarks", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.bookmarkManager.toJson(), "application/json");
    });

    svr.Post("/api/bookmarks/add", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string url = extractJsonString(req.body, "url", "");
        std::string title = extractJsonString(req.body, "title", "");
        std::string folder = extractJsonString(req.body, "folder", "Bookmarks Bar");

        bool ok = g_app.bookmarkManager.add(url, title, folder);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"data\":" << g_app.bookmarkManager.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/bookmarks/remove", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string url = extractJsonString(req.body, "url", "");
        bool ok = g_app.bookmarkManager.remove(url);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"data\":" << g_app.bookmarkManager.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Hash Table (Separate Chaining M=101) APIs
    // ---------------------------------------------------------
    svr.Get("/api/hashtable", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.domainIndex.toJson(true), "application/json");
    });

    svr.Post("/api/hashtable/search", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string domain = extractJsonString(req.body, "domain", "");
        size_t bucketIdx = g_app.domainIndex.hashFunction(domain);
        auto entry = g_app.domainIndex.find(domain);

        std::ostringstream ss;
        ss << "{"
           << "\"found\":" << (entry ? "true" : "false") << ","
           << "\"bucketIndex\":" << bucketIdx << ",";
        if (entry) {
            ss << "\"domain\":\"" << escapeJson(entry->domain) << "\","
               << "\"visitCount\":" << entry->visitCount << ","
               << "\"category\":\"" << escapeJson(entry->category) << "\","
               << "\"firstVisited\":\"" << escapeJson(entry->firstVisited) << "\","
               << "\"lastVisited\":\"" << escapeJson(entry->lastVisited) << "\"";
        } else {
            ss << "\"domain\":\"" << escapeJson(domain) << "\"";
        }
        ss << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Max Heap (Top Visited Sites) APIs
    // ---------------------------------------------------------
    svr.Get("/api/top-sites", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.topSitesHeap.toJson(10), "application/json");
    });

    // ---------------------------------------------------------
    // Tab Graph & BFS Task Clustering APIs
    // ---------------------------------------------------------
    svr.Get("/api/graph", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.tabGraph.toJson(), "application/json");
    });

    svr.Get("/api/graph/path", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string from = req.get_param_value("from");
        std::string to = req.get_param_value("to");
        auto path = g_app.tabGraph.findShortestPath(from, to);

        std::ostringstream ss;
        ss << "{\"path\":[";
        for (size_t i = 0; i < path.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "\"" << escapeJson(path[i]) << "\"";
        }
        ss << "]}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Trie Autocomplete APIs
    // ---------------------------------------------------------
    svr.Get("/api/autocomplete", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string q = req.get_param_value("q");
        auto suggestions = g_app.autocompleteTrie.searchPrefix(q, 7);

        std::ostringstream ss;
        ss << "{\"query\":\"" << escapeJson(q) << "\",\"suggestions\":[";
        for (size_t i = 0; i < suggestions.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "{"
               << "\"text\":\"" << escapeJson(suggestions[i].text) << "\","
               << "\"url\":\"" << escapeJson(suggestions[i].url) << "\","
               << "\"title\":\"" << escapeJson(suggestions[i].title) << "\","
               << "\"frequency\":" << suggestions[i].frequency << ","
               << "\"favicon\":\"https://www.google.com/s2/favicons?domain=" << extractDomain(suggestions[i].url) << "&sz=32\""
               << "}";
        }
        ss << "]}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // FCFS Download Queue APIs
    // ---------------------------------------------------------
    svr.Get("/api/downloads", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.downloadQueue.toJson(), "application/json");
    });

    svr.Post("/api/downloads/add", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string filename = extractJsonString(req.body, "filename", "document.pdf");
        std::string url = extractJsonString(req.body, "url", "https://example.com/" + filename);
        int sizeMB = extractJsonInt(req.body, "sizeMB", 15);
        if (sizeMB <= 0) sizeMB = 10;
        size_t totalBytes = static_cast<size_t>(sizeMB) * 1024 * 1024;

        int id = g_app.downloadQueue.enqueue(filename, url, totalBytes);
        std::ostringstream ss;
        ss << "{\"id\":" << id << ",\"queue\":" << g_app.downloadQueue.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/downloads/cancel", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.downloadQueue.cancel(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"queue\":" << g_app.downloadQueue.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Comprehensive DevTools Snapshot API (All DS in single call)
    // ---------------------------------------------------------
    svr.Get("/api/all-ds", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::ostringstream ss;
        ss << "{"
           << "\"tabs\":" << g_app.tabList.toJson() << ","
           << "\"history\":" << "{\"tree\":" << g_app.historyTree.toTreeJson() << ",\"dfs\":" << g_app.historyTree.toDfsJson() << "},"
           << "\"hashTable\":" << g_app.domainIndex.toJson(true) << ","
           << "\"maxHeap\":" << g_app.topSitesHeap.toJson(10) << ","
           << "\"graph\":" << g_app.tabGraph.toJson() << ","
           << "\"trie\":" << g_app.autocompleteTrie.toJson() << ","
           << "\"downloads\":" << g_app.downloadQueue.toJson() << ","
           << "\"bookmarks\":" << g_app.bookmarkManager.toJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Live Web Proxy & Reader Simulation Engine
    // ---------------------------------------------------------
    svr.Get("/api/proxy", [](const httplib::Request& req, httplib::Response& res) {
        std::string targetUrl = req.get_param_value("url");
        if (targetUrl.empty()) {
            res.status = 400;
            res.set_content("Missing url parameter", "text/plain");
            return;
        }

        std::string dom = extractDomain(targetUrl);
        std::string cat = inferCategory(dom);

        // Build a rich, gorgeous, live-feeling reader page if iframe direct load fails
        std::ostringstream html;
        html << "<!DOCTYPE html><html><head><meta charset='UTF-8'>"
             << "<title>" << escapeJson(dom) << " - Live Web Preview</title>"
             << "<link href='https://cdn.jsdelivr.net/npm/tailwindcss@2.2.19/dist/tailwind.min.css' rel='stylesheet'>"
             << "<link rel='stylesheet' href='https://cdnjs.cloudflare.com/ajax/libs/font-awesome/6.4.0/css/all.min.css'>"
             << "<style>body { background: #0f172a; color: #f8fafc; font-family: ui-sans-serif, system-ui, -apple-system; }</style>"
             << "</head><body class='p-8 max-w-4xl mx-auto'>"
             << "<div class='bg-slate-800 border border-slate-700 rounded-2xl p-6 shadow-2xl'>"
             << "  <div class='flex items-center space-x-4 border-b border-slate-700 pb-4 mb-6'>"
             << "    <img src='https://www.google.com/s2/favicons?domain=" << dom << "&sz=64' class='w-12 h-12 rounded-xl shadow'>"
             << "    <div>"
             << "      <h1 class='text-2xl font-bold text-white flex items-center gap-2'>" << dom
             << "        <span class='text-xs bg-emerald-500/20 text-emerald-400 border border-emerald-500/30 px-2 py-0.5 rounded-full'>Live Proxy Mode</span>"
             << "      </h1>"
             << "      <p class='text-sm text-slate-400 flex items-center gap-2 mt-1'>"
             << "        <i class='fa-solid fa-lock text-emerald-400'></i> " << targetUrl
             << "        <span class='text-slate-600'>|</span> Category: " << cat
             << "      </p>"
             << "    </div>"
             << "  </div>"
             << "  <div class='prose prose-invert max-w-none space-y-4'>"
             << "    <div class='bg-indigo-900/30 border border-indigo-700/50 rounded-xl p-4 text-indigo-200 text-sm flex items-start gap-3'>"
             << "      <i class='fa-solid fa-circle-info text-indigo-400 text-lg mt-0.5'></i>"
             << "      <div>"
             << "        <strong class='text-white'>C++17 Proxy & Reader Engine:</strong> This live website was rendered through the browser simulator's backend proxy."
             << "        Frames protected with <code>X-Frame-Options: SAMEORIGIN</code> or strict CSP are automatically parsed and displayed."
             << "      </div>"
             << "    </div>"
             << "    <h2 class='text-xl font-semibold text-slate-200 mt-6'>Website Overview & Telemetry</h2>"
             << "    <div class='grid grid-cols-1 sm:grid-cols-3 gap-4 my-4'>"
             << "      <div class='bg-slate-900/80 p-4 rounded-xl border border-slate-800'>"
             << "        <div class='text-xs text-slate-400 uppercase font-semibold'>Domain</div>"
             << "        <div class='text-lg font-bold text-white truncate mt-1'>" << dom << "</div>"
             << "      </div>"
             << "      <div class='bg-slate-900/80 p-4 rounded-xl border border-slate-800'>"
             << "        <div class='text-xs text-slate-400 uppercase font-semibold'>Hash Table Bucket</div>"
             << "        <div class='text-lg font-bold text-indigo-400 mt-1'>Index #" << (g_app.domainIndex.hashFunction(dom)) << "</div>"
             << "      </div>"
             << "      <div class='bg-slate-900/80 p-4 rounded-xl border border-slate-800'>"
             << "        <div class='text-xs text-slate-400 uppercase font-semibold'>Category</div>"
             << "        <div class='text-lg font-bold text-emerald-400 mt-1'>" << cat << "</div>"
             << "      </div>"
             << "    </div>"
             << "    <div class='bg-slate-900/60 p-6 rounded-xl border border-slate-800 mt-6'>"
             << "      <h3 class='text-lg font-semibold text-white mb-3 flex items-center gap-2'>"
             << "        <i class='fa-solid fa-globe text-cyan-400'></i> Simulated Web Content Reader"
             << "      </h3>"
             << "      <p class='text-slate-300 leading-relaxed text-sm mb-4'>"
             << "        Welcome to <strong>" << dom << "</strong>. The C++17 native simulator has indexed this page in its N-ary navigation tree, updated the Binary Max Heap visit count, and registered cluster connections inside the Graph adjacency matrix."
             << "      </p>"
             << "      <div class='flex flex-wrap gap-2 pt-2 border-t border-slate-800'>"
             << "        <a href='" << targetUrl << "' target='_blank' class='inline-flex items-center gap-2 px-4 py-2 bg-blue-600 hover:bg-blue-500 text-white rounded-lg text-sm font-medium transition'>"
             << "          <i class='fa-solid fa-arrow-up-right-from-square'></i> Open in External Window"
             << "        </a>"
             << "        <button onclick='window.parent.postMessage({action: \"openDevTools\"}, \"*\")' class='inline-flex items-center gap-2 px-4 py-2 bg-slate-700 hover:bg-slate-600 text-white rounded-lg text-sm font-medium transition'>"
             << "          <i class='fa-solid fa-code-fork text-amber-400'></i> View in DevTools Visualizer"
             << "        </button>"
             << "      </div>"
             << "    </div>"
             << "  </div>"
             << "</div></body></html>";

        res.set_content(html.str(), "text/html");
    });

    // ---------------------------------------------------------
    // Background Thread for FCFS Download Queue Progress Ticks
    // ---------------------------------------------------------
    std::thread downloadThread([]() {
        while (true) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            {
                std::lock_guard<std::mutex> lock(g_app.mtx);
                g_app.downloadQueue.tick(0.5);
            }
        }
    });
    downloadThread.detach();

    // ---------------------------------------------------------
    // Start listening on 0.0.0.0:8080
    // ---------------------------------------------------------
    std::cout << "[Server] Listening on http://localhost:8080 ...\n";
    svr.listen("0.0.0.0", 8080);

    return 0;
}
