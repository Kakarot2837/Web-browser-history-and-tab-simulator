#pragma once
#include <string>
#include <vector>
#include <memory>
#include <sstream>
#include <algorithm>
#include <fstream>
#include <chrono>
#include <iomanip>

namespace BrowserDS {

inline std::string escapeJson(const std::string& s) {
    std::ostringstream o;
    for (char c : s) {
        switch (c) {
            case '"': o << "\\\""; break;
            case '\\': o << "\\\\"; break;
            case '\b': o << "\\b"; break;
            case '\f': o << "\\f"; break;
            case '\n': o << "\\n"; break;
            case '\r': o << "\\r"; break;
            case '\t': o << "\\t"; break;
            default:
                if (static_cast<unsigned char>(c) < 32) {
                    o << "\\u" << std::hex << std::setw(4) << std::setfill('0') << static_cast<int>(c);
                } else {
                    o << c;
                }
        }
    }
    return o.str();
}

inline std::string getCurrentIsoTime() {
    auto now = std::chrono::system_clock::now();
    std::time_t in_time_t = std::chrono::system_clock::to_time_t(now);
    std::stringstream ss;
    ss << std::put_time(std::localtime(&in_time_t), "%Y-%m-%d %H:%M:%S");
    return ss.str();
}

struct HistoryNode {
    int id;
    std::string url;
    std::string title;
    std::string timestamp;
    int parentId;
    std::vector<std::shared_ptr<HistoryNode>> children;

    HistoryNode(int id, const std::string& url, const std::string& title, const std::string& ts, int parentId = -1)
        : id(id), url(url), title(title), timestamp(ts), parentId(parentId) {}

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"id\":" << id << ","
           << "\"url\":\"" << escapeJson(url) << "\","
           << "\"title\":\"" << escapeJson(title) << "\","
           << "\"timestamp\":\"" << escapeJson(timestamp) << "\","
           << "\"parentId\":" << parentId << ","
           << "\"children\":[";
        for (size_t i = 0; i < children.size(); ++i) {
            if (i > 0) ss << ",";
            ss << children[i]->toJson();
        }
        ss << "]}";
        return ss.str();
    }
};

class HistoryTree {
private:
    std::shared_ptr<HistoryNode> root;
    int nextId;
    int lastVisitedId;

    std::shared_ptr<HistoryNode> findNodeRecursive(std::shared_ptr<HistoryNode> current, int id) {
        if (!current) return nullptr;
        if (current->id == id) return current;
        for (auto& child : current->children) {
            auto res = findNodeRecursive(child, id);
            if (res) return res;
        }
        return nullptr;
    }

    void dfsHelper(std::shared_ptr<HistoryNode> node, int depth, std::vector<std::pair<std::shared_ptr<HistoryNode>, int>>& order) {
        if (!node) return;
        if (node->id != 0) { // Don't include dummy root in output traversal if desired, or include it
            order.push_back({node, depth});
        }
        for (auto& child : node->children) {
            dfsHelper(child, depth + 1, order);
        }
    }

    void flattenRecursive(std::shared_ptr<HistoryNode> node, std::vector<std::shared_ptr<HistoryNode>>& list) {
        if (!node) return;
        if (node->id != 0) {
            list.push_back(node);
        }
        for (auto& child : node->children) {
            flattenRecursive(child, list);
        }
    }

public:
    HistoryTree() : nextId(1), lastVisitedId(0) {
        // Root node ID = 0 (Start of browsing session)
        root = std::make_shared<HistoryNode>(0, "about:blank", "Browser Session Start", getCurrentIsoTime(), -1);
    }

    int addVisit(const std::string& url, const std::string& title, int parentId = -1) {
        if (parentId < 0) {
            parentId = lastVisitedId;
        }
        auto parentNode = findNodeRecursive(root, parentId);
        if (!parentNode) {
            parentNode = root;
            parentId = 0;
        }

        std::string ts = getCurrentIsoTime();
        int id = nextId++;
        auto newNode = std::make_shared<HistoryNode>(id, url, title, ts, parentId);
        parentNode->children.push_back(newNode);
        lastVisitedId = id;
        return id;
    }

    void setLastVisited(int id) {
        if (findNodeRecursive(root, id)) {
            lastVisitedId = id;
        }
    }

    int getLastVisitedId() const {
        return lastVisitedId;
    }

    std::vector<std::pair<std::shared_ptr<HistoryNode>, int>> getDfsTraversal() {
        std::vector<std::pair<std::shared_ptr<HistoryNode>, int>> order;
        dfsHelper(root, 0, order);
        return order;
    }

    std::vector<std::shared_ptr<HistoryNode>> getAllVisits() {
        std::vector<std::shared_ptr<HistoryNode>> list;
        flattenRecursive(root, list);
        return list;
    }

    void clear() {
        root = std::make_shared<HistoryNode>(0, "about:blank", "Browser Session Start", getCurrentIsoTime(), -1);
        nextId = 1;
        lastVisitedId = 0;
    }

    std::string toTreeJson() const {
        return root ? root->toJson() : "{}";
    }

    std::string toDfsJson() {
        auto traversal = getDfsTraversal();
        std::ostringstream ss;
        ss << "[";
        for (size_t i = 0; i < traversal.size(); ++i) {
            if (i > 0) ss << ",";
            auto node = traversal[i].first;
            int depth = traversal[i].second;
            ss << "{"
               << "\"id\":" << node->id << ","
               << "\"url\":\"" << escapeJson(node->url) << "\","
               << "\"title\":\"" << escapeJson(node->title) << "\","
               << "\"timestamp\":\"" << escapeJson(node->timestamp) << "\","
               << "\"parentId\":" << node->parentId << ","
               << "\"depth\":" << depth << ","
               << "\"dfsIndex\":" << i
               << "}";
        }
        ss << "]";
        return ss.str();
    }

    // CSV Persistence: data/history.csv
    void saveToCsv(const std::string& filepath) {
        std::ofstream file(filepath);
        if (!file.is_open()) return;
        file << "id,url,title,timestamp,parentId\n";
        auto all = getAllVisits();
        for (auto& node : all) {
            // Simple CSV escaping for commas/quotes
            std::string escTitle = node->title;
            for (size_t pos = 0; (pos = escTitle.find('"', pos)) != std::string::npos; pos += 2) {
                escTitle.insert(pos, "\"");
            }
            file << node->id << ",\""
                 << node->url << "\",\""
                 << escTitle << "\",\""
                 << node->timestamp << "\","
                 << node->parentId << "\n";
        }
        file.close();
    }

    void loadFromCsv(const std::string& filepath) {
        std::ifstream file(filepath);
        if (!file.is_open()) return;

        std::string line;
        // Skip header
        if (!std::getline(file, line)) return;

        struct Row {
            int id;
            std::string url;
            std::string title;
            std::string timestamp;
            int parentId;
        };
        std::vector<Row> rows;

        while (std::getline(file, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) {
                line.pop_back();
            }
            if (line.empty()) continue;
            std::vector<std::string> cols;
            bool inQuotes = false;
            std::string cur;
            for (char c : line) {
                if (c == '"') {
                    inQuotes = !inQuotes;
                } else if (c == ',' && !inQuotes) {
                    cols.push_back(cur);
                    cur.clear();
                } else {
                    cur.push_back(c);
                }
            }
            cols.push_back(cur);

            if (cols.size() >= 5) {
                try {
                    Row r;
                    r.id = std::stoi(cols[0]);
                    r.url = cols[1];
                    r.title = cols[2];
                    r.timestamp = cols[3];
                    r.parentId = std::stoi(cols[4]);
                    rows.push_back(r);
                } catch (...) {}
            }
        }
        file.close();

        if (rows.empty()) return;

        // Reconstruct tree
        clear();
        int maxId = 0;
        for (const auto& r : rows) {
            if (r.id > maxId) maxId = r.id;
            auto parentNode = findNodeRecursive(root, r.parentId);
            if (!parentNode) parentNode = root;
            auto newNode = std::make_shared<HistoryNode>(r.id, r.url, r.title, r.timestamp, r.parentId);
            parentNode->children.push_back(newNode);
            lastVisitedId = r.id;
        }
        nextId = maxId + 1;
    }
};

} // namespace BrowserDS
