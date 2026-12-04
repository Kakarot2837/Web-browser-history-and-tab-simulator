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
// 1. TRIE FOR URL AUTOCOMPLETE
// -------------------------------------------------------------
struct AutocompleteSuggestion {
    std::string text;
    std::string url;
    std::string title;
    int frequency;
};

class TrieNode {
public:
    char character;
    bool isEndOfWord;
    int frequency;
    std::string fullUrl;
    std::string title;
    std::unordered_map<char, std::shared_ptr<TrieNode>> children;

    TrieNode(char c = '\0') : character(c), isEndOfWord(false), frequency(0) {}
};

class Trie {
private:
    std::shared_ptr<TrieNode> root;
    size_t totalWords;

    void collectSuggestions(std::shared_ptr<TrieNode> node, const std::string& currentPrefix,
                            std::vector<AutocompleteSuggestion>& results, size_t limit) const {
        if (!node) return;
        if (node->isEndOfWord) {
            results.push_back({currentPrefix, node->fullUrl, node->title, node->frequency});
            if (results.size() >= limit * 3) return; // Collect a pool to sort by frequency
        }

        for (auto& pair : node->children) {
            collectSuggestions(pair.second, currentPrefix + pair.first, results, limit);
        }
    }

    void dumpNodeJson(std::shared_ptr<TrieNode> node, const std::string& prefix, std::ostringstream& ss, int depth, int maxDepth = 4) const {
        if (!node) return;
        ss << "{"
           << "\"char\":\"" << (node->character == '\0' ? "ROOT" : std::string(1, node->character)) << "\","
           << "\"prefix\":\"" << escapeJson(prefix) << "\","
           << "\"isEnd\":" << (node->isEndOfWord ? "true" : "false") << ","
           << "\"freq\":" << node->frequency << ","
           << "\"children\":[";

        if (depth < maxDepth) {
            bool first = true;
            for (auto& pair : node->children) {
                if (!first) ss << ",";
                first = false;
                dumpNodeJson(pair.second, prefix + pair.first, ss, depth + 1, maxDepth);
            }
        }
        ss << "]}";
    }

public:
    Trie() : root(std::make_shared<TrieNode>()), totalWords(0) {}

    void insert(const std::string& text, const std::string& url = "", const std::string& title = "", int freq = 1) {
        if (text.empty()) return;
        std::string lowerText = text;
        std::transform(lowerText.begin(), lowerText.end(), lowerText.begin(), ::tolower);

        auto curr = root;
        for (char c : lowerText) {
            if (curr->children.find(c) == curr->children.end()) {
                curr->children[c] = std::make_shared<TrieNode>(c);
            }
            curr = curr->children[c];
        }

        if (!curr->isEndOfWord) {
            curr->isEndOfWord = true;
            totalWords++;
        }
        curr->frequency += freq;
        curr->fullUrl = url.empty() ? text : url;
        curr->title = title.empty() ? text : title;
    }

    std::vector<AutocompleteSuggestion> searchPrefix(const std::string& prefix, size_t limit = 6) const {
        if (prefix.empty()) return {};
        std::string lowerPrefix = prefix;
        std::transform(lowerPrefix.begin(), lowerPrefix.end(), lowerPrefix.begin(), ::tolower);

        auto curr = root;
        for (char c : lowerPrefix) {
            if (curr->children.find(c) == curr->children.end()) {
                return {}; // Prefix not found
            }
            curr = curr->children[c];
        }

        std::vector<AutocompleteSuggestion> results;
        collectSuggestions(curr, lowerPrefix, results, limit);

        // Sort by frequency descending
        std::sort(results.begin(), results.end(), [](const AutocompleteSuggestion& a, const AutocompleteSuggestion& b) {
            return a.frequency > b.frequency;
        });

        if (results.size() > limit) {
            results.resize(limit);
        }
        return results;
    }

    size_t size() const { return totalWords; }

    std::string toJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"totalWords\":" << totalWords << ","
           << "\"tree\":";
        dumpNodeJson(root, "", ss, 0, 4);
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

} // namespace BrowserDS
