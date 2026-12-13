#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <queue>
#include <memory>
#include <sstream>
#include <algorithm>
#include "HistoryTree.h"

namespace BrowserDS {

// -------------------------------------------------------------
// 1. ARENA TRIE FOR URL AUTOCOMPLETE (ZERO RAW POINTERS)
// -------------------------------------------------------------
struct AutocompleteSuggestion {
    std::string text;
    std::string url;
    std::string title;
    int frequency;
};

struct TrieNode {
    char character;
    bool isEndOfWord;
    int frequency;
    std::string fullUrl;
    std::string title;
    std::unordered_map<char, int32_t> children;

    TrieNode(char c = '\0') : character(c), isEndOfWord(false), frequency(0) {}
};

class Trie {
private:
    std::vector<TrieNode> arena;
    size_t totalWords;

    bool isValidIdx(int32_t idx) const {
        return idx >= 0 && static_cast<size_t>(idx) < arena.size();
    }

    // Iterative DFS collection using explicit std::vector stack
    void collectSuggestions(int32_t startIdx, const std::string& startPrefix,
                            std::vector<AutocompleteSuggestion>& results, size_t limit) const {
        if (!isValidIdx(startIdx)) return;
        struct Frame { int32_t idx; std::string prefix; };
        std::vector<Frame> stack;
        stack.push_back({startIdx, startPrefix});

        while (!stack.empty()) {
            Frame f = std::move(stack.back());
            stack.pop_back();
            if (!isValidIdx(f.idx)) continue;

            const auto& node = arena[f.idx];
            if (node.isEndOfWord) {
                results.push_back({f.prefix, node.fullUrl, node.title, node.frequency});
                if (results.size() >= limit * 4) return;
            }
            for (const auto& pair : node.children) {
                stack.push_back({pair.second, f.prefix + pair.first});
            }
        }
    }

    // Iterative JSON serializer using explicit std::vector stack
    void dumpNodeJson(int32_t rootIdx, std::ostringstream& ss, int maxDepth = 4) const {
        if (!isValidIdx(rootIdx)) {
            ss << "{}";
            return;
        }
        struct Frame {
            int32_t idx;
            std::string prefix;
            int depth;
            size_t childCursor;
            bool opened;
            std::vector<std::pair<char, int32_t>> childList;
        };
        std::vector<Frame> stack;
        stack.push_back({rootIdx, "", 0, 0, false, {}});

        while (!stack.empty()) {
            Frame& top = stack.back();
            if (!isValidIdx(top.idx)) {
                stack.pop_back();
                continue;
            }
            const auto& node = arena[top.idx];
            if (!top.opened) {
                top.opened = true;
                if (top.depth < maxDepth) {
                    top.childList.reserve(node.children.size());
                    for (const auto& pair : node.children) {
                        top.childList.push_back(pair);
                    }
                }
                ss << "{"
                   << "\"char\":\"" << (node.character == '\0' ? "ROOT" : std::string(1, node.character)) << "\","
                   << "\"prefix\":\"" << escapeJson(top.prefix) << "\","
                   << "\"isEnd\":" << (node.isEndOfWord ? "true" : "false") << ","
                   << "\"freq\":" << node.frequency << ","
                   << "\"children\":[";
            }
            if (top.childCursor < top.childList.size()) {
                if (top.childCursor > 0) ss << ",";
                auto p = top.childList[top.childCursor++];
                std::string nextPrefix = top.prefix + p.first;
                int nextDepth = top.depth + 1;
                stack.push_back({p.second, std::move(nextPrefix), nextDepth, 0, false, {}});
            } else {
                ss << "]}";
                stack.pop_back();
            }
        }
    }

public:
    Trie() : totalWords(0) {
        arena.reserve(1024);
        arena.emplace_back('\0'); // index 0 = ROOT
    }

    void clear() {
        arena.clear();
        arena.emplace_back('\0');
        totalWords = 0;
    }

    void insert(const std::string& text, const std::string& url = "", const std::string& title = "", int freq = 1) {
        if (text.empty()) return;
        std::string boundedText = boundUrl(text);
        std::string boundedUrl = boundUrl(url.empty() ? boundedText : url);
        std::string lowerText = boundedText;
        std::transform(lowerText.begin(), lowerText.end(), lowerText.begin(), ::tolower);

        int32_t curr = 0;
        for (char c : lowerText) {
            if (!isValidIdx(curr)) return;
            auto it = arena[curr].children.find(c);
            if (it == arena[curr].children.end()) {
                if (arena.size() >= MAX_TRIE_NODES) return; // Bounded RAM limit
                int32_t newIdx = static_cast<int32_t>(arena.size());
                arena.emplace_back(c);
                arena[curr].children[c] = newIdx;
                curr = newIdx;
            } else {
                curr = it->second;
            }
        }

        if (!isValidIdx(curr)) return;
        if (!arena[curr].isEndOfWord) {
            arena[curr].isEndOfWord = true;
            totalWords++;
        }
        arena[curr].frequency += freq;
        arena[curr].fullUrl = boundedUrl;
        arena[curr].title = title.empty() ? boundedText : title;
    }

    std::vector<AutocompleteSuggestion> searchPrefix(const std::string& prefix, size_t limit = 6) const {
        if (prefix.empty()) return {};
        std::string lowerPrefix = boundUrl(prefix);
        std::transform(lowerPrefix.begin(), lowerPrefix.end(), lowerPrefix.begin(), ::tolower);

        int32_t curr = 0;
        for (char c : lowerPrefix) {
            if (!isValidIdx(curr)) return {};
            auto it = arena[curr].children.find(c);
            if (it == arena[curr].children.end()) {
                return {};
            }
            curr = it->second;
        }

        std::vector<AutocompleteSuggestion> results;
        collectSuggestions(curr, lowerPrefix, results, limit);

        std::sort(results.begin(), results.end(), [](const AutocompleteSuggestion& a, const AutocompleteSuggestion& b) {
            return a.frequency > b.frequency;
        });

        if (results.size() > limit) {
            results.resize(limit);
        }
        return results;
    }

    size_t size() const { return totalWords; }
    size_t nodeCount() const { return arena.size(); }

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"totalWords\":" << totalWords << ","
           << "\"arenaNodes\":" << arena.size() << ","
           << "\"maxNodes\":" << MAX_TRIE_NODES << ","
           << "\"tree\":";
        dumpNodeJson(0, ss, 4);
        ss << "}";
        return ss.str();
    }
};

// -------------------------------------------------------------
// 2. FCFS DOWNLOAD QUEUE
// -------------------------------------------------------------
struct DownloadItem {
    int id;
    std::string filename;
    std::string url;
    size_t totalBytes;
    size_t downloadedBytes;
    std::string status; // "Queued", "Downloading", "Completed", "Cancelled", "Quarantined"
    std::string riskReason;
    std::string sha256;
    double progressPercent;
    double speedKBps;
    std::string addedAt;
    std::string completedAt;

    DownloadItem(int id, const std::string& fn, const std::string& u, size_t total)
        : id(id), filename(fn), url(u), totalBytes(total), downloadedBytes(0),
          status("Queued"), riskReason(""), sha256(""), progressPercent(0.0), speedKBps(0.0),
          addedAt(getCurrentIsoTime()), completedAt("") {}
};

class DownloadQueue {
private:
    std::vector<DownloadItem> items; // Storage for all items (FCFS ordering)
    int nextDownloadId;
    int activeIndex; // Index of currently running download (-1 if idle)

    static std::string getDangerousExtension(const std::string& filename) {
        std::string lower = filename;
        std::transform(lower.begin(), lower.end(), lower.begin(), ::tolower);
        // Strip query string if any
        size_t q = lower.find('?');
        if (q != std::string::npos) lower = lower.substr(0, q);

        static const std::vector<std::string> dangerous = {".exe", ".bat", ".ps1", ".vbs", ".com"};
        for (const auto& ext : dangerous) {
            if (lower.size() >= ext.size() &&
                lower.compare(lower.size() - ext.size(), ext.size(), ext) == 0) {
                return ext;
            }
        }
        return "";
    }

    void startNextQueued() {
        activeIndex = -1;
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].status == "Queued") {
                items[i].status = "Downloading";
                activeIndex = static_cast<int>(i);
                break;
            }
        }
    }

public:
    DownloadQueue() : nextDownloadId(1), activeIndex(-1) {}

    int enqueue(const std::string& filename, const std::string& url, size_t totalBytes = 10485760) { // default 10MB
        int id = nextDownloadId++;
        DownloadItem item(id, filename, url, totalBytes);

        std::string ext = getDangerousExtension(filename);
        if (!ext.empty()) {
            item.status = "Quarantined";
            item.riskReason = "Executable script/binary (" + ext + ") blocked by Download Protection";
            items.push_back(item);
            return id;
        }

        items.push_back(item);
        if (activeIndex == -1) {
            startNextQueued();
        }
        return id;
    }

    int enqueueScanned(const std::string& filename, const std::string& url, size_t totalBytes,
                       bool isQuarantined, const std::string& riskReason, const std::string& sha256) {
        int id = nextDownloadId++;
        DownloadItem item(id, filename, url, totalBytes);
        item.sha256 = sha256;

        if (isQuarantined) {
            item.status = "Quarantined";
            item.riskReason = riskReason;
            items.push_back(item);
            return id;
        }

        items.push_back(item);
        if (activeIndex == -1) {
            startNextQueued();
        }
        return id;
    }

    bool cancel(int id) {
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].id == id) {
                items[i].status = "Cancelled";
                items[i].completedAt = getCurrentIsoTime();
                if (activeIndex == static_cast<int>(i)) {
                    startNextQueued();
                }
                return true;
            }
        }
        return false;
    }

    bool discard(int id) {
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].id == id) {
                int idx = static_cast<int>(i);
                items.erase(items.begin() + idx);
                if (activeIndex == idx) {
                    startNextQueued();
                } else if (activeIndex > idx) {
                    activeIndex--;
                }
                return true;
            }
        }
        return false;
    }

    bool allow(int id) {
        for (size_t i = 0; i < items.size(); ++i) {
            if (items[i].id == id && items[i].status == "Quarantined") {
                items[i].status = "Queued";
                items[i].riskReason = "Allowed by user";
                if (activeIndex == -1) {
                    startNextQueued();
                }
                return true;
            }
        }
        return false;
    }

    // Advance download progress (simulated chunk processing)
    void tick(double deltaSeconds = 0.5) {
        if (activeIndex < 0 || activeIndex >= static_cast<int>(items.size())) {
            startNextQueued();
            if (activeIndex == -1) return;
        }

        auto& cur = items[activeIndex];
        if (cur.status != "Downloading") return;

        // Simulated download rate: ~1.5 MB/s to 4 MB/s with slight variation
        size_t chunkSize = static_cast<size_t>((1500000 + (cur.id * 370000) % 2500000) * deltaSeconds);
        cur.downloadedBytes += chunkSize;
        cur.speedKBps = (chunkSize / 1024.0) / (deltaSeconds > 0 ? deltaSeconds : 1.0);

        if (cur.downloadedBytes >= cur.totalBytes) {
            cur.downloadedBytes = cur.totalBytes;
            cur.progressPercent = 100.0;
            cur.status = "Completed";
            cur.speedKBps = 0.0;
            cur.completedAt = getCurrentIsoTime();
            startNextQueued();
        } else {
            cur.progressPercent = (static_cast<double>(cur.downloadedBytes) / static_cast<double>(cur.totalBytes)) * 100.0;
        }
    }

    int getQuarantinedCount() const {
        int c = 0;
        for (const auto& it : items) {
            if (it.status == "Quarantined") c++;
        }
        return c;
    }

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"totalCount\":" << items.size() << ","
           << "\"quarantinedCount\":" << getQuarantinedCount() << ","
           << "\"activeId\":" << (activeIndex >= 0 ? items[activeIndex].id : -1) << ","
           << "\"items\":[";

        for (size_t i = 0; i < items.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& it = items[i];
            ss << "{"
               << "\"id\":" << it.id << ","
               << "\"filename\":\"" << escapeJson(it.filename) << "\","
               << "\"url\":\"" << escapeJson(it.url) << "\","
               << "\"totalBytes\":" << it.totalBytes << ","
               << "\"downloadedBytes\":" << it.downloadedBytes << ","
               << "\"status\":\"" << it.status << "\","
               << "\"riskReason\":\"" << escapeJson(it.riskReason) << "\","
               << "\"sha256\":\"" << escapeJson(it.sha256) << "\","
               << "\"progressPercent\":" << std::fixed << std::setprecision(1) << it.progressPercent << ","
               << "\"speedKBps\":" << std::fixed << std::setprecision(1) << it.speedKBps << ","
               << "\"addedAt\":\"" << escapeJson(it.addedAt) << "\","
               << "\"completedAt\":\"" << escapeJson(it.completedAt) << "\""
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

// -------------------------------------------------------------
// 3. TAB TIMER MIN-HEAP (SELF-DESTRUCTING COUNTDOWN TABS)
// -------------------------------------------------------------
struct TabTimerEntry {
    int tabId;
    std::string persona;
    std::string title;
    std::string url;
    long long expireEpochMs;
};

class TabTimerMinHeap {
private:
    std::vector<TabTimerEntry> heap;

    void heapifyUp(size_t idx) {
        while (idx > 0) {
            size_t parent = (idx - 1) / 2;
            if (heap[idx].expireEpochMs < heap[parent].expireEpochMs) {
                std::swap(heap[idx], heap[parent]);
                idx = parent;
            } else {
                break;
            }
        }
    }

    void heapifyDown(size_t idx) {
        size_t n = heap.size();
        while (idx < n) {
            size_t smallest = idx;
            size_t left = 2 * idx + 1;
            size_t right = 2 * idx + 2;
            if (left < n && heap[left].expireEpochMs < heap[smallest].expireEpochMs) {
                smallest = left;
            }
            if (right < n && heap[right].expireEpochMs < heap[smallest].expireEpochMs) {
                smallest = right;
            }
            if (smallest != idx) {
                std::swap(heap[idx], heap[smallest]);
                idx = smallest;
            } else {
                break;
            }
        }
    }

public:
    bool empty() const { return heap.empty(); }
    size_t size() const { return heap.size(); }

    const TabTimerEntry& peek() const {
        return heap[0];
    }

    TabTimerEntry pop() {
        TabTimerEntry top = heap[0];
        if (heap.size() == 1) {
            heap.pop_back();
        } else {
            heap[0] = heap.back();
            heap.pop_back();
            heapifyDown(0);
        }
        return top;
    }

    void pushOrUpdate(int tabId, const std::string& persona, const std::string& title, const std::string& url, long long expireEpochMs) {
        for (size_t i = 0; i < heap.size(); ++i) {
            if (heap[i].tabId == tabId && heap[i].persona == persona) {
                heap[i].title = title;
                heap[i].url = url;
                heap[i].expireEpochMs = expireEpochMs;
                heapifyUp(i);
                heapifyDown(i);
                return;
            }
        }
        heap.push_back({tabId, persona, title, url, expireEpochMs});
        heapifyUp(heap.size() - 1);
    }

    bool remove(int tabId, const std::string& persona) {
        for (size_t i = 0; i < heap.size(); ++i) {
            if (heap[i].tabId == tabId && heap[i].persona == persona) {
                if (i == heap.size() - 1) {
                    heap.pop_back();
                } else {
                    heap[i] = heap.back();
                    heap.pop_back();
                    heapifyUp(i);
                    heapifyDown(i);
                }
                return true;
            }
        }
        return false;
    }

    void clearPersona(const std::string& persona) {
        std::vector<TabTimerEntry> kept;
        for (const auto& e : heap) {
            if (e.persona != persona) kept.push_back(e);
        }
        heap = std::move(kept);
        // Re-heapify bottom-up O(N)
        for (int i = static_cast<int>(heap.size()) / 2 - 1; i >= 0; --i) {
            heapifyDown(static_cast<size_t>(i));
        }
    }

    std::string toJson() const {
        long long nowMs = getCurrentEpochMs();
        std::ostringstream ss;
        ss << "{"
           << "\"size\":" << heap.size() << ","
           << "\"heapArray\":[";
        for (size_t i = 0; i < heap.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& e = heap[i];
            int remSec = (e.expireEpochMs > nowMs) ? static_cast<int>((e.expireEpochMs - nowMs + 999) / 1000) : 0;
            size_t left = 2 * i + 1;
            size_t right = 2 * i + 2;
            int parent = (i > 0) ? static_cast<int>((i - 1) / 2) : -1;
            ss << "{"
               << "\"index\":" << i << ","
               << "\"tabId\":" << e.tabId << ","
               << "\"persona\":\"" << escapeJson(e.persona) << "\","
               << "\"title\":\"" << escapeJson(e.title) << "\","
               << "\"url\":\"" << escapeJson(e.url) << "\","
               << "\"expireEpochMs\":" << e.expireEpochMs << ","
               << "\"remainingSeconds\":" << remSec << ","
               << "\"parent\":" << parent << ","
               << "\"leftChild\":" << (left < heap.size() ? static_cast<int>(left) : -1) << ","
               << "\"rightChild\":" << (right < heap.size() ? static_cast<int>(right) : -1)
               << "}";
        }
        ss << "],\"sortedQueue\":[";
        TabTimerMinHeap copy = *this;
        bool first = true;
        while (!copy.empty()) {
            auto e = copy.pop();
            if (!first) ss << ",";
            first = false;
            int remSec = (e.expireEpochMs > nowMs) ? static_cast<int>((e.expireEpochMs - nowMs + 999) / 1000) : 0;
            ss << "{"
               << "\"tabId\":" << e.tabId << ","
               << "\"persona\":\"" << escapeJson(e.persona) << "\","
               << "\"title\":\"" << escapeJson(e.title) << "\","
               << "\"remainingSeconds\":" << remSec
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

// -------------------------------------------------------------
// 4. SMART UNIVERSAL CLIPBOARD (HASH MAP + PREFIX TRIE + PERSISTENT data/clipboard.txt)
// -------------------------------------------------------------
struct ClipboardItem {
    int id;
    std::string content;
    std::string type; // "link", "code", "text"
    std::string tag;
    std::string sourceUrl;
    std::string timestamp;
};

class ClipboardManager {
private:
    static constexpr size_t MAX_CLIPBOARD_ITEMS = 50;
    std::vector<ClipboardItem> items;
    std::unordered_map<int, size_t> idToIndex; // Hash Map for O(1) lookup by ID
    Trie searchTrie;                           // Arena-backed Prefix Trie for instant snippet lookup
    std::string filePath;
    int nextId;

    static std::string detectType(const std::string& content) {
        if (content.rfind("http://", 0) == 0 || content.rfind("https://", 0) == 0) {
            return "link";
        }
        if (content.find('{') != std::string::npos || content.find("();") != std::string::npos ||
            content.find("#include") != std::string::npos || content.find("const ") != std::string::npos ||
            content.find("def ") != std::string::npos || content.find("function ") != std::string::npos ||
            content.find("std::") != std::string::npos) {
            return "code";
        }
        return "text";
    }

    static std::string encodeField(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (char c : s) {
            if (c == '\\') out += "\\\\";
            else if (c == '|') out += "\\p";
            else if (c == '\n') out += "\\n";
            else if (c == '\r') out += "\\r";
            else out.push_back(c);
        }
        return out;
    }

    static std::string decodeField(const std::string& s) {
        std::string out;
        out.reserve(s.size());
        for (size_t i = 0; i < s.size(); ++i) {
            if (s[i] == '\\' && i + 1 < s.size()) {
                char n = s[i + 1];
                if (n == '\\') { out.push_back('\\'); i++; continue; }
                if (n == 'p') { out.push_back('|'); i++; continue; }
                if (n == 'n') { out.push_back('\n'); i++; continue; }
                if (n == 'r') { out.push_back('\r'); i++; continue; }
            }
            out.push_back(s[i]);
        }
        return out;
    }

    void rebuildIndices() {
        idToIndex.clear();
        searchTrie.clear();
        for (size_t i = 0; i < items.size(); ++i) {
            const auto& it = items[i];
            idToIndex[it.id] = i;
            std::string clipKey = "clipboard://" + std::to_string(it.id);
            std::string titleLabel = it.content.substr(0, std::min<size_t>(it.content.size(), 60));
            searchTrie.insert(it.content.substr(0, std::min<size_t>(it.content.size(), 40)), clipKey, titleLabel, 5);
            if (!it.tag.empty()) searchTrie.insert(it.tag, clipKey, titleLabel, 4);
            searchTrie.insert(it.type, clipKey, titleLabel, 3);
            std::string dom = extractDomain(it.sourceUrl);
            if (!dom.empty() && dom != "unknown") {
                searchTrie.insert(dom, clipKey, titleLabel, 2);
            }
        }
    }

    void save() const {
        std::ofstream f(filePath);
        if (!f.is_open()) return;
        for (const auto& it : items) {
            f << it.id << "|"
              << encodeField(it.type) << "|"
              << encodeField(it.tag) << "|"
              << encodeField(it.sourceUrl) << "|"
              << encodeField(it.timestamp) << "|"
              << encodeField(it.content) << "\n";
        }
        f.close();
    }

    void load() {
        items.clear();
        nextId = 1;
        std::ifstream f(filePath);
        if (f.is_open()) {
            std::string line;
            while (std::getline(f, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                if (line.empty()) continue;
                std::vector<std::string> cols;
                std::stringstream ss(line);
                std::string tok;
                while (std::getline(ss, tok, '|')) {
                    cols.push_back(tok);
                }
                if (cols.size() >= 6) {
                    try {
                        ClipboardItem it;
                        it.id = std::stoi(cols[0]);
                        it.type = decodeField(cols[1]);
                        it.tag = decodeField(cols[2]);
                        it.sourceUrl = boundUrl(decodeField(cols[3]));
                        it.timestamp = decodeField(cols[4]);
                        it.content = decodeField(cols[5]);
                        if (it.id >= nextId) nextId = it.id + 1;
                        items.push_back(std::move(it));
                    } catch (...) {}
                }
            }
            f.close();
        }
        if (items.empty()) {
            ClipboardItem a{nextId++, "https://en.wikipedia.org/wiki/Data_structure", "link", "dsa", "https://en.wikipedia.org", getCurrentIsoTime()};
            ClipboardItem b{nextId++, "g++ -std=c++17 -Wall -Wextra src/api_connector.cpp -o backend.exe -lws2_32", "code", "build", "local://terminal", getCurrentIsoTime()};
            items.push_back(std::move(a));
            items.push_back(std::move(b));
            save();
        }
        rebuildIndices();
    }

public:
    ClipboardManager(const std::string& path = "data/clipboard.txt") : filePath(path), nextId(1) {
        load();
    }

    int add(const std::string& content, const std::string& type = "", const std::string& sourceUrl = "", const std::string& tag = "") {
        if (content.empty()) return -1;
        std::string resolvedType = type.empty() ? detectType(content) : type;
        std::string resolvedTag = tag.empty() ? resolvedType : tag;
        ClipboardItem item{nextId++, content, resolvedType, resolvedTag, boundUrl(sourceUrl), getCurrentIsoTime()};
        items.insert(items.begin(), item);
        if (items.size() > MAX_CLIPBOARD_ITEMS) {
            items.pop_back();
        }
        rebuildIndices();
        save();
        return item.id;
    }

    bool remove(int id) {
        auto it = idToIndex.find(id);
        if (it == idToIndex.end() || it->second >= items.size()) return false;
        items.erase(items.begin() + static_cast<ptrdiff_t>(it->second));
        rebuildIndices();
        save();
        return true;
    }

    std::string toJson(const std::string& query = "") const {
        std::string lowerQ = query;
        std::transform(lowerQ.begin(), lowerQ.end(), lowerQ.begin(), ::tolower);

        std::unordered_set<int> trieMatchedIds;
        if (!lowerQ.empty()) {
            auto hits = searchTrie.searchPrefix(lowerQ, 20);
            for (const auto& h : hits) {
                if (h.url.rfind("clipboard://", 0) == 0) {
                    try { trieMatchedIds.insert(std::stoi(h.url.substr(12))); } catch (...) {}
                }
            }
        }

        std::ostringstream ss;
        ss << "{\"totalCount\":" << items.size() << ",\"trieNodes\":" << searchTrie.nodeCount() << ",\"items\":[";
        bool first = true;
        for (const auto& it : items) {
            if (!lowerQ.empty()) {
                bool trieHit = (trieMatchedIds.find(it.id) != trieMatchedIds.end());
                if (!trieHit) {
                    std::string c = it.content, t = it.type, tg = it.tag, s = it.sourceUrl;
                    std::transform(c.begin(), c.end(), c.begin(), ::tolower);
                    std::transform(t.begin(), t.end(), t.begin(), ::tolower);
                    std::transform(tg.begin(), tg.end(), tg.begin(), ::tolower);
                    std::transform(s.begin(), s.end(), s.begin(), ::tolower);
                    if (c.find(lowerQ) == std::string::npos &&
                        t.find(lowerQ) == std::string::npos &&
                        tg.find(lowerQ) == std::string::npos &&
                        s.find(lowerQ) == std::string::npos) {
                        continue;
                    }
                }
            }
            if (!first) ss << ",";
            first = false;
            ss << "{"
               << "\"id\":" << it.id << ","
               << "\"content\":\"" << escapeJson(it.content) << "\","
               << "\"type\":\"" << escapeJson(it.type) << "\","
               << "\"tag\":\"" << escapeJson(it.tag) << "\","
               << "\"sourceUrl\":\"" << escapeJson(it.sourceUrl) << "\","
               << "\"timestamp\":\"" << escapeJson(it.timestamp) << "\""
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

// -------------------------------------------------------------
// 5. SMART BOOKMARK REMINDERS (MIN-HEAP BY DUE TIMESTAMP)
// -------------------------------------------------------------
struct ReminderItem {
    int id;
    std::string url;
    std::string title;
    std::string note;
    long long dueEpochMs;
    std::string dueLabel;
};

class ReminderMinHeap {
private:
    std::vector<ReminderItem> heap;
    int nextId;

    void heapifyUp(size_t idx) {
        while (idx > 0) {
            size_t parent = (idx - 1) / 2;
            if (heap[idx].dueEpochMs < heap[parent].dueEpochMs) {
                std::swap(heap[idx], heap[parent]);
                idx = parent;
            } else {
                break;
            }
        }
    }

    void heapifyDown(size_t idx) {
        size_t n = heap.size();
        while (idx < n) {
            size_t smallest = idx;
            size_t left = 2 * idx + 1;
            size_t right = 2 * idx + 2;
            if (left < n && heap[left].dueEpochMs < heap[smallest].dueEpochMs) smallest = left;
            if (right < n && heap[right].dueEpochMs < heap[smallest].dueEpochMs) smallest = right;
            if (smallest != idx) {
                std::swap(heap[idx], heap[smallest]);
                idx = smallest;
            } else {
                break;
            }
        }
    }

    static std::string formatEpochIso(long long epochMs) {
        std::time_t tt = static_cast<std::time_t>(epochMs / 1000);
        std::stringstream ss;
        std::tm* tmPtr = std::localtime(&tt);
        if (tmPtr) {
            ss << std::put_time(tmPtr, "%Y-%m-%d %H:%M:%S");
        }
        return ss.str();
    }

public:
    ReminderMinHeap() : nextId(1) {
        // Seed one helpful sample reminder due in 30 minutes
        long long due = getCurrentEpochMs() + 30LL * 60000LL;
        push("https://en.wikipedia.org/wiki/Data_structure", "Review Data Structures", "Min-Heap & LRU Cache revision", due);
    }

    int push(const std::string& url, const std::string& title, const std::string& note, long long dueEpochMs) {
        if (dueEpochMs <= 0) {
            dueEpochMs = getCurrentEpochMs() + 15LL * 60000LL;
        }
        int id = nextId++;
        std::string safeUrl = boundUrl(url);
        std::string safeTitle = title.empty() ? safeUrl : title;
        heap.push_back({id, safeUrl, safeTitle, note, dueEpochMs, formatEpochIso(dueEpochMs)});
        heapifyUp(heap.size() - 1);
        return id;
    }

    bool removeById(int id) {
        for (size_t i = 0; i < heap.size(); ++i) {
            if (heap[i].id == id) {
                if (i == heap.size() - 1) {
                    heap.pop_back();
                } else {
                    heap[i] = heap.back();
                    heap.pop_back();
                    heapifyUp(i);
                    heapifyDown(i);
                }
                return true;
            }
        }
        return false;
    }

    ReminderItem pop() {
        ReminderItem top = heap[0];
        if (heap.size() == 1) {
            heap.pop_back();
        } else {
            heap[0] = heap.back();
            heap.pop_back();
            heapifyDown(0);
        }
        return top;
    }

    bool empty() const { return heap.empty(); }
    size_t size() const { return heap.size(); }

    std::string toJson() const {
        long long nowMs = getCurrentEpochMs();
        ReminderMinHeap copy = *this;
        std::vector<ReminderItem> sorted;
        sorted.reserve(heap.size());
        int dueCount = 0;
        while (!copy.empty()) {
            auto r = copy.pop();
            if (r.dueEpochMs <= nowMs) dueCount++;
            sorted.push_back(std::move(r));
        }

        std::ostringstream ss;
        ss << "{"
           << "\"size\":" << heap.size() << ","
           << "\"dueCount\":" << dueCount << ","
           << "\"items\":[";
        for (size_t i = 0; i < sorted.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& r = sorted[i];
            bool isDue = (r.dueEpochMs <= nowMs);
            long long diffSec = (r.dueEpochMs > nowMs) ? ((r.dueEpochMs - nowMs + 999) / 1000) : 0;
            ss << "{"
               << "\"id\":" << r.id << ","
               << "\"url\":\"" << escapeJson(r.url) << "\","
               << "\"title\":\"" << escapeJson(r.title) << "\","
               << "\"note\":\"" << escapeJson(r.note) << "\","
               << "\"dueEpochMs\":" << r.dueEpochMs << ","
               << "\"dueLabel\":\"" << escapeJson(r.dueLabel) << "\","
               << "\"isDue\":" << (isDue ? "true" : "false") << ","
               << "\"remainingSeconds\":" << diffSec
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

} // namespace BrowserDS
