#pragma once
#include <string>
#include <vector>
#include <sstream>
#include <iostream>
#include <algorithm>
#include "HistoryTree.h"

namespace BrowserDS {

struct TabNode {
    int id;
    std::string url;
    std::string title;
    std::string favicon;
    bool isPinned;
    int zoom; // 100 default
    long long expireEpochMs; // 0 if no countdown timer
    std::string createdAt;
    TabNode* prev;
    TabNode* next;

    TabNode(int id, const std::string& url, const std::string& title, bool isPinned = false, int zoom = 100)
        : id(id), url(url), title(title), isPinned(isPinned), zoom(zoom),
          expireEpochMs(0), createdAt(getCurrentIsoTime()), prev(nullptr), next(nullptr) {
        favicon = "https://www.google.com/s2/favicons?domain=" + extractDomain(url) + "&sz=32";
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
    TabNode* head;
    TabNode* tail;
    TabNode* activeTab;
    int tabCount;
    int nextTabId;
    std::vector<TabSnapshot> closedTabStack; // LIFO Stack

public:
    TabList(const std::string& initialUrl = "https://www.wikipedia.org",
            const std::string& initialTitle = "Wikipedia, the free encyclopedia")
        : head(nullptr), tail(nullptr), activeTab(nullptr), tabCount(0), nextTabId(1) {
        createTab(initialUrl, initialTitle);
    }

    ~TabList() {
        clear();
    }

    void clear(bool resetNextId = false) {
        TabNode* curr = head;
        while (curr) {
            TabNode* tmp = curr->next;
            delete curr;
            curr = tmp;
        }
        head = nullptr;
        tail = nullptr;
        activeTab = nullptr;
        tabCount = 0;
        closedTabStack.clear();
        if (resetNextId) {
            nextTabId = 1;
        }
    }

    TabNode* createTab(const std::string& url = "about:blank", const std::string& title = "New Tab", bool isPinned = false) {
        int id = nextTabId++;
        TabNode* node = new TabNode(id, url, title, isPinned);

        if (!head) {
            head = node;
            tail = node;
        } else {
            tail->next = node;
            node->prev = tail;
            tail = node;
        }
        tabCount++;
        activeTab = node;
        return node;
    }

    TabNode* findTab(int id) const {
        TabNode* curr = head;
        while (curr) {
            if (curr->id == id) return curr;
            curr = curr->next;
        }
        return nullptr;
    }

    bool switchTab(int id) {
        TabNode* node = findTab(id);
        if (node) {
            activeTab = node;
            return true;
        }
        return false;
    }

    bool closeTab(int id) {
        TabNode* node = findTab(id);
        if (!node) return false;

        // Push snapshot to LIFO closed stack
        TabSnapshot snap;
        snap.id = node->id;
        snap.url = node->url;
        snap.title = node->title;
        snap.favicon = node->favicon;
        snap.isPinned = node->isPinned;
        snap.closedAt = getCurrentIsoTime();
        closedTabStack.push_back(snap);

        // Adjust active tab if closing active
        if (activeTab == node) {
            if (node->next) {
                activeTab = node->next;
            } else if (node->prev) {
                activeTab = node->prev;
            } else {
                activeTab = nullptr;
            }
        }

        // Unlink from Doubly Linked List
        if (node->prev) {
            node->prev->next = node->next;
        } else {
            head = node->next;
        }

        if (node->next) {
            node->next->prev = node->prev;
        } else {
            tail = node->prev;
        }

        delete node;
        tabCount--;

        // If all tabs were closed, spawn a clean New Tab
        if (tabCount == 0) {
            createTab("about:blank", "New Tab");
        }

        return true;
    }

    // LIFO restore last closed tab
    bool restoreTab() {
        if (closedTabStack.empty()) return false;

        TabSnapshot snap = closedTabStack.back();
        closedTabStack.pop_back();

        int id = snap.id;
        if (findTab(id)) {
            id = nextTabId++;
        } else if (id >= nextTabId) {
            nextTabId = id + 1;
        }

        TabNode* node = new TabNode(id, snap.url, snap.title, snap.isPinned);
        node->favicon = snap.favicon;

        if (!head) {
            head = node;
            tail = node;
        } else {
            tail->next = node;
            node->prev = tail;
            tail = node;
        }
        tabCount++;
        activeTab = node;
        return true;
    }

    bool togglePin(int id) {
        TabNode* node = findTab(id);
        if (!node) return false;
        node->isPinned = !node->isPinned;

        if (node->isPinned && node != head) {
            if (node->prev) node->prev->next = node->next;
            if (node->next) node->next->prev = node->prev;
            if (node == tail) tail = node->prev;

            TabNode* curr = head;
            TabNode* lastPinned = nullptr;
            while (curr) {
                if (curr->isPinned) lastPinned = curr;
                curr = curr->next;
            }

            if (!lastPinned) {
                node->prev = nullptr;
                node->next = head;
                head->prev = node;
                head = node;
            } else {
                node->next = lastPinned->next;
                node->prev = lastPinned;
                if (lastPinned->next) {
                    lastPinned->next->prev = node;
                } else {
                    tail = node;
                }
                lastPinned->next = node;
            }
        }
        return true;
    }

    bool moveTab(int id, const std::string& direction) {
        TabNode* node = findTab(id);
        if (!node) return false;

        if (direction == "left" && node->prev) {
            TabNode* prevNode = node->prev;
            TabNode* pprev = prevNode->prev;
            TabNode* nnext = node->next;

            if (pprev) pprev->next = node;
            else head = node;

            node->prev = pprev;
            node->next = prevNode;

            prevNode->prev = node;
            prevNode->next = nnext;

            if (nnext) nnext->prev = prevNode;
            else tail = prevNode;
            return true;
        } else if (direction == "right" && node->next) {
            TabNode* nextNode = node->next;
            TabNode* pprev = node->prev;
            TabNode* nnnext = nextNode->next;

            if (pprev) pprev->next = nextNode;
            else head = nextNode;

            nextNode->prev = pprev;
            nextNode->next = node;

            node->prev = nextNode;
            node->next = nnnext;

            if (nnnext) nnnext->prev = node;
            else tail = node;
            return true;
        }
        return false;
    }

    bool updateActiveUrl(const std::string& url, const std::string& title) {
        if (!activeTab) return false;
        activeTab->url = url;
        activeTab->title = title.empty() ? url : title;
        activeTab->favicon = "https://www.google.com/s2/favicons?domain=" + extractDomain(url) + "&sz=32";
        return true;
    }

    bool updateTabUrl(int id, const std::string& url, const std::string& title) {
        TabNode* target = (id >= 0) ? findTab(id) : activeTab;
        if (!target) target = activeTab;
        if (!target) return false;
        target->url = url;
        target->title = title.empty() ? url : title;
        target->favicon = "https://www.google.com/s2/favicons?domain=" + extractDomain(url) + "&sz=32";
        return true;
    }

    bool setTabTimer(int id, long long expireMs) {
        TabNode* node = findTab(id);
        if (!node) return false;
        node->expireEpochMs = expireMs;
        return true;
    }

    bool setZoom(int id, int zoom) {
        TabNode* node = findTab(id);
        if (!node) return false;
        node->zoom = zoom;
        return true;
    }

    TabNode* getActiveTab() const {
        return activeTab;
    }

    int getTabCount() const {
        return tabCount;
    }

    int getClosedCount() const {
        return static_cast<int>(closedTabStack.size());
    }

    std::vector<SavedTabRecord> exportTabs() const {
        std::vector<SavedTabRecord> records;
        TabNode* curr = head;
        while (curr) {
            records.push_back({curr->id, curr->url, curr->title, curr->isPinned, curr->zoom});
            curr = curr->next;
        }
        return records;
    }

    void rebuildFromRecords(const std::vector<SavedTabRecord>& records, int savedActiveTabId) {
        clear(true);
        if (records.empty()) {
            createTab("about:blank", "New Tab");
            return;
        }

        int maxId = 0;
        TabNode* restoredActive = nullptr;
        for (const auto& rec : records) {
            if (rec.id > maxId) maxId = rec.id;
            TabNode* node = new TabNode(rec.id, rec.url, rec.title, rec.isPinned, rec.zoom);
            if (!head) {
                head = node;
                tail = node;
            } else {
                tail->next = node;
                node->prev = tail;
                tail = node;
            }
            tabCount++;
            if (rec.id == savedActiveTabId) {
                restoredActive = node;
            }
        }
        nextTabId = maxId + 1;
        activeTab = restoredActive ? restoredActive : head;
    }

    std::string toJson() const {
        long long nowMs = getCurrentEpochMs();
        std::ostringstream ss;
        ss << "{"
           << "\"count\":" << tabCount << ","
           << "\"activeTabId\":" << (activeTab ? activeTab->id : -1) << ","
           << "\"tabs\":[";

        TabNode* curr = head;
        bool first = true;
        int idx = 0;
        while (curr) {
            if (!first) ss << ",";
            first = false;
            int remainingSec = 0;
            if (curr->expireEpochMs > nowMs) {
                remainingSec = static_cast<int>((curr->expireEpochMs - nowMs + 999) / 1000);
            }
            ss << "{"
               << "\"id\":" << curr->id << ","
               << "\"url\":\"" << escapeJson(curr->url) << "\","
               << "\"title\":\"" << escapeJson(curr->title) << "\","
               << "\"favicon\":\"" << escapeJson(curr->favicon) << "\","
               << "\"isPinned\":" << (curr->isPinned ? "true" : "false") << ","
               << "\"isActive\":" << ((activeTab && activeTab->id == curr->id) ? "true" : "false") << ","
               << "\"zoom\":" << curr->zoom << ","
               << "\"remainingSeconds\":" << remainingSec << ","
               << "\"expireEpochMs\":" << curr->expireEpochMs << ","
               << "\"prevId\":" << (curr->prev ? curr->prev->id : -1) << ","
               << "\"nextId\":" << (curr->next ? curr->next->id : -1) << ","
               << "\"index\":" << idx++
               << "}";
            curr = curr->next;
        }
        ss << "],";

        // Closed Stack (LIFO)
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
