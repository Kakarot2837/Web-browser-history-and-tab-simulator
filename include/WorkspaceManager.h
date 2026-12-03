#pragma once
#include <string>
#include <vector>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <algorithm>
#include "HistoryTree.h"
#include "TabList.h"
#include "HashTable.h"
#include "MaxHeap.h"
#include "TabGraph.h"
#include "BonusDS.h"

namespace BrowserDS {

struct WorkspaceMeta {
    std::string safeName;
    std::string name;
    std::string savedAt;
    int tabCount;
    int nodeCount;
};

class WorkspaceManager {
private:
    std::string baseDir;

    static std::string sanitizeName(const std::string& raw) {
        std::string out;
        for (char c : raw) {
            if (std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_') {
                out.push_back(c);
            } else if (c == ' ') {
                out.push_back('_');
            }
        }
        if (out.empty()) out = "workspace";
        return out;
    }

    static std::string encodeField(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c == '%') out += "%25";
            else if (c == '|') out += "%7C";
            else if (c == '\n') out += "%0A";
            else if (c == '\r') out += "%0D";
            else out.push_back(c);
        }
        return out;
    }

    static std::string decodeField(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '%' && i + 2 < s.size()) {
                std::string hex = s.substr(i + 1, 2);
                if (hex == "25") { out.push_back('%'); i += 2; continue; }
                if (hex == "7C") { out.push_back('|'); i += 2; continue; }
                if (hex == "0A") { out.push_back('\n'); i += 2; continue; }
                if (hex == "0D") { out.push_back('\r'); i += 2; continue; }
            }
            out.push_back(s[i]);
        }
        return out;
    }

    static std::vector<std::string> splitLine(const std::string& line) {
        std::vector<std::string> parts;
        std::string cur;
        for (char c : line) {
            if (c == '|') {
                parts.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        parts.push_back(cur);
        return parts;
    }

    void ensureDir() const {
        std::error_code ec;
        std::filesystem::create_directories(baseDir, ec);
    }

public:
    WorkspaceManager(const std::string& dir = "data/workspaces") : baseDir(dir) {
        ensureDir();
    }

    bool freezeWorkspace(const std::string& rawName, bool clearAfterSave, TabList& tabList, const HistoryTree& historyTree) {
        ensureDir();
        std::string displayName = rawName.empty() ? ("Workspace_" + getCurrentIsoTime()) : rawName;
        std::string safe = sanitizeName(displayName);
        std::string path = baseDir + "/" + safe + ".ws";

        std::ofstream file(path);
        if (!file.is_open()) return false;

        auto tabs = tabList.exportTabs();
        auto nodes = historyTree.getAllVisits();
        int activeTabId = tabList.getActiveTab() ? tabList.getActiveTab()->id : -1;
        int lastVisitedId = historyTree.getLastVisitedId();
        std::string savedAt = getCurrentIsoTime();

        file << "NAME|" << encodeField(displayName) << "\n";
        file << "SAVED_AT|" << encodeField(savedAt) << "\n";
        file << "ACTIVE_TAB_ID|" << activeTabId << "\n";
        file << "LAST_VISITED_ID|" << lastVisitedId << "\n";
        file << "TAB_COUNT|" << tabs.size() << "\n";
        file << "NODE_COUNT|" << nodes.size() << "\n";

        for (const auto& t : tabs) {
            file << "TAB|" << t.id << "|" << (t.isPinned ? 1 : 0) << "|" << t.zoom
                 << "|" << encodeField(t.url) << "|" << encodeField(t.title) << "\n";
        }

        for (const auto& n : nodes) {
            file << "NODE|" << n->id << "|" << n->parentId
                 << "|" << encodeField(n->timestamp) << "|" << encodeField(n->url)
                 << "|" << encodeField(n->title) << "\n";
        }

        file.close();

        if (clearAfterSave) {
            tabList.clear(true);
            tabList.createTab("about:blank", "New Tab");
        }
        return true;
    }

    bool loadWorkspace(const std::string& rawName, TabList& tabList, HistoryTree& historyTree,
                       HashTable& domainIndex, MaxHeap& topSitesHeap, TabGraph& tabGraph, Trie& autocompleteTrie) {
        ensureDir();
        std::string safe = sanitizeName(rawName);
        std::string path = baseDir + "/" + safe + ".ws";
        std::ifstream file(path);
        if (!file.is_open()) return false;

        int activeTabId = -1;
        int lastVisitedId = 0;
        std::vector<SavedTabRecord> tabs;
        std::vector<HistoryNode> nodes;

        std::string line;
        while (std::getline(file, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
                line.pop_back();
            }
            if (line.empty()) continue;
            auto cols = splitLine(line);
            if (cols.empty()) continue;

            if (cols[0] == "ACTIVE_TAB_ID" && cols.size() >= 2) {
                try { activeTabId = std::stoi(cols[1]); } catch (...) {}
            } else if (cols[0] == "LAST_VISITED_ID" && cols.size() >= 2) {
                try { lastVisitedId = std::stoi(cols[1]); } catch (...) {}
            } else if (cols[0] == "TAB" && cols.size() >= 6) {
                try {
                    SavedTabRecord rec;
                    rec.id = std::stoi(cols[1]);
                    rec.isPinned = (std::stoi(cols[2]) != 0);
                    rec.zoom = std::stoi(cols[3]);
                    rec.url = decodeField(cols[4]);
                    rec.title = decodeField(cols[5]);
                    tabs.push_back(rec);
                } catch (...) {}
            } else if (cols[0] == "NODE" && cols.size() >= 6) {
                try {
                    int id = std::stoi(cols[1]);
                    int parentId = std::stoi(cols[2]);
                    std::string ts = decodeField(cols[3]);
                    std::string url = decodeField(cols[4]);
                    std::string title = decodeField(cols[5]);
                    nodes.emplace_back(id, url, title, ts, parentId);
                } catch (...) {}
            }
        }
        file.close();

        // 1. Rebuild DLL
        tabList.rebuildFromRecords(tabs, activeTabId);

        // 2. Reconstruct History Tree & persist CSV
        historyTree.rebuildFromRecords(nodes, lastVisitedId);
        historyTree.saveToCsv("data/history.csv");

        // 3. Rebuild HashTable, MaxHeap, TabGraph, and update Trie
        domainIndex.clear();
        topSitesHeap.clear();
        tabGraph.clear();

        auto allVisits = historyTree.getAllVisits();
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

        return true;
    }

    bool deleteWorkspace(const std::string& rawName) {
        ensureDir();
        std::string safe = sanitizeName(rawName);
        std::string path = baseDir + "/" + safe + ".ws";
        std::error_code ec;
        return std::filesystem::remove(path, ec);
    }

    std::vector<WorkspaceMeta> listWorkspaces() const {
        ensureDir();
        std::vector<WorkspaceMeta> list;
        std::error_code ec;
        for (const auto& entry : std::filesystem::directory_iterator(baseDir, ec)) {
            if (!entry.is_regular_file()) continue;
            if (entry.path().extension() != ".ws") continue;

            WorkspaceMeta meta;
            meta.safeName = entry.path().stem().string();
            meta.name = meta.safeName;
            meta.savedAt = "";
            meta.tabCount = 0;
            meta.nodeCount = 0;

            std::ifstream f(entry.path());
            std::string line;
            while (std::getline(f, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
                    line.pop_back();
                }
                auto cols = splitLine(line);
                if (cols.size() < 2) continue;
                if (cols[0] == "NAME") meta.name = decodeField(cols[1]);
                else if (cols[0] == "SAVED_AT") meta.savedAt = decodeField(cols[1]);
                else if (cols[0] == "TAB_COUNT") { try { meta.tabCount = std::stoi(cols[1]); } catch (...) {} }
                else if (cols[0] == "NODE_COUNT") { try { meta.nodeCount = std::stoi(cols[1]); } catch (...) {} }
                else if (cols[0] == "TAB" || cols[0] == "NODE") break;
            }
            list.push_back(meta);
        }

        std::sort(list.begin(), list.end(), [](const WorkspaceMeta& a, const WorkspaceMeta& b) {
            return a.savedAt > b.savedAt;
        });
        return list;
    }

    std::string toJson() const {
        auto list = listWorkspaces();
        std::ostringstream ss;
        ss << "{\"workspaces\":[";
        for (size_t i = 0; i < list.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "{"
               << "\"safeName\":\"" << escapeJson(list[i].safeName) << "\","
               << "\"name\":\"" << escapeJson(list[i].name) << "\","
               << "\"savedAt\":\"" << escapeJson(list[i].savedAt) << "\","
               << "\"tabCount\":" << list[i].tabCount << ","
               << "\"nodeCount\":" << list[i].nodeCount
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

} // namespace BrowserDS
