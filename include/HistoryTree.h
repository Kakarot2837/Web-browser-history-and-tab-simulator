#pragma once
#include <string>
#include <vector>
#include <memory>
#include <sstream>
#include <algorithm>
#include <fstream>
#include <chrono>
#include <iomanip>
#include <unordered_map>
#include <unordered_set>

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

inline long long getCurrentEpochMs() {
    return std::chrono::duration_cast<std::chrono::milliseconds>(
        std::chrono::system_clock::now().time_since_epoch()
    ).count();
}

inline std::string extractDomain(const std::string& url) {
    if (url.empty()) return "unknown";
    if (url == "about:blank") return "about:blank";
    std::string clean = url;
    size_t proto = clean.find("://");
    if (proto != std::string::npos) {
        clean = clean.substr(proto + 3);
    }
    size_t slash = clean.find('/');
    if (slash != std::string::npos) {
        clean = clean.substr(0, slash);
    }
    size_t query = clean.find('?');
    if (query != std::string::npos) {
        clean = clean.substr(0, query);
    }
    size_t colon = clean.find(':');
    if (colon != std::string::npos) {
        clean = clean.substr(0, colon);
    }
    if (clean.rfind("www.", 0) == 0) {
        clean = clean.substr(4);
    }
    std::transform(clean.begin(), clean.end(), clean.begin(), ::tolower);
    return clean.empty() ? "local" : clean;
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

struct RabbitHoleStatus {
    int depth;
    bool isRabbitHole;
    int startNodeId;
    std::string startUrl;
    std::string startTitle;
    bool isLoop;
    std::string loopDomain;
    std::vector<std::string> loopChain;
    std::vector<std::string> pathChain;

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"depth\":" << depth << ","
           << "\"isRabbitHole\":" << (isRabbitHole ? "true" : "false") << ","
           << "\"startNodeId\":" << startNodeId << ","
           << "\"startUrl\":\"" << escapeJson(startUrl) << "\","
           << "\"startTitle\":\"" << escapeJson(startTitle) << "\","
           << "\"isLoop\":" << (isLoop ? "true" : "false") << ","
           << "\"loopDomain\":\"" << escapeJson(loopDomain) << "\","
           << "\"loopChain\":[";
        for (size_t i = 0; i < loopChain.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "\"" << escapeJson(loopChain[i]) << "\"";
        }
        ss << "],\"pathChain\":[";
        for (size_t i = 0; i < pathChain.size(); ++i) {
            if (i > 0) ss << ",";
            ss << "\"" << escapeJson(pathChain[i]) << "\"";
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
    std::unordered_map<int, int> lastForwardChild;

    std::shared_ptr<HistoryNode> findNodeRecursive(std::shared_ptr<HistoryNode> current, int id) const {
        if (!current) return nullptr;
        if (current->id == id) return current;
        for (const auto& child : current->children) {
            auto res = findNodeRecursive(child, id);
            if (res) return res;
        }
        return nullptr;
    }

    void dfsHelper(std::shared_ptr<HistoryNode> node, int depth, std::vector<std::pair<std::shared_ptr<HistoryNode>, int>>& order) const {
        if (!node) return;
        if (node->id != 0) {
            order.push_back({node, depth});
        }
        for (const auto& child : node->children) {
            dfsHelper(child, depth + 1, order);
        }
    }

    void flattenRecursive(std::shared_ptr<HistoryNode> node, std::vector<std::shared_ptr<HistoryNode>>& list) const {
        if (!node) return;
        if (node->id != 0) {
            list.push_back(node);
        }
        for (const auto& child : node->children) {
            flattenRecursive(child, list);
        }
    }

    std::vector<std::shared_ptr<HistoryNode>> getAncestorChain(int targetId) const {
        std::vector<std::shared_ptr<HistoryNode>> chain;
        int curId = targetId;
        std::unordered_set<int> guard;
        while (curId > 0 && guard.find(curId) == guard.end()) {
            guard.insert(curId);
            auto node = findNodeRecursive(root, curId);
            if (!node) break;
            chain.push_back(node);
            curId = node->parentId;
        }
        std::reverse(chain.begin(), chain.end());
        return chain;
    }

public:
    HistoryTree() : nextId(1), lastVisitedId(0) {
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
        lastForwardChild[parentId] = id;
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

    std::shared_ptr<HistoryNode> getNode(int id) const {
        return findNodeRecursive(root, id);
    }

    bool canGoBack() const {
        auto curr = findNodeRecursive(root, lastVisitedId);
        return curr && curr->id != 0 && curr->parentId >= 0;
    }

    bool canGoForward() const {
        auto curr = findNodeRecursive(root, lastVisitedId);
        return curr && !curr->children.empty();
    }

    std::shared_ptr<HistoryNode> goBack() {
        auto curr = findNodeRecursive(root, lastVisitedId);
        if (!curr || curr->id == 0 || curr->parentId < 0) return nullptr;
        auto parent = findNodeRecursive(root, curr->parentId);
        if (!parent) return nullptr;
        lastForwardChild[parent->id] = curr->id;
        lastVisitedId = parent->id;
        return parent;
    }

    std::shared_ptr<HistoryNode> goForward() {
        auto curr = findNodeRecursive(root, lastVisitedId);
        if (!curr || curr->children.empty()) return nullptr;

        std::shared_ptr<HistoryNode> target = nullptr;
        auto it = lastForwardChild.find(curr->id);
        if (it != lastForwardChild.end()) {
            for (const auto& child : curr->children) {
                if (child->id == it->second) {
                    target = child;
                    break;
                }
            }
        }
        if (!target) {
            target = curr->children.back();
        }
        lastVisitedId = target->id;
        return target;
    }

    std::shared_ptr<HistoryNode> jumpToNode(int nodeId) {
        auto target = findNodeRecursive(root, nodeId);
        if (!target) return nullptr;

        auto chain = getAncestorChain(nodeId);
        int prevId = 0;
        for (const auto& n : chain) {
            lastForwardChild[prevId] = n->id;
            prevId = n->id;
        }
        lastVisitedId = target->id;
        return target;
    }

    std::shared_ptr<HistoryNode> teleportToStart() {
        auto chain = getAncestorChain(lastVisitedId);
        if (chain.empty()) {
            lastVisitedId = 0;
            return root;
        }
        // If already at the branch root (depth 1 / chain size 1), jump to root 0 (depth 0)
        if (chain.size() == 1) {
            lastForwardChild[0] = chain[0]->id;
            lastVisitedId = 0;
            return root;
        }
        auto startNode = chain.front();
        return jumpToNode(startNode->id);
    }

    RabbitHoleStatus analyzeRabbitHole() const {
        RabbitHoleStatus status;
        status.depth = 0;
        status.isRabbitHole = false;
        status.startNodeId = 0;
        status.startUrl = "about:blank";
        status.startTitle = "Browser Session Start";
        status.isLoop = false;

        auto chain = getAncestorChain(lastVisitedId);
        if (chain.empty()) return status;

        status.depth = static_cast<int>(chain.size());
        status.isRabbitHole = (status.depth >= 6);
        status.startNodeId = chain.front()->id;
        status.startUrl = chain.front()->url;
        status.startTitle = chain.front()->title;

        std::vector<std::string> domains;
        for (const auto& n : chain) {
            std::string d = extractDomain(n->url);
            domains.push_back(d);
            status.pathChain.push_back(d);
        }

        // DFS Path Cycle / Loop Detection on current root-to-active path
        // Detect if current URL or domain repeats an earlier ancestor with a transition in between (A -> B -> ... -> A)
        if (chain.size() >= 3) {
            const auto& currNode = chain.back();
            const std::string& currDom = domains.back();
            if (currDom != "about:blank" && currDom != "unknown") {
                for (int i = static_cast<int>(chain.size()) - 2; i >= 0; --i) {
                    bool sameDomainWithDetour = (domains[i] == currDom && i < static_cast<int>(chain.size()) - 2);
                    bool sameUrlWithDetour = (chain[i]->url == currNode->url && i < static_cast<int>(chain.size()) - 2);
                    if (sameDomainWithDetour || sameUrlWithDetour) {
                        status.isLoop = true;
                        status.loopDomain = currDom;
                        for (size_t k = static_cast<size_t>(i); k < domains.size(); ++k) {
                            status.loopChain.push_back(domains[k]);
                        }
                        break;
                    }
                }
            }
        }

        return status;
    }

    std::vector<std::pair<std::shared_ptr<HistoryNode>, int>> getDfsTraversal() const {
        std::vector<std::pair<std::shared_ptr<HistoryNode>, int>> order;
        dfsHelper(root, 0, order);
        return order;
    }

    std::vector<std::shared_ptr<HistoryNode>> getAllVisits() const {
        std::vector<std::shared_ptr<HistoryNode>> list;
        flattenRecursive(root, list);
        return list;
    }

    int getNodeCount() const {
        return static_cast<int>(getAllVisits().size());
    }

    void clear() {
        root = std::make_shared<HistoryNode>(0, "about:blank", "Browser Session Start", getCurrentIsoTime(), -1);
        nextId = 1;
        lastVisitedId = 0;
        lastForwardChild.clear();
    }

    void rebuildFromRecords(const std::vector<HistoryNode>& records, int restoredLastVisitedId) {
        clear();
        int maxId = 0;
        for (const auto& r : records) {
            if (r.id <= 0) continue;
            if (r.id > maxId) maxId = r.id;
            auto parentNode = findNodeRecursive(root, r.parentId);
            if (!parentNode) parentNode = root;
            int actualParentId = parentNode->id;
            auto newNode = std::make_shared<HistoryNode>(r.id, r.url, r.title, r.timestamp, actualParentId);
            parentNode->children.push_back(newNode);
            lastForwardChild[actualParentId] = r.id;
            lastVisitedId = r.id;
        }
        nextId = maxId + 1;
        if (restoredLastVisitedId >= 0 && findNodeRecursive(root, restoredLastVisitedId)) {
            jumpToNode(restoredLastVisitedId);
        }
    }

    std::string toTreeJson() const {
        return root ? root->toJson() : "{}";
    }

    std::string toDfsJson() const {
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
    void saveToCsv(const std::string& filepath) const {
        std::ofstream file(filepath);
        if (!file.is_open()) return;
        file << "id,url,title,timestamp,parentId\n";
        auto all = getAllVisits();
        for (const auto& node : all) {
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
        if (!std::getline(file, line)) return;

        std::vector<HistoryNode> rows;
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
                    int id = std::stoi(cols[0]);
                    int parentId = std::stoi(cols[4]);
                    rows.emplace_back(id, cols[1], cols[2], cols[3], parentId);
                } catch (...) {}
            }
        }
        file.close();

        if (rows.empty()) return;
        rebuildFromRecords(rows, rows.back().id);
    }
};

} // namespace BrowserDS
