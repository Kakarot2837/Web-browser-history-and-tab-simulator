#pragma once
#include <string>
#include <vector>
#include <optional>
#include <sstream>
#include <algorithm>
#include <fstream>
#include <chrono>
#include <iomanip>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>

namespace BrowserDS {

static constexpr size_t MAX_TREE_NODES = 2000;
static constexpr size_t MAX_TRIE_NODES = 15000;
static constexpr size_t MAX_URL_LEN = 512;
static constexpr size_t MAX_CLOSED_TABS = 25;
static constexpr size_t MAX_ACTIVE_TABS = 4;
static constexpr int RAM_SAVED_PER_SLEEPING_MB = 150;

inline std::string boundUrl(const std::string& url) {
    if (url.size() <= MAX_URL_LEN) return url;
    return url.substr(0, MAX_URL_LEN);
}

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

// Arena-backed HistoryNode (zero raw pointers, int32_t indices with -1 as null)
struct HistoryNode {
    int id;
    std::string url;
    std::string title;
    std::string timestamp;
    int parentId;
    int32_t parentIdx;
    std::vector<int32_t> childIndices;

    HistoryNode(int id = 0, const std::string& url = "", const std::string& title = "",
                const std::string& ts = "", int parentId = -1, int32_t parentIdx = -1)
        : id(id), url(boundUrl(url)), title(title), timestamp(ts), parentId(parentId), parentIdx(parentIdx) {}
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
    std::vector<HistoryNode> arena;
    std::unordered_map<int, int32_t> idToIdx;
    int nextId;
    int lastVisitedId;
    size_t flushedToDiskCount;
    std::unordered_map<int, int> lastForwardChild;

    bool isValidIdx(int32_t idx) const {
        return idx >= 0 && static_cast<size_t>(idx) < arena.size();
    }

    int32_t findIdxById(int id) const {
        auto it = idToIdx.find(id);
        if (it == idToIdx.end()) return -1;
        return isValidIdx(it->second) ? it->second : -1;
    }

    // Two-tier RAM-to-persistent storage compaction when arena hits MAX_TREE_NODES
    void flushOldestToPersistentTier(const std::string& archivePath = "data/history.csv") {
        if (arena.size() < MAX_TREE_NODES) return;

        // Protect root (idx 0) and active ancestor chain from flushing
        std::unordered_set<int> protectedIds;
        protectedIds.insert(0);
        int32_t curIdx = findIdxById(lastVisitedId);
        int guard = 0;
        while (isValidIdx(curIdx) && guard++ < static_cast<int>(MAX_TREE_NODES)) {
            protectedIds.insert(arena[curIdx].id);
            curIdx = arena[curIdx].parentIdx;
        }

        // Flush oldest 25% of non-protected nodes
        size_t targetFlush = MAX_TREE_NODES / 4;
        std::vector<HistoryNode> flushed;
        std::vector<HistoryNode> kept;
        kept.reserve(arena.size());

        for (size_t i = 0; i < arena.size(); ++i) {
            const auto& n = arena[i];
            if (n.id != 0 && protectedIds.find(n.id) == protectedIds.end() && flushed.size() < targetFlush) {
                flushed.push_back(n);
            } else {
                kept.push_back(n);
            }
        }

        if (flushed.empty()) return;

        // Append flushed cold nodes to persistent data/history.csv without duplicates
        std::unordered_set<int> existingIds;
        {
            std::ifstream chk(archivePath);
            std::string line;
            if (chk.is_open() && std::getline(chk, line)) {
                while (std::getline(chk, line)) {
                    size_t comma = line.find(',');
                    if (comma != std::string::npos) {
                        try { existingIds.insert(std::stoi(line.substr(0, comma))); } catch (...) {}
                    }
                }
            }
        }

        bool writeHeader = existingIds.empty();
        if (writeHeader) {
            std::ifstream chk2(archivePath);
            writeHeader = !chk2.good() || chk2.peek() == std::ifstream::traits_type::eof();
        }
        std::ofstream arch(archivePath, std::ios::app);
        if (arch.is_open()) {
            if (writeHeader) {
                arch << "id,url,title,timestamp,parentId\n";
            }
            for (const auto& n : flushed) {
                if (existingIds.find(n.id) != existingIds.end()) continue;
                std::string escTitle = n.title;
                for (size_t pos = 0; (pos = escTitle.find('"', pos)) != std::string::npos; pos += 2) {
                    escTitle.insert(pos, "\"");
                }
                arch << n.id << ",\"" << n.url << "\",\"" << escTitle << "\",\""
                     << n.timestamp << "\"," << n.parentId << "\n";
            }
            arch.close();
        }
        flushedToDiskCount += flushed.size();

        // Rebuild contiguous arena & re-link indices cleanly
        arena.clear();
        idToIdx.clear();
        for (auto& n : kept) {
            n.childIndices.clear();
            n.parentIdx = -1;
            int32_t newIdx = static_cast<int32_t>(arena.size());
            idToIdx[n.id] = newIdx;
            arena.push_back(std::move(n));
        }

        for (size_t i = 1; i < arena.size(); ++i) {
            int32_t pIdx = findIdxById(arena[i].parentId);
            if (!isValidIdx(pIdx)) {
                pIdx = 0;
                arena[i].parentId = 0;
            }
            arena[i].parentIdx = pIdx;
            arena[pIdx].childIndices.push_back(static_cast<int32_t>(i));
        }
    }

    std::vector<int32_t> getAncestorIndices(int targetId) const {
        std::vector<int32_t> chain;
        int32_t curIdx = findIdxById(targetId);
        std::unordered_set<int32_t> guard;
        while (isValidIdx(curIdx) && arena[curIdx].id > 0 && guard.find(curIdx) == guard.end()) {
            guard.insert(curIdx);
            chain.push_back(curIdx);
            curIdx = arena[curIdx].parentIdx;
        }
        std::reverse(chain.begin(), chain.end());
        return chain;
    }

public:
    HistoryTree() : nextId(1), lastVisitedId(0), flushedToDiskCount(0) {
        arena.reserve(256);
        arena.emplace_back(0, "about:blank", "Browser Session Start", getCurrentIsoTime(), -1, -1);
        idToIdx[0] = 0;
    }

    int addVisit(const std::string& url, const std::string& title, int parentId = -1) {
        if (arena.size() >= MAX_TREE_NODES) {
            flushOldestToPersistentTier("data/history.csv");
        }
        if (parentId < 0) {
            parentId = lastVisitedId;
        }
        int32_t parentIdx = findIdxById(parentId);
        if (!isValidIdx(parentIdx)) {
            parentIdx = 0;
            parentId = 0;
        }

        std::string ts = getCurrentIsoTime();
        int id = nextId++;
        int32_t newIdx = static_cast<int32_t>(arena.size());
        arena.emplace_back(id, boundUrl(url), title, ts, parentId, parentIdx);
        idToIdx[id] = newIdx;
        arena[parentIdx].childIndices.push_back(newIdx);
        lastForwardChild[parentId] = id;
        lastVisitedId = id;
        return id;
    }

    void setLastVisited(int id) {
        if (isValidIdx(findIdxById(id))) {
            lastVisitedId = id;
        }
    }

    int getLastVisitedId() const { return lastVisitedId; }
    size_t getArenaSize() const { return arena.size(); }
    size_t getFlushedCount() const { return flushedToDiskCount; }

    std::optional<HistoryNode> getNode(int id) const {
        int32_t idx = findIdxById(id);
        if (!isValidIdx(idx)) return std::nullopt;
        return arena[idx];
    }

    bool canGoBack() const {
        int32_t idx = findIdxById(lastVisitedId);
        return isValidIdx(idx) && arena[idx].id != 0 && arena[idx].parentId >= 0;
    }

    bool canGoForward() const {
        int32_t idx = findIdxById(lastVisitedId);
        return isValidIdx(idx) && !arena[idx].childIndices.empty();
    }

    std::optional<HistoryNode> goBack() {
        int32_t idx = findIdxById(lastVisitedId);
        if (!isValidIdx(idx) || arena[idx].id == 0) return std::nullopt;
        int32_t pIdx = arena[idx].parentIdx;
        if (!isValidIdx(pIdx)) pIdx = findIdxById(arena[idx].parentId);
        if (!isValidIdx(pIdx)) return std::nullopt;

        lastForwardChild[arena[pIdx].id] = arena[idx].id;
        lastVisitedId = arena[pIdx].id;
        return arena[pIdx];
    }

    std::optional<HistoryNode> goForward() {
        int32_t idx = findIdxById(lastVisitedId);
        if (!isValidIdx(idx) || arena[idx].childIndices.empty()) return std::nullopt;

        int32_t targetIdx = -1;
        auto it = lastForwardChild.find(arena[idx].id);
        if (it != lastForwardChild.end()) {
            for (int32_t cIdx : arena[idx].childIndices) {
                if (isValidIdx(cIdx) && arena[cIdx].id == it->second) {
                    targetIdx = cIdx;
                    break;
                }
            }
        }
        if (!isValidIdx(targetIdx)) {
            targetIdx = arena[idx].childIndices.back();
        }
        if (!isValidIdx(targetIdx)) return std::nullopt;

        lastVisitedId = arena[targetIdx].id;
        return arena[targetIdx];
    }

    std::optional<HistoryNode> jumpToNode(int nodeId) {
        int32_t idx = findIdxById(nodeId);
        if (!isValidIdx(idx)) return std::nullopt;

        auto chain = getAncestorIndices(nodeId);
        int prevId = 0;
        for (int32_t nIdx : chain) {
            if (isValidIdx(nIdx)) {
                lastForwardChild[prevId] = arena[nIdx].id;
                prevId = arena[nIdx].id;
            }
        }
        lastVisitedId = arena[idx].id;
        return arena[idx];
    }

    std::optional<HistoryNode> teleportToStart() {
        auto chain = getAncestorIndices(lastVisitedId);
        if (chain.empty()) {
            lastVisitedId = 0;
            return arena[0];
        }
        if (chain.size() == 1) {
            lastForwardChild[0] = arena[chain[0]].id;
            lastVisitedId = 0;
            return arena[0];
        }
        return jumpToNode(arena[chain.front()].id);
    }

    RabbitHoleStatus analyzeRabbitHole() const {
        RabbitHoleStatus status;
        status.depth = 0;
        status.isRabbitHole = false;
        status.startNodeId = 0;
        status.startUrl = "about:blank";
        status.startTitle = "Browser Session Start";
        status.isLoop = false;

        auto chain = getAncestorIndices(lastVisitedId);
        if (chain.empty()) return status;

        status.depth = static_cast<int>(chain.size());
        status.isRabbitHole = (status.depth >= 6);
        status.startNodeId = arena[chain.front()].id;
        status.startUrl = arena[chain.front()].url;
        status.startTitle = arena[chain.front()].title;

        std::vector<std::string> domains;
        domains.reserve(chain.size());
        for (int32_t idx : chain) {
            std::string d = extractDomain(arena[idx].url);
            domains.push_back(d);
            status.pathChain.push_back(d);
        }

        if (chain.size() >= 3) {
            const auto& currNode = arena[chain.back()];
            const std::string& currDom = domains.back();
            if (currDom != "about:blank" && currDom != "unknown") {
                for (int i = static_cast<int>(chain.size()) - 2; i >= 0; --i) {
                    bool sameDomainWithDetour = (domains[i] == currDom && i < static_cast<int>(chain.size()) - 2);
                    bool sameUrlWithDetour = (arena[chain[i]].url == currNode.url && i < static_cast<int>(chain.size()) - 2);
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

    // Iterative pre-order DFS using explicit std::vector stack (zero recursion)
    std::vector<std::pair<HistoryNode, int>> getDfsTraversal() const {
        std::vector<std::pair<HistoryNode, int>> order;
        if (arena.empty()) return order;

        struct Frame { int32_t idx; int depth; };
        std::vector<Frame> stack;
        stack.push_back({0, 0});

        while (!stack.empty()) {
            Frame f = stack.back();
            stack.pop_back();
            if (!isValidIdx(f.idx)) continue;

            const auto& node = arena[f.idx];
            if (node.id != 0) {
                order.push_back({node, f.depth});
            }
            for (int i = static_cast<int>(node.childIndices.size()) - 1; i >= 0; --i) {
                stack.push_back({node.childIndices[i], f.depth + 1});
            }
        }
        return order;
    }

    std::vector<HistoryNode> getAllVisits() const {
        std::vector<HistoryNode> list;
        auto dfs = getDfsTraversal();
        list.reserve(dfs.size());
        for (const auto& p : dfs) {
            list.push_back(p.first);
        }
        return list;
    }

    int getNodeCount() const {
        return static_cast<int>(arena.size() > 0 ? arena.size() - 1 : 0);
    }

    void clear() {
        arena.clear();
        idToIdx.clear();
        lastForwardChild.clear();
        arena.emplace_back(0, "about:blank", "Browser Session Start", getCurrentIsoTime(), -1, -1);
        idToIdx[0] = 0;
        nextId = 1;
        lastVisitedId = 0;
    }

    void rebuildFromRecords(const std::vector<HistoryNode>& records, int restoredLastVisitedId) {
        clear();
        int maxId = 0;
        size_t startIdx = (records.size() > MAX_TREE_NODES - 1) ? (records.size() - (MAX_TREE_NODES - 1)) : 0;
        if (startIdx > 0) flushedToDiskCount += startIdx;

        for (size_t i = startIdx; i < records.size(); ++i) {
            const auto& r = records[i];
            if (r.id <= 0) continue;
            if (r.id > maxId) maxId = r.id;
            int32_t parentIdx = findIdxById(r.parentId);
            if (!isValidIdx(parentIdx)) parentIdx = 0;
            int actualParentId = arena[parentIdx].id;

            int32_t newIdx = static_cast<int32_t>(arena.size());
            arena.emplace_back(r.id, boundUrl(r.url), r.title, r.timestamp, actualParentId, parentIdx);
            idToIdx[r.id] = newIdx;
            arena[parentIdx].childIndices.push_back(newIdx);
            lastForwardChild[actualParentId] = r.id;
            lastVisitedId = r.id;
        }
        nextId = maxId + 1;
        if (restoredLastVisitedId >= 0 && isValidIdx(findIdxById(restoredLastVisitedId))) {
            jumpToNode(restoredLastVisitedId);
        }
    }

    static std::string nodeSingleJson(const HistoryNode& node) {
        std::ostringstream ss;
        ss << "{"
           << "\"id\":" << node.id << ","
           << "\"url\":\"" << escapeJson(node.url) << "\","
           << "\"title\":\"" << escapeJson(node.title) << "\","
           << "\"timestamp\":\"" << escapeJson(node.timestamp) << "\","
           << "\"parentId\":" << node.parentId << ","
           << "\"children\":[]"
           << "}";
        return ss.str();
    }

    // Iterative JSON serializer using explicit std::vector stack (zero recursion)
    std::string toTreeJson() const {
        if (arena.empty()) return "{}";
        struct JsonFrame { int32_t idx; size_t childCursor; bool opened; };
        std::vector<JsonFrame> stack;
        stack.push_back({0, 0, false});
        std::ostringstream ss;

        while (!stack.empty()) {
            JsonFrame& top = stack.back();
            if (!isValidIdx(top.idx)) {
                stack.pop_back();
                continue;
            }
            const auto& node = arena[top.idx];
            if (!top.opened) {
                top.opened = true;
                ss << "{"
                   << "\"id\":" << node.id << ","
                   << "\"url\":\"" << escapeJson(node.url) << "\","
                   << "\"title\":\"" << escapeJson(node.title) << "\","
                   << "\"timestamp\":\"" << escapeJson(node.timestamp) << "\","
                   << "\"parentId\":" << node.parentId << ","
                   << "\"children\":[";
            }
            if (top.childCursor < node.childIndices.size()) {
                if (top.childCursor > 0) ss << ",";
                int32_t cIdx = node.childIndices[top.childCursor++];
                stack.push_back({cIdx, 0, false});
            } else {
                ss << "]}";
                stack.pop_back();
            }
        }
        return ss.str();
    }

    std::string toDfsJson() const {
        auto traversal = getDfsTraversal();
        std::ostringstream ss;
        ss << "[";
        for (size_t i = 0; i < traversal.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& node = traversal[i].first;
            int depth = traversal[i].second;
            ss << "{"
               << "\"id\":" << node.id << ","
               << "\"url\":\"" << escapeJson(node.url) << "\","
               << "\"title\":\"" << escapeJson(node.title) << "\","
               << "\"timestamp\":\"" << escapeJson(node.timestamp) << "\","
               << "\"parentId\":" << node.parentId << ","
               << "\"depth\":" << depth << ","
               << "\"dfsIndex\":" << i
               << "}";
        }
        ss << "]";
        return ss.str();
    }

    // CSV Persistence: data/history.csv (preserves flushed cold rows + active RAM arena)
    void saveToCsv(const std::string& filepath) const {
        std::vector<HistoryNode> coldRows;
        if (flushedToDiskCount > 0) {
            std::ifstream in(filepath);
            std::string line;
            if (in.is_open() && std::getline(in, line)) {
                while (std::getline(in, line)) {
                    while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                    if (line.empty()) continue;
                    std::vector<std::string> cols;
                    bool inQuotes = false;
                    std::string cur;
                    for (char c : line) {
                        if (c == '"') inQuotes = !inQuotes;
                        else if (c == ',' && !inQuotes) { cols.push_back(cur); cur.clear(); }
                        else cur.push_back(c);
                    }
                    cols.push_back(cur);
                    if (cols.size() >= 5) {
                        try {
                            int id = std::stoi(cols[0]);
                            if (idToIdx.find(id) == idToIdx.end()) {
                                int parentId = std::stoi(cols[4]);
                                coldRows.emplace_back(id, boundUrl(cols[1]), cols[2], cols[3], parentId, -1);
                            }
                        } catch (...) {}
                    }
                }
            }
        }

        std::ofstream file(filepath);
        if (!file.is_open()) return;
        file << "id,url,title,timestamp,parentId\n";
        auto writeRow = [&file](const HistoryNode& node) {
            std::string escTitle = node.title;
            for (size_t pos = 0; (pos = escTitle.find('"', pos)) != std::string::npos; pos += 2) {
                escTitle.insert(pos, "\"");
            }
            file << node.id << ",\""
                 << node.url << "\",\""
                 << escTitle << "\",\""
                 << node.timestamp << "\","
                 << node.parentId << "\n";
        };
        for (const auto& cold : coldRows) {
            writeRow(cold);
        }
        auto all = getAllVisits();
        for (const auto& node : all) {
            writeRow(node);
        }
        file.close();
    }

    // Lazy reload up to `maxToLoad` cold entries from data/history.csv into RAM on demand
    int lazyReloadColdEntries(const std::string& filepath = "data/history.csv", int maxToLoad = 50) {
        std::ifstream file(filepath);
        if (!file.is_open()) return 0;
        std::string line;
        if (!std::getline(file, line)) return 0;

        std::vector<HistoryNode> coldCandidates;
        while (std::getline(file, line)) {
            while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
            if (line.empty()) continue;
            std::vector<std::string> cols;
            bool inQuotes = false;
            std::string cur;
            for (char c : line) {
                if (c == '"') inQuotes = !inQuotes;
                else if (c == ',' && !inQuotes) { cols.push_back(cur); cur.clear(); }
                else cur.push_back(c);
            }
            cols.push_back(cur);
            if (cols.size() >= 5) {
                try {
                    int id = std::stoi(cols[0]);
                    if (id > 0 && idToIdx.find(id) == idToIdx.end()) {
                        int parentId = std::stoi(cols[4]);
                        coldCandidates.emplace_back(id, boundUrl(cols[1]), cols[2], cols[3], parentId, -1);
                    }
                } catch (...) {}
            }
        }
        file.close();

        if (coldCandidates.empty()) return 0;
        size_t take = std::min(coldCandidates.size(), static_cast<size_t>(maxToLoad > 0 ? maxToLoad : 50));
        size_t start = coldCandidates.size() - take;
        int loaded = 0;
        for (size_t i = start; i < coldCandidates.size(); ++i) {
            if (arena.size() >= MAX_TREE_NODES) {
                flushOldestToPersistentTier(filepath);
            }
            const auto& r = coldCandidates[i];
            int32_t parentIdx = findIdxById(r.parentId);
            if (!isValidIdx(parentIdx)) parentIdx = 0;
            int actualParentId = arena[parentIdx].id;
            int32_t newIdx = static_cast<int32_t>(arena.size());
            arena.emplace_back(r.id, boundUrl(r.url), r.title, r.timestamp, actualParentId, parentIdx);
            idToIdx[r.id] = newIdx;
            arena[parentIdx].childIndices.push_back(newIdx);
            if (r.id >= nextId) nextId = r.id + 1;
            if (flushedToDiskCount > 0) flushedToDiskCount--;
            loaded++;
        }
        return loaded;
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
                    rows.emplace_back(id, boundUrl(cols[1]), cols[2], cols[3], parentId, -1);
                } catch (...) {}
            }
        }
        file.close();

        if (rows.empty()) return;
        rebuildFromRecords(rows, rows.back().id);
    }
};

} // namespace BrowserDS
