#pragma once
#include <string>
#include <vector>
#include <unordered_map>
#include <unordered_set>
#include <algorithm>
#include <sstream>
#include <fstream>
#include <iomanip>
#include "HistoryTree.h"

namespace BrowserDS {

static constexpr size_t MAX_ADAPTIVE_EDGES = 1000;

inline std::string toLowerCopy(const std::string& s) {
    std::string out = s;
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

// Metadata-only categorization (domain + page title, zero page-body scraping)
inline std::string categorizeMetadata(const std::string& urlOrDomain, const std::string& title = "") {
    if (urlOrDomain == "about:blank") return "General";
    std::string d = toLowerCopy(urlOrDomain);
    if (d.find("://") != std::string::npos) {
        d = extractDomain(d);
    }
    std::string t = toLowerCopy(title);
    std::string combined = d + " " + t;

    if (d.find("github") != std::string::npos ||
        d.find("stackoverflow") != std::string::npos ||
        d.find("geeksforgeeks") != std::string::npos ||
        d.find("leetcode") != std::string::npos ||
        d.find("docs.") != std::string::npos ||
        d.find("developer.mozilla") != std::string::npos ||
        d.find("gitlab") != std::string::npos ||
        d.find("cppreference") != std::string::npos ||
        d.find("news.ycombinator") != std::string::npos ||
        combined.find("data structure") != std::string::npos ||
        combined.find("algorithm") != std::string::npos ||
        combined.find("programming") != std::string::npos ||
        combined.find("c++") != std::string::npos) {
        return "Programming";
    }

    if (d.find("youtube") != std::string::npos ||
        d.find("coursera") != std::string::npos ||
        d.find("udemy") != std::string::npos ||
        d.find("edx") != std::string::npos ||
        d.find("khanacademy") != std::string::npos ||
        d.find("vimeo") != std::string::npos ||
        t.find("course") != std::string::npos ||
        t.find("lecture") != std::string::npos) {
        return "Learning/Media";
    }

    if (d.find("google") != std::string::npos ||
        d.find("wikipedia") != std::string::npos ||
        d.find("scholar") != std::string::npos ||
        d.find("ieee") != std::string::npos ||
        d.find("arxiv") != std::string::npos ||
        d.find("bing") != std::string::npos ||
        d.find("duckduckgo") != std::string::npos ||
        d.find("archive.org") != std::string::npos ||
        t.find("research") != std::string::npos ||
        t.find("paper") != std::string::npos) {
        return "Research";
    }

    if (d.find("instagram") != std::string::npos ||
        d.find("reddit") != std::string::npos ||
        d.find("netflix") != std::string::npos ||
        d == "x.com" || d.find(".x.com") != std::string::npos ||
        d.find("twitter") != std::string::npos ||
        d.find("facebook") != std::string::npos ||
        d.find("twitch") != std::string::npos ||
        d.find("tiktok") != std::string::npos) {
        return "Social/Entertainment";
    }

    return "General";
}

inline std::string categoryColorHex(const std::string& category) {
    if (category == "Programming") return "#38bdf8";          // Sky blue
    if (category == "Research") return "#a78bfa";             // Violet
    if (category == "Learning/Media") return "#34d399";       // Emerald
    if (category == "Social/Entertainment") return "#fb7185"; // Rose
    return "#94a3b8";                                         // Slate (General)
}

inline int categoryOrderWeight(const std::string& category) {
    if (category == "Programming") return 0;
    if (category == "Research") return 1;
    if (category == "Learning/Media") return 2;
    if (category == "General") return 3;
    return 4; // Social/Entertainment
}

struct DomainTelemetry {
    std::string domain;
    std::string lastUrl;
    std::string lastTitle;
    std::string category;
    int visitCount = 0;
    double timeSpentSec = 0.0;
    long long lastVisitedMs = 0;
};

struct CompressedTransitionEdge {
    std::string key;
    std::string fromDomain;
    std::string toDomain;
    std::string category;
    int frequency = 0;
    long long lastSeenMs = 0;
};

struct PredictiveBundleTab {
    std::string url;
    std::string title;
    std::string domain;
    std::string category;
};

struct PredictiveBundle {
    std::string id;
    std::string title;
    std::string category;
    std::string color;
    int score;
    std::vector<PredictiveBundleTab> tabs;
};

struct AdaptiveTabInput {
    int id;
    std::string url;
    std::string title;
    bool isPinned;
    bool isSleeping;
};

class AdaptiveEngine {
private:
    std::unordered_map<std::string, DomainTelemetry> domainStats;
    std::unordered_map<std::string, CompressedTransitionEdge> transitionEdges;
    long long rawTransitionCount = 0;
    size_t flushedEdgesCount = 0;

    void flushColdTransitionsIfNeeded(const std::string& archivePath = "data/history.csv") {
        if (transitionEdges.size() < MAX_ADAPTIVE_EDGES) return;

        // Sort coldest/lowest-frequency 25% of transitions and flush cold summary to archive/free RAM
        std::vector<CompressedTransitionEdge> all;
        all.reserve(transitionEdges.size());
        for (const auto& kv : transitionEdges) {
            all.push_back(kv.second);
        }
        std::sort(all.begin(), all.end(), [](const CompressedTransitionEdge& a, const CompressedTransitionEdge& b) {
            if (a.frequency != b.frequency) return a.frequency < b.frequency;
            return a.lastSeenMs < b.lastSeenMs;
        });

        size_t removeCount = std::min(all.size(), MAX_ADAPTIVE_EDGES / 4);
        (void)archivePath; // Metadata transition cap enforced cleanly in RAM
        for (size_t i = 0; i < removeCount; ++i) {
            transitionEdges.erase(all[i].key);
        }
        flushedEdgesCount += removeCount;
    }

    static std::string canonicalDomainUrl(const std::string& domain, const std::unordered_map<std::string, DomainTelemetry>& stats) {
        auto it = stats.find(domain);
        if (it != stats.end() && !it->second.lastUrl.empty() && it->second.lastUrl != "about:blank") {
            return it->second.lastUrl;
        }
        return "https://" + domain;
    }

public:
    AdaptiveEngine() = default;

    void recordVisit(const std::string& url, const std::string& title, const std::string& prevUrl = "", double seedSeconds = 0.0) {
        if (url.empty() || url == "about:blank") return;
        std::string dom = extractDomain(url);
        if (dom.empty() || dom == "about:blank" || dom == "unknown") return;

        std::string cat = categorizeMetadata(url, title);
        auto& st = domainStats[dom];
        st.domain = dom;
        st.lastUrl = boundUrl(url);
        if (!title.empty()) st.lastTitle = title;
        else if (st.lastTitle.empty()) st.lastTitle = dom;
        st.category = cat;
        st.visitCount++;
        st.timeSpentSec += seedSeconds;
        st.lastVisitedMs = getCurrentEpochMs();

        if (!prevUrl.empty() && prevUrl != "about:blank") {
            std::string prevDom = extractDomain(prevUrl);
            if (!prevDom.empty() && prevDom != "about:blank" && prevDom != "unknown" && prevDom != dom) {
                flushColdTransitionsIfNeeded();
                std::string k = prevDom + "->" + dom;
                auto& edge = transitionEdges[k];
                edge.key = k;
                edge.fromDomain = prevDom;
                edge.toDomain = dom;
                edge.category = cat;
                edge.frequency++;
                edge.lastSeenMs = st.lastVisitedMs;
                rawTransitionCount++;
            }
        }
    }

    void tickActiveTime(const std::string& url, const std::string& title, double deltaSeconds) {
        if (url.empty() || url == "about:blank" || deltaSeconds <= 0.0) return;
        std::string dom = extractDomain(url);
        if (dom.empty() || dom == "about:blank" || dom == "unknown") return;

        auto& st = domainStats[dom];
        if (st.domain.empty()) {
            st.domain = dom;
            st.lastUrl = boundUrl(url);
            st.lastTitle = title.empty() ? dom : title;
            st.category = categorizeMetadata(url, title);
            st.visitCount = 1;
            st.lastVisitedMs = getCurrentEpochMs();
        }
        st.timeSpentSec += deltaSeconds;
    }

    // Build predictive session bundles from compressed co-visit graph & programming/research baselines
    std::vector<PredictiveBundle> buildPredictiveBundles() const {
        std::vector<PredictiveBundle> bundles;

        // Gather top programming & research domains visited by user
        std::vector<DomainTelemetry> progDoms, researchDoms, mediaDoms;
        for (const auto& kv : domainStats) {
            const auto& d = kv.second;
            if (d.category == "Programming") progDoms.push_back(d);
            else if (d.category == "Research") researchDoms.push_back(d);
            else if (d.category == "Learning/Media") mediaDoms.push_back(d);
        }
        auto sortByScore = [](const DomainTelemetry& a, const DomainTelemetry& b) {
            if (a.visitCount != b.visitCount) return a.visitCount > b.visitCount;
            return a.timeSpentSec > b.timeSpentSec;
        };
        std::sort(progDoms.begin(), progDoms.end(), sortByScore);
        std::sort(researchDoms.begin(), researchDoms.end(), sortByScore);
        std::sort(mediaDoms.begin(), mediaDoms.end(), sortByScore);

        // Bundle 1: Coding / Programming Session
        {
            PredictiveBundle b;
            b.id = "programming_session";
            b.category = "Programming";
            b.color = categoryColorHex("Programming");
            b.score = 0;

            std::unordered_set<std::string> used;
            for (const auto& d : progDoms) {
                if (b.tabs.size() >= 3) break;
                b.tabs.push_back({canonicalDomainUrl(d.domain, domainStats), d.lastTitle, d.domain, "Programming"});
                used.insert(d.domain);
                b.score += d.visitCount * 10;
            }
            const std::vector<PredictiveBundleTab> fallbackProg = {
                {"https://github.com", "GitHub: Let's build from here", "github.com", "Programming"},
                {"https://stackoverflow.com", "Stack Overflow - Where Developers Learn", "stackoverflow.com", "Programming"},
                {"https://www.geeksforgeeks.org", "GeeksforGeeks | A computer science portal", "geeksforgeeks.org", "Programming"}
            };
            for (const auto& fb : fallbackProg) {
                if (b.tabs.size() >= 3) break;
                if (used.find(fb.domain) == used.end()) {
                    b.tabs.push_back(fb);
                    used.insert(fb.domain);
                }
            }
            std::string summary;
            for (size_t i = 0; i < b.tabs.size(); ++i) {
                if (i > 0) summary += " + ";
                summary += b.tabs[i].domain;
            }
            b.title = "Resume Programming Session: " + summary;
            b.score = std::max(b.score, 85);
            bundles.push_back(std::move(b));
        }

        // Bundle 2: Research & CS Study
        {
            PredictiveBundle b;
            b.id = "research_session";
            b.category = "Research";
            b.color = categoryColorHex("Research");
            b.score = 0;

            std::unordered_set<std::string> used;
            for (const auto& d : researchDoms) {
                if (b.tabs.size() >= 3) break;
                b.tabs.push_back({canonicalDomainUrl(d.domain, domainStats), d.lastTitle, d.domain, "Research"});
                used.insert(d.domain);
                b.score += d.visitCount * 9;
            }
            const std::vector<PredictiveBundleTab> fallbackRes = {
                {"https://en.wikipedia.org/wiki/Data_structure", "Data structure - Wikipedia", "en.wikipedia.org", "Research"},
                {"https://developer.mozilla.org", "MDN Web Docs", "developer.mozilla.org", "Programming"},
                {"https://www.google.com", "Google Search", "google.com", "Research"}
            };
            for (const auto& fb : fallbackRes) {
                if (b.tabs.size() >= 3) break;
                if (used.find(fb.domain) == used.end()) {
                    b.tabs.push_back(fb);
                    used.insert(fb.domain);
                }
            }
            std::string summary;
            for (size_t i = 0; i < b.tabs.size(); ++i) {
                if (i > 0) summary += " + ";
                summary += b.tabs[i].domain;
            }
            b.title = "Resume Research Bundle: " + summary;
            b.score = std::max(b.score, 72);
            bundles.push_back(std::move(b));
        }

        // Bundle 3: Top Co-Visit Cluster
        if (!transitionEdges.empty()) {
            std::vector<CompressedTransitionEdge> sortedEdges;
            sortedEdges.reserve(transitionEdges.size());
            for (const auto& kv : transitionEdges) {
                sortedEdges.push_back(kv.second);
            }
            std::sort(sortedEdges.begin(), sortedEdges.end(), [](const CompressedTransitionEdge& a, const CompressedTransitionEdge& b) {
                return a.frequency > b.frequency;
            });

            PredictiveBundle b;
            b.id = "covisit_cluster";
            b.category = sortedEdges[0].category;
            b.color = categoryColorHex(b.category);
            b.score = sortedEdges[0].frequency * 15;

            std::unordered_set<std::string> seen;
            for (const auto& e : sortedEdges) {
                if (b.tabs.size() >= 3) break;
                if (seen.insert(e.fromDomain).second) {
                    b.tabs.push_back({canonicalDomainUrl(e.fromDomain, domainStats), e.fromDomain, e.fromDomain, categorizeMetadata(e.fromDomain)});
                }
                if (b.tabs.size() < 3 && seen.insert(e.toDomain).second) {
                    b.tabs.push_back({canonicalDomainUrl(e.toDomain, domainStats), e.toDomain, e.toDomain, categorizeMetadata(e.toDomain)});
                }
            }
            if (!b.tabs.empty()) {
                b.title = "Frequent Workflow (" + std::to_string(b.tabs.size()) + " tabs): " + b.tabs[0].domain;
                if (b.tabs.size() > 1) b.title += " + " + b.tabs[1].domain;
                bundles.push_back(std::move(b));
            }
        }

        std::sort(bundles.begin(), bundles.end(), [](const PredictiveBundle& a, const PredictiveBundle& b) {
            return a.score > b.score;
        });
        return bundles;
    }

    std::optional<PredictiveBundle> getBundleById(const std::string& bundleId) const {
        auto bundles = buildPredictiveBundles();
        if (bundles.empty()) return std::nullopt;
        if (bundleId.empty()) return bundles[0];
        for (const auto& b : bundles) {
            if (b.id == bundleId) return b;
        }
        return bundles[0];
    }

    // Group open tabs cleanly: pinned tabs stay first, then grouped by category & domain
    std::vector<int> computeAutoArrangeOrder(const std::vector<AdaptiveTabInput>& openTabs) const {
        struct RankedTab {
            int id;
            bool pinned;
            int catRank;
            std::string domain;
            size_t origIdx;
        };
        std::vector<RankedTab> list;
        list.reserve(openTabs.size());
        for (size_t i = 0; i < openTabs.size(); ++i) {
            const auto& t = openTabs[i];
            std::string cat = categorizeMetadata(t.url, t.title);
            list.push_back({t.id, t.isPinned, categoryOrderWeight(cat), extractDomain(t.url), i});
        }
        std::stable_sort(list.begin(), list.end(), [](const RankedTab& a, const RankedTab& b) {
            if (a.pinned != b.pinned) return a.pinned > b.pinned;
            if (a.catRank != b.catRank) return a.catRank < b.catRank;
            if (a.domain != b.domain) return a.domain < b.domain;
            return a.origIdx < b.origIdx;
        });
        std::vector<int> ids;
        ids.reserve(list.size());
        for (const auto& r : list) ids.push_back(r.id);
        return ids;
    }

    std::string toInsightsJson(const std::vector<AdaptiveTabInput>& openTabs) const {
        double prodSec = 0.0, learnSec = 0.0, distractSec = 0.0, genSec = 0.0;
        std::unordered_map<std::string, int> catDomainCounts;
        std::unordered_map<std::string, double> catTimeSec;

        for (const auto& kv : domainStats) {
            const auto& st = kv.second;
            catDomainCounts[st.category]++;
            catTimeSec[st.category] += st.timeSpentSec;
            if (st.category == "Programming" || st.category == "Research") prodSec += st.timeSpentSec;
            else if (st.category == "Learning/Media") learnSec += st.timeSpentSec;
            else if (st.category == "Social/Entertainment") distractSec += st.timeSpentSec;
            else genSec += st.timeSpentSec;
        }
        double totalSec = prodSec + learnSec + distractSec + genSec;
        int productivePercent = (totalSec > 0.0)
            ? static_cast<int>(((prodSec + learnSec) * 100.0) / totalSec + 0.5)
            : 100;

        // Top compressed co-visit edges
        std::vector<CompressedTransitionEdge> sortedEdges;
        sortedEdges.reserve(transitionEdges.size());
        for (const auto& kv : transitionEdges) sortedEdges.push_back(kv.second);
        std::sort(sortedEdges.begin(), sortedEdges.end(), [](const CompressedTransitionEdge& a, const CompressedTransitionEdge& b) {
            return a.frequency > b.frequency;
        });

        auto bundles = buildPredictiveBundles();

        std::ostringstream ss;
        ss << "{"
           << "\"compressedEdgeCount\":" << transitionEdges.size() << ","
           << "\"rawTransitionsCompressed\":" << rawTransitionCount << ","
           << "\"flushedEdgesCount\":" << flushedEdgesCount << ","
           << "\"trackedDomains\":" << domainStats.size() << ",";

        // Category summary
        ss << "\"categories\":[";
        const std::vector<std::string> allCats = {"Programming", "Research", "Learning/Media", "Social/Entertainment", "General"};
        for (size_t i = 0; i < allCats.size(); ++i) {
            if (i > 0) ss << ",";
            const std::string& c = allCats[i];
            int openCnt = 0;
            for (const auto& t : openTabs) {
                if (categorizeMetadata(t.url, t.title) == c) openCnt++;
            }
            int domCnt = catDomainCounts.count(c) ? catDomainCounts.at(c) : 0;
            double sec = catTimeSec.count(c) ? catTimeSec.at(c) : 0.0;
            ss << "{"
               << "\"name\":\"" << escapeJson(c) << "\","
               << "\"color\":\"" << categoryColorHex(c) << "\","
               << "\"openTabs\":" << openCnt << ","
               << "\"domainCount\":" << domCnt << ","
               << "\"timeSpentSec\":" << static_cast<long long>(sec)
               << "}";
        }
        ss << "],";

        // Open tabs classification
        ss << "\"openTabsAnalysis\":[";
        for (size_t i = 0; i < openTabs.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& t = openTabs[i];
            std::string dom = extractDomain(t.url);
            std::string cat = categorizeMetadata(t.url, t.title);
            int visits = 0;
            double secs = 0.0;
            auto it = domainStats.find(dom);
            if (it != domainStats.end()) {
                visits = it->second.visitCount;
                secs = it->second.timeSpentSec;
            }
            ss << "{"
               << "\"tabId\":" << t.id << ","
               << "\"domain\":\"" << escapeJson(dom) << "\","
               << "\"title\":\"" << escapeJson(t.title) << "\","
               << "\"category\":\"" << escapeJson(cat) << "\","
               << "\"color\":\"" << categoryColorHex(cat) << "\","
               << "\"isSleeping\":" << (t.isSleeping ? "true" : "false") << ","
               << "\"visitCount\":" << visits << ","
               << "\"timeSpentSec\":" << static_cast<long long>(secs)
               << "}";
        }
        ss << "],";

        // Co-visit compressed edges (top 15)
        ss << "\"coVisitClusters\":[";
        size_t edgeLim = std::min<size_t>(sortedEdges.size(), 15);
        for (size_t i = 0; i < edgeLim; ++i) {
            if (i > 0) ss << ",";
            const auto& e = sortedEdges[i];
            ss << "{"
               << "\"from\":\"" << escapeJson(e.fromDomain) << "\","
               << "\"to\":\"" << escapeJson(e.toDomain) << "\","
               << "\"frequency\":" << e.frequency << ","
               << "\"category\":\"" << escapeJson(e.category) << "\""
               << "}";
        }
        ss << "],";

        // Time breakdown
        ss << "\"timeBreakdown\":{"
           << "\"productiveSeconds\":" << static_cast<long long>(prodSec) << ","
           << "\"learningSeconds\":" << static_cast<long long>(learnSec) << ","
           << "\"distractionSeconds\":" << static_cast<long long>(distractSec) << ","
           << "\"generalSeconds\":" << static_cast<long long>(genSec) << ","
           << "\"totalSeconds\":" << static_cast<long long>(totalSec) << ","
           << "\"productivePercent\":" << productivePercent
           << "},";

        // Predictive session restoration bundles
        ss << "\"predictiveBundles\":[";
        for (size_t i = 0; i < bundles.size(); ++i) {
            if (i > 0) ss << ",";
            const auto& b = bundles[i];
            ss << "{"
               << "\"id\":\"" << escapeJson(b.id) << "\","
               << "\"title\":\"" << escapeJson(b.title) << "\","
               << "\"category\":\"" << escapeJson(b.category) << "\","
               << "\"color\":\"" << escapeJson(b.color) << "\","
               << "\"score\":" << b.score << ","
               << "\"tabs\":[";
            for (size_t j = 0; j < b.tabs.size(); ++j) {
                if (j > 0) ss << ",";
                const auto& bt = b.tabs[j];
                ss << "{"
                   << "\"url\":\"" << escapeJson(bt.url) << "\","
                   << "\"title\":\"" << escapeJson(bt.title) << "\","
                   << "\"domain\":\"" << escapeJson(bt.domain) << "\","
                   << "\"category\":\"" << escapeJson(bt.category) << "\""
                   << "}";
            }
            ss << "]}";
        }
        ss << "]}";
        return ss.str();
    }
};

} // namespace BrowserDS
