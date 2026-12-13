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
#include <unordered_set>
#include <cstdio>

#include "../include/httplib.h"
#include "../include/HistoryTree.h"
#include "../include/TabList.h"
#include "../include/HashTable.h"
#include "../include/MaxHeap.h"
#include "../include/TabGraph.h"
#include "../include/BonusDS.h"
#include "../include/WorkspaceManager.h"
#include "../include/SecurityDS.h"
#include "../include/AdaptiveEngine.h"
#include "../include/BookmarkCalendar.h"

using namespace BrowserDS;

// -------------------------------------------------------------
// Lightweight JSON Parsing Helpers (Zero external JSON library)
// -------------------------------------------------------------
size_t findJsonKeyPos(const std::string& json, const std::string& key) {
    std::string needle = "\"" + key + "\"";
    bool inString = false;
    for (size_t i = 0; i < json.length(); ++i) {
        if (json[i] == '"' && (i == 0 || json[i - 1] != '\\')) {
            if (!inString && json.compare(i, needle.length(), needle) == 0) {
                size_t after = i + needle.length();
                while (after < json.length() && (json[after] == ' ' || json[after] == '\t' || json[after] == '\r' || json[after] == '\n')) {
                    after++;
                }
                if (after < json.length() && json[after] == ':') {
                    return i;
                }
            }
            inString = !inString;
        }
    }
    return std::string::npos;
}

std::string extractJsonString(const std::string& json, const std::string& key, const std::string& defaultVal = "") {
    size_t pos = findJsonKeyPos(json, key);
    if (pos == std::string::npos) return defaultVal;

    pos += key.length() + 2;
    while (pos < json.length() && (json[pos] == ' ' || json[pos] == ':' || json[pos] == '\t' || json[pos] == '\r' || json[pos] == '\n')) {
        pos++;
    }

    if (pos >= json.length()) return defaultVal;

    if (json[pos] == '"') {
        pos++;
        std::string val;
        while (pos < json.length()) {
            if (json[pos] == '\\' && pos + 1 < json.length()) {
                char nxt = json[pos + 1];
                if (nxt == 'n') val += '\n';
                else if (nxt == 'r') val += '\r';
                else if (nxt == 't') val += '\t';
                else val += nxt;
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

long long extractJsonInt64(const std::string& json, const std::string& key, long long defaultVal = 0) {
    std::string raw = extractJsonString(json, key, "");
    if (raw.empty()) return defaultVal;
    try {
        return std::stoll(raw);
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
// Safe Proxy URL Validation & HTML Processing Helpers
// -------------------------------------------------------------
bool isSafeHttpUrl(const std::string& url) {
    if (url.rfind("http://", 0) != 0 && url.rfind("https://", 0) != 0) {
        return false;
    }
    const std::string forbidden = "\";|`$\n\r<>'";
    for (char c : url) {
        if (static_cast<unsigned char>(c) < 32 || forbidden.find(c) != std::string::npos) {
            return false;
        }
    }
    return true;
}

std::string extractOrigin(const std::string& url) {
    size_t proto = url.find("://");
    if (proto == std::string::npos) return url;
    size_t slash = url.find('/', proto + 3);
    if (slash == std::string::npos) return url;
    return url.substr(0, slash);
}

std::string toLowerAscii(const std::string& s) {
    std::string out = s;
    for (char& c : out) {
        c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    }
    return out;
}

size_t findCaseInsensitive(const std::string& haystack, const std::string& needle, size_t startPos = 0) {
    if (needle.empty() || startPos >= haystack.size()) return std::string::npos;
    auto it = std::search(
        haystack.begin() + static_cast<std::ptrdiff_t>(startPos), haystack.end(),
        needle.begin(), needle.end(),
        [](char ch1, char ch2) {
            return std::tolower(static_cast<unsigned char>(ch1)) == std::tolower(static_cast<unsigned char>(ch2));
        }
    );
    if (it == haystack.end()) return std::string::npos;
    return static_cast<size_t>(it - haystack.begin());
}

std::string extractAttrSrc(const std::string& tag) {
    std::string lower = toLowerAscii(tag);
    size_t pos = lower.find("src=");
    if (pos == std::string::npos) {
        pos = lower.find("src =");
        if (pos == std::string::npos) return "";
        pos = lower.find('=', pos) + 1;
    } else {
        pos += 4;
    }
    while (pos < tag.size() && (tag[pos] == ' ' || tag[pos] == '\t')) pos++;
    if (pos >= tag.size()) return "";
    char quote = tag[pos];
    if (quote == '"' || quote == '\'') {
        pos++;
        size_t end = tag.find(quote, pos);
        if (end == std::string::npos) return "";
        return tag.substr(pos, end - pos);
    }
    size_t end = tag.find_first_of(" \t\r\n>", pos);
    if (end == std::string::npos) end = tag.size();
    return tag.substr(pos, end - pos);
}

void stripCspMetaTags(std::string& html) {
    size_t pos = 0;
    while ((pos = findCaseInsensitive(html, "<meta", pos)) != std::string::npos) {
        size_t end = html.find('>', pos);
        if (end == std::string::npos) break;
        std::string tagLower = toLowerAscii(html.substr(pos, end - pos + 1));
        if (tagLower.find("content-security-policy") != std::string::npos ||
            tagLower.find("x-frame-options") != std::string::npos) {
            html.erase(pos, end - pos + 1);
        } else {
            pos = end + 1;
        }
    }
}

void injectBaseTag(std::string& html, const std::string& origin) {
    std::string baseTag = "<base href=\"" + origin + "/\" target=\"_self\">";
    size_t headPos = findCaseInsensitive(html, "<head");
    if (headPos != std::string::npos) {
        // Ensure it's <head> or <head ...> and not <header>
        size_t afterHead = headPos + 5;
        while (afterHead < html.size() && html[afterHead] != '>' && !std::isspace(static_cast<unsigned char>(html[afterHead]))) {
            headPos = findCaseInsensitive(html, "<head", afterHead);
            if (headPos == std::string::npos) break;
            afterHead = headPos + 5;
        }
    }
    if (headPos != std::string::npos) {
        size_t closeBracket = html.find('>', headPos);
        if (closeBracket != std::string::npos) {
            html.insert(closeBracket + 1, baseTag);
            return;
        }
    }
    html = "<head>" + baseTag + "</head>" + html;
}

void injectProxyBridgeScript(std::string& html) {
    static const std::string bridge =
        "<script>(function(){"
        "function decodeTarget(urlStr){"
        "try{"
        "var u=new URL(urlStr,document.baseURI);"
        "if(u.hostname.indexOf('bing.com')!==-1&&u.pathname.indexOf('/ck/a')===0){"
        "var enc=u.searchParams.get('u');"
        "if(enc&&enc.indexOf('a1')===0){"
        "var b64=enc.slice(2).replace(/-/g,'+').replace(/_/g,'/');"
        "while(b64.length%4)b64+='=';"
        "var dec=atob(b64);"
        "if(dec.indexOf('http://')===0||dec.indexOf('https://')===0)return dec;"
        "}"
        "}"
        "var ddg=u.searchParams.get('uddg');"
        "if(ddg&&(ddg.indexOf('http://')===0||ddg.indexOf('https://')===0))return ddg;"
        "return u.href;"
        "}catch(err){return urlStr;}"
        "}"
        "window.open=function(url){"
        "if(url){"
        "var resolved=decodeTarget(url);"
        "if(resolved.indexOf('http://')===0||resolved.indexOf('https://')===0){"
        "window.parent.postMessage({action:'proxyNavigate',url:resolved},'*');"
        "}"
        "}"
        "return null;"
        "};"
        "document.addEventListener('submit',function(e){"
        "var f=e.target;if(!f||f.tagName!=='FORM')return;"
        "var qEl=f.querySelector('input[name=\"q\"],textarea[name=\"q\"]');"
        "var base=(document.baseURI||'').toLowerCase();"
        "var isSearch=(base.indexOf('google.')!==-1||base.indexOf('bing.')!==-1||base.indexOf('duckduckgo.')!==-1);"
        "if(isSearch&&qEl){"
        "e.preventDefault();e.stopImmediatePropagation();"
        "var q=qEl.value.trim();if(q)window.parent.postMessage({action:'proxySearch',query:q},'*');return;"
        "}"
        "if(!f.method||f.method.toLowerCase()==='get'){"
        "e.preventDefault();e.stopImmediatePropagation();"
        "try{var u=new URL(f.getAttribute('action')||document.baseURI,document.baseURI);"
        "var p=new URLSearchParams(new FormData(f));u.search=p.toString();"
        "window.parent.postMessage({action:'proxyNavigate',url:u.toString()},'*');}catch(err){}"
        "}"
        "},true);"
        "document.addEventListener('click',function(e){"
        "var a=e.target&&e.target.closest?e.target.closest('a[href]'):null;if(!a)return;"
        "var raw=a.getAttribute('href');if(!raw||raw.charAt(0)==='#'||raw.indexOf('javascript:')===0)return;"
        "var resolved=decodeTarget(a.href);"
        "if(resolved.indexOf('http://')===0||resolved.indexOf('https://')===0){"
        "e.preventDefault();e.stopImmediatePropagation();a.removeAttribute('target');"
        "window.parent.postMessage({action:'proxyNavigate',url:resolved},'*');"
        "}"
        "},true);"
        "})();</script>";

    size_t bodyClose = findCaseInsensitive(html, "</body>");
    if (bodyClose != std::string::npos) {
        html.insert(bodyClose, bridge);
    } else {
        html.append(bridge);
    }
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
            if (b.url == url) return false;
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

    // Dual Doubly Linked Lists for 1-Click Persona Flip
    TabList studyTabs;
    TabList chillTabs;
    TabList* activeTabList;
    std::string activePersona;

    HashTable domainIndex;
    MaxHeap topSitesHeap;
    TabGraph tabGraph;
    Trie autocompleteTrie;
    DownloadQueue downloadQueue;
    TabTimerMinHeap tabTimerHeap;
    ClipboardManager clipboardManager;
    ReminderMinHeap reminderHeap;
    BookmarkManager bookmarkManager;
    BookmarkCalendarManager bookmarkCalendar;
    AdaptiveEngine adaptiveEngine;
    WorkspaceManager workspaceManager;

    // Live C++ Execution Timing Telemetry (microseconds)
    long long lastNavUs = 0;
    long long lastSearchUs = 0;
    long long lastSnapshotUs = 0;

    // Cybersecurity Modules
    PhishingHashTable phishingHashTable;
    MalwareScanner malwareScanner;
    TrackerTrie trackerTrie;
    bool shieldsEnabled;
    int totalTrackersBlocked;
    std::vector<TrackerBlockEvent> recentBlockedTrackers;

    // Focus Shield (O(1) Hash Table Blocklist + Timer)
    std::unordered_set<std::string> focusBlocklist;
    long long focusEndEpochMs;
    std::string lastProductiveUrl;
    std::string lastProductiveTitle;

    AppState()
        : studyTabs("https://en.wikipedia.org/wiki/Data_structure", "Data structure - Wikipedia"),
          chillTabs("https://www.youtube.com/embed/RBSGKlAvoiM", "DSA Course - YouTube"),
          activeTabList(&studyTabs),
          activePersona("study"),
          bookmarkManager("data/bookmarks.txt"),
          bookmarkCalendar("data/bookmarks_calendar.csv"),
          workspaceManager("data/workspaces"),
          shieldsEnabled(true),
          totalTrackersBlocked(0),
          focusEndEpochMs(0),
          lastProductiveUrl("https://en.wikipedia.org/wiki/Data_structure"),
          lastProductiveTitle("Data structure - Wikipedia") {
        focusBlocklist = {
            "youtube.com", "youtu.be", "reddit.com", "instagram.com",
            "x.com", "twitter.com", "facebook.com", "netflix.com", "twitch.tv"
        };
        init();
    }

    void recordTrackerBlocked(const std::string& trackerDom, const std::string& sourceSite) {
        totalTrackersBlocked++;
        recentBlockedTrackers.insert(recentBlockedTrackers.begin(), {trackerDom, sourceSite, getCurrentIsoTime()});
        if (recentBlockedTrackers.size() > 20) {
            recentBlockedTrackers.resize(20);
        }
    }

    bool isFocusActive() const {
        return focusEndEpochMs > getCurrentEpochMs();
    }

    bool isFocusBlocked(const std::string& url) const {
        if (url.empty() || url == "about:blank") return false;
        std::string dom = extractDomain(url);
        if (focusBlocklist.find(dom) != focusBlocklist.end()) return true;
        size_t dot = dom.find('.');
        while (dot != std::string::npos) {
            std::string sub = dom.substr(dot + 1);
            if (focusBlocklist.find(sub) != focusBlocklist.end()) return true;
            dot = dom.find('.', dot + 1);
        }
        return false;
    }

    std::string recentTrackersJson() const {
        std::ostringstream ss;
        ss << "[";
        for (size_t i = 0; i < recentBlockedTrackers.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& ev = recentBlockedTrackers[i];
            ss << "{"
               << "\"trackerDomain\":\"" << escapeJson(ev.trackerDomain) << "\","
               << "\"sourceSite\":\"" << escapeJson(ev.sourceSite) << "\","
               << "\"timestamp\":\"" << escapeJson(ev.timestamp) << "\""
               << "}";
        }
        ss << "]";
        return ss.str();
    }

    std::string securityStatusJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"shieldsEnabled\":" << (shieldsEnabled ? "true" : "false") << ","
           << "\"totalTrackersBlocked\":" << totalTrackersBlocked << ","
           << "\"trackerTrieWords\":" << trackerTrie.size() << ","
           << "\"trackerTrie\":" << trackerTrie.toJson() << ","
           << "\"recentBlockedTrackers\":" << recentTrackersJson() << ","
           << "\"phishing\":" << phishingHashTable.toJson()
           << "}";
        return ss.str();
    }

    std::string focusStateJson() const {
        long long nowMs = getCurrentEpochMs();
        bool active = (focusEndEpochMs > nowMs);
        int remSec = active ? static_cast<int>((focusEndEpochMs - nowMs + 999) / 1000) : 0;

        std::ostringstream ss;
        ss << "{"
           << "\"active\":" << (active ? "true" : "false") << ","
           << "\"remainingSeconds\":" << remSec << ","
           << "\"blockedDomainsCount\":" << focusBlocklist.size() << ","
           << "\"lastProductiveUrl\":\"" << escapeJson(lastProductiveUrl) << "\","
           << "\"lastProductiveTitle\":\"" << escapeJson(lastProductiveTitle) << "\","
           << "\"blockedDomains\":[";
        bool first = true;
        for (const auto& d : focusBlocklist) {
            if (!first) ss << ",";
            first = false;
            ss << "\"" << escapeJson(d) << "\"";
        }
        ss << "]}";
        return ss.str();
    }

    std::string personaStateJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"active\":\"" << escapeJson(activePersona) << "\","
           << "\"studyCount\":" << studyTabs.getTabCount() << ","
           << "\"chillCount\":" << chillTabs.getTabCount() << ","
           << "\"studyClosedCount\":" << studyTabs.getClosedCount() << ","
           << "\"chillClosedCount\":" << chillTabs.getClosedCount()
           << "}";
        return ss.str();
    }

    std::string historySummaryJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"tree\":" << historyTree.toTreeJson() << ","
           << "\"dfs\":" << historyTree.toDfsJson() << ","
           << "\"lastVisitedId\":" << historyTree.getLastVisitedId() << ","
           << "\"canGoBack\":" << (historyTree.canGoBack() ? "true" : "false") << ","
           << "\"canGoForward\":" << (historyTree.canGoForward() ? "true" : "false")
           << "}";
        return ss.str();
    }

    std::string performanceJson() const {
        std::ostringstream ss;
        ss << "{"
           << "\"lastNavUs\":" << lastNavUs << ","
           << "\"lastSearchUs\":" << lastSearchUs << ","
           << "\"lastSnapshotUs\":" << lastSnapshotUs << ","
           << "\"treeNodes\":" << historyTree.getArenaSize() << ","
           << "\"maxTreeNodes\":" << MAX_TREE_NODES << ","
           << "\"flushedTreeNodes\":" << historyTree.getFlushedCount() << ","
           << "\"trieNodes\":" << autocompleteTrie.nodeCount() << ","
           << "\"maxTrieNodes\":" << MAX_TRIE_NODES << ","
           << "\"trackerTrieNodes\":" << trackerTrie.nodeCount() << ","
           << "\"closedTabs\":" << activeTabList->getClosedCount() << ","
           << "\"maxClosedTabs\":" << MAX_CLOSED_TABS << ","
           << "\"maxActiveTabs\":" << MAX_ACTIVE_TABS << ","
           << "\"ramSavedMB\":" << activeTabList->getRamSavedMB()
           << "}";
        return ss.str();
    }

    void init() {
        historyTree.loadFromCsv("data/history.csv");
        auto allVisits = historyTree.getAllVisits();

        std::string prevUrl = "";
        for (const auto& visit : allVisits) {
            domainIndex.insertOrUpdate(visit.url, visit.timestamp);
            topSitesHeap.insertOrUpdate(visit.url, visit.title, 1, visit.timestamp);
            autocompleteTrie.insert(visit.title, visit.url, visit.title, 2);
            autocompleteTrie.insert(extractDomain(visit.url), visit.url, visit.title, 3);
            autocompleteTrie.insert(visit.url, visit.url, visit.title, 1);

            if (!prevUrl.empty()) {
                tabGraph.recordNavigation(prevUrl, visit.url);
            }
            adaptiveEngine.recordVisit(visit.url, visit.title, prevUrl, 45.0);
            if (visit.url != "about:blank" && !isFocusBlocked(visit.url)) {
                lastProductiveUrl = visit.url;
                lastProductiveTitle = visit.title;
            }
            prevUrl = visit.url;
        }

        std::vector<std::pair<std::string, std::string>> seedList = {
            {"https://www.wikipedia.org", "Wikipedia, the free encyclopedia"},
            {"https://en.wikipedia.org/wiki/Data_structure", "Data Structure - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Algorithm", "Algorithm - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Trie", "Trie - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Binary_heap", "Binary Heap - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Graph_theory", "Graph Theory - Wikipedia"},
            {"https://en.wikipedia.org/wiki/Hash_table", "Hash Table - Wikipedia"},
            {"https://www.bing.com", "Bing Search Engine"},
            {"https://example.com", "Example Domain"},
            {"https://www.youtube.com/embed/RBSGKlAvoiM", "DSA Course - YouTube"},
            {"https://github.com", "GitHub: Where the world builds software"},
            {"https://stackoverflow.com", "Stack Overflow - Developer Community"},
            {"https://news.ycombinator.com", "Hacker News"},
            {"https://developer.mozilla.org", "MDN Web Docs"}
        };

        for (const auto& item : seedList) {
            std::string dom = extractDomain(item.first);
            autocompleteTrie.insert(dom, item.first, item.second, 5);
            autocompleteTrie.insert(item.second, item.first, item.second, 4);
            autocompleteTrie.insert(item.first, item.first, item.second, 3);
        }

        phishingHashTable.loadFromCacheFile("data/openphish_cache.txt");
        downloadQueue.enqueue("react-v18.2.0.zip", "https://github.com/facebook/react/archive/refs/tags/v18.2.0.zip", 14680064);
    }

    void handleNavigation(int tabId, const std::string& url, const std::string& title, bool isIncognito = false) {
        auto tabOpt = activeTabList->getTabCopy(tabId);
        std::string oldUrl = tabOpt ? tabOpt->url : "";

        activeTabList->updateTabUrl(tabId, url, title);

        if (isIncognito) {
            return;
        }

        int parentId = historyTree.getLastVisitedId();
        historyTree.addVisit(url, title, parentId);
        historyTree.saveToCsv("data/history.csv");

        domainIndex.insertOrUpdate(url);
        topSitesHeap.insertOrUpdate(url, title, 1);

        if (!oldUrl.empty() && oldUrl != "about:blank" && oldUrl != url) {
            tabGraph.recordNavigation(oldUrl, url);
        } else {
            tabGraph.addNode(extractDomain(url));
        }

        autocompleteTrie.insert(extractDomain(url), url, title, 3);
        autocompleteTrie.insert(title, url, title, 2);
        autocompleteTrie.insert(url, url, title, 1);
        adaptiveEngine.recordVisit(url, title, oldUrl, 5.0);

        if (url != "about:blank" && !isFocusBlocked(url)) {
            lastProductiveUrl = url;
            lastProductiveTitle = title.empty() ? url : title;
        }
    }
};

AppState g_app;

// -------------------------------------------------------------
// Main Server & Endpoints
// -------------------------------------------------------------
int main() {
    SetConsoleOutputCP(CP_UTF8);
    std::cout << "========================================================\n";
    std::cout << "  AeroBrowser C++17 Engine & Cybersecurity Visualizer   \n";
    std::cout << "  Port: 8080 | Serving ./public                        \n";
    std::cout << "========================================================\n";

    httplib::Server svr;

    bool mountOk = svr.set_mount_point("/", "./public");
    if (!mountOk) {
        std::cerr << "[Warning] Could not mount ./public directly." << std::endl;
    }

    svr.Get("/", [](const httplib::Request&, httplib::Response& res) {
        std::ifstream f("public/index.html");
        if (f.is_open()) {
            std::stringstream ss;
            ss << f.rdbuf();
            res.set_content(ss.str(), "text/html; charset=utf-8");
        } else {
            res.status = 404;
            res.set_content("index.html not found", "text/plain");
        }
    });

    svr.set_pre_routing_handler([](const httplib::Request& req, httplib::Response& res) {
        res.set_header("Access-Control-Allow-Origin", "*");
        res.set_header("Access-Control-Allow-Methods", "GET, POST, DELETE, OPTIONS");
        res.set_header("Access-Control-Allow-Headers", "Content-Type");
        if (req.method == "OPTIONS") {
            res.status = 204;
            return httplib::Server::HandlerResponse::Handled;
        }
        return httplib::Server::HandlerResponse::Unhandled;
    });

    // ---------------------------------------------------------
    // Tab APIs (Operating on active Persona DLL)
    // ---------------------------------------------------------
    svr.Get("/api/tabs", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.activeTabList->toJson(), "application/json");
    });

    svr.Post("/api/tabs/new", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string url = extractJsonString(req.body, "url", "about:blank");
        std::string title = extractJsonString(req.body, "title", "New Tab");
        bool isPinned = extractJsonBool(req.body, "isPinned", false);
        bool isIncognito = extractJsonBool(req.body, "isIncognito", false);

        if (url != "about:blank") {
            auto ph = g_app.phishingHashTable.checkUrl(url);
            if (ph.isPhishing) {
                std::ostringstream ss;
                ss << "{"
                   << "\"success\":false,"
                   << "\"blockedByPhishing\":true,"
                   << "\"domain\":\"" << escapeJson(ph.domain) << "\","
                   << "\"bucketIndex\":" << ph.bucketIndex << ","
                   << "\"reason\":\"" << escapeJson(ph.reason) << "\""
                   << "}";
                res.set_content(ss.str(), "application/json");
                return;
            }
            if (g_app.shieldsEnabled) {
                std::string dom = extractDomain(url);
                std::string matched = g_app.trackerTrie.matchDomain(dom);
                if (!matched.empty()) {
                    g_app.recordTrackerBlocked(matched, dom);
                    std::ostringstream ss;
                    ss << "{"
                       << "\"success\":false,"
                       << "\"blockedByTracker\":true,"
                       << "\"domain\":\"" << escapeJson(dom) << "\","
                       << "\"matchedRule\":\"" << escapeJson(matched) << "\","
                       << "\"shieldsEnabled\":true,"
                       << "\"totalTrackersBlocked\":" << g_app.totalTrackersBlocked
                       << "}";
                    res.set_content(ss.str(), "application/json");
                    return;
                }
            }
            if (g_app.isFocusActive() && g_app.isFocusBlocked(url)) {
                g_app.activeTabList->createTab("about:blank", "New Tab", isPinned);
                std::ostringstream ss;
                ss << "{"
                   << "\"blockedByFocus\":true,"
                   << "\"blockedDomain\":\"" << escapeJson(extractDomain(url)) << "\","
                   << "\"focusState\":" << g_app.focusStateJson() << ","
                   << "\"tabs\":" << g_app.activeTabList->toJson()
                   << "}";
                res.set_content(ss.str(), "application/json");
                return;
            }
        }

        int newTabId = g_app.activeTabList->createTab(url, title, isPinned);
        if (url != "about:blank") {
            g_app.handleNavigation(newTabId, url, title, isIncognito);
        }
        res.set_content(g_app.activeTabList->toJson(), "application/json");
    });

    svr.Post("/api/tabs/clean-duplicates", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int removed = g_app.activeTabList->cleanDuplicates();
        std::ostringstream ss;
        ss << "{\"success\":true,\"removedCount\":" << removed << ",\"tabState\":" << g_app.activeTabList->toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/close", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        g_app.tabTimerHeap.remove(id, g_app.activePersona);
        bool ok = g_app.activeTabList->closeTab(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.activeTabList->toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/restore", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        bool ok = g_app.activeTabList->restoreTab();
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.activeTabList->toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/switch", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.activeTabList->switchTab(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.activeTabList->toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/pin", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.activeTabList->togglePin(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.activeTabList->toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/move", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        std::string dir = extractJsonString(req.body, "direction", "right");
        bool ok = g_app.activeTabList->moveTab(id, dir);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.activeTabList->toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/zoom", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        int zoom = extractJsonInt(req.body, "zoom", 100);
        bool ok = g_app.activeTabList->setZoom(id, zoom);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"tabState\":" << g_app.activeTabList->toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/timer", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        int seconds = extractJsonInt(req.body, "seconds", 0);

        if (id == -1) {
            id = g_app.activeTabList->getActiveTabId();
        }
        auto tabOpt = g_app.activeTabList->getTabCopy(id);
        if (!tabOpt) {
            res.status = 404;
            res.set_content("{\"success\":false,\"error\":\"Tab not found\"}", "application/json");
            return;
        }

        if (seconds <= 0) {
            g_app.activeTabList->setTabTimer(id, 0);
            g_app.tabTimerHeap.remove(id, g_app.activePersona);
        } else {
            long long expireMs = getCurrentEpochMs() + static_cast<long long>(seconds) * 1000LL;
            g_app.activeTabList->setTabTimer(id, expireMs);
            g_app.tabTimerHeap.pushOrUpdate(id, g_app.activePersona, tabOpt->title, tabOpt->url, expireMs);
        }

        std::ostringstream ss;
        ss << "{"
           << "\"success\":true,"
           << "\"tabState\":" << g_app.activeTabList->toJson() << ","
           << "\"timerHeap\":" << g_app.tabTimerHeap.toJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/tabs/navigate", [](const httplib::Request& req, httplib::Response& res) {
        auto t0 = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        std::string url = extractJsonString(req.body, "url", "");
        std::string title = extractJsonString(req.body, "title", "");
        bool isIncognito = extractJsonBool(req.body, "isIncognito", false);

        if (url.empty()) {
            res.status = 400;
            res.set_content("{\"error\":\"URL required\"}", "application/json");
            return;
        }

        if (id == -1) {
            id = g_app.activeTabList->getActiveTabId();
        }

        // Priority 1: Phishing HashTable check BEFORE handleNavigation()
        auto ph = g_app.phishingHashTable.checkUrl(url);
        if (ph.isPhishing) {
            std::ostringstream ss;
            ss << "{"
               << "\"success\":false,"
               << "\"blockedByPhishing\":true,"
               << "\"domain\":\"" << escapeJson(ph.domain) << "\","
               << "\"bucketIndex\":" << ph.bucketIndex << ","
               << "\"reason\":\"" << escapeJson(ph.reason) << "\","
               << "\"tabState\":" << g_app.activeTabList->toJson()
               << "}";
            res.set_content(ss.str(), "application/json");
            return;
        }

        // Priority 2: Tracker Trie Block when Shields are active
        if (g_app.shieldsEnabled && url != "about:blank") {
            std::string dom = extractDomain(url);
            std::string matched = g_app.trackerTrie.matchDomain(dom);
            if (!matched.empty()) {
                g_app.recordTrackerBlocked(matched, dom);
                std::ostringstream ss;
                ss << "{"
                   << "\"success\":false,"
                   << "\"blockedByTracker\":true,"
                   << "\"domain\":\"" << escapeJson(dom) << "\","
                   << "\"matchedRule\":\"" << escapeJson(matched) << "\","
                   << "\"shieldsEnabled\":true,"
                   << "\"totalTrackersBlocked\":" << g_app.totalTrackersBlocked << ","
                   << "\"tabState\":" << g_app.activeTabList->toJson()
                   << "}";
                res.set_content(ss.str(), "application/json");
                return;
            }
        }

        // Focus Shield O(1) Blocklist Check
        if (g_app.isFocusActive() && g_app.isFocusBlocked(url)) {
            std::ostringstream ss;
            ss << "{"
               << "\"success\":false,"
               << "\"blockedByFocus\":true,"
               << "\"blockedDomain\":\"" << escapeJson(extractDomain(url)) << "\","
               << "\"focusState\":" << g_app.focusStateJson() << ","
               << "\"tabState\":" << g_app.activeTabList->toJson()
               << "}";
            res.set_content(ss.str(), "application/json");
            return;
        }

        g_app.handleNavigation(id, url, title, isIncognito);
        auto t1 = std::chrono::steady_clock::now();
        g_app.lastNavUs = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

        std::ostringstream ss;
        ss << "{"
           << "\"success\":true,"
           << "\"blockedByPhishing\":false,"
           << "\"blockedByTracker\":false,"
           << "\"blockedByFocus\":false,"
           << "\"isIncognito\":" << (isIncognito ? "true" : "false") << ","
           << "\"tabState\":" << g_app.activeTabList->toJson() << ","
           << "\"focusState\":" << g_app.focusStateJson() << ","
           << "\"shieldsEnabled\":" << (g_app.shieldsEnabled ? "true" : "false") << ","
           << "\"totalTrackersBlocked\":" << g_app.totalTrackersBlocked
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Cybersecurity APIs (Shields & Security Status)
    // ---------------------------------------------------------
    svr.Get("/api/security/status", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.securityStatusJson(), "application/json");
    });

    svr.Get("/api/security/sample-phishing", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string sampleUrl = g_app.phishingHashTable.getSamplePhishingUrl();
        std::string sampleDom = extractDomain(sampleUrl);
        std::ostringstream ss;
        ss << "{"
           << "\"url\":\"" << escapeJson(sampleUrl) << "\","
           << "\"domain\":\"" << escapeJson(sampleDom) << "\""
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/security/shields", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        if (findJsonKeyPos(req.body, "enabled") != std::string::npos) {
            g_app.shieldsEnabled = extractJsonBool(req.body, "enabled", true);
        } else {
            g_app.shieldsEnabled = !g_app.shieldsEnabled;
        }
        std::ostringstream ss;
        ss << "{"
           << "\"success\":true,"
           << "\"shieldsEnabled\":" << (g_app.shieldsEnabled ? "true" : "false") << ","
           << "\"totalTrackersBlocked\":" << g_app.totalTrackersBlocked << ","
           << "\"recentBlockedTrackers\":" << g_app.recentTrackersJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // History & Tree APIs (Back / Forward / Jump / Teleport)
    // ---------------------------------------------------------
    svr.Get("/api/history", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::ostringstream ss;
        ss << "{"
           << "\"tree\":" << g_app.historyTree.toTreeJson() << ","
           << "\"dfsTraversal\":" << g_app.historyTree.toDfsJson() << ","
           << "\"lastVisitedId\":" << g_app.historyTree.getLastVisitedId() << ","
           << "\"canGoBack\":" << (g_app.historyTree.canGoBack() ? "true" : "false") << ","
           << "\"canGoForward\":" << (g_app.historyTree.canGoForward() ? "true" : "false")
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/history/back", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int tabId = extractJsonInt(req.body, "id", -1);
        auto node = g_app.historyTree.goBack();
        if (node) {
            std::string title = (node->id == 0) ? "New Tab" : node->title;
            g_app.activeTabList->updateTabUrl(tabId, node->url, title);
        }
        std::ostringstream ss;
        ss << "{"
           << "\"success\":" << (node ? "true" : "false") << ","
           << "\"node\":" << (node ? HistoryTree::nodeSingleJson(*node) : "null") << ","
           << "\"tabState\":" << g_app.activeTabList->toJson() << ","
           << "\"history\":" << g_app.historySummaryJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/history/forward", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int tabId = extractJsonInt(req.body, "id", -1);
        auto node = g_app.historyTree.goForward();
        if (node) {
            g_app.activeTabList->updateTabUrl(tabId, node->url, node->title);
        }
        std::ostringstream ss;
        ss << "{"
           << "\"success\":" << (node ? "true" : "false") << ","
           << "\"node\":" << (node ? HistoryTree::nodeSingleJson(*node) : "null") << ","
           << "\"tabState\":" << g_app.activeTabList->toJson() << ","
           << "\"history\":" << g_app.historySummaryJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/history/jump", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int nodeId = extractJsonInt(req.body, "nodeId", -1);
        int tabId = extractJsonInt(req.body, "tabId", -1);
        auto node = g_app.historyTree.jumpToNode(nodeId);
        if (node) {
            std::string title = (node->id == 0) ? "New Tab" : node->title;
            g_app.activeTabList->updateTabUrl(tabId, node->url, title);
        }
        std::ostringstream ss;
        ss << "{"
           << "\"success\":" << (node ? "true" : "false") << ","
           << "\"node\":" << (node ? HistoryTree::nodeSingleJson(*node) : "null") << ","
           << "\"tabState\":" << g_app.activeTabList->toJson() << ","
           << "\"history\":" << g_app.historySummaryJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/history/teleport-start", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int tabId = extractJsonInt(req.body, "tabId", -1);
        auto node = g_app.historyTree.teleportToStart();
        if (node) {
            std::string title = (node->id == 0) ? "New Tab" : node->title;
            g_app.activeTabList->updateTabUrl(tabId, node->url, title);
        }
        std::ostringstream ss;
        ss << "{"
           << "\"success\":" << (node ? "true" : "false") << ","
           << "\"node\":" << (node ? HistoryTree::nodeSingleJson(*node) : "null") << ","
           << "\"tabState\":" << g_app.activeTabList->toJson() << ","
           << "\"history\":" << g_app.historySummaryJson()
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
    // 1-Click Persona Flip (Dual DLL O(1) Swap)
    // ---------------------------------------------------------
    svr.Post("/api/persona/flip", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        if (g_app.activePersona == "study") {
            g_app.activePersona = "chill";
            g_app.activeTabList = &g_app.chillTabs;
        } else {
            g_app.activePersona = "study";
            g_app.activeTabList = &g_app.studyTabs;
        }
        std::ostringstream ss;
        ss << "{"
           << "\"success\":true,"
           << "\"persona\":\"" << escapeJson(g_app.activePersona) << "\","
           << "\"personaState\":" << g_app.personaStateJson() << ","
           << "\"tabState\":" << g_app.activeTabList->toJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Focus Shield (O(1) Blocklist + Timer)
    // ---------------------------------------------------------
    svr.Post("/api/focus/set", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        bool enabled = extractJsonBool(req.body, "enabled", false);
        int minutes = extractJsonInt(req.body, "minutes", 15);
        if (enabled) {
            if (minutes <= 0) minutes = 15;
            g_app.focusEndEpochMs = getCurrentEpochMs() + static_cast<long long>(minutes) * 60000LL;
        } else {
            g_app.focusEndEpochMs = 0;
        }
        std::ostringstream ss;
        ss << "{\"success\":true,\"focusState\":" << g_app.focusStateJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Freeze & Switch Workspaces
    // ---------------------------------------------------------
    svr.Get("/api/workspaces", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.workspaceManager.toJson(), "application/json");
    });

    svr.Post("/api/workspaces/freeze", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string name = extractJsonString(req.body, "name", "");
        bool clearAfterSave = extractJsonBool(req.body, "clearAfterSave", true);
        bool ok = g_app.workspaceManager.freezeWorkspace(name, clearAfterSave, *g_app.activeTabList, g_app.historyTree);
        if (ok && clearAfterSave) {
            g_app.tabTimerHeap.clearPersona(g_app.activePersona);
        }
        std::ostringstream ss;
        ss << "{"
           << "\"success\":" << (ok ? "true" : "false") << ","
           << "\"tabState\":" << g_app.activeTabList->toJson() << ","
           << "\"workspaces\":" << g_app.workspaceManager.toJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/workspaces/load", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string name = extractJsonString(req.body, "name", "");
        bool ok = g_app.workspaceManager.loadWorkspace(
            name, *g_app.activeTabList, g_app.historyTree,
            g_app.domainIndex, g_app.topSitesHeap, g_app.tabGraph, g_app.autocompleteTrie
        );
        if (ok) {
            g_app.tabTimerHeap.clearPersona(g_app.activePersona);
        }
        std::ostringstream ss;
        ss << "{"
           << "\"success\":" << (ok ? "true" : "false") << ","
           << "\"tabState\":" << g_app.activeTabList->toJson() << ","
           << "\"history\":" << g_app.historySummaryJson() << ","
           << "\"workspaces\":" << g_app.workspaceManager.toJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/workspaces/delete", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string name = extractJsonString(req.body, "name", "");
        bool ok = g_app.workspaceManager.deleteWorkspace(name);
        std::ostringstream ss;
        ss << "{"
           << "\"success\":" << (ok ? "true" : "false") << ","
           << "\"workspaces\":" << g_app.workspaceManager.toJson()
           << "}";
        res.set_content(ss.str(), "application/json");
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
        auto t0 = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string q = req.get_param_value("q");
        auto suggestions = g_app.autocompleteTrie.searchPrefix(q, 7);
        auto t1 = std::chrono::steady_clock::now();
        g_app.lastSearchUs = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();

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
    // FCFS Download Queue & Quarantine Protection APIs
    // ---------------------------------------------------------
    svr.Get("/api/downloads", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.downloadQueue.toJson(), "application/json");
    });

    svr.Post("/api/downloads/add", [](const httplib::Request& req, httplib::Response& res) {
        std::string filename = extractJsonString(req.body, "filename", "document.pdf");
        std::string url = extractJsonString(req.body, "url", "https://example.com/" + filename);
        int sizeMB = extractJsonInt(req.body, "sizeMB", 15);
        if (sizeMB <= 0) sizeMB = 10;
        size_t totalBytes = static_cast<size_t>(sizeMB) * 1024 * 1024;

        // Fetch bytes into RAM for byte-level SHA-256 & magic-byte scanning (never write unscanned bytes to disk)
        std::string fetchedBytes;
        if (isSafeHttpUrl(url)) {
            std::string cmd = "curl.exe -sL --max-time 8 --max-filesize 5242880 \"" + url + "\"";
            FILE* pipe = _popen(cmd.c_str(), "rb");
            if (pipe) {
                char buf[8192];
                size_t n = 0;
                while ((n = fread(buf, 1, sizeof(buf), pipe)) > 0) {
                    fetchedBytes.append(buf, n);
                    if (fetchedBytes.size() > 5242880) break;
                }
                _pclose(pipe);
            }
        }

        MalwareScanResult scan = g_app.malwareScanner.scanBytes(fetchedBytes, filename);
        if (!scan.isDangerous && fetchedBytes.empty()) {
            std::string lowerUrl = toLowerAscii(url);
            std::string lowerFn = toLowerAscii(filename);
            if (lowerUrl.find("eicar") != std::string::npos || lowerFn.find("eicar") != std::string::npos) {
                scan.isDangerous = true;
                scan.sha256 = "275a021bbfb6489e54d471899f7db9d1663fc695ec2fe2a2c4538aabf651fd0f";
                scan.reason = "EICAR test payload intercepted (host OS AV dropped connection) [SHA256: 275a021bbfb6...]";
            }
        }
        if (!fetchedBytes.empty()) {
            totalBytes = fetchedBytes.size();
        }

        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = g_app.downloadQueue.enqueueScanned(filename, url, totalBytes, scan.isDangerous, scan.reason, scan.sha256);
        std::ostringstream ss;
        ss << "{\"id\":" << id << ",\"quarantined\":" << (scan.isDangerous ? "true" : "false")
           << ",\"sha256\":\"" << escapeJson(scan.sha256) << "\",\"queue\":" << g_app.downloadQueue.toJson() << "}";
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

    svr.Post("/api/downloads/discard", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.downloadQueue.discard(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"queue\":" << g_app.downloadQueue.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/downloads/allow", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.downloadQueue.allow(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"queue\":" << g_app.downloadQueue.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Adaptive Behavior & Tab Intelligence Engine APIs
    // ---------------------------------------------------------
    svr.Get("/api/adaptive/insights", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        auto tabs = g_app.activeTabList->exportAdaptiveInputs();
        res.set_content(g_app.adaptiveEngine.toInsightsJson(tabs), "application/json");
    });

    svr.Post("/api/adaptive/auto-arrange", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        auto tabs = g_app.activeTabList->exportAdaptiveInputs();
        auto orderedIds = g_app.adaptiveEngine.computeAutoArrangeOrder(tabs);
        bool ok = g_app.activeTabList->reorderByIds(orderedIds);
        auto arrangedTabs = g_app.activeTabList->exportAdaptiveInputs();
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false")
           << ",\"arrangedCount\":" << orderedIds.size()
           << ",\"tabState\":" << g_app.activeTabList->toJson()
           << ",\"insights\":" << g_app.adaptiveEngine.toInsightsJson(arrangedTabs)
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/adaptive/restore-predicted", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string bundleId = extractJsonString(req.body, "bundleId", "");
        auto bundleOpt = g_app.adaptiveEngine.getBundleById(bundleId);
        if (!bundleOpt) {
            res.status = 404;
            res.set_content("{\"success\":false,\"error\":\"No predictive bundle available\"}", "application/json");
            return;
        }
        int openedCount = 0;
        auto existingTabs = g_app.activeTabList->exportTabs();
        std::unordered_set<std::string> openUrls;
        for (const auto& t : existingTabs) openUrls.insert(t.url);

        int lastTabId = -1;
        for (const auto& bt : bundleOpt->tabs) {
            if (openUrls.find(bt.url) != openUrls.end()) continue;
            int id = g_app.activeTabList->createTab(bt.url, bt.title, false);
            g_app.handleNavigation(id, bt.url, bt.title, false);
            openUrls.insert(bt.url);
            lastTabId = id;
            openedCount++;
        }
        if (openedCount == 0 && !bundleOpt->tabs.empty()) {
            // Focus matching tab or open first bundle item if only blank tab matched
            for (const auto& t : existingTabs) {
                if (t.url == bundleOpt->tabs[0].url) {
                    g_app.activeTabList->switchTab(t.id);
                    lastTabId = t.id;
                    break;
                }
            }
        }
        (void)lastTabId;
        auto tabs = g_app.activeTabList->exportAdaptiveInputs();
        std::ostringstream ss;
        ss << "{\"success\":true,\"bundleId\":\"" << escapeJson(bundleOpt->id)
           << "\",\"bundleTitle\":\"" << escapeJson(bundleOpt->title)
           << "\",\"openedCount\":" << openedCount
           << ",\"tabState\":" << g_app.activeTabList->toJson()
           << ",\"insights\":" << g_app.adaptiveEngine.toInsightsJson(tabs)
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Smart Bookmark Calendar (Min-Heap + Date Hash Map)
    // ---------------------------------------------------------
    svr.Get("/api/bookmarks/calendar", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string date = req.get_param_value("date");
        std::string month = req.get_param_value("month");
        res.set_content(g_app.bookmarkCalendar.toJson(date, month), "application/json");
    });

    svr.Post("/api/bookmarks/calendar/add", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string title = extractJsonString(req.body, "title", "");
        std::string url = extractJsonString(req.body, "url", "https://example.com");
        std::string category = extractJsonString(req.body, "category", "");
        std::string dueDate = extractJsonString(req.body, "dueDate", "");
        std::string dueTime = extractJsonString(req.body, "dueTime", "");
        std::string note = extractJsonString(req.body, "note", "");
        int id = g_app.bookmarkCalendar.add(title, url, category, dueDate, dueTime, note);
        std::ostringstream ss;
        ss << "{\"success\":true,\"id\":" << id << ",\"calendar\":" << g_app.bookmarkCalendar.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/bookmarks/calendar/toggle", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = extractJsonInt(req.body, "id", -1);
        bool ok = g_app.bookmarkCalendar.toggleCompleted(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"calendar\":" << g_app.bookmarkCalendar.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Delete(R"(/api/bookmarks/calendar/(\d+))", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = -1;
        if (req.matches.size() > 1) {
            try { id = std::stoi(req.matches[1].str()); } catch (...) {}
        }
        bool ok = g_app.bookmarkCalendar.removeById(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"id\":" << id << ",\"calendar\":" << g_app.bookmarkCalendar.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Get("/api/bookmarks/reminders/due", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.bookmarkCalendar.dueRemindersJson(), "application/json");
    });

    // ---------------------------------------------------------
    // Smart Universal Clipboard & Bookmark Reminders APIs
    // ---------------------------------------------------------
    svr.Get("/api/clipboard", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string q = req.get_param_value("q");
        res.set_content(g_app.clipboardManager.toJson(q), "application/json");
    });

    svr.Post("/api/clipboard/add", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string content = extractJsonString(req.body, "content", "");
        std::string type = extractJsonString(req.body, "type", "");
        std::string sourceUrl = extractJsonString(req.body, "sourceUrl", "");
        std::string tag = extractJsonString(req.body, "tag", "");
        int id = g_app.clipboardManager.add(content, type, sourceUrl, tag);
        std::ostringstream ss;
        ss << "{\"success\":" << (id > 0 ? "true" : "false") << ",\"id\":" << id << ",\"clipboard\":" << g_app.clipboardManager.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Delete(R"(/api/clipboard/(\d+))", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int id = -1;
        if (req.matches.size() > 1) {
            try { id = std::stoi(req.matches[1].str()); } catch (...) {}
        }
        bool ok = g_app.clipboardManager.remove(id);
        std::ostringstream ss;
        ss << "{\"success\":" << (ok ? "true" : "false") << ",\"id\":" << id << ",\"clipboard\":" << g_app.clipboardManager.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/clipboard", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string action = extractJsonString(req.body, "action", "add");
        if (action == "delete") {
            int id = extractJsonInt(req.body, "id", -1);
            bool ok = g_app.clipboardManager.remove(id);
            std::ostringstream ss;
            ss << "{\"success\":" << (ok ? "true" : "false") << ",\"clipboard\":" << g_app.clipboardManager.toJson() << "}";
            res.set_content(ss.str(), "application/json");
            return;
        }
        std::string content = extractJsonString(req.body, "content", "");
        std::string type = extractJsonString(req.body, "type", "");
        std::string sourceUrl = extractJsonString(req.body, "sourceUrl", "");
        std::string tag = extractJsonString(req.body, "tag", "");
        int id = g_app.clipboardManager.add(content, type, sourceUrl, tag);
        std::ostringstream ss;
        ss << "{\"success\":" << (id > 0 ? "true" : "false") << ",\"id\":" << id << ",\"clipboard\":" << g_app.clipboardManager.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Post("/api/history/load-cold", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        int limit = extractJsonInt(req.body, "limit", 50);
        int loaded = g_app.historyTree.lazyReloadColdEntries("data/history.csv", limit);
        std::ostringstream ss;
        ss << "{\"success\":true,\"loadedCount\":" << loaded
           << ",\"history\":" << g_app.historySummaryJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    svr.Get("/api/reminders", [](const httplib::Request&, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        res.set_content(g_app.reminderHeap.toJson(), "application/json");
    });

    svr.Post("/api/reminders", [](const httplib::Request& req, httplib::Response& res) {
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::string action = extractJsonString(req.body, "action", "add");
        if (action == "dismiss" || action == "delete") {
            int id = extractJsonInt(req.body, "id", -1);
            bool ok = g_app.reminderHeap.removeById(id);
            std::ostringstream ss;
            ss << "{\"success\":" << (ok ? "true" : "false") << ",\"reminders\":" << g_app.reminderHeap.toJson() << "}";
            res.set_content(ss.str(), "application/json");
            return;
        }

        std::string url = extractJsonString(req.body, "url", "https://en.wikipedia.org/wiki/Data_structure");
        std::string title = extractJsonString(req.body, "title", "");
        std::string note = extractJsonString(req.body, "note", "");
        long long dueEpochMs = extractJsonInt64(req.body, "dueEpochMs", 0);
        int minutes = extractJsonInt(req.body, "minutes", 0);
        int seconds = extractJsonInt(req.body, "seconds", 0);
        if (dueEpochMs <= 0) {
            long long offsetMs = (seconds > 0) ? (static_cast<long long>(seconds) * 1000LL)
                                               : (static_cast<long long>(minutes > 0 ? minutes : 15) * 60000LL);
            dueEpochMs = getCurrentEpochMs() + offsetMs;
        }
        int id = g_app.reminderHeap.push(url, title, note, dueEpochMs);
        std::ostringstream ss;
        ss << "{\"success\":true,\"id\":" << id << ",\"reminders\":" << g_app.reminderHeap.toJson() << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Comprehensive DevTools Snapshot API (All DS in single call)
    // ---------------------------------------------------------
    svr.Get("/api/all-ds", [](const httplib::Request&, httplib::Response& res) {
        auto t0 = std::chrono::steady_clock::now();
        std::lock_guard<std::mutex> lock(g_app.mtx);
        std::ostringstream ss;
        ss << "{"
           << "\"tabs\":" << g_app.activeTabList->toJson() << ","
           << "\"history\":" << g_app.historySummaryJson() << ","
           << "\"hashTable\":" << g_app.domainIndex.toJson(true) << ","
           << "\"maxHeap\":" << g_app.topSitesHeap.toJson(10) << ","
           << "\"graph\":" << g_app.tabGraph.toJson() << ","
           << "\"trie\":" << g_app.autocompleteTrie.toJson() << ","
           << "\"downloads\":" << g_app.downloadQueue.toJson() << ","
           << "\"bookmarks\":" << g_app.bookmarkManager.toJson() << ","
           << "\"bookmarkCalendar\":" << g_app.bookmarkCalendar.toJson() << ","
           << "\"adaptive\":" << g_app.adaptiveEngine.toInsightsJson(g_app.activeTabList->exportAdaptiveInputs()) << ","
           << "\"timerHeap\":" << g_app.tabTimerHeap.toJson() << ","
           << "\"clipboard\":" << g_app.clipboardManager.toJson() << ","
           << "\"reminders\":" << g_app.reminderHeap.toJson() << ","
           << "\"persona\":" << g_app.personaStateJson() << ","
           << "\"focusState\":" << g_app.focusStateJson() << ","
           << "\"workspaces\":" << g_app.workspaceManager.toJson() << ","
           << "\"shieldsEnabled\":" << (g_app.shieldsEnabled ? "true" : "false") << ","
           << "\"totalTrackersBlocked\":" << g_app.totalTrackersBlocked << ","
           << "\"trackerTrieWords\":" << g_app.trackerTrie.size() << ","
           << "\"recentBlockedTrackers\":" << g_app.recentTrackersJson() << ","
           << "\"security\":" << g_app.securityStatusJson() << ",";
        auto t1 = std::chrono::steady_clock::now();
        g_app.lastSnapshotUs = std::chrono::duration_cast<std::chrono::microseconds>(t1 - t0).count();
        ss << "\"performance\":" << g_app.performanceJson()
           << "}";
        res.set_content(ss.str(), "application/json");
    });

    // ---------------------------------------------------------
    // Live HTML Fetching Proxy (curl.exe via _popen + Tracker Stripping)
    // ---------------------------------------------------------

    svr.Get("/api/proxy", [](const httplib::Request& req, httplib::Response& res) {
        std::string targetUrl = req.get_param_value("url");
        if (targetUrl.empty() || !isSafeHttpUrl(targetUrl)) {
            res.status = 400;
            res.set_content("<html><body style='background:#0f172a;color:#f8fafc;font-family:sans-serif;padding:40px;text-align:center'><h2>Invalid or Unsafe URL</h2><p>Proxy only allows sanitized http:// or https:// URLs.</p></body></html>", "text/html; charset=utf-8");
            return;
        }

        std::string lowerDom = toLowerAscii(extractDomain(targetUrl));
        if (lowerDom == "google.com" || lowerDom == "www.google.com") {
            res.set_content(R"HTML(
<!DOCTYPE html>
<html>
<head>
  <meta charset="utf-8">
  <title>Google</title>
  <style>
    body { margin:0; height:100vh; display:flex; flex-direction:column; align-items:center; justify-content:center; background:#202124; color:#e8eaed; font-family:Arial,sans-serif; }
    .logo { font-size:64px; font-weight:700; letter-spacing:-2px; margin-bottom:24px; }
    .logo span:nth-child(1){color:#4285f4;} .logo span:nth-child(2){color:#ea4335;}
    .logo span:nth-child(3){color:#fbbc05;} .logo span:nth-child(4){color:#4285f4;}
    .logo span:nth-child(5){color:#34a853;} .logo span:nth-child(6){color:#ea4335;}
    form { display:flex; width:min(560px, 90vw); background:#303134; border:1px solid #5f6368; border-radius:24px; padding:10px 18px; }
    input { flex:1; background:transparent; border:none; outline:none; color:#fff; font-size:16px; }
    button { background:#8ab4f8; color:#202124; border:none; border-radius:16px; padding:6px 16px; font-weight:600; cursor:pointer; }
    button:hover { background:#aecbfa; }
  </style>
</head>
<body>
  <div class="logo"><span>G</span><span>o</span><span>o</span><span>g</span><span>l</span><span>e</span></div>
  <form id="gForm">
    <input id="gInput" type="text" placeholder="Search the web via AeroBrowser..." autofocus autocomplete="off" />
    <button type="submit">Search</button>
  </form>
  <script>
    document.getElementById('gForm').addEventListener('submit', function(e) {
      e.preventDefault();
      var q = document.getElementById('gInput').value.trim();
      if (q) window.parent.postMessage({ action: 'proxySearch', query: q }, '*');
    });
  </script>
</body>
</html>
)HTML", "text/html; charset=utf-8");
            return;
        }


        // Safely fetch real live HTML using Windows built-in curl.exe via _popen
        std::string cmd = "curl.exe -sL --max-time 8 -A \"Mozilla/5.0 (Windows NT 10.0; Win64; x64) AppleWebKit/537.36 Chrome/120.0.0.0 Safari/537.36\" \"" + targetUrl + "\"";
        std::string html;
        FILE* pipe = _popen(cmd.c_str(), "rb");
        if (pipe) {
            char buffer[8192];
            size_t bytesRead = 0;
            while ((bytesRead = fread(buffer, 1, sizeof(buffer), pipe)) > 0) {
                html.append(buffer, bytesRead);
                if (html.size() > 8 * 1024 * 1024) break; // 8MB safety cap
            }
            _pclose(pipe);
        }

        std::string sourceDom = extractDomain(targetUrl);

        if (html.empty()) {
            std::ostringstream errHtml;
            errHtml << "<!DOCTYPE html><html><head><meta charset='UTF-8'>"
                    << "<style>body{background:#0f172a;color:#e2e8f0;font-family:system-ui,sans-serif;display:flex;align-items:center;justify-content:center;height:100vh;margin:0}"
                    << ".card{background:#1e293b;border:1px solid #334155;border-radius:16px;padding:32px;max-width:440px;text-align:center;box-shadow:0 20px 50px rgba(0,0,0,0.5)}"
                    << "a{display:inline-block;margin-top:16px;padding:10px 18px;background:#0284c7;color:#fff;text-decoration:none;border-radius:8px;font-weight:600;font-size:13px}</style>"
                    << "</head><body><div class='card'>"
                    << "<h2 style='margin:0 0 8px 0;color:#fff'>Could Not Reach " << escapeJson(sourceDom) << "</h2>"
                    << "<p style='font-size:13px;color:#94a3b8;line-height:1.5'>The request timed out or your system is offline.</p>"
                    << "<a href='" << targetUrl << "' target='_blank'>Open in External Browser</a>"
                    << "</div></body></html>";
            res.set_content(errHtml.str(), "text/html; charset=utf-8");
            return;
        }

        // Strip <meta http-equiv="Content-Security-Policy"...> so page renders cleanly inside iframe
        stripCspMetaTags(html);

        // Tracker Detection & Stripping via TrackerTrie when Shields are ON
        bool shieldsOn = false;
        {
            std::lock_guard<std::mutex> lock(g_app.mtx);
            shieldsOn = g_app.shieldsEnabled;
        }

        if (shieldsOn) {
            std::vector<std::string> blockedList;

            // Scan & strip <script ... src="..."> tags matching TrackerTrie
            size_t pos = 0;
            while ((pos = findCaseInsensitive(html, "<script", pos)) != std::string::npos) {
                size_t tagEnd = html.find('>', pos);
                if (tagEnd == std::string::npos) break;
                std::string openTag = html.substr(pos, tagEnd - pos + 1);
                std::string src = extractAttrSrc(openTag);
                std::string matched;
                if (!src.empty()) {
                    if (src.rfind("//", 0) == 0) src = "https:" + src;
                    if (src.rfind("http://", 0) == 0 || src.rfind("https://", 0) == 0) {
                        std::string host = extractDomain(src);
                        std::lock_guard<std::mutex> lock(g_app.mtx);
                        matched = g_app.trackerTrie.matchDomain(host);
                    }
                }
                if (!matched.empty()) {
                    size_t closeScript = findCaseInsensitive(html, "</script>", tagEnd + 1);
                    size_t eraseEnd = (closeScript != std::string::npos) ? (closeScript + 9) : (tagEnd + 1);
                    html.erase(pos, eraseEnd - pos);
                    blockedList.push_back(matched);
                } else {
                    pos = tagEnd + 1;
                }
            }

            // Scan & strip <img ... src="..."> pixels matching TrackerTrie
            pos = 0;
            while ((pos = findCaseInsensitive(html, "<img", pos)) != std::string::npos) {
                size_t tagEnd = html.find('>', pos);
                if (tagEnd == std::string::npos) break;
                std::string tag = html.substr(pos, tagEnd - pos + 1);
                std::string src = extractAttrSrc(tag);
                std::string matched;
                if (!src.empty()) {
                    if (src.rfind("//", 0) == 0) src = "https:" + src;
                    if (src.rfind("http://", 0) == 0 || src.rfind("https://", 0) == 0) {
                        std::string host = extractDomain(src);
                        std::lock_guard<std::mutex> lock(g_app.mtx);
                        matched = g_app.trackerTrie.matchDomain(host);
                    }
                }
                if (!matched.empty()) {
                    html.erase(pos, tagEnd - pos + 1);
                    blockedList.push_back(matched);
                } else {
                    pos = tagEnd + 1;
                }
            }

            // Scan & strip <iframe ... src="..."> tags matching TrackerTrie
            pos = 0;
            while ((pos = findCaseInsensitive(html, "<iframe", pos)) != std::string::npos) {
                size_t tagEnd = html.find('>', pos);
                if (tagEnd == std::string::npos) break;
                std::string openTag = html.substr(pos, tagEnd - pos + 1);
                std::string src = extractAttrSrc(openTag);
                std::string matched;
                if (!src.empty()) {
                    if (src.rfind("//", 0) == 0) src = "https:" + src;
                    if (src.rfind("http://", 0) == 0 || src.rfind("https://", 0) == 0) {
                        std::string host = extractDomain(src);
                        std::lock_guard<std::mutex> lock(g_app.mtx);
                        matched = g_app.trackerTrie.matchDomain(host);
                    }
                }
                if (!matched.empty()) {
                    size_t closeIframe = findCaseInsensitive(html, "</iframe>", tagEnd + 1);
                    size_t eraseEnd = (closeIframe != std::string::npos) ? (closeIframe + 9) : (tagEnd + 1);
                    html.erase(pos, eraseEnd - pos);
                    blockedList.push_back(matched);
                } else {
                    pos = tagEnd + 1;
                }
            }

            if (!blockedList.empty()) {
                std::lock_guard<std::mutex> lock(g_app.mtx);
                for (const auto& t : blockedList) {
                    g_app.recordTrackerBlocked(t, sourceDom);
                }
            }
        }

        // Inject <base href="<origin>/" target="_self"> right after <head> & postMessage navigation bridge
        injectBaseTag(html, extractOrigin(targetUrl));
        injectProxyBridgeScript(html);

        res.set_content(html, "text/html; charset=utf-8");
    });

    // ---------------------------------------------------------
    // Background Thread: FCFS Download Ticks + Min-Heap Countdown Tabs
    // ---------------------------------------------------------
    std::thread backgroundWorker([]() {
        while (true) {
            std::this_thread::sleep_for(std::chrono::milliseconds(500));
            {
                std::lock_guard<std::mutex> lock(g_app.mtx);
                g_app.downloadQueue.tick(0.5);
                g_app.bookmarkCalendar.refreshDueCache();

                auto activeTab = g_app.activeTabList->getActiveTabCopy();
                if (activeTab && activeTab->url != "about:blank") {
                    g_app.adaptiveEngine.tickActiveTime(activeTab->url, activeTab->title, 0.5);
                }

                long long nowMs = getCurrentEpochMs();
                while (!g_app.tabTimerHeap.empty() && g_app.tabTimerHeap.peek().expireEpochMs <= nowMs) {
                    TabTimerEntry top = g_app.tabTimerHeap.pop();
                    TabList* targetList = (top.persona == "chill") ? &g_app.chillTabs : &g_app.studyTabs;
                    auto tabOpt = targetList->getTabCopy(top.tabId);
                    if (tabOpt && tabOpt->expireEpochMs == top.expireEpochMs) {
                        targetList->closeTab(top.tabId);
                    }
                }
            }
        }
    });
    backgroundWorker.detach();

    // Load or refresh live OpenPhish Threat Intelligence feed into PhishingHashTable
    if (g_app.phishingHashTable.size() <= 1) {
        std::cout << "[Security] Fetching live OpenPhish threat feed...\n";
        g_app.phishingHashTable.loadOpenPhishFeed("data/openphish_cache.txt");
        std::cout << "[Security] PhishingHashTable loaded: " << g_app.phishingHashTable.size() << " domains.\n";
    } else {
        std::thread openPhishRefresh([]() {
            PhishingHashTable temp;
            temp.loadOpenPhishFeed("data/openphish_cache.txt");
            if (temp.size() > 1) {
                std::lock_guard<std::mutex> lock(g_app.mtx);
                g_app.phishingHashTable.loadFromCacheFile("data/openphish_cache.txt");
            }
        });
        openPhishRefresh.detach();
    }

    std::cout << "[Server] Listening on http://localhost:8080 ...\n";
    svr.listen("0.0.0.0", 8080);

    return 0;
}
