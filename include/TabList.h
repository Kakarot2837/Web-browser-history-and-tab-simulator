#pragma once
#include <string>
#include <vector>
#include <optional>
#include <sstream>
#include <iostream>
#include <algorithm>
#include <cstdint>
#include <unordered_map>
#include <unordered_set>
#include "HistoryTree.h"
#include "AdaptiveEngine.h"

namespace BrowserDS {

struct TabNode {
    int id;
    std::string url;
    std::string title;
    std::string favicon;
    bool isPinned;
    bool isSleeping;
    int zoom; // 100 default
    long long expireEpochMs; // 0 if no countdown timer
    std::string createdAt;
    bool alive;
    int32_t prevIdx;
    int32_t nextIdx;
    int32_t lruPrevIdx;
    int32_t lruNextIdx;

    TabNode(int id = 0, const std::string& url = "about:blank", const std::string& title = "New Tab",
            bool isPinned = false, int zoom = 100)
        : id(id), url(boundUrl(url)), title(title), isPinned(isPinned), isSleeping(false), zoom(zoom),
          expireEpochMs(0), createdAt(getCurrentIsoTime()), alive(true),
          prevIdx(-1), nextIdx(-1), lruPrevIdx(-1), lruNextIdx(-1) {
        favicon = "https://www.google.com/s2/favicons?domain=" + extractDomain(this->url) + "&sz=32";
    }
};

struct TabSnapshot {
    int id;
    std::string url;
    std::string title;
    std::string favicon;
    bool isPinned;
    std::string closedAt;
};

struct SavedTabRecord {
    int id;
    std::string url;
    std::string title;
    bool isPinned;
    int zoom;
};

class TabList {
private:
    std::vector<TabNode> arena;
    std::vector<int32_t> freeSlots;
    std::unordered_map<int, int32_t> idToIdx;

    int32_t headIdx;
    int32_t tailIdx;
    int32_t activeIdx;

    // O(1) LRU Cache Doubly Linked List (MRU at lruHeadIdx, LRU at lruTailIdx)
    int32_t lruHeadIdx;
    int32_t lruTailIdx;

    int tabCount;
    int nextTabId;
    std::vector<TabSnapshot> closedTabStack; // Bounded LIFO Stack (MAX_CLOSED_TABS = 25)

    bool isValidIdx(int32_t idx) const {
        return idx >= 0 && static_cast<size_t>(idx) < arena.size() && arena[idx].alive;
    }

    int32_t findIdxById(int id) const {
        auto it = idToIdx.find(id);
        if (it == idToIdx.end()) return -1;
        return isValidIdx(it->second) ? it->second : -1;
    }

    int32_t allocNode(const TabNode& node) {
        int32_t idx = -1;
        if (!freeSlots.empty()) {
            idx = freeSlots.back();
            freeSlots.pop_back();
            arena[idx] = node;
        } else {
            idx = static_cast<int32_t>(arena.size());
            arena.push_back(node);
        }
        arena[idx].alive = true;
        idToIdx[node.id] = idx;
        return idx;
    }

    void unlinkFromLru(int32_t idx) {
        if (!isValidIdx(idx)) return;
        int32_t p = arena[idx].lruPrevIdx;
        int32_t n = arena[idx].lruNextIdx;

        if (isValidIdx(p)) arena[p].lruNextIdx = n;
        else if (lruHeadIdx == idx) lruHeadIdx = n;

        if (isValidIdx(n)) arena[n].lruPrevIdx = p;
        else if (lruTailIdx == idx) lruTailIdx = p;

        arena[idx].lruPrevIdx = -1;
        arena[idx].lruNextIdx = -1;
    }

    // O(1) move-to-front in LRU list & wake tab
    void touchLru(int32_t idx) {
        if (!isValidIdx(idx)) return;
        arena[idx].isSleeping = false;
        if (lruHeadIdx == idx) return;

        unlinkFromLru(idx);

        arena[idx].lruPrevIdx = -1;
        arena[idx].lruNextIdx = lruHeadIdx;
        if (isValidIdx(lruHeadIdx)) {
            arena[lruHeadIdx].lruPrevIdx = idx;
        } else {
            lruTailIdx = idx;
        }
        lruHeadIdx = idx;
    }

    void enforceLruSleepBudget() {
        int awakeCount = 0;
        int32_t cur = lruHeadIdx;
        int guard = 0;
        while (isValidIdx(cur) && guard++ <= tabCount + 2) {
            if (!arena[cur].isSleeping) awakeCount++;
            cur = arena[cur].lruNextIdx;
        }

        // Put untouched non-active tabs beyond MAX_ACTIVE_TABS to sleep (LRU first)
        cur = lruTailIdx;
        guard = 0;
        while (awakeCount > static_cast<int>(MAX_ACTIVE_TABS) && isValidIdx(cur) && guard++ <= tabCount + 2) {
            int32_t prev = arena[cur].lruPrevIdx;
            if (cur != activeIdx && !arena[cur].isSleeping && !arena[cur].isPinned) {
                arena[cur].isSleeping = true;
                awakeCount--;
            }
            cur = prev;
        }
        // Fallback: if pinned tabs still push awakeCount > MAX_ACTIVE_TABS, sleep non-active pinned LRU tabs too
        cur = lruTailIdx;
        guard = 0;
        while (awakeCount > static_cast<int>(MAX_ACTIVE_TABS) && isValidIdx(cur) && guard++ <= tabCount + 2) {
            int32_t prev = arena[cur].lruPrevIdx;
            if (cur != activeIdx && !arena[cur].isSleeping) {
                arena[cur].isSleeping = true;
                awakeCount--;
            }
            cur = prev;
        }
    }

    void pushClosedSnapshot(const TabNode& node) {
        if (closedTabStack.size() >= MAX_CLOSED_TABS) {
            closedTabStack.erase(closedTabStack.begin());
        }
        TabSnapshot snap;
        snap.id = node.id;
        snap.url = node.url;
        snap.title = node.title;
        snap.favicon = node.favicon;
        snap.isPinned = node.isPinned;
        snap.closedAt = getCurrentIsoTime();
        closedTabStack.push_back(snap);
    }

    void appendIdxToDll(int32_t idx) {
        arena[idx].prevIdx = tailIdx;
        arena[idx].nextIdx = -1;
        if (!isValidIdx(headIdx)) {
            headIdx = idx;
            tailIdx = idx;
        } else {
            arena[tailIdx].nextIdx = idx;
            tailIdx = idx;
        }
        tabCount++;
    }

    void freeNode(int32_t idx) {
        if (!isValidIdx(idx)) return;
        unlinkFromLru(idx);
        idToIdx.erase(arena[idx].id);
        arena[idx].alive = false;
        arena[idx].prevIdx = -1;
        arena[idx].nextIdx = -1;
        freeSlots.push_back(idx);
    }

public:
    TabList(const std::string& initialUrl = "https://www.wikipedia.org",
            const std::string& initialTitle = "Wikipedia, the free encyclopedia")
        : headIdx(-1), tailIdx(-1), activeIdx(-1), lruHeadIdx(-1), lruTailIdx(-1),
          tabCount(0), nextTabId(1) {
        arena.reserve(32);
        createTab(initialUrl, initialTitle);
    }

    ~TabList() = default;

    void clear(bool resetNextId = false) {
        arena.clear();
        freeSlots.clear();
        idToIdx.clear();
        headIdx = -1;
        tailIdx = -1;
        activeIdx = -1;
        lruHeadIdx = -1;
        lruTailIdx = -1;
        tabCount = 0;
        closedTabStack.clear();
        if (resetNextId) {
            nextTabId = 1;
        }
    }

    int createTab(const std::string& url = "about:blank", const std::string& title = "New Tab", bool isPinned = false) {
        int id = nextTabId++;
        int32_t idx = allocNode(TabNode(id, boundUrl(url), title, isPinned));
        appendIdxToDll(idx);
        activeIdx = idx;
        touchLru(idx);
        enforceLruSleepBudget();
        return id;
    }

    bool hasTab(int id) const {
        return isValidIdx(findIdxById(id));
    }

    std::optional<TabNode> getTabCopy(int id) const {
        int32_t idx = findIdxById(id);
        if (!isValidIdx(idx)) return std::nullopt;
        return arena[idx];
    }

    int getActiveTabId() const {
        return isValidIdx(activeIdx) ? arena[activeIdx].id : -1;
    }

    std::optional<TabNode> getActiveTabCopy() const {
        if (!isValidIdx(activeIdx)) return std::nullopt;
        return arena[activeIdx];
    }

    bool switchTab(int id) {
        int32_t idx = findIdxById(id);
        if (!isValidIdx(idx)) return false;
        activeIdx = idx;
        touchLru(idx);
        enforceLruSleepBudget();
        return true;
    }

    bool closeTab(int id) {
        int32_t idx = findIdxById(id);
        if (!isValidIdx(idx)) return false;

        pushClosedSnapshot(arena[idx]);

        int32_t p = arena[idx].prevIdx;
        int32_t n = arena[idx].nextIdx;

        if (activeIdx == idx) {
            if (isValidIdx(n)) activeIdx = n;
            else if (isValidIdx(p)) activeIdx = p;
            else activeIdx = -1;
        }

        if (isValidIdx(p)) arena[p].nextIdx = n;
        else headIdx = n;

        if (isValidIdx(n)) arena[n].prevIdx = p;
        else tailIdx = p;

        freeNode(idx);
        tabCount--;

        if (isValidIdx(activeIdx)) {
            touchLru(activeIdx);
        }
        if (tabCount == 0) {
            createTab("about:blank", "New Tab");
        } else {
            enforceLruSleepBudget();
        }
        return true;
    }

    // LIFO restore last closed tab
    bool restoreTab() {
        if (closedTabStack.empty()) return false;

        TabSnapshot snap = closedTabStack.back();
        closedTabStack.pop_back();

        int id = snap.id;
        if (hasTab(id)) {
            id = nextTabId++;
        } else if (id >= nextTabId) {
            nextTabId = id + 1;
        }

        TabNode node(id, snap.url, snap.title, snap.isPinned);
        node.favicon = snap.favicon;
        int32_t idx = allocNode(node);
        appendIdxToDll(idx);
        activeIdx = idx;
        touchLru(idx);
        enforceLruSleepBudget();
        return true;
    }

    // O(N) Hash Set Duplicate URL Removal (preserves active tab)
    int cleanDuplicates() {
        if (tabCount <= 1) return 0;
        std::unordered_set<std::string> seenUrls;
        if (isValidIdx(activeIdx)) {
            seenUrls.insert(arena[activeIdx].url);
        }

        std::vector<int> duplicateIds;
        int32_t curr = headIdx;
        int guard = 0;
        while (isValidIdx(curr) && guard++ <= tabCount + 2) {
            if (curr != activeIdx) {
                if (seenUrls.find(arena[curr].url) != seenUrls.end()) {
                    duplicateIds.push_back(arena[curr].id);
                } else {
                    seenUrls.insert(arena[curr].url);
                }
            }
            curr = arena[curr].nextIdx;
        }

        int removed = 0;
        for (int dupId : duplicateIds) {
            if (closeTab(dupId)) removed++;
        }
        return removed;
    }

    bool togglePin(int id) {
        int32_t idx = findIdxById(id);
        if (!isValidIdx(idx)) return false;
        arena[idx].isPinned = !arena[idx].isPinned;

        if (arena[idx].isPinned && idx != headIdx) {
            int32_t p = arena[idx].prevIdx;
            int32_t n = arena[idx].nextIdx;
            if (isValidIdx(p)) arena[p].nextIdx = n;
            if (isValidIdx(n)) arena[n].prevIdx = p;
            if (tailIdx == idx) tailIdx = p;

            int32_t curr = headIdx;
            int32_t lastPinned = -1;
            int guard = 0;
            while (isValidIdx(curr) && guard++ <= tabCount + 2) {
                if (arena[curr].isPinned) lastPinned = curr;
                curr = arena[curr].nextIdx;
            }

            if (!isValidIdx(lastPinned)) {
                arena[idx].prevIdx = -1;
                arena[idx].nextIdx = headIdx;
                if (isValidIdx(headIdx)) arena[headIdx].prevIdx = idx;
                headIdx = idx;
            } else {
                int32_t after = arena[lastPinned].nextIdx;
                arena[idx].nextIdx = after;
                arena[idx].prevIdx = lastPinned;
                if (isValidIdx(after)) arena[after].prevIdx = idx;
                else tailIdx = idx;
                arena[lastPinned].nextIdx = idx;
            }
        }
        return true;
    }

    bool moveTab(int id, const std::string& direction) {
        int32_t idx = findIdxById(id);
        if (!isValidIdx(idx)) return false;

        if (direction == "left" && isValidIdx(arena[idx].prevIdx)) {
            int32_t pIdx = arena[idx].prevIdx;
            int32_t ppIdx = arena[pIdx].prevIdx;
            int32_t nIdx = arena[idx].nextIdx;

            if (isValidIdx(ppIdx)) arena[ppIdx].nextIdx = idx;
            else headIdx = idx;

            arena[idx].prevIdx = ppIdx;
            arena[idx].nextIdx = pIdx;

            arena[pIdx].prevIdx = idx;
            arena[pIdx].nextIdx = nIdx;

            if (isValidIdx(nIdx)) arena[nIdx].prevIdx = pIdx;
            else tailIdx = pIdx;
            return true;
        } else if (direction == "right" && isValidIdx(arena[idx].nextIdx)) {
            int32_t nIdx = arena[idx].nextIdx;
            int32_t pIdx = arena[idx].prevIdx;
            int32_t nnIdx = arena[nIdx].nextIdx;

            if (isValidIdx(pIdx)) arena[pIdx].nextIdx = nIdx;
            else headIdx = nIdx;

            arena[nIdx].prevIdx = pIdx;
            arena[nIdx].nextIdx = idx;

            arena[idx].prevIdx = nIdx;
            arena[idx].nextIdx = nnIdx;

            if (isValidIdx(nnIdx)) arena[nnIdx].prevIdx = idx;
            else tailIdx = idx;
            return true;
        }
        return false;
    }

    bool updateActiveUrl(const std::string& url, const std::string& title) {
        if (!isValidIdx(activeIdx)) return false;
        std::string safeUrl = boundUrl(url);
        arena[activeIdx].url = safeUrl;
        arena[activeIdx].title = title.empty() ? safeUrl : title;
        arena[activeIdx].favicon = "https://www.google.com/s2/favicons?domain=" + extractDomain(safeUrl) + "&sz=32";
        touchLru(activeIdx);
        enforceLruSleepBudget();
        return true;
    }

    bool updateTabUrl(int id, const std::string& url, const std::string& title) {
        int32_t targetIdx = (id >= 0) ? findIdxById(id) : activeIdx;
        if (!isValidIdx(targetIdx)) targetIdx = activeIdx;
        if (!isValidIdx(targetIdx)) return false;

        std::string safeUrl = boundUrl(url);
        arena[targetIdx].url = safeUrl;
        arena[targetIdx].title = title.empty() ? safeUrl : title;
        arena[targetIdx].favicon = "https://www.google.com/s2/favicons?domain=" + extractDomain(safeUrl) + "&sz=32";
        touchLru(targetIdx);
        enforceLruSleepBudget();
        return true;
    }

    bool setTabTimer(int id, long long expireMs) {
        int32_t idx = findIdxById(id);
        if (!isValidIdx(idx)) return false;
        arena[idx].expireEpochMs = expireMs;
        return true;
    }

    bool setZoom(int id, int zoom) {
        int32_t idx = findIdxById(id);
        if (!isValidIdx(idx)) return false;
        arena[idx].zoom = zoom;
        return true;
    }

    int getTabCount() const { return tabCount; }
    int getClosedCount() const { return static_cast<int>(closedTabStack.size()); }

    int getSleepingTabCount() const {
        int sleeping = 0;
        int32_t curr = headIdx;
        int guard = 0;
        while (isValidIdx(curr) && guard++ <= tabCount + 2) {
            if (arena[curr].isSleeping) sleeping++;
            curr = arena[curr].nextIdx;
        }
        return sleeping;
    }

    int getRamSavedMB() const {
        return getSleepingTabCount() * RAM_SAVED_PER_SLEEPING_MB;
    }

    std::vector<SavedTabRecord> exportTabs() const {
        std::vector<SavedTabRecord> records;
        int32_t curr = headIdx;
        int guard = 0;
        while (isValidIdx(curr) && guard++ <= tabCount + 2) {
            records.push_back({arena[curr].id, arena[curr].url, arena[curr].title, arena[curr].isPinned, arena[curr].zoom});
            curr = arena[curr].nextIdx;
        }
        return records;
    }

    std::vector<AdaptiveTabInput> exportAdaptiveInputs() const {
        std::vector<AdaptiveTabInput> out;
        int32_t curr = headIdx;
        int guard = 0;
        while (isValidIdx(curr) && guard++ <= tabCount + 2) {
            const auto& t = arena[curr];
            out.push_back({t.id, t.url, t.title, t.isPinned, t.isSleeping});
            curr = t.nextIdx;
        }
        return out;
    }

    bool reorderByIds(const std::vector<int>& orderedIds) {
        if (orderedIds.size() <= 1 || tabCount <= 1) return false;
        std::vector<int32_t> newOrder;
        std::unordered_set<int32_t> included;
        newOrder.reserve(tabCount);

        for (int id : orderedIds) {
            int32_t idx = findIdxById(id);
            if (isValidIdx(idx) && included.insert(idx).second) {
                newOrder.push_back(idx);
            }
        }
        // Append any untouched active tabs safely so none get lost
        int32_t curr = headIdx;
        int guard = 0;
        while (isValidIdx(curr) && guard++ <= tabCount + 2) {
            if (included.insert(curr).second) {
                newOrder.push_back(curr);
            }
            curr = arena[curr].nextIdx;
        }

        if (newOrder.empty()) return false;
        headIdx = newOrder.front();
        tailIdx = newOrder.back();
        for (size_t i = 0; i < newOrder.size(); ++i) {
            int32_t idx = newOrder[i];
            arena[idx].prevIdx = (i > 0) ? newOrder[i - 1] : -1;
            arena[idx].nextIdx = (i + 1 < newOrder.size()) ? newOrder[i + 1] : -1;
        }
        return true;
    }

    void rebuildFromRecords(const std::vector<SavedTabRecord>& records, int savedActiveTabId) {
        clear(true);
        if (records.empty()) {
            createTab("about:blank", "New Tab");
            return;
        }

        int maxId = 0;
        int32_t restoredActiveIdx = -1;
        for (const auto& rec : records) {
            if (rec.id > maxId) maxId = rec.id;
            int32_t idx = allocNode(TabNode(rec.id, boundUrl(rec.url), rec.title, rec.isPinned, rec.zoom));
            appendIdxToDll(idx);
            touchLru(idx);
            if (rec.id == savedActiveTabId) {
                restoredActiveIdx = idx;
            }
        }
        nextTabId = maxId + 1;
        activeIdx = isValidIdx(restoredActiveIdx) ? restoredActiveIdx : headIdx;
        if (isValidIdx(activeIdx)) {
            touchLru(activeIdx);
        }
        enforceLruSleepBudget();
    }

    std::string toJson() const {
        long long nowMs = getCurrentEpochMs();
        int sleepingCount = getSleepingTabCount();
        int awakeCount = tabCount - sleepingCount;
        int ramSaved = sleepingCount * RAM_SAVED_PER_SLEEPING_MB;

        std::ostringstream ss;
        ss << "{"
           << "\"count\":" << tabCount << ","
           << "\"awakeTabCount\":" << awakeCount << ","
           << "\"sleepingTabCount\":" << sleepingCount << ","
           << "\"ramSavedMB\":" << ramSaved << ","
           << "\"maxActiveTabs\":" << MAX_ACTIVE_TABS << ","
           << "\"activeTabId\":" << getActiveTabId() << ","
           << "\"tabs\":[";

        int32_t curr = headIdx;
        bool first = true;
        int idxCounter = 0;
        int guard = 0;
        while (isValidIdx(curr) && guard++ <= tabCount + 2) {
            if (!first) ss << ",";
            first = false;
            const auto& t = arena[curr];
            int remainingSec = 0;
            if (t.expireEpochMs > nowMs) {
                remainingSec = static_cast<int>((t.expireEpochMs - nowMs + 999) / 1000);
            }
            int prevId = isValidIdx(t.prevIdx) ? arena[t.prevIdx].id : -1;
            int nextId = isValidIdx(t.nextIdx) ? arena[t.nextIdx].id : -1;
            std::string cat = categorizeMetadata(t.url, t.title);
            std::string catColor = categoryColorHex(cat);

            ss << "{"
               << "\"id\":" << t.id << ","
               << "\"url\":\"" << escapeJson(t.url) << "\","
               << "\"title\":\"" << escapeJson(t.title) << "\","
               << "\"favicon\":\"" << escapeJson(t.favicon) << "\","
               << "\"category\":\"" << escapeJson(cat) << "\","
               << "\"categoryColor\":\"" << escapeJson(catColor) << "\","
               << "\"isPinned\":" << (t.isPinned ? "true" : "false") << ","
               << "\"isSleeping\":" << (t.isSleeping ? "true" : "false") << ","
               << "\"isActive\":" << (activeIdx == curr ? "true" : "false") << ","
               << "\"zoom\":" << t.zoom << ","
               << "\"remainingSeconds\":" << remainingSec << ","
               << "\"expireEpochMs\":" << t.expireEpochMs << ","
               << "\"prevId\":" << prevId << ","
               << "\"nextId\":" << nextId << ","
               << "\"index\":" << idxCounter++
               << "}";
            curr = t.nextIdx;
        }
        ss << "],";

        // LRU Order (MRU -> LRU)
        ss << "\"lruOrder\":[";
        int32_t lruCur = lruHeadIdx;
        bool firstLru = true;
        int lruGuard = 0;
        while (isValidIdx(lruCur) && lruGuard++ <= tabCount + 2) {
            if (!firstLru) ss << ",";
            firstLru = false;
            const auto& t = arena[lruCur];
            ss << "{"
               << "\"id\":" << t.id << ","
               << "\"title\":\"" << escapeJson(t.title) << "\","
               << "\"isSleeping\":" << (t.isSleeping ? "true" : "false") << ","
               << "\"isActive\":" << (activeIdx == lruCur ? "true" : "false")
               << "}";
            lruCur = t.lruNextIdx;
        }
        ss << "],";

        // Closed Stack (LIFO, bounded by MAX_CLOSED_TABS = 25)
        ss << "\"closedStack\":[";
        for (int i = static_cast<int>(closedTabStack.size()) - 1; i >= 0; --i) {
            if (i < static_cast<int>(closedTabStack.size()) - 1) ss << ",";
            const auto& snap = closedTabStack[i];
            ss << "{"
               << "\"id\":" << snap.id << ","
               << "\"url\":\"" << escapeJson(snap.url) << "\","
               << "\"title\":\"" << escapeJson(snap.title) << "\","
               << "\"favicon\":\"" << escapeJson(snap.favicon) << "\","
               << "\"closedAt\":\"" << escapeJson(snap.closedAt) << "\""
               << "}";
        }
        ss << "]}";
        return ss.str();
    }
};

} // namespace BrowserDS
