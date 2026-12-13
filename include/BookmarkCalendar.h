#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <sstream>
#include <fstream>
#include <algorithm>
#include <iomanip>
#include <ctime>
#include "HistoryTree.h"
#include "AdaptiveEngine.h"

namespace BrowserDS {

struct CalendarBookmark {
    int id;
    std::string title;
    std::string url;
    std::string category;
    std::string dueDate; // YYYY-MM-DD
    std::string dueTime; // HH:MM
    std::string note;
    bool completed;
    long long dueEpochMs;
};

struct CalHeapNode {
    int id;
    long long dueEpochMs;
};

class BookmarkCalendarManager {
private:
    std::vector<CalendarBookmark> items;
    std::unordered_map<int, size_t> idToVectorIdx;
    // O(1) calendar-day lookup keyed by YYYY-MM-DD
    std::unordered_map<std::string, std::vector<int>> dateIndex;
    // Min-Heap ordered by earliest dueEpochMs (active incomplete reminders)
    std::vector<CalHeapNode> minHeap;
    std::string csvPath;
    int nextId;
    long long cachedDueCount = 0;

    static long long parseDueEpochMs(const std::string& dueDate, const std::string& dueTime) {
        std::tm tmVal{};
        tmVal.tm_isdst = -1;
        int y = 0, m = 0, d = 0, hh = 9, mm = 0;
        if (sscanf(dueDate.c_str(), "%d-%d-%d", &y, &m, &d) == 3) {
            if (!dueTime.empty()) {
                sscanf(dueTime.c_str(), "%d:%d", &hh, &mm);
            }
            tmVal.tm_year = y - 1900;
            tmVal.tm_mon = m - 1;
            tmVal.tm_mday = d;
            tmVal.tm_hour = hh;
            tmVal.tm_min = mm;
            tmVal.tm_sec = 0;
            std::time_t tt = std::mktime(&tmVal);
            if (tt != static_cast<std::time_t>(-1)) {
                return static_cast<long long>(tt) * 1000LL;
            }
        }
        return getCurrentEpochMs() + 3600LL * 1000LL;
    }

    static std::string currentDateOffsetDays(int offsetDays) {
        auto now = std::chrono::system_clock::now() + std::chrono::hours(24 * offsetDays);
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm* tmPtr = std::localtime(&tt);
        std::stringstream ss;
        if (tmPtr) ss << std::put_time(tmPtr, "%Y-%m-%d");
        return ss.str();
    }

    static std::string currentTimePlusMinutes(int plusMin) {
        auto now = std::chrono::system_clock::now() + std::chrono::minutes(plusMin);
        std::time_t tt = std::chrono::system_clock::to_time_t(now);
        std::tm* tmPtr = std::localtime(&tt);
        std::stringstream ss;
        if (tmPtr) ss << std::put_time(tmPtr, "%H:%M");
        return ss.str();
    }

    void heapifyUp(size_t idx) {
        while (idx > 0) {
            size_t parent = (idx - 1) / 2;
            if (minHeap[idx].dueEpochMs < minHeap[parent].dueEpochMs) {
                std::swap(minHeap[idx], minHeap[parent]);
                idx = parent;
            } else {
                break;
            }
        }
    }

    void heapifyDown(size_t idx) {
        size_t n = minHeap.size();
        while (idx < n) {
            size_t smallest = idx;
            size_t l = 2 * idx + 1;
            size_t r = 2 * idx + 2;
            if (l < n && minHeap[l].dueEpochMs < minHeap[smallest].dueEpochMs) smallest = l;
            if (r < n && minHeap[r].dueEpochMs < minHeap[smallest].dueEpochMs) smallest = r;
            if (smallest != idx) {
                std::swap(minHeap[idx], minHeap[smallest]);
                idx = smallest;
            } else {
                break;
            }
        }
    }

    void rebuildIndicesAndHeap() {
        idToVectorIdx.clear();
        dateIndex.clear();
        minHeap.clear();
        for (size_t i = 0; i < items.size(); ++i) {
            idToVectorIdx[items[i].id] = i;
            if (!items[i].dueDate.empty()) {
                dateIndex[items[i].dueDate].push_back(items[i].id);
            }
            if (!items[i].completed) {
                minHeap.push_back({items[i].id, items[i].dueEpochMs});
            }
        }
        for (int i = static_cast<int>(minHeap.size()) / 2 - 1; i >= 0; --i) {
            heapifyDown(static_cast<size_t>(i));
        }
        refreshDueCache();
    }

    static std::string escapeCsvField(const std::string& val) {
        std::string out = val;
        for (size_t pos = 0; (pos = out.find('"', pos)) != std::string::npos; pos += 2) {
            out.insert(pos, "\"");
        }
        for (char& c : out) {
            if (c == '\n' || c == '\r') c = ' ';
        }
        return out;
    }

    static std::vector<std::string> parseCsvRow(const std::string& line) {
        std::vector<std::string> cols;
        bool inQuotes = false;
        std::string cur;
        for (size_t i = 0; i < line.size(); ++i) {
            char c = line[i];
            if (c == '"') {
                if (inQuotes && i + 1 < line.size() && line[i + 1] == '"') {
                    cur.push_back('"');
                    i++;
                } else {
                    inQuotes = !inQuotes;
                }
            } else if (c == ',' && !inQuotes) {
                cols.push_back(cur);
                cur.clear();
            } else {
                cur.push_back(c);
            }
        }
        cols.push_back(cur);
        return cols;
    }

public:
    BookmarkCalendarManager(const std::string& path = "data/bookmarks_calendar.csv")
        : csvPath(path), nextId(1) {
        load();
    }

    void load() {
        items.clear();
        nextId = 1;
        std::ifstream file(csvPath);
        if (file.is_open()) {
            std::string line;
            std::getline(file, line); // header
            while (std::getline(file, line)) {
                while (!line.empty() && (line.back() == '\r' || line.back() == '\n')) line.pop_back();
                if (line.empty()) continue;
                auto cols = parseCsvRow(line);
                if (cols.size() >= 8) {
                    try {
                        CalendarBookmark b;
                        b.id = std::stoi(cols[0]);
                        b.title = cols[1];
                        b.url = boundUrl(cols[2]);
                        b.category = cols[3].empty() ? categorizeMetadata(b.url, b.title) : cols[3];
                        b.dueDate = cols[4];
                        b.dueTime = cols[5];
                        b.note = cols[6];
                        b.completed = (cols[7] == "1" || cols[7] == "true");
                        b.dueEpochMs = parseDueEpochMs(b.dueDate, b.dueTime);
                        if (b.id >= nextId) nextId = b.id + 1;
                        items.push_back(std::move(b));
                    } catch (...) {}
                }
            }
            file.close();
        }

        if (items.empty()) {
            std::string today = currentDateOffsetDays(0);
            std::string tomorrow = currentDateOffsetDays(1);
            addInternal("Data Structures Revision", "https://en.wikipedia.org/wiki/Data_structure",
                        "Research", today, currentTimePlusMinutes(45), "Review N-ary Tree & Min-Heap bounds", false, false);
            addInternal("DSA Algorithms Practice", "https://www.geeksforgeeks.org",
                        "Programming", tomorrow, "18:00", "Solve Graph BFS & Trie problems", false, false);
            save();
        } else {
            rebuildIndicesAndHeap();
        }
    }

    void save() const {
        std::ofstream file(csvPath);
        if (!file.is_open()) return;
        file << "id,title,url,category,dueDate,dueTime,note,completed\n";
        for (const auto& b : items) {
            file << b.id << ","
                 << "\"" << escapeCsvField(b.title) << "\","
                 << "\"" << escapeCsvField(b.url) << "\","
                 << "\"" << escapeCsvField(b.category) << "\","
                 << "\"" << escapeCsvField(b.dueDate) << "\","
                 << "\"" << escapeCsvField(b.dueTime) << "\","
                 << "\"" << escapeCsvField(b.note) << "\","
                 << (b.completed ? 1 : 0) << "\n";
        }
        file.close();
    }

private:
    int addInternal(const std::string& title, const std::string& url, const std::string& category,
                    const std::string& dueDate, const std::string& dueTime, const std::string& note,
                    bool completed, bool persistNow) {
        std::string safeUrl = boundUrl(url.empty() ? "https://example.com" : url);
        std::string safeDate = dueDate.empty() ? currentDateOffsetDays(0) : dueDate;
        std::string safeTime = dueTime.empty() ? "23:59" : dueTime;
        std::string safeCat = category.empty() ? categorizeMetadata(safeUrl, title) : category;

        CalendarBookmark b;
        b.id = nextId++;
        b.title = title.empty() ? extractDomain(safeUrl) : title;
        b.url = safeUrl;
        b.category = safeCat;
        b.dueDate = safeDate;
        b.dueTime = safeTime;
        b.note = note;
        b.completed = completed;
        b.dueEpochMs = parseDueEpochMs(b.dueDate, b.dueTime);

        items.push_back(std::move(b));
        rebuildIndicesAndHeap();
        if (persistNow) save();
        return items.back().id;
    }

public:
    int add(const std::string& title, const std::string& url, const std::string& category = "",
            const std::string& dueDate = "", const std::string& dueTime = "", const std::string& note = "") {
        return addInternal(title, url, category, dueDate, dueTime, note, false, true);
    }

    bool toggleCompleted(int id) {
        auto it = idToVectorIdx.find(id);
        if (it == idToVectorIdx.end()) return false;
        items[it->second].completed = !items[it->second].completed;
        rebuildIndicesAndHeap();
        save();
        return true;
    }

    bool removeById(int id) {
        auto it = idToVectorIdx.find(id);
        if (it == idToVectorIdx.end()) return false;
        items.erase(items.begin() + static_cast<ptrdiff_t>(it->second));
        rebuildIndicesAndHeap();
        save();
        return true;
    }

    // O(1) Min-Heap peek used inside 500ms background worker
    void refreshDueCache() {
        long long nowMs = getCurrentEpochMs();
        if (minHeap.empty() || minHeap[0].dueEpochMs > nowMs) {
            cachedDueCount = 0;
            return;
        }
        long long cnt = 0;
        for (const auto& node : minHeap) {
            if (node.dueEpochMs <= nowMs) cnt++;
        }
        cachedDueCount = cnt;
    }

    long long getCachedDueCount() const { return cachedDueCount; }

    std::string dueRemindersJson() const {
        long long nowMs = getCurrentEpochMs();
        std::vector<const CalendarBookmark*> dueList;
        for (const auto& b : items) {
            if (!b.completed && b.dueEpochMs <= nowMs) {
                dueList.push_back(&b);
            }
        }
        std::sort(dueList.begin(), dueList.end(), [](const CalendarBookmark* a, const CalendarBookmark* b) {
            return a->dueEpochMs < b->dueEpochMs;
        });

        const CalendarBookmark* nextUpcoming = nullptr;
        if (!minHeap.empty()) {
            auto it = idToVectorIdx.find(minHeap[0].id);
            if (it != idToVectorIdx.end()) {
                nextUpcoming = &items[it->second];
            }
        }

        std::ostringstream ss;
        ss << "{"
           << "\"dueCount\":" << dueList.size() << ","
           << "\"heapSize\":" << minHeap.size() << ","
           << "\"dueItems\":[";
        for (size_t i = 0; i < dueList.size(); ++i) {
            if (i > 0) ss << ",";
            const auto* b = dueList[i];
            ss << "{"
               << "\"id\":" << b->id << ","
               << "\"title\":\"" << escapeJson(b->title) << "\","
               << "\"url\":\"" << escapeJson(b->url) << "\","
               << "\"category\":\"" << escapeJson(b->category) << "\","
               << "\"color\":\"" << categoryColorHex(b->category) << "\","
               << "\"dueDate\":\"" << escapeJson(b->dueDate) << "\","
               << "\"dueTime\":\"" << escapeJson(b->dueTime) << "\","
               << "\"note\":\"" << escapeJson(b->note) << "\","
               << "\"dueEpochMs\":" << b->dueEpochMs
               << "}";
        }
        ss << "],\"nextDue\":";
        if (nextUpcoming) {
            ss << "{"
               << "\"id\":" << nextUpcoming->id << ","
               << "\"title\":\"" << escapeJson(nextUpcoming->title) << "\","
               << "\"url\":\"" << escapeJson(nextUpcoming->url) << "\","
               << "\"dueDate\":\"" << escapeJson(nextUpcoming->dueDate) << "\","
               << "\"dueTime\":\"" << escapeJson(nextUpcoming->dueTime) << "\","
               << "\"dueEpochMs\":" << nextUpcoming->dueEpochMs
               << "}";
        } else {
            ss << "null";
        }
        ss << "}";
        return ss.str();
    }

    std::string toJson(const std::string& filterDate = "", const std::string& filterMonth = "") const {
        long long nowMs = getCurrentEpochMs();
        std::string today = currentDateOffsetDays(0);

        // Build filtered list using O(1) dateIndex lookup when exact date specified
        std::vector<const CalendarBookmark*> matched;
        if (!filterDate.empty()) {
            auto dit = dateIndex.find(filterDate);
            if (dit != dateIndex.end()) {
                for (int id : dit->second) {
                    auto vit = idToVectorIdx.find(id);
                    if (vit != idToVectorIdx.end()) {
                        matched.push_back(&items[vit->second]);
                    }
                }
            }
        } else {
            for (const auto& b : items) {
                if (!filterMonth.empty() && b.dueDate.rfind(filterMonth, 0) != 0) continue;
                matched.push_back(&b);
            }
        }

        std::sort(matched.begin(), matched.end(), [](const CalendarBookmark* a, const CalendarBookmark* b) {
            if (a->completed != b->completed) return a->completed < b->completed;
            return a->dueEpochMs < b->dueEpochMs;
        });

        int dueCount = 0;
        int todayCount = 0;
        for (const auto& b : items) {
            if (!b.completed && b.dueEpochMs <= nowMs) dueCount++;
            if (!b.completed && b.dueDate == today) todayCount++;
        }

        std::ostringstream ss;
        ss << "{"
           << "\"totalCount\":" << items.size() << ","
           << "\"dueCount\":" << dueCount << ","
           << "\"todayCount\":" << todayCount << ","
           << "\"today\":\"" << today << "\","
           << "\"heapSize\":" << minHeap.size() << ","
           << "\"items\":[";
        for (size_t i = 0; i < matched.size(); ++i) {
            if (i > 0) ss << ",";
            const auto* b = matched[i];
            bool isDue = (!b->completed && b->dueEpochMs <= nowMs);
            ss << "{"
               << "\"id\":" << b->id << ","
               << "\"title\":\"" << escapeJson(b->title) << "\","
               << "\"url\":\"" << escapeJson(b->url) << "\","
               << "\"category\":\"" << escapeJson(b->category) << "\","
               << "\"color\":\"" << categoryColorHex(b->category) << "\","
               << "\"dueDate\":\"" << escapeJson(b->dueDate) << "\","
               << "\"dueTime\":\"" << escapeJson(b->dueTime) << "\","
               << "\"note\":\"" << escapeJson(b->note) << "\","
               << "\"completed\":" << (b->completed ? "true" : "false") << ","
               << "\"isDue\":" << (isDue ? "true" : "false") << ","
               << "\"dueEpochMs\":" << b->dueEpochMs
               << "}";
        }
        ss << "],\"dates\":{";
        bool firstDate = true;
        for (const auto& kv : dateIndex) {
            if (!firstDate) ss << ",";
            firstDate = false;
            ss << "\"" << escapeJson(kv.first) << "\":[";
            for (size_t j = 0; j < kv.second.size(); ++j) {
                if (j > 0) ss << ",";
                int id = kv.second[j];
                auto vit = idToVectorIdx.find(id);
                std::string col = (vit != idToVectorIdx.end()) ? categoryColorHex(items[vit->second].category) : "#38bdf8";
                bool done = (vit != idToVectorIdx.end()) ? items[vit->second].completed : false;
                ss << "{\"id\":" << id << ",\"color\":\"" << col << "\",\"completed\":" << (done ? "true" : "false") << "}";
            }
            ss << "]";
        }
        ss << "}}";
        return ss.str();
    }
};

} // namespace BrowserDS
